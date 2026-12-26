// =======================================================================
//
// VoxelEdit.h
//
// ブロックの本当の形を相手にする、視線・設置・水の判定。マスを読む関数 at(x, y, z) だけを受け取り、ほかの物には依存しない。
//
//   CastRay : 視線が最初に当たる面。スラブの上の空いた所や、階段のへこみは通り抜ける
//   Aim     : その面へ置く時の、相手のマスと、置いた後の中身。スラブ 2 枚は丸ごとの 1 つになり、水の中では水に浸かる
//   LiquidAt: 点を包む液体。水に浸かったスラブの上の隙間も水の中になる
//
// =======================================================================
#pragma once

#include <cfloat>

#include "VoxelWorld.h"

namespace voxel {


struct RayHit {
	std::array<int, 3> cell{}, before{};           // 当たったマスと、その面の向こうの空いたマス
	std::array<int, 3> normal{};                   // 始まりが中に埋まっていたら 0
	std::array<float, 3> point{};
	float distance = 0.0f;
	Cell block;
};

// 固体にだけ当たる。direction は長さ 1。at は std::optional<Cell> を返し、読めない所で終わる。
template<typename At>
std::optional<RayHit> CastRay(const Rules& rules, const std::array<float, 3>& origin, const std::array<float, 3>& direction, float maxDistance, At&& at){
	std::array<int, 3> cell{}, previous{};
	std::array<float, 3> next{}, delta{};
	for(std::size_t k = 0; k < 3; ++k){
		previous[k] = cell[k] = static_cast<int>(std::floor(origin[k]));
		delta[k] = std::abs(direction[k]) > 1.0e-8f ? 1.0f / std::abs(direction[k]) : FLT_MAX;
		next[k] = delta[k] == FLT_MAX ? FLT_MAX : (direction[k] > 0.0f ? static_cast<float>(cell[k]) + 1.0f - origin[k] : origin[k] - static_cast<float>(cell[k])) * delta[k];
	}
	std::size_t axis = 1;
	float distance = 0.0f;
	while(distance <= maxDistance){
		const std::optional<Cell> block = at(cell[0], cell[1], cell[2]);
		if(!block) return std::nullopt;
		if(rules.Of(block->block).Solid()){
			float nearest = FLT_MAX;
			std::array<int, 3> normal{};
			if(!block->Partial()){
				nearest = distance;
				if(distance > 0.0f) normal[axis] = direction[axis] > 0.0f ? -1 : 1;
			}
			else for(int n = 0; n < 8; ++n) if(Octants(block->state) >> n & 1){
				// 小さな箱へ入る所。箱どうしの境目は、手前の箱の表面より必ず遠い。
				const std::array<int, 3> bit{n & 1, n >> 2, n >> 1 & 1};
				float enter = 0.0f, leave = FLT_MAX;
				std::array<int, 3> side{};
				for(std::size_t k = 0; k < 3; ++k){
					const float low = static_cast<float>(cell[k]) + 0.5f * static_cast<float>(bit[k]) - origin[k], high = low + 0.5f;
					if(delta[k] == FLT_MAX){ if(low > 0.0f || high < 0.0f) leave = -1.0f; continue; }
					const float from = (direction[k] > 0.0f ? low : high) / direction[k], to = (direction[k] > 0.0f ? high : low) / direction[k];
					if(from > enter){ enter = from; side = {}; side[k] = direction[k] > 0.0f ? -1 : 1; }
					leave = (std::min)(leave, to);
				}
				if(enter < leave && enter < nearest){ nearest = enter; normal = side; }
			}
			if(nearest <= maxDistance){
				RayHit hit;
				hit.cell = cell;
				hit.normal = normal;
				hit.distance = nearest;
				hit.block = *block;
				for(std::size_t k = 0; k < 3; ++k){ hit.point[k] = origin[k] + direction[k] * nearest; hit.before[k] = cell[k] + normal[k]; }
				// 面の向こうがふさがっていたら (低い天井の下のスラブなど)、視線が通って来たマスにする。
				const std::optional<Cell> beyond = at(hit.before[0], hit.before[1], hit.before[2]);
				if(!beyond || rules.Of(beyond->block).Solid()) hit.before = previous;
				return hit;
			}
			if(nearest != FLT_MAX) return std::nullopt;
		}
		axis = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2);
		previous = cell;
		distance = next[axis];
		next[axis] += delta[axis];
		cell[axis] += direction[axis] > 0.0f ? 1 : -1;
	}
	return std::nullopt;
}

