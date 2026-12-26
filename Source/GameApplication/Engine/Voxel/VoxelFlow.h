// =======================================================================
//
// VoxelFlow.h
//
// 水源から広がる液体と、液体どうしの反応。変わった所の周りだけを、一段ずつ調べ直す。
//   ・水源 (もとからある川・海・溶岩、置いた物、水に浸かったブロック) は減らない。水は水源から 7 マスまで、下へは落ちきるまで
//     (届く長さと速さは、液体ごとに Blocks.yaml の flow。溶岩は短く、遅い)
//   ・下に空きがあれば落ちる。落ちた先の床で、また 7 マス広がる。4 マス以内に落ちられる所があれば、そちらへだけ流れる
//   ・2 つ以上の水源に挟まれたマス (下が床か水源) は、水源になる (flow の refill)
//   ・違う液体や、決まったブロックに触れると反応する (Blocks.yaml の contacts)。反応は待たずに起きる
//   ・水源を断つと、遠い所から順に引く
//
//   Flow::Wake(at)   : そのマスが変わった。周りも調べる
//   Flow::Step(...)  : 1 段進める。書いた数を返す
//   Flow::TakeMet()  : 反応した所
//   CurrentAt(...)   : そのマスの流れの向きと速さ
//
// Engine に依存しない。
//
// =======================================================================
#pragma once

#include <array>
#include <cstddef>
#include <cmath>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "VoxelRules.h"

namespace voxel {

class Flow {
public:
	using Place = std::array<int, 3>;
	static constexpr std::size_t kMostRead = 512, kMostWrite = 64;       // 1 段で調べる / 変えるマスの上限。残りは次の段で
	static constexpr float kStep = 0.2f;                                 // 1 段の秒数
	struct Met { Place at; Cell before, after; };

	void Wake(const Place& at){
		Add(at);
		for(const auto& [dx, dz] : kFacingStep){
			Add({at[0] + dx, at[1], at[2] + dz});
			Add({at[0] + dx, at[1] + 1, at[2] + dz});       // 隣の上の水は、ここが空いたかどうかで広がり方が変わる
		}
		Add({at[0], at[1] + 1, at[2]});
		Add({at[0], at[1] - 1, at[2]});
	}
	void Clear(){ m_queue.clear(); m_waiting.clear(); m_later.clear(); }
	bool Empty() const { return m_queue.empty() && m_later.empty(); }
	std::vector<Met> TakeMet(){ return std::exchange(m_met, {}); }

	// read(x, y, z) は std::optional<Cell> (読めない所は nullopt)、write(x, y, z, cell) は成否を返す。書いた所は自分で Wake する。
	template<typename Read, typename Write>
	std::size_t Step(const Rules& rules, Read&& read, Write&& write){
		std::size_t wrote = 0;
		++m_tick;
		// ready: 遅い液体が、自分の番を待ち終えたマス。
		const auto look = [&](const Place& at, bool ready){
			const std::optional<Cell> now = read(at[0], at[1], at[2]);
			if(!now) return;
			if(const std::optional<Cell> made = React(rules, at, *now, read)){
				if(made->Same(*now) || !write(at[0], at[1], at[2], *made)) return;
				if(m_met.size() < 256) m_met.push_back({at, *now, *made});
				++wrote;
				Wake(at);
				return;
			}
			if(!Yields(rules, *now)) return;
			const Cell next = Wanted(rules, at, *now, read);
			if(next.Same(*now)) return;
			const auto wait = static_cast<unsigned>(std::lround(rules.Of(IsLiquid(rules, next) ? next.block : now->block).flow.every / kStep));
			if(wait > 1 && !ready){ m_later.try_emplace(at, m_tick + wait); return; }
			if(!write(at[0], at[1], at[2], next)) return;
			++wrote;
			Wake(at);
		};
		std::vector<Place> due;
		for(auto it = m_later.begin(); it != m_later.end() && due.size() < kMostWrite;){
			if(it->second > m_tick){ ++it; continue; }
			due.push_back(it->first);
			it = m_later.erase(it);
		}
		for(const Place& at : due) look(at, true);
		for(std::size_t left = (std::min)(m_queue.size(), kMostRead); left > 0 && wrote < kMostWrite; --left){
			const Place at = m_queue.front();
			m_queue.pop_front();
			m_waiting.erase(at);
			look(at, false);
		}
		return wrote;
	}

