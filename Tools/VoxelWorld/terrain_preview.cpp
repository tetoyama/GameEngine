// 地形の地図と眺めを PNG にする: terrain_preview <out> <seed> <map|view> [中心 x z] [1 画素の m]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "Engine/Voxel/VoxelTerrain.h"
#include "image.h"

using namespace voxel;

struct Color { float r, g, b; };
static Color Mix3(Color a, Color b, float t){ return {Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t)}; }

static Color Ground(const TerrainColumn& c, float sea){
	if(c.HasWater()) return Mix3({0.25f, 0.5f, 0.62f}, {0.05f, 0.16f, 0.34f}, Saturate((c.water - c.height) / 45.0f));
	Color land = Mix3({0.55f, 0.52f, 0.26f}, {0.2f, 0.38f, 0.14f}, SmoothStep(0.3f, 0.6f, c.humidity));
	land = Mix3(land, {0.08f, 0.3f, 0.08f}, SmoothStep(0.5f, 0.75f, c.temperature) * SmoothStep(0.5f, 0.75f, c.humidity));
	land = Mix3(land, {0.86f, 0.7f, 0.42f}, SmoothStep(0.25f, 0.45f, c.temperature) * SmoothStep(0.42f, 0.28f, c.humidity));
	land = Mix3(land, {0.46f, 0.5f, 0.38f}, SmoothStep(-0.05f, -0.4f, c.temperature));
	if(c.height < sea + 3.0f) land = {0.78f, 0.72f, 0.52f};
	land = Mix3(land, {0.45f, 0.42f, 0.39f}, SmoothStep(0.75f, 1.2f, c.slope));
	return Mix3(land, {0.95f, 0.96f, 1.0f}, SmoothStep(-0.42f, -0.55f, c.temperature) * SmoothStep(1.7f, 1.1f, c.slope));
}

template<typename Row> static void Parallel(int rows, Row&& row){
	const unsigned count = (std::max)(1u, std::thread::hardware_concurrency() / 2);
	std::vector<std::thread> threads;
	std::atomic<int> next{0};
	for(unsigned n = 0; n < count; ++n) threads.emplace_back([&]{ for(int y; (y = next++) < rows;) row(y); });
	for(auto& thread : threads) thread.join();
}

int main(int argc, char** argv){
	if(argc < 4) return 1;
	TerrainSettings settings;
	settings.seed = std::strtoull(argv[2], nullptr, 10);
	const bool view = argv[3][0] == 'v';
	const double cx = argc > 5 ? std::atof(argv[4]) : 0.0, cz = argc > 5 ? std::atof(argv[5]) : 0.0;
	const double scale = argc > 6 ? std::atof(argv[6]) : 8.0;
	const Terrain terrain(settings);
	if(argv[3][0] == 'c'){   // 陸と海の形だけ
		Image image(1024, 1024);
		Parallel(1024, [&](int y){ for(int x = 0; x < 1024; ++x){
			const double wz = cz + (y - 512) * scale;
			const float land = terrain.LandMass(cx + (x - 512) * scale, wz), cold = SmoothStep(50.0f, 65.0f, std::abs(terrain.Latitude(wz)));
			const Color c = land < 0.0f ? Mix3({0.2f, 0.42f, 0.55f}, {0.04f, 0.12f, 0.3f}, Saturate(-land * 3.5f)) : Mix3(Mix3({0.45f, 0.55f, 0.25f}, {0.7f, 0.6f, 0.35f}, Saturate(land * 1.6f)), {0.9f, 0.93f, 0.96f}, cold);
			image.Set(x, 1023 - y, c.r, c.g, c.b);
		} });
		return image.Save(argv[1]) ? 0 : 1;
	}
	const auto start = std::chrono::steady_clock::now();
	constexpr int size = 1024;
	std::vector<TerrainColumn> columns(size * size);
	const double cell = view ? 3.0 : scale;
	const double left = cx - cell * size / 2, top = view ? cz : cz - cell * size / 2;
	constexpr int part = 32;
	Parallel((size / part) * (size / part), [&](int index){
		const int px = index % (size / part) * part, py = index / (size / part) * part;
		const auto region = terrain.Region(left + px * cell, top + py * cell, part, part, cell, cell > 15.0);
		for(int y = 0; y < part; ++y) for(int x = 0; x < part; ++x) columns[static_cast<std::size_t>(py + y) * size + px + x] = region[static_cast<std::size_t>(y) * part + x];
	});
	std::printf("%.2f us/column (wall, all threads)\n", std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / (size * size));
	const auto top_of = [&](int x, int y){ const auto& c = columns[static_cast<std::size_t>((std::clamp)(y, 0, size - 1)) * size + (std::clamp)(x, 0, size - 1)]; return (std::max)(c.height, c.water); };
	std::vector<Color> colors(columns.size());
	for(int y = 0; y < size; ++y) for(int x = 0; x < size; ++x){
		const float nx = (top_of(x - 1, y) - top_of(x + 1, y)) / static_cast<float>(2 * cell), nz = (top_of(x, y - 1) - top_of(x, y + 1)) / static_cast<float>(2 * cell);
		const float light = (std::max)((-0.55f * nx * -1.0f * -1.0f + 0.62f - 0.5f * nz * 1.0f) / std::sqrt(1.0f + nx * nx + nz * nz) / 0.62f, 0.0f);
		const Color c = Ground(columns[static_cast<std::size_t>(y) * size + x], settings.seaLevel);
		const float shade = 0.32f + 0.68f * light;
		colors[static_cast<std::size_t>(y) * size + x] = {c.r * shade, c.g * shade, c.b * shade};
	}
	if(!view){
		Image image(size, size);
		for(int y = 0; y < size; ++y) for(int x = 0; x < size; ++x){ const Color c = colors[static_cast<std::size_t>(y) * size + x]; image.Set(x, size - 1 - y, c.r, c.g, c.b); }   // 北 (+z) を上に
		return image.Save(argv[1]) ? 0 : 1;
	}
	// 手前から奥へ、縦の線で塗る。
	Image image(1280, 640);
	const float eye = (std::max)(top_of(size / 2, 0) + 90.0f, 190.0f);
	Parallel(image.width, [&](int column){
		int filled = image.height;
		const double angle = (column - image.width / 2) / 900.0;
		for(double distance = 8.0; distance < size * cell && filled > 0; distance *= 1.0022){
			const double wx = distance * angle, wz = distance;
			const int gx = static_cast<int>(wx / cell) + size / 2, gz = static_cast<int>(wz / cell);
			if(gx < 0 || gz < 0 || gx >= size || gz >= size) break;
			const int y = (std::max)(0, static_cast<int>(235.0 + (eye - top_of(gx, gz)) / distance * 900.0));
			const Color c = Mix3(colors[static_cast<std::size_t>(gz) * size + gx], {0.68f, 0.78f, 0.9f}, 1.0f - std::exp(-static_cast<float>(distance) / 3800.0f));
			for(; filled > y; --filled) image.Set(column, filled - 1, c.r, c.g, c.b);
		}
		for(int y = 0; y < filled; ++y) image.Set(column, y, 0.45f + 0.23f * y / 300.0f, 0.62f + 0.16f * y / 300.0f, 0.88f);
	});
	return image.Save(argv[1]) ? 0 : 1;
}
