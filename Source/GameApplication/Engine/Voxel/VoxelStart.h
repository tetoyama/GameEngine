// =======================================================================
//
// VoxelStart.h
//
// 種から世界を始めるための 2 つ。
//   SeedOf    : 人が打った文字 → 種。整数ならその数、それ以外は文字から決まる数 (同じ文字なら、いつも同じ世界)
//   FindStart : どんな種でも、歩き始められる場所。暖かめの開けた陸で、足元が平らで、頭の上が空いている所
//
// =======================================================================
#pragma once

#include <charconv>
#include <string_view>

#include "VoxelWorld.h"

namespace voxel {

// 0 にはならない (0 は「World の YAML の種」の意味)。
inline std::int32_t SeedOf(std::string_view text) noexcept {
	while(!text.empty() && text.front() == ' ') text.remove_prefix(1);
	while(!text.empty() && text.back() == ' ') text.remove_suffix(1);
	std::int32_t number = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	if(error == std::errc{} && end == text.data() + text.size() && number != 0) return number;
	std::uint64_t hash = 0x3c6ef372fe94f82bull;
	for(const char c : text) hash = Mix(hash ^ static_cast<unsigned char>(c)) + 0x9e3779b97f4a7c15ull;
	number = static_cast<std::int32_t>(static_cast<std::uint32_t>(Mix(hash) >> 32));
	return number ? number : 1;
}

struct StartPlace { int x = 0, z = 0; float y = 0.0f; bool land = false; };      // マス (x, z) の真ん中の、立つ高さ y

// (x, z) に近い方から探す。約 25 km 四方に陸が無ければ、land = false で水面か海底の高さを返す。
inline StartPlace FindStart(const World& world, int x, int z){
	constexpr int kStep = 96, kSide = 24, kRings = 5;                             // 荒い格子の幅と、1 枚の辺の数
	const Rules& rules = world.GetRules();
	const float sea = static_cast<float>(rules.terrain.seaLevel);
	struct Spot { float score; int x, z; };

	// 足元の 5 × 5 マスが平らで、乾いていて、上に 3 マス空いている。
	const auto stand = [&](int cx, int cz) -> std::optional<StartPlace> {
		const std::shared_ptr<const Columns> columns = world.ColumnsAt(cx, cz);
		for(int row = 2; row < kChunk - 2; row += 2) for(int column = 2; column < kChunk - 2; column += 2){
			const int top = columns->Top(column, row);
			bool good = true;
			for(int n = 0; n < 25 && good; ++n){
				const int px = column + n % 5 - 2, pz = row + n / 5 - 2;
				good = std::abs(columns->Top(px, pz) - top) <= 1 && columns->Water(px, pz) < columns->Top(px, pz) && !columns->site[static_cast<std::size_t>(pz * kChunk + px)];
			}
			if(!good) continue;
			for(int y = top; y < top + 4 && good; ++y){
				const std::shared_ptr<const Cube> cube = world.MakeCube(cx, CubeOf(y), cz);
				for(int n = 0; n < 9 && good; ++n){
					const Cell cell = cube->CellAt(column + n % 3 - 1, y & 15, row + n / 3 - 1);
					good = !rules.Of(cell.block).Solid() || (y == top && FormOf(cell.state) == kSlab);
				}
			}
			const bool slab = columns->SlabAt(column, row) != Columns::Slab::None;
			if(good) return StartPlace{cx * kChunk + column, cz * kChunk + row, static_cast<float>(top) + (slab ? 0.5f : 0.0f), true};
		}
		return std::nullopt;
	};

	for(int ring = 0; ring <= kRings; ++ring){
		std::vector<Spot> spots;
		for(int tz = -ring; tz <= ring; ++tz) for(int tx = -ring; tx <= ring; ++tx){
			if((std::max)(std::abs(tx), std::abs(tz)) != ring) continue;
			const int left = x + (tx * kSide - kSide / 2) * kStep, front = z + (tz * kSide - kSide / 2) * kStep;
			const std::vector<TerrainColumn> land = world.Land().Region(left, front, kSide, kSide, kStep, true);
			for(int n = 0; n < kSide * kSide; ++n){
				const TerrainColumn& at = land[static_cast<std::size_t>(n)];
				const float height = at.height - sea;
				if(at.HasWater() || height < 3.0f || height > 70.0f || at.slope > 0.35f) continue;
				const int px = left + n % kSide * kStep, pz = front + n / kSide * kStep;
				const Biome& biome = rules.biomes[static_cast<std::size_t>(world.BiomeOf(at, px, pz))];
				// 木のある、暑すぎも寒すぎもしない所を好む。1 点 = 1.5 km 分の近さ。
				const float score = (biome.trees.empty() ? -0.6f : 0.0f) - std::abs(at.temperature - 0.3f) * 1.2f - at.slope * 2.0f - height * 0.006f
					- static_cast<float>(std::hypot(px - x, pz - z)) / 1500.0f;
				spots.push_back({score, px, pz});
			}
		}
		std::stable_sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b){ return a.score > b.score; });
		for(std::size_t n = 0; n < (std::min)(spots.size(), std::size_t{24}); ++n){
			for(int around = 0; around < 9; ++around){
				const int to = (around * 4 + 4) % 9;       // 真ん中のチャンクから
				if(const auto place = stand(CubeOf(spots[n].x) + to % 3 - 1, CubeOf(spots[n].z) + to / 3 - 1)) return *place;
			}
		}
	}
	const std::shared_ptr<const Columns> columns = world.ColumnsAt(CubeOf(x), CubeOf(z));
	return {x, z, static_cast<float>((std::max)(columns->Top(x & 15, z & 15), columns->Water(x & 15, z & 15))), false};
}

} // namespace voxel
