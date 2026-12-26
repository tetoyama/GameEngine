// =======================================================================
//
// VoxelFlow.h
//
// 水源から広がる液体。変わった所の周りだけを、一段ずつ調べ直す。
//   ・水源 (もとからある川・海、置いた水、水に浸かったブロック) は減らない。流れは水源から 7 マスまで、下へは落ちきるまで
//   ・下に空きがあれば落ちる。落ちた先の床で、また 7 マス広がる。4 マス以内に落ちられる所があれば、そちらへだけ流れる
//   ・2 つ以上の水源に挟まれたマス (下が床か水源) は、水源になる
//   ・水源を断つと、遠い所から順に引く
//
//   Flow::Wake(at)   : そのマスが変わった。周りも調べる
//   Flow::Step(...)  : 1 段進める。書いた数を返す
//   CurrentAt(...)   : そのマスの流れの向きと速さ
//
// Engine に依存しない。
//
// =======================================================================
#pragma once

#include <array>
#include <cstddef>
#include <deque>
#include <optional>
#include <set>
#include <vector>

#include "VoxelRules.h"

namespace voxel {

class Flow {
public:
	using Place = std::array<int, 3>;
	static constexpr std::size_t kMostRead = 512, kMostWrite = 64;       // 1 段で調べる / 変えるマスの上限。残りは次の段で

	void Wake(const Place& at){
		Add(at);
		for(const auto& [dx, dz] : kFacingStep){
			Add({at[0] + dx, at[1], at[2] + dz});
			Add({at[0] + dx, at[1] + 1, at[2] + dz});       // 隣の上の水は、ここが空いたかどうかで広がり方が変わる
		}
		Add({at[0], at[1] + 1, at[2]});
		Add({at[0], at[1] - 1, at[2]});
	}
	void Clear(){ m_queue.clear(); m_waiting.clear(); }
	bool Empty() const { return m_queue.empty(); }

	// read(x, y, z) は std::optional<Cell> (読めない所は nullopt)、write(x, y, z, cell) は成否を返す。書いた所は自分で Wake する。
	template<typename Read, typename Write>
	std::size_t Step(const Rules& rules, Read&& read, Write&& write){
		std::size_t wrote = 0;
		for(std::size_t left = (std::min)(m_queue.size(), kMostRead); left > 0 && wrote < kMostWrite; --left){
			const Place at = m_queue.front();
			m_queue.pop_front();
			m_waiting.erase(at);
			const std::optional<Cell> now = read(at[0], at[1], at[2]);
			if(!now || !Yields(rules, *now)) continue;
			const Cell next = Wanted(rules, at, *now, read);
			if(next.Same(*now) || !write(at[0], at[1], at[2], next)) continue;
			++wrote;
			Wake(at);
		}
		return wrote;
	}

	static bool IsLiquid(const Rules& rules, const Cell& cell){ return rules.Of(cell.block).shape == BlockShape::Liquid; }
	// 水の入って来られるマス: 空気、乾いた草花。
	static bool IsOpen(const Rules& rules, const Cell& cell){ return cell.block == kAir || (rules.Of(cell.block).shape == BlockShape::Cross && !LiquidOf(cell.state)); }

private:
	std::deque<Place> m_queue;
	std::set<Place> m_waiting;

	void Add(const Place& at){ if(m_waiting.insert(at).second) m_queue.push_back(at); }
	static bool Yields(const Rules& rules, const Cell& cell){ return IsOpen(rules, cell) || (IsLiquid(rules, cell) && IsFlowing(cell.state)); }

	template<typename Read>
	static Cell Wanted(const Rules& rules, const Place& at, const Cell& now, Read&& read){
		const Cell dry = IsLiquid(rules, now) ? Cell{} : now;
		const auto get = [&](int x, int y, int z){ return read(x, y, z).value_or(Cell{rules.stone}); };      // 読めない所は壁とみなす
		if(const BlockId above = rules.LiquidIn(get(at[0], at[1] + 1, at[2]))) return {above, kFlowing};
		int best = 8, sources = 0, low = 0;
		BlockId from = kAir;
		for(std::size_t side = 0; side < 4; ++side){
			const Place to{at[0] + kFacingStep[side][0], at[1], at[2] + kFacingStep[side][1]};
			const Cell cell = get(to[0], to[1], to[2]);
			const BlockId liquid = rules.LiquidIn(cell);
			if(!liquid) continue;
			const bool flowing = IsLiquid(rules, cell) && IsFlowing(cell.state);
			const int drop = IsLiquid(rules, cell) ? DropOf(cell.state) : 0;
			if(!flowing && liquid == rules.water){ ++sources; low = (std::max)(low, drop); }
			const Cell under = get(to[0], to[1] - 1, to[2]);
			if(IsOpen(rules, under) || (flowing && rules.LiquidIn(under))) continue;            // まず下へ落ちる
			const int next = flowing ? drop + 1 : (std::min)(drop + 1, 7);
			if(next >= best || !Leads(rules, to, (static_cast<int>(side) + 2) & 3, liquid, get)) continue;
			best = next;
			from = liquid;
		}
		if(sources >= 2){
			const Cell under = get(at[0], at[1] - 1, at[2]);
			if(rules.Of(under.block).Solid() || (rules.LiquidIn(under) && !(IsLiquid(rules, under) && IsFlowing(under.state)))) return {rules.water, static_cast<State>(low)};
		}
		return best < 8 ? Cell{from, static_cast<State>(kFlowing | best)} : dry;
	}

	// from のマスの水は、side の向きへ流れるか。近くに落ちられる所があれば、一番近い向きだけ。
	template<typename Get>
	static bool Leads(const Rules& rules, const Place& from, int side, BlockId liquid, Get&& get){
		const auto passes = [&](const Cell& cell){ return IsOpen(rules, cell) || (cell.block == liquid && IsFlowing(cell.state)); };
		int nearest = 5, own = 5;
		for(int first = 0; first < 4; ++first){
			std::vector<Place> edge{{from[0] + kFacingStep[static_cast<std::size_t>(first)][0], from[1], from[2] + kFacingStep[static_cast<std::size_t>(first)][1]}};
			std::set<Place> seen{from};
			for(int step = 1; step < nearest + (first == side ? 1 : 0) && step <= 4 && !edge.empty(); ++step){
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
	const float length = std::sqrt(flow[0] * flow[0] + flow[2] * flow[2]);
	if(length > 1.0e-3f) for(float& one : flow) one *= (std::min)(length * 6.0f, 1.8f) / length;
	if(Flow::IsLiquid(rules, cell) && IsFlowing(cell.state) && DropOf(cell.state) == 0) flow[1] = -3.0f;
	return flow;
}

} // namespace voxel