enum class Build : std::uint8_t { Block, Slab, Stairs };
struct Placing { std::array<int, 3> cell{}; Cell block; };

// lookX, lookZ: 見ている水平の向き。階段はその向きへ上る。置けなければ nullopt。
template<typename At>
std::optional<Placing> Aim(const Rules& rules, const RayHit& hit, BlockId block, Build build, float lookX, float lookZ, At&& at){
	const bool cube = rules.Of(block).Opaque();
	const auto whole = [&](const Cell& old, State half){ return old.block == block && FormOf(old.state) == half; };
	// スラブの空いた側をねらうと、同じマスが埋まる。
	if(cube && build == Build::Slab && ((hit.normal[1] > 0 && whole(hit.block, kSlab)) || (hit.normal[1] < 0 && whole(hit.block, kTopSlab)))) return Placing{hit.cell, block};
	const std::optional<Cell> old = at(hit.before[0], hit.before[1], hit.before[2]);
	if(!old || hit.before == hit.cell) return std::nullopt;
	const float height = hit.point[1] - std::floor(hit.point[1]);
	const bool top = hit.normal[1] < 0 || (hit.normal[1] == 0 && height > 0.5f);
	if(cube && build == Build::Slab && whole(*old, top ? kSlab : kTopSlab)) return Placing{hit.before, block};
	if(rules.Of(old->block).Solid()) return std::nullopt;
	Cell cell{block};
	if(cube && build == Build::Slab) cell.state = top ? kTopSlab : kSlab;
	if(cube && build == Build::Stairs) cell.state = MakeStairs({std::abs(lookX) >= std::abs(lookZ) ? (lookX >= 0.0f ? Facing::East : Facing::West) : (lookZ >= 0.0f ? Facing::North : Facing::South), top});
	if(rules.Of(block).trunk && build == Build::Block) cell.state = MakeLog({hit.normal[0] ? 0 : hit.normal[2] ? 2 : 1});      // 丸太は、置いた面から伸びる向き
	return Placing{hit.before, rules.Soak(cell, *old)};
}

// at の幹が無くなった。そこへ端を向けていた幹に、年輪の見える切り口を付ける。斜めにつながっていた枝は、端の先が空いている時だけ。
// read(place) → std::optional<Cell>、write(place, cell)。
template<typename Read, typename Write>
void CutLogs(const Rules& rules, const std::array<int, 3>& at, Read&& read, Write&& write){
	for(int n = 0; n < 27; ++n){
		const std::array<int, 3> d{n % 3 - 1, n / 9 - 1, n / 3 % 3 - 1};
		const std::array<int, 3> place{at[0] + d[0], at[1] + d[1], at[2] + d[2]};
		const std::optional<Cell> cell = n == 13 ? std::nullopt : read(place);
		if(!cell || !rules.Of(cell->block).trunk || !IsLog(cell->state)) continue;
		Log log = LogOf(cell->state);
		const int side = d[static_cast<std::size_t>(log.axis)];
		if(side == 0 || (side > 0 ? log.low : log.high)) continue;
		if(std::abs(d[0]) + std::abs(d[1]) + std::abs(d[2]) > 1){
			std::array<int, 3> front = place;
			front[static_cast<std::size_t>(log.axis)] -= side;
			if(const std::optional<Cell> next = read(front); !next || rules.Of(next->block).Opaque()) continue;
		}
		(side > 0 ? log.low : log.high) = true;
		write(place, Cell{cell->block, MakeLog(log)});
	}
}

// x, y, z はマスの中の位置 (0..1)。above はその真上のマス。
inline BlockId LiquidAt(const Rules& rules, const Cell& cell, const Cell& above, float x, float y, float z){
	const BlockId liquid = rules.LiquidIn(cell);
	if(!liquid) return kAir;
	const bool whole = rules.Of(cell.block).shape == BlockShape::Liquid;
	if(!whole && cell.Partial() && Octants(cell.state) >> ((x >= 0.5f ? 1 : 0) + (z >= 0.5f ? 2 : 0) + (y >= 0.5f ? 4 : 0)) & 1) return kAir;
	return y < (whole ? LiquidHeight(cell.state) : kLiquidLevel) || rules.LiquidIn(above) ? liquid : kAir;
}

} // namespace voxel