	static bool IsLiquid(const Rules& rules, const Cell& cell){ return rules.Of(cell.block).shape == BlockShape::Liquid; }
	// 水の入って来られるマス: 空気、乾いた草花。
	static bool IsOpen(const Rules& rules, const Cell& cell){ return cell.block == kAir || (rules.Of(cell.block).shape == BlockShape::Cross && !LiquidOf(cell.state)); }

private:
	std::deque<Place> m_queue;
	std::set<Place> m_waiting;
	std::map<Place, unsigned> m_later;                    // 遅い液体が次に動く段
	std::vector<Met> m_met;
	unsigned m_tick = 0;

	void Add(const Place& at){ if(m_waiting.insert(at).second) m_queue.push_back(at); }
	static bool Yields(const Rules& rules, const Cell& cell){ return IsOpen(rules, cell) || (IsLiquid(rules, cell) && IsFlowing(cell.state)); }

	// 触れている物との反応で、このマスが変わる物。
	template<typename Read>
	static std::optional<Cell> React(const Rules& rules, const Place& at, const Cell& now, Read&& read){
		const BlockId liquid = rules.LiquidIn(now);
		if(!rules.reacts[now.block] && !rules.reacts[liquid]) return std::nullopt;
		static constexpr int kSides[6][3]{{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};      // 最後の 2 つが上と下
		std::array<std::optional<Cell>, 6> beside;
		for(std::size_t n = 0; n < 6; ++n) beside[n] = read(at[0] + kSides[n][0], at[1] + kSides[n][1], at[2] + kSides[n][2]);
		const auto holds = [&](std::size_t n, BlockId block){ return beside[n] && (beside[n]->block == block || rules.LiquidIn(*beside[n]) == block); };
		const bool whole = IsLiquid(rules, now);
		for(const Contact& one : rules.contacts){
			if(whole && one.liquid == now.block){
				const BlockId made = IsFlowing(now.state) ? one.flowing : one.source;
				if(made != kKeep) for(std::size_t n = 0; n < 5; ++n) if(holds(n, one.with)) return Cell{made};
			}
			if(now.block != one.with) continue;
			if(whole && one.under != kKeep && holds(4, one.liquid)) return Cell{one.under};
			if(one.other != kKeep) for(std::size_t n = 0; n < 6; ++n) if(holds(n, one.liquid)) return Cell{one.other, rules.Of(now.block).Opaque() && rules.Of(one.other).Opaque() ? now.state : State{0}};      // スラブはスラブのまま変わる
		}
		return std::nullopt;
	}

	template<typename Read>
	static Cell Wanted(const Rules& rules, const Place& at, const Cell& now, Read&& read){
		const Cell dry = IsLiquid(rules, now) ? Cell{} : now;
		const auto get = [&](int x, int y, int z){ return read(x, y, z).value_or(Cell{rules.stone}); };      // 読めない所は壁とみなす
		if(const BlockId above = rules.LiquidIn(get(at[0], at[1] + 1, at[2]))) return {above, kFlowing};
		const BlockId own = IsLiquid(rules, now) ? now.block : kAir;      // もう入っている液体を優先する
		int best = 8, sources = 0, low = 0;
		BlockId from = kAir, filler = kAir;
		for(std::size_t side = 0; side < 4; ++side){
			const Place to{at[0] + kFacingStep[side][0], at[1], at[2] + kFacingStep[side][1]};
			const Cell cell = get(to[0], to[1], to[2]);
			const BlockId liquid = rules.LiquidIn(cell);
			if(!liquid) continue;
			const bool flowing = IsLiquid(rules, cell) && IsFlowing(cell.state);
			const int drop = IsLiquid(rules, cell) ? DropOf(cell.state) : 0;
			if(!flowing && rules.Of(liquid).flow.refill && (!filler || filler == liquid)){ filler = liquid; ++sources; low = (std::max)(low, drop); }
			const Cell under = get(to[0], to[1] - 1, to[2]);
			if(IsOpen(rules, under) || (flowing && rules.LiquidIn(under))) continue;            // まず下へ落ちる
			const int loss = rules.Of(liquid).flow.loss, next = flowing ? drop + loss : (std::min)(drop + loss, 7);
			if(next > 7 || (from == own && own && liquid != own)) continue;
			if((next >= best && !(own && liquid == own && from != own)) || !Leads(rules, to, (static_cast<int>(side) + 2) & 3, liquid, get)) continue;
			best = next;
			from = liquid;
		}
		if(sources >= 2){
			const Cell under = get(at[0], at[1] - 1, at[2]);
			if(rules.Of(under.block).Solid() || (rules.LiquidIn(under) && !(IsLiquid(rules, under) && IsFlowing(under.state)))) return {filler, static_cast<State>(low)};
		}
		return best < 8 ? Cell{from, static_cast<State>(kFlowing | best)} : dry;
	}

	// from のマスの水は、side の向きへ流れるか。近くに落ちられる所があれば、一番近い向きだけ。
	template<typename Get>
	static bool Leads(const Rules& rules, const Place& from, int side, BlockId liquid, Get&& get){
		const auto passes = [&](const Cell& cell){ return IsOpen(rules, cell) || (cell.block == liquid && IsFlowing(cell.state)); };
		const int reach = (std::max)(4 / rules.Of(liquid).flow.loss, 1);
		int nearest = 5, own = 5;
		for(int first = 0; first < 4; ++first){
			std::vector<Place> edge{{from[0] + kFacingStep[static_cast<std::size_t>(first)][0], from[1], from[2] + kFacingStep[static_cast<std::size_t>(first)][1]}};
			std::set<Place> seen{from};
			for(int step = 1; step < nearest + (first == side ? 1 : 0) && step <= reach && !edge.empty(); ++step){
				std::vector<Place> next;
				bool found = false;
				for(const Place& at : edge){
					if(!seen.insert(at).second || !passes(get(at[0], at[1], at[2]))) continue;
					const Cell under = get(at[0], at[1] - 1, at[2]);
					if(passes(under) || rules.LiquidIn(under) == liquid){ found = true; break; }
					for(const auto& [dx, dz] : kFacingStep) next.push_back({at[0] + dx, at[1], at[2] + dz});
				}
				if(found){ if(first == side) own = step; nearest = (std::min)(nearest, step); break; }
				edge = std::move(next);
			}
		}
		return own <= nearest;
	}
};

// 水平の流れ (マス/秒)。高い方から低い方へ。落ちている水は下向き。
template<typename Read>
std::array<float, 3> CurrentAt(const Rules& rules, const Flow::Place& at, Read&& read){
	const Cell cell = read(at[0], at[1], at[2]).value_or(Cell{});
	const BlockId liquid = rules.LiquidIn(cell);
	if(!liquid) return {};
	const auto height = [&](const Cell& one){ return Flow::IsLiquid(rules, one) ? LiquidHeight(one.state) : kLiquidLevel; };
	const float own = height(cell);
	std::array<float, 3> flow{};
	for(const auto& [dx, dz] : kFacingStep){
		const std::optional<Cell> next = read(at[0] + dx, at[1], at[2] + dz);
		if(!next) continue;
		float fall = 0.0f;
		if(rules.LiquidIn(*next) == liquid) fall = own - height(*next);
		else if(Flow::IsOpen(rules, *next)) fall = rules.LiquidIn(read(at[0] + dx, at[1] - 1, at[2] + dz).value_or(Cell{})) == liquid ? own : 0.0f;
		flow[0] += static_cast<float>(dx) * fall;
		flow[2] += static_cast<float>(dz) * fall;
	}
	const float pace = (std::min)(std::sqrt(0.2f / rules.Of(liquid).flow.every), 1.0f);      // 遅い液体は、押す力も弱い
	const float length = std::sqrt(flow[0] * flow[0] + flow[2] * flow[2]);
	if(length > 1.0e-3f) for(float& one : flow) one *= (std::min)(length * 6.0f, 1.8f) / length * pace;
	if(Flow::IsLiquid(rules, cell) && IsFlowing(cell.state) && DropOf(cell.state) == 0) flow[1] = -3.0f * pace;
	return flow;
}

} // namespace voxel
