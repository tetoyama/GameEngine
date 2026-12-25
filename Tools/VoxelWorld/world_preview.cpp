// World.yaml を読んで、世界の中身を画像にする。
//   world_preview <World.yaml> <out.png> top     <x> <z> [m/画素]   上から見た地図 (1 m/画素 なら実際のブロック)
//   world_preview <World.yaml> <out.png> section <x> <z>            東西の断面
//   world_preview <World.yaml> <out.png> biomes  <x> <z> [m/画素]   バイオームの色分けと割合
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>

#include "Engine/Voxel/VoxelWorld.h"
#include "image.h"
using namespace voxel;

template<typename Row> static void Parallel(int rows, Row&& row){
	const unsigned count = (std::max)(1u, std::thread::hardware_concurrency() / 2);
	std::vector<std::thread> threads;
	std::atomic<int> next{0};
	for(unsigned n = 0; n < count; ++n) threads.emplace_back([&]{ for(int y; (y = next++) < rows;) row(y); });
	for(auto& thread : threads) thread.join();
}

int main(int argc, char** argv){
	if(argc < 6) return 1;
	const World world(RulesLoader::LoadFile(argv[1]));
	const Rules& rules = world.GetRules();
	for(const std::string& error : rules.errors) std::printf("error %s\n", error.c_str());
	if(rules.biomes.empty()) return 1;
	std::printf("%zu blocks, %zu biomes, %zu cave biomes, %zu patterns\n", rules.blocks.size(), rules.biomes.size(), rules.caveBiomes.size(), rules.patterns.size());
	const int cx = std::atoi(argv[4]), cz = std::atoi(argv[5]);
	const float scale = argc > 6 ? static_cast<float>(std::atof(argv[6])) : 1.0f;
	const auto start = std::chrono::steady_clock::now();
	const auto ms = [&]{ return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };

	if(!std::strcmp(argv[3], "section")){
		constexpr int width = 1536;
		const int bottom = CubeOf(world.BottomLevel()) * kChunk, height = 400 - bottom;
		Image image(width, height);
		const int first = FloorDiv(cx - width / 2, kChunk);
		Parallel(width / kChunk, [&](int n){
			std::shared_ptr<const Cube> cube;
			for(int y = bottom; y < 400; ++y) for(int x = 0; x < kChunk; ++x){
				if((y & 15) == 0 && x == 0) cube = world.MakeCube(first + n, CubeOf(y), CubeOf(cz));
				const BlockId id = cube->Get(x, y & 15, cz & 15);
				const auto& color = rules.Of(id).mapColor;
				if(id == kAir){
					const bool below = y < world.ColumnsAt(first + n, FloorDiv(cz, kChunk))->Top(x, FloorMod(cz, kChunk));
					if(below) image.Set(n * kChunk + x, height - 1 - (y - bottom), 0.04f, 0.03f, 0.05f); else image.Set(n * kChunk + x, height - 1 - (y - bottom), 0.6f, 0.78f, 0.95f);
				}
				else if(id == rules.water) image.Set(n * kChunk + x, height - 1 - (y - bottom), 0.1f, 0.35f, 0.75f);
				else image.Set(n * kChunk + x, height - 1 - (y - bottom), std::sqrt(color[0]), std::sqrt(color[1]), std::sqrt(color[2]));
			}
		});
		std::printf("%d columns %.0f ms\n", width / kChunk, ms());
		return image.Save(argv[2]) ? 0 : 1;
	}
	constexpr int size = 1024;
	Image image(size, size);
	if(!std::strcmp(argv[3], "top")){
		const int fx = FloorDiv(cx - size / 2, kChunk), fz = FloorDiv(cz - size / 2, kChunk), side = size / kChunk;
		std::vector<int> tops(size * size, INT_MIN);
		std::vector<BlockId> ids(size * size);
		Parallel(side * side, [&](int n){
			const int left = n % side * kChunk, near_ = n / side * kChunk;
			int left_over = kChunk * kChunk;
			for(int cube = CubeOf(world.Highest(fx + n % side, fz + n / side) - 1); left_over > 0; --cube){
				const std::shared_ptr<const Cube> blocks = world.MakeCube(fx + n % side, cube, fz + n / side);
				for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
					const auto at = static_cast<std::size_t>((near_ + z) * size + left + x);
					for(int y = kChunk - 1; y >= 0 && tops[at] == INT_MIN; --y){
						const BlockId id = blocks->Get(x, y, z);
						if(id == kAir || rules.Of(id).shape == BlockShape::Cross) continue;
						tops[at] = cube * kChunk + y;
						ids[at] = id;
						--left_over;
					}
				}
			}
		});
		std::printf("%d columns %.0f ms\n", side * side, ms());
		for(int z = 0; z < size; ++z) for(int x = 0; x < size; ++x){
			const int here = tops[static_cast<std::size_t>(z * size + x)], west = tops[static_cast<std::size_t>(z * size + (std::max)(x - 1, 0))], north = tops[static_cast<std::size_t>((std::min)(z + 1, size - 1) * size + x)];
			const auto& color = rules.Of(ids[static_cast<std::size_t>(z * size + x)]).mapColor;
			const float light = (std::clamp)(0.95f + 0.16f * static_cast<float>((std::clamp)(here - west, -3, 3) + (std::clamp)(here - north, -3, 3)), 0.35f, 1.5f);
			image.Set(x, size - 1 - z, std::sqrt(color[0]) * light, std::sqrt(color[1]) * light, std::sqrt(color[2]) * light);
		}
	}
	else{
		std::vector<std::atomic<int>> counts(rules.biomes.size());
		constexpr int part = 32;
		Parallel((size / part) * (size / part), [&](int n){
			const int px = n % (size / part) * part, pz = n / (size / part) * part;
			const double left = cx + (px - size / 2) * scale, bottom = cz + (pz - size / 2) * scale;
			const auto region = world.Land().Region(left, bottom, part, part, scale, scale > 15.0f);
			for(int z = 0; z < part; ++z) for(int x = 0; x < part; ++x){
				const TerrainColumn& column = region[static_cast<std::size_t>(z * part + x)];
				const int biome = world.BiomeOf(column, left + x * scale, bottom + z * scale);
				++counts[static_cast<std::size_t>(biome)];
				const Biome& at = rules.biomes[static_cast<std::size_t>(biome)];
				const BlockId top = !at.trees.empty() && at.treeDensity > 1.0f ? *std::find_if(rules.patterns[static_cast<std::size_t>(at.trees[0])].cells.rbegin(), rules.patterns[static_cast<std::size_t>(at.trees[0])].cells.rend(), [](BlockId id){ return id != kKeep; }) : at.layers.back().block;
				const auto& color = rules.Of(top).mapColor;
				float light = (std::clamp)(1.0f + (column.height - 200.0f) * 0.0012f, 0.7f, 1.3f);
				if(column.HasWater()) image.Set(px + x, size - 1 - pz - z, 0.1f, Lerp(0.5f, 0.2f, Saturate((column.water - column.height) / 40.0f)), Lerp(0.7f, 0.4f, Saturate((column.water - column.height) / 40.0f)));
				else image.Set(px + x, size - 1 - pz - z, std::sqrt(color[0]) * light, std::sqrt(color[1]) * light, std::sqrt(color[2]) * light);
			}
		});
		for(std::size_t n = 0; n < counts.size(); ++n) std::printf("%-16s %5.2f %%\n", rules.biomes[n].name.c_str(), counts[n] * 100.0 / (size * size));
		std::printf("%.0f ms\n", ms());
	}
	return image.Save(argv[2]) ? 0 : 1;
}
