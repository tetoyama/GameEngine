// =======================================================================
//
// generate_pixels.cpp
//
// ブロックの世界の 16 x 16 の画像を計算だけで作る。1 枚ごとに 色 (.png)、法線 (_normal)、AO / 粗さ / 金属 (_orm)、光る所 (_emissive)。
//   ・ブロックの画像: 同じ名前の大きい画像 (Asset/Voxel/Texture か Asset/Texture/Surface) があれば、平均の色をそれに合わせる。
//     Blocks.yaml の color と遠景の色が、どちらの画像でもそのまま使える。
//   ・Item... : 持ち物の絵、掘った時のひび、選んだブロックの枠、画面の印
//   ・Asset/Voxel/Icon: 画面に出す絵 (96 x 96)。Blocks.yaml と Items.yaml の名前ごとに、固いブロックは斜めから見た箱、ほかは絵を拡大した物
//
//   generate_pixels.exe <repo> [名前 ...]          cl /std:c++20 /O2 /EHsc /MD /utf-8 /I Source\GameApplication /I Source\GameApplication\Backends ... yaml-cpp.lib
//
// =======================================================================
#define _CRT_SECURE_NO_WARNINGS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <yaml-cpp/yaml.h>

#include "Engine/Voxel/VoxelRules.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace {
using Microsoft::WRL::ComPtr;
constexpr int N = 16;
constexpr float kPi = 3.14159265f;

struct Rgb { float r = 0, g = 0, b = 0; };
Rgb Hex(std::uint32_t v){ return {static_cast<float>(v >> 16 & 255) / 255.0f, static_cast<float>(v >> 8 & 255) / 255.0f, static_cast<float>(v & 255) / 255.0f}; }
Rgb Mix(Rgb a, Rgb b, float t){ return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
Rgb Scale(Rgb a, float s){ return {a.r * s, a.g * s, a.b * s}; }
float Linear(float c){ return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float Display(float c){ return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

std::uint32_t Hash(int x, int y, std::uint32_t seed){
	std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}
float Chance(int x, int y, std::uint32_t seed){ return static_cast<float>(Hash(x, y, seed) & 0xffff) / 65536.0f; }
int Wrap(int v, int size = N){ return ((v % size) + size) % size; }
// 端がつながる、なめらかな値 (0..1)。cells = 1 枚の中のむらの数。
float Noise(float x, float y, int cells, std::uint32_t seed){
	const float u = x / N * static_cast<float>(cells), v = y / N * static_cast<float>(cells);
	const int ix = static_cast<int>(std::floor(u)), iy = static_cast<int>(std::floor(v));
	float fx = u - static_cast<float>(ix), fy = v - static_cast<float>(iy);
	fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
	const auto at = [&](int dx, int dy){ return Chance(Wrap(ix + dx, cells), Wrap(iy + dy, cells), seed); };
	return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy;
}

struct Pixel { Rgb color; float height = 0.5f, rough = 0.85f, metal = 0, alpha = 1, glow = 0; };
struct Tile {
	std::array<Pixel, N * N> pixels{};
	float bump = 1.4f;                                   // 法線の強さ
	bool keepColor = false;                              // 大きい画像の色に合わせない
	Pixel& At(int x, int y){ return pixels[static_cast<std::size_t>(Wrap(y) * N + Wrap(x))]; }
	const Pixel& At(int x, int y) const { return pixels[static_cast<std::size_t>(Wrap(y) * N + Wrap(x))]; }
	void Each(const std::function<Pixel(int, int)>& f){ for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) At(x, y) = f(x, y); }
	void Clear(Rgb color = {}){ Each([&](int, int){ Pixel p; p.color = color; p.alpha = 0; p.height = 0.3f; return p; }); }
	void Put(int x, int y, Rgb color, float height = 0.7f, float rough = 0.8f, float glow = 0){
		if(x < 0 || y < 0 || x >= N || y >= N) return;
		Pixel p; p.color = color; p.height = height; p.rough = rough; p.glow = glow;
		At(x, y) = p;
	}
	void Box(int x, int y, int w, int h, Rgb color, float height = 0.7f, float rough = 0.8f){ for(int j = 0; j < h; ++j) for(int i = 0; i < w; ++i) Put(x + i, y + j, color, height, rough); }
};
using Palette = std::vector<Rgb>;
// 値を段に分けて色を選ぶ。
Rgb Pick(const Palette& palette, float value){ return palette[static_cast<std::size_t>(std::clamp(static_cast<int>(value * static_cast<float>(palette.size())), 0, static_cast<int>(palette.size()) - 1))]; }

// むらと粒: 大きなむらに 1 画素の粒を混ぜて段に分ける。どの地面もこれが土台。
Tile Ground(const Palette& palette, std::uint32_t seed, float grain, float rough, int cells = 5){
	Tile t;
	t.Each([&](int x, int y){
		const float value = Noise(static_cast<float>(x), static_cast<float>(y), cells, seed) * (1 - grain) + Chance(x, y, seed + 1) * grain;
		Pixel p;
		p.color = Pick(palette, std::clamp((value - 0.5f) * 1.7f + 0.5f, 0.0f, 0.999f));
		p.height = value;
		p.rough = rough + (value - 0.5f) * 0.12f;
		return p;
	});
	return t;
}
const Palette kStone{Hex(0x5d5c5b), Hex(0x6d6c6a), Hex(0x787775), Hex(0x838280), Hex(0x929190)};
const Palette kDirt{Hex(0x4f3623), Hex(0x63452d), Hex(0x725136), Hex(0x80603f), Hex(0x957350)};
const Palette kGrass{Hex(0x33552a), Hex(0x406731), Hex(0x4c7739), Hex(0x5b8945), Hex(0x719c55)};
const Palette kSandy{Hex(0xc2ab7c), Hex(0xcdb88a), Hex(0xd5c294), Hex(0xddcb9f), Hex(0xe5d5ad)};
const Palette kWood{Hex(0x6d5030), Hex(0x82613b), Hex(0x957146), Hex(0xa68052), Hex(0xb48e5e)};
const Palette kIron{Hex(0x6f7478), Hex(0x9aa0a4), Hex(0xbcc2c5), Hex(0xd9dedf), Hex(0xf4f7f7)};
const Palette kGold{Hex(0x9a6410), Hex(0xcf9420), Hex(0xecbb35), Hex(0xfbdc62), Hex(0xfff3a8)};
const Palette kCrystal{Hex(0x1f6f8f), Hex(0x2f9dbd), Hex(0x55c6dd), Hex(0x8fe6f2), Hex(0xd6fbff)};
const Palette kCoal{Hex(0x141416), Hex(0x1f1f23), Hex(0x2b2b30), Hex(0x3b3b42), Hex(0x55555e)};

Tile Rock(){
	Tile t = Ground(kStone, 11, 0.32f, 0.86f, 4);
	// 短い横のひび。
	for(const auto& [x, y, w] : {std::array{2, 3, 4}, {9, 6, 5}, {4, 10, 4}, {12, 13, 3}}) for(int i = 0; i < w; ++i){ Pixel& p = t.At(x + i, y + (i > w / 2)); p.color = kStone[0]; p.height = 0.15f; Pixel& q = t.At(x + i, y + (i > w / 2) + 1); q.color = kStone[4]; q.height = 0.8f; }
	return t;
}
Tile Dirt(){
	Tile t = Ground(kDirt, 21, 0.5f, 0.95f);
	for(const auto& [x, y] : {std::pair{3, 4}, {11, 2}, {7, 9}, {13, 12}, {2, 13}}){ t.Put(x, y, Hex(0x8c8175), 0.95f); t.Put(x + 1, y, Hex(0x776d63), 0.85f); t.At(x, y + 1).color = kDirt[0]; }
	return t;
}
Tile Grass(){
	Tile t = Ground(kGrass, 31, 0.55f, 0.94f);
	// 上へ伸びる葉先。
	for(int n = 0; n < 26; ++n){ const int x = static_cast<int>(Hash(n, 0, 32) % N), y = static_cast<int>(Hash(n, 1, 32) % N); t.At(x, y).color = kGrass[4]; t.At(x, y).height = 1.0f; t.At(x, y + 1).color = kGrass[3]; t.At(x + 1, y + 1).color = kGrass[0]; t.At(x + 1, y + 1).height = 0.1f; }
	return t;
}
// 石のかたまりを敷き詰める。点に近い順で区切る。
Tile Stones(const std::vector<std::array<int, 2>>& centres, const Palette& palette, Rgb gap, std::uint32_t seed, float edge, float rough){
	Tile t;
	t.Each([&](int x, int y){
		float first = 1e9f, second = 1e9f;
		std::size_t owner = 0;
		for(std::size_t n = 0; n < centres.size(); ++n){
			int dx = std::abs(x - centres[n][0]), dy = std::abs(y - centres[n][1]);
			dx = std::min(dx, N - dx); dy = std::min(dy, N - dy);
			const float d = std::sqrt(static_cast<float>(dx * dx + dy * dy)) + Chance(x, y, seed) * 0.4f;
			if(d < first){ second = first; first = d; owner = n; } else second = std::min(second, d);
		}
		Pixel p;
		const float wall = second - first;
		if(wall < edge){ p.color = gap; p.height = 0; p.rough = 0.97f; return p; }
		int dx = x - centres[owner][0], dy = y - centres[owner][1];
		if(dx > N / 2) dx -= N; if(dx < -N / 2) dx += N; if(dy > N / 2) dy -= N; if(dy < -N / 2) dy += N;
		p.color = Pick(palette, std::clamp(0.5f - static_cast<float>(dx + dy) * 0.09f + (Chance(static_cast<int>(owner), 3, seed) - 0.5f) * 0.35f + (Chance(x, y, seed + 1) - 0.5f) * 0.22f, 0.0f, 0.999f));
		p.height = std::clamp(0.4f + wall * 0.22f, 0.0f, 1.0f);
		p.rough = rough;
		return p;
	});
	t.bump = 1.8f;
	return t;
}
Tile Cobble(){ return Stones({{3, 3}, {9, 2}, {14, 5}, {6, 8}, {12, 10}, {1, 10}, {5, 14}, {11, 15}}, kStone, Hex(0x3f3e3d), 41, 1.1f, 0.88f); }
Tile Gravel(){ return Stones({{2, 1}, {6, 2}, {10, 1}, {14, 3}, {1, 6}, {5, 6}, {9, 5}, {13, 8}, {3, 10}, {7, 10}, {11, 12}, {15, 12}, {2, 14}, {6, 14}}, {Hex(0x5c5552), Hex(0x6f6865), Hex(0x827b77), Hex(0x958d86), Hex(0xa8a099)}, Hex(0x453f3c), 51, 0.6f, 0.93f); }
Tile Planks(){
	Tile t;
	t.Each([](int x, int y){
		const int board = y / 4, row = y % 4, joint = (board * 7 + 3) % N;
		Pixel p;
		const float grain = Noise(static_cast<float>(x) * 0.35f, static_cast<float>(y * 5), 8, 61) * 0.7f + Chance(x / 3, y, 62) * 0.3f;
		p.color = Pick({kWood[1], kWood[2], kWood[3], kWood[4]}, std::clamp(grain + (Chance(board, 0, 63) - 0.5f) * 0.3f, 0.0f, 0.999f));
		p.height = 0.75f; p.rough = 0.72f;
		if(row == 3 || x == joint){ p.color = kWood[0]; p.height = 0.1f; p.rough = 0.9f; }
		else if(row == 0) p.color = Mix(p.color, kWood[4], 0.5f);
		if(row == 1 && (x == Wrap(joint + 1) || x == Wrap(joint - 1))){ p.color = Hex(0x4b3822); p.height = 0.5f; }
		return p;
	});
	return t;
}
Tile Bricks(){
	Tile t;
	t.Each([](int x, int y){
		const int row = y / 4, u = Wrap(x + (row % 2) * 4), column = u / 8;
		Pixel p;
		if(y % 4 == 3 || u % 8 == 7){ p.color = Pick({Hex(0xa09a90), Hex(0xb3ada2)}, Chance(x, y, 71)); p.height = 0.1f; p.rough = 0.95f; return p; }
		p.color = Pick({Hex(0x7c3a2c), Hex(0x8f4633), Hex(0x9d503b), Hex(0xab5d46)}, std::clamp(Chance(row, column, 72) * 0.6f + Chance(x, y, 73) * 0.4f, 0.0f, 0.999f));
		if(y % 4 == 0) p.color = Mix(p.color, Hex(0xc27a5e), 0.45f);
		p.height = 0.85f; p.rough = 0.82f;
		return p;
	});
	t.bump = 1.8f;
	return t;
}
Tile Sandstone(){
	Tile t = Ground(kSandy, 81, 0.35f, 0.9f);
	for(int x = 0; x < N; ++x) for(const auto& [y, color, height] : {std::tuple{0, 4, 0.95f}, {4, 1, 0.5f}, {5, 0, 0.1f}, {10, 1, 0.45f}, {15, 0, 0.05f}}){ if(y != 0 && y != 15 && Chance(x / 2, y, 82) < 0.22f) continue; t.At(x, y).color = kSandy[static_cast<std::size_t>(color)]; t.At(x, y).height = height; }
	return t;
}
Tile Snow(){ Tile t = Ground({Hex(0xd9e4ee), Hex(0xe6eef5), Hex(0xf0f5f9), Hex(0xf8fbfd), Hex(0xffffff)}, 91, 0.35f, 0.6f, 4); t.bump = 0.8f; return t; }
Tile Ice(){
	Tile t = Ground({Hex(0x86b4d8), Hex(0x93bee0), Hex(0x9fc8e6), Hex(0xacd2ec)}, 101, 0.15f, 0.12f, 3);
	for(int n = 0; n < 3; ++n){ int x = static_cast<int>(Hash(n, 0, 102) % N), y = static_cast<int>(Hash(n, 1, 102) % N); for(int i = 0; i < 6; ++i){ t.At(x, y).color = Hex(0xdaf0fb); t.At(x, y).rough = 0.35f; x += 1; y += Chance(n, i, 103) < 0.6f ? 1 : 0; } }
	t.bump = 0.5f;
	return t;
}
Tile Moss(bool glow){
	Tile t = Ground(glow ? Palette{Hex(0x14302e), Hex(0x1c413d), Hex(0x28554e), Hex(0x357065)} : Palette{Hex(0x3b4f1c), Hex(0x4a6124), Hex(0x5a742d), Hex(0x6d8838), Hex(0x829c48)}, glow ? 111u : 112u, 0.5f, 0.96f, 6);
	if(glow) for(int n = 0; n < 11; ++n){ Pixel& p = t.At(static_cast<int>(Hash(n, 0, 113) % N), static_cast<int>(Hash(n, 1, 113) % N)); p.color = Hex(0x8ff5dc); p.glow = 1; p.height = 1; }
	return t;
}
Tile MossyRock(){
	Tile t = Rock();
	const Tile moss = Moss(false);
	for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) if(Noise(static_cast<float>(x), static_cast<float>(y), 4, 121) + (Chance(x, y, 122) - 0.5f) * 0.25f > 0.52f){ t.At(x, y) = moss.At(x, y); t.At(x, y).height += 0.3f; }
	return t;
}
Tile ForestFloor(){
	Tile t = Ground({Hex(0x3d2a18), Hex(0x4d3520), Hex(0x5d4228), Hex(0x6c4e30)}, 131, 0.5f, 0.96f);
	const Palette leaves{Hex(0x8a5a28), Hex(0x9c6d30), Hex(0x6f6a2c), Hex(0x7a4420)};
	for(int n = 0; n < 15; ++n){ const int x = static_cast<int>(Hash(n, 0, 132) % N), y = static_cast<int>(Hash(n, 1, 132) % N); const Rgb c = Pick(leaves, Chance(n, 2, 132)); t.At(x, y).color = c; t.At(x + 1, y).color = Scale(c, 0.8f); t.At(x, y).height = 0.95f; if(n % 2) t.At(x + 1, y + 1).color = Scale(c, 0.65f); }
	return t;
}
Tile Ore(const Palette& palette, float metal, float rough, float glow){
	Tile t = Rock();
	for(const auto& [cx, cy, shape] : {std::array{3, 3, 0}, {10, 2, 1}, {13, 8, 0}, {6, 8, 1}, {2, 12, 1}, {10, 13, 0}}){
		static const std::array<std::array<const char*, 4>, 2> shapes{{{".##.", "####", "###.", ".#.."}, {"##..", "###.", ".###", "..#."}}};
		for(int y = 0; y < 4; ++y) for(int x = 0; x < 4; ++x) if(shapes[static_cast<std::size_t>(shape)][static_cast<std::size_t>(y)][x] == '#'){
			Pixel& p = t.At(cx + x - 1, cy + y - 1);
			p.color = Pick(palette, std::clamp(0.85f - static_cast<float>(x + y) * 0.16f + (Chance(cx + x, cy + y, 141) - 0.5f) * 0.3f, 0.0f, 0.999f));
			p.height = 0.95f; p.metal = metal; p.rough = rough; p.glow = glow * (x + y < 3 ? 1.0f : 0.5f);
		}
	}
	return t;
}
// 岩の上に重ねる鉱脈。岩の所は透ける。
Tile Vein(const Palette& palette, float metal, float rough, float glow){
	const Tile bare = Rock(), whole = Ore(palette, metal, rough, glow);
	Tile t = whole;
	t.keepColor = true;
	for(int n = 0; n < N * N; ++n){
		Pixel& p = t.pixels[static_cast<std::size_t>(n)];
		if(p.height > 0.94f && (p.color.r != bare.pixels[static_cast<std::size_t>(n)].color.r || p.color.b != bare.pixels[static_cast<std::size_t>(n)].color.b)) continue;
		p.color = palette[palette.size() / 2]; p.alpha = 0; p.glow = 0; p.height = 0.4f; p.metal = 0;
	}
	return t;
}
// 岩ごとの模様。色の平均は Rock にそろえるので、Blocks.yaml の color がそのまま岩の色になる。
Tile Speckled(const Palette& base, const Palette& grains, float amount, std::uint32_t seed){
	Tile t = Ground(base, seed, 0.5f, 0.84f, 6);
	for(int n = 0; n < static_cast<int>(amount * 256); ++n){
		const int x = static_cast<int>(Hash(n, 0, seed + 3) % N), y = static_cast<int>(Hash(n, 1, seed + 3) % N);
		const Rgb c = Pick(grains, Chance(n, 2, seed + 3));
		t.At(x, y).color = c; t.At(x, y).height = 0.75f;
		if(n % 3 == 0){ t.At(x + 1, y).color = Scale(c, 0.9f); t.At(x + 1, y).height = 0.6f; }
	}
	t.bump = 1.0f;
	return t;
}
Tile Layered(const Palette& palette, std::uint32_t seed, float slope, int bands, float rough){
	Tile t;
	t.Each([&](int x, int y){
		const float bend = (Noise(static_cast<float>(x), static_cast<float>(y), 3, seed) - 0.5f) * slope;
		const int band = Wrap(static_cast<int>(std::floor((static_cast<float>(y) + bend + 16.0f) * static_cast<float>(bands) / N)), bands);
		const float within = std::fmod((static_cast<float>(y) + bend + 16.0f) * static_cast<float>(bands) / N, 1.0f);
		Pixel p;
		const float value = Chance(band, 0, seed + 1) * 0.6f + Chance(x / 2, y, seed + 2) * 0.4f;
		p.color = Pick(palette, std::clamp(value, 0.0f, 0.999f));
		p.height = 0.45f + 0.4f * Chance(band, 1, seed + 1) - (within < 1.0f / 3 && Chance(x / 3, y, seed + 4) < 0.7f ? 0.3f : 0.0f);
		if(within < 0.26f && Chance(x / 4, band, seed + 5) < 0.6f) p.color = palette.front();
		p.rough = rough;
		return p;
	});
	return t;
}
Tile Marble(){
	Tile t = Ground({Hex(0x8a8a8c), Hex(0x949496), Hex(0x9c9c9d), Hex(0xa4a4a4)}, 321, 0.2f, 0.42f, 4);
	// 斜めに走る脈。端で次の画像へつながる。
	for(const auto& [start, seed] : {std::pair{2, 322u}, {10, 323u}}){
		int x = start;
		for(int y = 0; y < N; ++y){ x += y < 8 ? (Chance(y, 0, seed) < 0.55f ? 1 : 0) : (Chance(15 - y, 0, seed) < 0.55f ? -1 : 0); Pixel& p = t.At(x, y); p.color = Hex(0x626469); p.height = 0.35f; if(Chance(y, 1, seed) < 0.5f) t.At(x + 1, y).color = Hex(0x7a7c80); }
	}
	t.bump = 0.6f;
	return t;
}
Tile Basalt(){
	Tile t = Ground({Hex(0x5c5b5e), Hex(0x6b6a6d), Hex(0x787779), Hex(0x868588)}, 331, 0.45f, 0.8f, 6);
	for(int n = 0; n < 14; ++n){ const int x = static_cast<int>(Hash(n, 0, 332) % N), y = static_cast<int>(Hash(n, 1, 332) % N); t.At(x, y).color = Hex(0x38373a); t.At(x, y).height = 0.05f; t.At(x, y + 1).color = Hex(0xa09fa3); t.At(x, y + 1).height = 0.8f; }
	return t;
}
// 冷えて固まったガラス。黒に、紫の細い割れ目と、つやのある面。
Tile Obsidian(){
	Tile t = Ground({Hex(0x0d0a14), Hex(0x15101f), Hex(0x1d162b), Hex(0x2a203d)}, 334, 0.35f, 0.16f, 5);
	for(int n = 0; n < 5; ++n){
		int x = static_cast<int>(Hash(n, 0, 335) % N), y = static_cast<int>(Hash(n, 1, 335) % N);
		for(int step = 0; step < 5; ++step){ Pixel& p = t.At(x, y); p.color = Hex(step == 2 ? 0x7a62a8 : 0x4a3a6c); p.height = 0.9f; p.rough = 0.1f; x += 1; if(Chance(n, step, 336) < 0.6f) y += n % 2 ? 1 : -1; }
	}
	t.keepColor = true;
	t.bump = 0.7f;
	return t;
}
// ---- 細工した石。灰色で描き、岩の色を掛ける ----
const Palette kWork{Hex(0x8f8f8f), Hex(0xa2a2a2), Hex(0xadadad), Hex(0xb8b8b8), Hex(0xc8c8c8)};
const Rgb kSeam = Hex(0x666666);
Pixel Worked(int x, int y, std::uint32_t seed, float grain, float tone, float rough){
	Pixel p;
	p.color = Pick(kWork, std::clamp(0.5f + tone + (Chance(x, y, seed) - 0.5f) * grain, 0.0f, 0.999f));
	p.height = 0.8f; p.rough = rough;
	return p;
}
// 縁の上と左を明るく、下と右を暗く。
void Edge(Pixel& p, int u, int v, int w, int h){
	if(u == 0 || v == 0) p.color = kWork[4];
	else if(u == w - 1 || v == h - 1){ p.color = kWork[0]; p.height = 0.6f; }
}
Tile WorkPolished(){ Tile t; t.Each([](int x, int y){ Pixel p = Worked(x, y, 341, 0.35f, 0, 0.45f); Edge(p, x, y, N, N); return p; }); t.bump = 0.8f; return t; }
Tile WorkBricks(){
	Tile t;
	t.Each([](int x, int y){
		const int row = y / 4, u = Wrap(x + (row % 2) * 4) % 8, v = y % 4, column = Wrap(x + (row % 2) * 4) / 8;
		if(u == 7 || v == 3){ Pixel p; p.color = kSeam; p.height = 0.1f; p.rough = 0.95f; return p; }
		Pixel p = Worked(x, y, 351, 0.5f, (Chance(row, column, 352) - 0.5f) * 0.4f, 0.75f);
		Edge(p, u, v, 7, 3);
		return p;
	});
	t.bump = 1.7f;
	return t;
}
Tile WorkTiles(){
	Tile t;
	t.Each([](int x, int y){
		const int u = x % 8, v = y % 8;
		if(u == 7 || v == 7){ Pixel p; p.color = kSeam; p.height = 0.1f; p.rough = 0.95f; return p; }
		Pixel p = Worked(x, y, 361, 0.4f, (x / 8 + y / 8) % 2 ? -0.22f : 0.14f, 0.55f);
		Edge(p, u, v, 7, 7);
		return p;
	});
	t.bump = 1.4f;
	return t;
}
Tile WorkPillar(bool top){
	Tile t;
	t.Each([&](int x, int y){
		if(top){
			const int ring = std::min({x, y, 15 - x, 15 - y});
			Pixel p = Worked(x, y, 371, 0.3f, ring == 0 ? 0.2f : ring == 2 ? -0.5f : ring < 6 ? 0.1f : -0.05f, 0.5f);
			if(ring == 2) p.height = 0.2f;
			return p;
		}
		// 縦の溝。
		const int u = x % 4;
		Pixel p = Worked(x, y / 2, 372, 0.25f, u == 0 ? -0.55f : u == 1 ? 0.35f : u == 3 ? -0.2f : 0.05f, 0.55f);
		p.height = u == 0 ? 0.15f : u == 2 ? 0.9f : 0.7f;
		return p;
	});
	t.bump = 1.6f;
	return t;
}
Tile WorkCobble(){ return Stones({{3, 3}, {9, 2}, {14, 5}, {6, 8}, {12, 10}, {1, 10}, {5, 14}, {11, 15}}, kWork, kSeam, 381, 1.1f, 0.88f); }
Tile Lava(){
	Tile t;
	t.Each([](int x, int y){
		const float v = Noise(static_cast<float>(x), static_cast<float>(y), 4, 151) * 0.75f + Chance(x, y, 152) * 0.25f;
		Pixel p;
		p.color = Pick({Hex(0x7a1e06), Hex(0xb5330a), Hex(0xe0570f), Hex(0xf58a1e), Hex(0xffc84a)}, std::clamp((v - 0.5f) * 1.8f + 0.5f, 0.0f, 0.999f));
		p.glow = 0.35f + 0.65f * v; p.height = 1 - v; p.rough = 0.6f;
		return p;
	});
	return t;
}
Tile CrystalBlock(){
	Tile t;
	t.Each([](int x, int y){
		// 斜めの面を持つ結晶。
		const int d = Wrap(x + y * 2, 16), e = Wrap(x - y, 8);
		Pixel p;
		p.color = Pick({Hex(0x5b2f9e), Hex(0x7a45c4), Hex(0x9a63df), Hex(0xbd8bf2), Hex(0xe2c4ff)}, std::clamp((d < 8 ? 0.62f : 0.3f) + (e == 0 ? 0.3f : 0.0f) + (Chance(x, y, 161) - 0.5f) * 0.2f, 0.0f, 0.999f));
		p.height = d < 8 ? 0.8f : 0.4f; p.rough = 0.15f; p.glow = e == 0 ? 0.9f : 0.25f;
		return p;
	});
	return t;
}
Tile Dripstone(){
	Tile t = Ground({Hex(0x6b5444), Hex(0x7d6351), Hex(0x8e735f), Hex(0x9f846e)}, 171, 0.3f, 0.85f);
	for(int x = 0; x < N; ++x) if(Chance(x, 0, 172) < 0.4f) for(int y = 0; y < N; ++y) if(Chance(x, y / 5, 173) < 0.75f){ t.At(x, y).color = Hex(0x5a4537); t.At(x, y).height = 0.15f; }
	return t;
}
Tile Bark(bool birch){
	Tile t;
	t.Each([&](int x, int y){
		Pixel p;
		if(birch){
			p.color = Pick({Hex(0xcfccc2), Hex(0xdcdad1), Hex(0xe8e6de)}, Chance(x, y / 2, 181));
			p.height = 0.7f;
			if(Chance(x / 4, y, 182) < 0.16f){ p.color = Hex(0x38352f); p.height = 0.2f; }
			else if(Chance(x / 3, y, 183) < 0.14f){ p.color = Hex(0xa39f94); p.height = 0.45f; }
			return p;
		}
		// 縦の割れ目。
		const int u = Wrap(x + (Chance(x / 4, y / 5, 184) < 0.5f ? 1 : 0)), ridge = u % 4;
		p.color = ridge == 0 ? Hex(0x3a2c1c) : ridge == 1 ? Hex(0x7c6040) : ridge == 2 ? Hex(0x6a5136) : Hex(0x58432c);
		if(Chance(u / 4, y, 185) < 0.13f) p.color = Hex(0x3a2c1c);
		p.color = Scale(p.color, 0.92f + 0.16f * Chance(x, y, 186));
		p.height = ridge == 0 ? 0.0f : ridge == 1 ? 0.9f : 0.7f; p.rough = 0.95f;
		return p;
	});
	t.bump = birch ? 0.8f : 1.8f;
	return t;
}
Tile LogTop(){
	Tile t;
	t.Each([](int x, int y){
		const int ring = std::max(std::abs(2 * x - 15), std::abs(2 * y - 15)) / 2;      // 0..7
		Pixel p;
		if(ring >= 7){ p.color = Chance(x, y, 191) < 0.4f ? Hex(0x4b3822) : Hex(0x5d472d); p.height = 0.9f; return p; }
		p.color = ring % 2 ? Hex(0xb4925f) : Hex(0x96754a);
		if(Chance(x, y, 192) < 0.2f) p.color = Mix(p.color, Hex(0xc8a873), 0.6f);
		if(ring == 0) p.color = Hex(0x7b5d38);
		p.height = ring % 2 ? 0.7f : 0.5f;
		return p;
	});
	return t;
}
Tile Cactus(){
	Tile t;
	t.Each([](int x, int y){ Pixel p; const int u = x % 4; p.color = u == 0 ? Hex(0x2f5a24) : u == 1 ? Hex(0x5f9440) : u == 2 ? Hex(0x4f8236) : Hex(0x41702d); p.height = u == 0 ? 0.0f : u == 1 ? 1.0f : 0.7f; p.rough = 0.65f; if(u == 1 && y % 4 == 1){ p.color = Hex(0xe8e2b8); p.height = 1; } return p; });
	return t;
}
Tile Coral(){
	Tile t = Ground({Hex(0xb8b0aa), Hex(0xcfc8c2), Hex(0xe2dcd6), Hex(0xf2eeea)}, 201, 0.4f, 0.8f);
	for(int n = 0; n < 12; ++n){ const int x = static_cast<int>(Hash(n, 0, 202) % N), y = static_cast<int>(Hash(n, 1, 202) % N); t.At(x, y).color = Hex(0x7d746e); t.At(x, y).height = 0; }
	return t;
}
Tile GrassSide(const Tile& dirt, const Tile& grass){
	// 不透明度 0 = 草 (気候の色が掛かる)、1 = 土。
	Tile t = dirt;
	for(int x = 0; x < N; ++x){
		const int depth = 3 + static_cast<int>(Chance(x, 0, 211) * 3.2f);
		for(int y = 0; y < depth; ++y){ t.At(x, y) = grass.At(x, y); t.At(x, y).alpha = 0; t.At(x, y).height = 0.95f; if(y == depth - 1) t.At(x, y).color = Scale(t.At(x, y).color, 0.72f); }
		t.At(x, depth).color = Scale(t.At(x, depth).color, 0.68f); t.At(x, depth).height = 0.1f;
	}
	t.keepColor = true;
	return t;
}
Tile Leaves(const Palette& palette, float snow, std::uint32_t seed){
	Tile t;
	t.Each([&](int x, int y){
		const float v = Noise(static_cast<float>(x), static_cast<float>(y), 8, seed) * 0.6f + Chance(x, y, seed + 1) * 0.4f;
		Pixel p;
		p.color = Pick(palette, std::clamp((v - 0.5f) * 2.1f + 0.5f, 0.0f, 0.999f));
		if(snow > 0 && v > 1 - snow * 0.62f) p.color = Hex(0xeef4f8);
		p.alpha = v < 0.33f ? 0.0f : 1.0f; p.height = v; p.rough = 0.72f;
		return p;
	});
	return t;
}

// ---- 草花 (下が根元) ----
void Blade(Tile& t, int x, int height, int lean, Rgb root, Rgb tip, int base = N - 1){
	for(int n = 0; n < height; ++n){ const float k = static_cast<float>(n) / static_cast<float>(std::max(height - 1, 1)); t.Put(x + static_cast<int>(std::lround(k * k * static_cast<float>(lean))), base - n, Mix(root, tip, k), 0.5f + 0.5f * k); }
}
Tile Tuft(std::uint32_t seed, int count, int low, int high, Rgb root, Rgb tip){
	Tile t; t.Clear(Mix(root, tip, 0.5f));
	for(int n = 0; n < count; ++n) Blade(t, 1 + static_cast<int>(Hash(n, 0, seed) % 14), low + static_cast<int>(Hash(n, 1, seed) % static_cast<std::uint32_t>(high - low + 1)), static_cast<int>(Hash(n, 2, seed) % 7) - 3, root, Mix(tip, root, Chance(n, 3, seed) * 0.35f));
	return t;
}
Tile Flower(Rgb petal, Rgb shade, Rgb heart, int height, bool tall, std::uint32_t seed){
	Tile t = Tuft(seed, 7, 3, 5, Hex(0x35491a), Hex(0x86a340));
	for(const auto& [x, h] : tall ? std::vector<std::pair<int, int>>{{3, height}, {7, height + 1}, {11, height}, {13, height - 2}} : std::vector<std::pair<int, int>>{{4, height - 2}, {8, height}, {12, height - 3}}){
		for(int n = 0; n < h; ++n) t.Put(x, 15 - n, Hex(0x4c7028));
		const int y = 15 - h;
		if(tall){ for(int n = 0; n < 5; ++n){ t.Put(x + (n % 2), y + n, n % 2 ? shade : petal, 0.9f); t.Put(x - (n % 2 ? 0 : 1), y + n, shade, 0.7f); } continue; }
		for(const auto& [dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) t.Put(x + dx, y + dy, dy > 0 ? shade : petal, 0.9f);
		t.Put(x, y, heart, 1);
	}
	return t;
}
enum class Part { Single, Root, Middle, Tip };
// 縦につながる草。茎の横の位置はどの段でも同じ。
Tile Strands(const std::vector<int>& columns, Part part, Rgb dark, Rgb bright, bool wavy, std::uint32_t seed, Rgb head = {}){
	Tile t; t.Clear(Mix(dark, bright, 0.5f));
	for(std::size_t n = 0; n < columns.size(); ++n){
		const int end = part == Part::Tip || part == Part::Single ? 2 + static_cast<int>(Hash(static_cast<int>(n), 0, seed) % 5) : 0;
		for(int y = end; y < N; ++y){
			const int sway = wavy ? (Wrap(y + static_cast<int>(n) * 5, 8) < 4 ? 0 : 1) : 0;
			const Rgb c = Mix(dark, bright, std::clamp(Chance(static_cast<int>(n), y / 3, seed) * 0.6f + 0.25f, 0.0f, 1.0f));
			t.Put(columns[n] + sway, y, c); if(wavy) t.Put(columns[n] + sway + 1, y, Scale(c, 0.75f));
			if(!wavy && y % 6 == static_cast<int>(n) % 6){ t.Put(columns[n], y, Scale(c, 0.6f)); if(part != Part::Root) t.Put(columns[n] + (n % 2 ? 1 : -1), y, bright); }
		}
		if(!wavy && end) for(int y = end - 1; y < end + 3; ++y) t.Put(columns[n], y, head, 1);
	}
	if(part == Part::Root || part == Part::Single) for(int n = 0; n < 5; ++n) Blade(t, 2 + n * 3, 3 + n % 3, n % 2 ? 1 : -1, dark, bright);
	return t;
}
Tile Vine(bool glow, bool end){
	Tile t; t.Clear(Hex(0x3a5a26));
	for(const auto& [x, length] : {std::pair{3, 16}, {8, 12}, {12, 15}}) for(int y = 0; y < (end ? length - 4 : N); ++y){
		t.Put(x + (y / 4) % 2, y, Hex(0x3c5422));
		if(y % 3 == x % 3){ t.Put(x + (y / 4) % 2 - 1, y, Hex(0x5c8436), 0.9f); t.Put(x + (y / 4) % 2 + 1, y, Hex(0x4c7030), 0.8f); }
		if(glow && y % 6 == x % 6) t.Put(x + (y / 4) % 2 + 1, y, Hex(0xffd77a), 1, 0.5f, 1);
	}
	return t;
}
Tile Mushroom(){
	Tile t; t.Clear(Hex(0x4fb8c8));
	for(const auto& [x, h, w] : {std::array{5, 9, 3}, {11, 6, 2}, {2, 4, 1}}){
		for(int n = 0; n < h; ++n) t.Put(x, 15 - n, Hex(0xcfe6dc), 0.6f, 0.7f, 0.15f);
		for(int dx = -w; dx <= w; ++dx){ t.Put(x + dx, 15 - h, Hex(0x3aa6bb), 0.9f, 0.5f, 0.7f); if(std::abs(dx) < w) t.Put(x + dx, 14 - h, dx == 0 ? Hex(0xb6fbff) : Hex(0x62d4e2), 1, 0.4f, 1); }
	}
	return t;
}
Tile CrystalBud(){
	Tile t; t.Clear(Hex(0x9a63df));
	for(const auto& [x, h, lean] : {std::array{7, 13, 0}, {4, 8, -2}, {11, 9, 2}, {2, 5, -1}, {13, 5, 1}}) for(int n = 0; n < h; ++n){ const int at = x + lean * n / h, half = n > h - 3 ? 0 : 1; for(int dx = -half; dx <= half; ++dx) t.Put(at + dx, 15 - n, dx < 0 ? Hex(0xe2c4ff) : dx == 0 ? Hex(0xab78ea) : Hex(0x7a45c4), 0.9f, 0.15f, dx < 0 ? 1.0f : 0.4f); }
	return t;
}

// ---- 家具 ----
Tile Workbench(bool top){
	Tile t = Planks();
	t.keepColor = true;
	if(top){
		for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) if(x == 0 || y == 0 || x == 15 || y == 15){ t.At(x, y).color = Hex(0x5a3f25); t.At(x, y).height = 1; }
		for(const int n : {5, 10}) for(int i = 2; i < 14; ++i){ t.At(n, i).color = Hex(0x4b341e); t.At(i, n).color = Hex(0x4b341e); t.At(n, i).height = t.At(i, n).height = 0; }
		return t;
	}
	for(int x = 0; x < N; ++x){ t.At(x, 0).color = Hex(0xb48e5e); t.At(x, 1).color = Hex(0x5a3f25); t.At(x, 1).height = 0.2f; }
	for(int y = 2; y < N; ++y) for(const int x : {0, 1, 14, 15}){ t.At(x, y).color = x % 15 ? Hex(0x6b4c2d) : Hex(0x563c23); t.At(x, y).height = 1; }
	// のこぎりと金づち。
	t.Box(4, 4, 2, 2, Hex(0x5a3f25), 1); t.Box(4, 6, 1, 6, Hex(0xbcc2c5), 1, 0.35f); t.Box(5, 6, 1, 5, Hex(0x9aa0a4), 1, 0.35f);
	t.Box(9, 4, 4, 2, Hex(0x8a9094), 1, 0.35f); t.Box(10, 6, 2, 6, Hex(0x6b4c2d), 1);
	return t;
}
Tile FurnaceSide(){
	Tile t = Cobble();
	t.keepColor = true;
	for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x) if(y == 0 || y == 15 || y == 7){ t.At(x, y).color = y == 7 ? kStone[0] : kStone[4]; t.At(x, y).height = y == 7 ? 0.1f : 1.0f; }
	return t;
}
Tile FurnaceFront(bool lit){
	Tile t = FurnaceSide();
	t.Box(3, 2, 10, 4, Hex(0x2b2a29), 0.1f); t.Box(3, 2, 10, 1, kStone[4], 1);
	t.Box(3, 9, 10, 6, lit ? Hex(0xb5400c) : Hex(0x201f1e), 0.0f);
	if(lit) for(int x = 3; x < 13; ++x) for(int y = 9; y < 15; ++y){ const int flame = 2 + static_cast<int>(Chance(x, 0, 221) * 4); Pixel& p = t.At(x, y); if(15 - y <= flame){ p.color = 15 - y < flame - 1 ? Hex(0xffe08a) : Hex(0xff8a1e); p.glow = 1; } else p.glow = 0.4f; }
	for(int x = 4; x < 13; x += 3) for(int y = 13; y < 15; ++y){ t.At(x, y).color = Hex(0x3a3938); t.At(x, y).glow = 0; t.At(x, y).height = 0.8f; }
	return t;
}
Tile Chest(int side){      // 0 横, 1 上, 2 前
	Tile t = Planks();
	t.keepColor = true;
	for(Pixel& p : t.pixels) p.color = Mix(p.color, Hex(0x8a5a24), 0.45f);
	for(int n = 0; n < N; ++n) for(const auto& [x, y] : {std::pair{n, 0}, {n, 15}, {0, n}, {15, n}}){ t.At(x, y).color = Hex(0x3f2a14); t.At(x, y).height = 1; }
	if(side != 1) for(int x = 1; x < 15; ++x){ t.At(x, 5).color = Hex(0x2f1f0f); t.At(x, 5).height = 0; }
	if(side == 2){ t.Box(6, 4, 4, 5, Hex(0x6f7478), 1, 0.35f); t.Box(7, 4, 2, 4, Hex(0xd9dedf), 1, 0.3f); t.Box(7, 6, 2, 1, Hex(0x2b2b30), 0.2f); }
	return t;
}
Tile Glass(bool frame){
	Tile t; t.Clear(Hex(0xd5eef5));
	if(frame) for(int n = 0; n < N; ++n) for(const auto& [x, y] : {std::pair{n, 0}, {n, 15}, {0, n}, {15, n}}) t.Put(x, y, (x + y) % 5 ? Hex(0xb8dbe6) : Hex(0xe6f8fc), 0.9f, 0.1f);
	else for(const auto& [x, y] : {std::pair{3, 6}, {4, 5}, {5, 4}, {6, 3}, {4, 8}, {5, 7}, {11, 12}, {12, 11}}) t.Put(x, y, Hex(0xf2fcff), 0.7f, 0.1f);
	return t;
}
Tile Torch(){
	Tile t; t.Clear(Hex(0x8a6a3c));
	for(int y = 7; y < N; ++y){ t.Put(7, y, Hex(0x9c7844)); t.Put(8, y, Hex(0x6f5230)); }
	t.Box(7, 5, 2, 2, Hex(0x2b2b30)); 
	for(const auto& [x, y, c] : {std::tuple{7, 5, 0xffd060u}, {8, 5, 0xffb030u}, {7, 4, 0xffe88au}, {8, 4, 0xfff6c8u}, {7, 3, 0xffa028u}, {8, 3, 0xffe88au}, {8, 2, 0xff8a1eu}, {6, 4, 0xff8a1eu}, {9, 4, 0xff8a1eu}}) t.Put(x, y, Hex(c), 1, 0.6f, 1);
	return t;
}
Tile Farmland(){ Tile t = Dirt(); t.keepColor = true; for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){ const int u = y % 4; Pixel& p = t.At(x, y); p.color = Scale(p.color, u == 0 ? 0.45f : u == 1 ? 0.85f : 0.65f); p.height = u == 0 ? 0.0f : u == 1 ? 1.0f : 0.7f; } return t; }
Tile Wheat(int stage){
	const Rgb root = stage < 3 ? Hex(0x3f6a1e) : Hex(0x9c7a2c), tip = stage < 3 ? Hex(0x7fae3a) : Hex(0xe2c05a);
	Tile t; t.Clear(tip);
	for(int n = 0; n < 8; ++n){ const int x = 1 + n * 2, h = 3 + stage * 3 + static_cast<int>(Hash(n, stage, 231) % 3); Blade(t, x, h, n % 3 - 1, root, tip); if(stage == 3){ const int lean = n % 3 - 1; for(int k = 0; k < 4; ++k) t.Put(x + lean + (k % 2), 15 - h + k, k % 2 ? Hex(0xc79a34) : Hex(0xf2d878), 1); } }
	return t;
}
Tile Sapling(){
	Tile t; t.Clear(Hex(0x4d6d2a));
	for(int y = 9; y < N; ++y) t.Put(7 + (y > 12), y, Hex(0x6d5030));
	for(const auto& [cx, cy, r] : {std::array{7, 6, 4}, {4, 9, 2}, {11, 9, 2}}) for(int y = -r; y <= r; ++y) for(int x = -r; x <= r; ++x) if(x * x + y * y <= r * r && Chance(cx + x, cy + y, 241) > 0.14f) t.Put(cx + x, cy + y, Pick(kGrass, std::clamp(0.6f - static_cast<float>(x + y) * 0.12f + (Chance(cx + x, cy + y, 242) - 0.5f) * 0.4f, 0.0f, 0.999f)), 0.9f);
	return t;
}
Tile Metal(const Palette& palette, float rough){ Tile t; t.keepColor = true; t.Each([&](int x, int y){ Pixel p; const int edge = std::min({x, y, 15 - x, 15 - y}); p.color = edge == 0 ? palette[1] : (x + y) % 9 == 0 ? palette[4] : Pick({palette[2], palette[3]}, Chance(x / 3, y / 3, 251)); if(edge == 0 && (x == 0 || y == 0)) p.color = palette[4]; p.metal = 1; p.rough = rough; p.height = edge == 0 ? 0.3f : 0.8f; return p; }); return t; }
Tile Bed(bool top){
	Tile t = Planks(); t.keepColor = true;
	if(!top){ t.Box(0, 0, 16, 7, Hex(0xa83a34), 0.9f, 0.95f); t.Box(0, 6, 16, 1, Hex(0x7c2723), 0.6f, 0.95f); return t; }
	t.Each([](int x, int y){ Pixel p; p.rough = 0.95f; p.color = y < 5 ? Hex(0xe8e4da) : Hex(0xa83a34); if(y == 5) p.color = Hex(0xd8d0c0); if(y > 5 && (x + y) % 8 == 0) p.color = Hex(0xc25a50); p.height = y < 5 ? 1.0f : 0.7f; if(x == 0 || x == 15) p.color = Scale(p.color, 0.8f); return p; });
	return t;
}

// ---- 持ち物 ----
// 文字で描く: '.' = 透明、数字 = palette、英字 = 追加の色。
Tile Drawn(const std::vector<std::string>& rows, const Palette& palette, const std::map<char, Rgb>& extra = {}, float metal = 0, float rough = 0.7f){
	Tile t; t.Clear(palette[palette.size() / 2]); t.keepColor = true;
	const int top = (N - static_cast<int>(rows.size())) / 2;
	for(int y = 0; y < static_cast<int>(rows.size()); ++y) for(int x = 0; x < static_cast<int>(rows[static_cast<std::size_t>(y)].size()); ++x){
		const char c = rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)];
		if(c >= '0' && c <= '9'){ t.Put(x, y + top, palette[static_cast<std::size_t>(c - '0')], 0.8f, rough); if(y + top >= 0 && y + top < N) t.At(x, y + top).metal = metal; }
		else if(const auto found = extra.find(c); found != extra.end()) t.Put(x, y + top, found->second);
	}
	return t;
}
const std::map<char, Rgb> kHandle{{'a', Hex(0x8a6538)}, {'b', Hex(0x5a3f22)}};
Tile Tool(const std::string& kind, const Palette& palette, float metal, float rough){
	static const std::map<std::string, std::vector<std::string>> shapes{
		{"Pickaxe", {"................", ".....11111......", "....1333321.....", ".....111.232....", "........ab132...", ".......ab.1231..", "......ab...131..", ".....ab....131..", "....ab.....131..", "...ab......121..", "..ab........1...", ".ab.............", ".b..............", "................"}},
		{"Axe", {"................", "........111.....", ".......13331....", "......1333321...", "......133ab21...", ".......1ab321...", ".......ab121....", "......ab........", ".....ab.........", "....ab..........", "...ab...........", "..ab............", ".ab.............", ".b.............."}},
		{"Shovel", {"................", "..........1111..", ".........133321.", ".........133331.", ".........233321.", "........ab2221..", ".......ab.11....", "......ab........", ".....ab.........", "....ab..........", "...ab...........", "..ab............", ".ab.............", ".b.............."}},
		{"Hoe", {"................", ".......11111....", "......1333321...", ".......111231...", "........ab121...", ".......ab.......", "......ab........", ".....ab.........", "....ab..........", "...ab...........", "..ab............", ".ab.............", ".b.............."}},
		{"Sword", {".............111", "............1331", "...........13321", "..........13321.", ".........13321..", "........13321...", ".......13321....", "..11..13321.....", "..12113321......", "...12121........", "...b121.........", "..ab.121........", ".ab...11........", "ab..............", "b..............."}}};
	return Drawn(shapes.at(kind), palette, kHandle, metal, rough);
}
// 身に着ける物。1〜5 = 地の色、x / y = 飾りの色。
Tile Worn(const char* kind, const Palette& p, const Rgb& gem, const Rgb& shine, float metal = 0, float glow = 0){
	static const std::map<std::string, std::vector<std::string>> shapes{
		{"Mask", {"................", "................", "................", "..111111111111..", ".13333333333331.", ".13xxxxxxxxxx31.", ".13xyyxxxxxxx31.", ".13xyxxxxxxxx31.", ".12xxxx11xxxx21.", ".122xx1221xx221.", "..1111122111111.", "......1221......", "......1111......"}},
		{"Pendant", {"................", "....11....11....", "...1..1..1..1...", "..1....11....1..", "..1..........1..", "..1..........1..", "...1........1...", "....1......1....", ".....1.11.1.....", "......1331......", ".....13yx31.....", ".....1yxxx1.....", ".....13xx31.....", "......1331......", ".......11......."}},
		{"Cloak", {"................", "......xxxx......", ".....13xx31.....", "....13322331....", "...1333223331...", "...1332332331...", "..133323323331..", "..133233332331..", "..133233332331..", ".13332333323331.", ".13323333332331.", ".12323333332321.", ".12.2322223.221.", "..1..11..11..1.."}},
		{"Gloves", {"................", "................", "..1111....1111..", ".133331..133331.", ".133331..133331.", ".13333111133331.", ".1333313313333..", ".13333133133331.", ".12333211233321.", "..xxxx....xxxx..", "..xyyx....xyyx..", "..1221....1221..", "..1111....1111.."}},
		{"Ring", {"................", "......1111......", ".....1yxx1......", ".....1xxx1......", "....113331.1....", "...133111331....", "..133......31...", "..13........31..", "..13........31..", "..13........21..", "..132......221..", "...1322..2221...", "....11222211....", "......1111......"}},
		{"Belt", {"................", "................", "................", "................", "..111......111..", ".13331111113331.", ".1333xxxxxx3331.", ".1332xy11xx2331.", ".1222xy11xx2221.", ".1222xxxxxx2221.", "..111111111111.."}},
		{"Boots", {"................", "................", "..11111..11111..", "..1xxx1..1xxx1..", "..13331..13331..", "..13321..13321..", "..13321..13321..", "..133211.133211.", "..1332331133233.", "..12222211222221", "..yxxxxx.yxxxxx.", "...111111.11111."}}};
	Tile t = Drawn(shapes.at(kind), p, {{'x', gem}, {'y', shine}}, metal, metal > 0 ? 0.35f : 0.85f);
	if(glow > 0) for(Pixel& one : t.pixels) if(one.color.r == gem.r && one.color.b == gem.b) one.glow = glow;
	return t;
}
Tile Backpack(const Rgb& trim, const Rgb& shine){ return Drawn({"................", "......1111......", ".....1....1.....", "...1133333311...", "..133333333331..", "..133333333321..", "..1sssstssss21..", "..1222stts2221..", "..122222222221..", "..121111111121..", "..121333333121..", "..12132tt23121..", "..121222222121..", "..121111111121..", "...0000000000..."}, {Hex(0x4a2c18), Hex(0x6b4226), Hex(0x8d5a34), Hex(0xb07a48)}, {{'s', trim}, {'t', shine}}, 0, 0.9f); }
Tile Lump(const Palette& p, float metal, float rough){ return Drawn({"................", "................", ".....1111.......", "....133321......", "...13343221.....", "..1334322211....", "..13322232221...", "..12222332221...", "..11222222211...", "...1122222110...", "....01111110....", "......0000......"}, p, {}, metal, rough); }
Tile Ingot(const Palette& p){ return Drawn({"................", "................", "................", "......11111111..", ".....134444431..", "....1344444321..", "...13333333221..", "..122222222110..", "..12222222210...", "..1111111110....", "................"}, p, {}, 1, 0.3f); }

struct Entry { std::string name; std::function<Tile()> make; };
std::vector<Entry> Entries(){
	const Rgb leafRoot = Hex(0x2f4a22), leafTip = Hex(0x74994a);
	std::vector<Entry> list{
		{"Rock", Rock}, {"Dirt", Dirt}, {"Grass", Grass}, {"Cobblestone", Cobble}, {"Gravel", Gravel}, {"WoodPlanks", Planks}, {"Bricks", Bricks}, {"Sandstone", Sandstone}, {"Snow", Snow}, {"Ice", Ice},
		{"Sand", []{ Tile t = Ground(kSandy, 251, 0.55f, 0.95f); t.bump = 0.8f; return t; }},
		{"Moss", []{ return Moss(false); }}, {"GlowMoss", []{ return Moss(true); }}, {"MossyRock", MossyRock}, {"ForestFloor", ForestFloor},
		{"VeinCoal", []{ return Vein(kCoal, 0, 0.5f, 0); }}, {"VeinIron", []{ return Vein({Hex(0x8a5a42), Hex(0xa9755a), Hex(0xc59174), Hex(0xdeb196)}, 0.5f, 0.45f, 0); }},
		{"VeinGold", []{ return Vein(kGold, 1, 0.3f, 0); }}, {"VeinCrystal", []{ return Vein(kCrystal, 0, 0.15f, 0.9f); }},
		{"Granite", []{ return Speckled({Hex(0x9a7a6c), Hex(0xa88878), Hex(0xb49686)}, {Hex(0x4c4440), Hex(0xd9c9bc), Hex(0xc87c66), Hex(0xe6dcd2)}, 0.34f, 311); }}, {"Andesite", []{ return Speckled({Hex(0x757876), Hex(0x808381), Hex(0x8a8d8b)}, {Hex(0x4e514f), Hex(0xb2b6b2), Hex(0x9ea29e)}, 0.2f, 315); }},
		{"Marble", Marble}, {"Basalt", Basalt}, {"Obsidian", Obsidian}, {"Limestone", []{ return Layered({Hex(0x757371), Hex(0x82807d), Hex(0x8d8b87), Hex(0x979590)}, 325, 3.0f, 4, 0.88f); }}, {"Slate", []{ return Layered({Hex(0x5a5c60), Hex(0x707276), Hex(0x808286), Hex(0x909296)}, 327, 1.6f, 7, 0.6f); }}, {"Deepslate", []{ return Layered({Hex(0x5e5e60), Hex(0x6f6f71), Hex(0x7d7d80), Hex(0x8c8c8f)}, 329, 5.0f, 5, 0.8f); }},
		{"WorkCobble", WorkCobble}, {"WorkPolished", WorkPolished}, {"WorkBricks", WorkBricks}, {"WorkTiles", WorkTiles}, {"WorkPillar", []{ return WorkPillar(false); }}, {"WorkPillarTop", []{ return WorkPillar(true); }},
		{"Lava", Lava}, {"Crystal", CrystalBlock}, {"Dripstone", Dripstone}, {"Bark", []{ return Bark(false); }}, {"BirchBark", []{ return Bark(true); }}, {"LogTop", LogTop}, {"Cactus", Cactus}, {"Coral", Coral},
		{"Leaves", []{ return Leaves({Hex(0x34521b), Hex(0x456824), Hex(0x587d2e), Hex(0x6d9339), Hex(0x86a948)}, 0, 261); }},
		{"Needles", []{ return Leaves({Hex(0x1f3a22), Hex(0x2a4a2b), Hex(0x375c35), Hex(0x487043)}, 0, 262); }}, {"NeedlesSnow", []{ return Leaves({Hex(0x24402c), Hex(0x345339), Hex(0x476848), Hex(0x55785a)}, 0.85f, 262); }},
		{"PlantGrass", [=]{ return Tuft(271, 15, 4, 9, leafRoot, leafTip); }}, {"PlantTallGrass", [=]{ return Tuft(272, 17, 8, 15, leafRoot, leafTip); }},
		{"PlantFern", []{ Tile t; t.Clear(Hex(0x4c7030)); for(const auto& [lean, h] : {std::pair{0, 13}, {-6, 10}, {6, 10}, {-4, 6}, {4, 7}}) for(int n = 0; n < h; ++n){ const float k = static_cast<float>(n) / static_cast<float>(h); const int x = 7 + static_cast<int>(std::lround(k * static_cast<float>(lean))), y = 15 - n; t.Put(x, y, Hex(0x3a5a26)); if(n > 2 && n % 2 == 0 && n < h - 1){ t.Put(x - 1, y, Hex(0x5f8a3a), 0.9f); t.Put(x + 1, y, Hex(0x4c7030), 0.8f); } } return t; }},
		{"PlantDeadBush", []{ Tile t; t.Clear(Hex(0x7a5a34)); for(const auto& [lean, h] : {std::pair{0, 9}, {-6, 11}, {6, 12}, {-4, 7}, {4, 6}}) Blade(t, 7, h, lean, Hex(0x5a4024), Hex(0x9a7646)); return t; }},
		{"PlantPoppy", []{ return Flower(Hex(0xe4371f), Hex(0xa81414), Hex(0x1c1512), 11, false, 281); }}, {"PlantDaisy", []{ return Flower(Hex(0xffffff), Hex(0xd8d6cc), Hex(0xf0b41c), 9, false, 282); }},
		{"PlantBlueBell", []{ return Flower(Hex(0x7090f0), Hex(0x3450c0), Hex(0xe8e0a0), 10, false, 283); }}, {"PlantLavender", []{ return Flower(Hex(0xa884e0), Hex(0x7450b0), Hex(0xc8a8f0), 11, true, 284); }},
		{"PlantGlowMushroom", Mushroom}, {"PlantCrystal", CrystalBud},
		{"PlantVine", []{ return Vine(false, false); }}, {"PlantVineEnd", []{ return Vine(false, true); }}, {"PlantGlowVine", []{ return Vine(true, false); }}, {"PlantGlowVineEnd", []{ return Vine(true, true); }},
		{"WorkbenchTop", []{ return Workbench(true); }}, {"WorkbenchSide", []{ return Workbench(false); }}, {"FurnaceSide", FurnaceSide}, {"FurnaceFront", []{ return FurnaceFront(false); }}, {"FurnaceLit", []{ return FurnaceFront(true); }},
		{"ChestSide", []{ return Chest(2); }}, {"ChestTop", []{ return Chest(1); }}, {"Glass", []{ return Glass(false); }}, {"GlassFrame", []{ return Glass(true); }}, {"Wheat0", []{ return Wheat(0); }}, {"Wheat1", []{ return Wheat(1); }}, {"Wheat2", []{ return Wheat(2); }}, {"Wheat3", []{ return Wheat(3); }}, {"Torch", Torch}, {"Farmland", Farmland}, {"Sapling", Sapling}, {"BedTop", []{ return Bed(true); }}, {"BedSide", []{ return Bed(false); }},
		{"IronBlock", []{ return Metal(kIron, 0.3f); }}, {"GoldBlock", []{ return Metal(kGold, 0.25f); }}, {"CrystalBlock", []{ Tile t = Metal(kCrystal, 0.12f); for(Pixel& p : t.pixels){ p.metal = 0; p.glow = 0.25f; } return t; }},

		{"ItemDiverMask", []{ return Worn("Mask", kIron, Hex(0x3a8fc0), Hex(0xd0f0ff), 0.8f); }}, {"ItemGuardPendant", []{ return Worn("Pendant", kGold, Hex(0x3f78d8), Hex(0xc0dcff), 0.8f); }}, {"ItemHeartPendant", []{ return Worn("Pendant", kGold, Hex(0xd82a3c), Hex(0xffb0b0), 0.8f, 0.3f); }},
		{"ItemFeatherCloak", []{ return Worn("Cloak", {Hex(0x4a6a80), Hex(0x86a8bc), Hex(0xc8dde6), Hex(0xeef7fa)}, Hex(0xd8a83c), Hex(0xf4d888)); }},
		{"ItemMinerGloves", []{ return Worn("Gloves", {Hex(0x4a3018), Hex(0x7a5228), Hex(0xa8763c), Hex(0xcc9c58)}, Hex(0x9aa0a4), Hex(0xf0f4f4)); }}, {"ItemEmberGloves", []{ return Worn("Gloves", {Hex(0x3a1410), Hex(0x6a241a), Hex(0x983a24), Hex(0xc05a34)}, Hex(0xff8a20), Hex(0xffe070), 0, 0.6f); }},
		{"ItemMagnetRing", []{ return Worn("Ring", kIron, Hex(0xd03028), Hex(0xff9080), 0.9f); }}, {"ItemHealRing", []{ return Worn("Ring", kGold, Hex(0x36b858), Hex(0xb8ffc4), 0.9f, 0.3f); }},
		{"ItemSpringBelt", []{ return Worn("Belt", {Hex(0x2a4a6a), Hex(0x3c6c94), Hex(0x5a94c0), Hex(0x8cc0e4)}, Hex(0xe0eef8), Hex(0xffffff)); }}, {"ItemLongBelt", []{ return Worn("Belt", {Hex(0x4a2c18), Hex(0x6b4226), Hex(0x8d5a34), Hex(0xb07a48)}, Hex(0xe0b040), Hex(0xfff0a8)); }},
		{"ItemRunnerBoots", []{ return Worn("Boots", {Hex(0x5a1a18), Hex(0x8a2a24), Hex(0xc04034), Hex(0xe4705c)}, Hex(0xf0f0e8), Hex(0xffffff)); }}, {"ItemSpringBoots", []{ return Worn("Boots", {Hex(0x1c4a34), Hex(0x2c6c4a), Hex(0x44986a), Hex(0x78c898)}, Hex(0x58c8e8), Hex(0xd0f6ff)); }},
		// 背負う荷物: s = 留め具の色
		{"ItemBackpack", []{ return Backpack(Hex(0xb98a4a), Hex(0xe0bb78)); }}, {"ItemIronBackpack", []{ return Backpack(Hex(0xbcc2c5), Hex(0xf4f7f7)); }}, {"ItemCrystalBackpack", []{ return Backpack(Hex(0x58c8e8), Hex(0xd0f6ff)); }},
		{"ItemStick", []{ return Drawn({"................", "...........ab...", "..........ab....", ".........ab.....", "........ab......", ".......ab.......", "......ab........", ".....ab.........", "....ab..........", "...ab...........", "...b............"}, kWood, kHandle); }},
		{"ItemCoal", []{ return Lump(kCoal, 0, 0.5f); }}, {"ItemCharcoal", []{ return Lump({Hex(0x1c1713), Hex(0x2a231d), Hex(0x3a3028), Hex(0x4c4036), Hex(0x625446)}, 0, 0.9f); }},
		{"ItemRawIron", []{ return Lump({Hex(0x7a4c38), Hex(0x9c6a50), Hex(0xbd8a6d), Hex(0xd9ab8e), Hex(0xf0cdb4)}, 0.4f, 0.6f); }}, {"ItemRawGold", []{ return Lump(kGold, 0.8f, 0.45f); }},
		{"ItemIron", []{ return Ingot(kIron); }}, {"ItemGold", []{ return Ingot(kGold); }},
		{"ItemCrystal", []{ return Drawn({"................", ".......11.......", "......1431......", "......1431......", ".....144321.....", ".....143321.....", "....1443221.....", "....1433221.....", "....1433221.....", ".....132210.....", ".....112210.....", "......1110......"}, kCrystal, {}, 0, 0.1f); }},
		{"ItemApple", []{ return Drawn({"................", ".......bb.......", ".......bcc......", "....111b1cc.....", "...1333122210...", "..133322222210..", "..133222222210..", "..132222222210..", "..122222222110..", "...1222222110...", "....11222110....", ".....11.110....."}, {Hex(0x6a1010), Hex(0x9c1c18), Hex(0xcf3026), Hex(0xf0705c)}, {{'b', Hex(0x5a3f22)}, {'c', Hex(0x6c9a3d)}}); }},
		{"ItemBread", []{ return Drawn({"................", "..........111...", "........1133321.", "......113323321.", "....11332233221.", "...133223322110.", "..13322332110...", "..1223322110....", "..12222110......", "...11110........"}, {Hex(0x6b4216), Hex(0x8f5c20), Hex(0xb97f32), Hex(0xdfae5a)}); }},
		{"ItemWheat", []{ return Drawn({"................", "........3.3.....", ".......23232....", "......3232323...", ".......23232....", "......1323231...", ".......12321....", "......1.121.1...", ".......1111.....", ".......000......", "......11111.....", ".....11.1.11...."}, {Hex(0x8a3a24), Hex(0xa07a28), Hex(0xcfa440), Hex(0xf0d274)}); }},
		{"ItemSeeds", []{ return Drawn({"................", "................", "......12........", ".....1321..12...", "......21..1321..", "...12......21...", "..1321..12......", "...21..1321..12.", "........21..132.", ".....12......1..", "....1321........", ".....21........."}, {Hex(0x2f4a16), Hex(0x4d6d2a), Hex(0x6c8f3d), Hex(0x9cbc5c)}); }},
		{"ItemBucket", []{ return Drawn({"................", "....11111111....", "...1........1...", "..13333333332...", "..13000000032...", "..14333333321...", "...143333321....", "...143333321....", "...143333321....", "....1433321.....", "....1433321.....", "....1111111....."}, kIron, {}, 1, 0.35f); }},
		{"ItemWaterBucket", []{ return Drawn({"................", "....11111111....", "...1........1...", "..13333333332...", "..13wwvwwvw32...", "..14333333321...", "...143333321....", "...143333321....", "...143333321....", "....1433321.....", "....1433321.....", "....1111111....."}, kIron, {{'w', Hex(0x2f6fd0)}, {'v', Hex(0x6fa8f0)}}, 1, 0.35f); }},
		{"ItemLavaBucket", []{ return Drawn({"................", "....11111111....", "...1........1...", "..13333333332...", "..13wwvwwvw32...", "..14333333321...", "...143333321....", "...143333321....", "...143333321....", "....1433321.....", "....1433321.....", "....1111111....."}, kIron, {{'w', Hex(0xf07a18)}, {'v', Hex(0xffc84a)}}, 1, 0.35f); }},
		{"ItemCrack", []{ // 不透明度 = 進み具合の逆。中心から外へ割れる
			Tile t; t.Clear(); t.keepColor = true;
			for(int arm = 0; arm < 7; ++arm){ float x = 7.5f, y = 7.5f, angle = static_cast<float>(arm) * 2 * kPi / 7 + Chance(arm, 0, 291); for(int n = 0; n < 12; ++n){ t.Put(static_cast<int>(x), static_cast<int>(y), Hex(0x141210), 0.1f, 1); if(static_cast<int>(x) >= 0 && static_cast<int>(x) < N && static_cast<int>(y) >= 0 && static_cast<int>(y) < N) t.At(static_cast<int>(x), static_cast<int>(y)).alpha = std::max(1 - static_cast<float>(n) * 0.075f, 0.08f); angle += (Chance(arm, n, 292) - 0.5f) * 1.5f; x += std::cos(angle); y += std::sin(angle); } }
			return t; }},
		{"ItemOutline", []{ Tile t; t.Clear(); t.keepColor = true; for(int n = 0; n < N; ++n) for(const auto& [x, y] : {std::pair{n, 0}, {n, 15}, {0, n}, {15, n}}) t.Put(x, y, Hex(0xffffff), 0.5f, 1); return t; }},
		{"ItemWhite", []{ Tile t; t.keepColor = true; t.Each([](int x, int y){ Pixel p; p.color = Scale({1, 1, 1}, 0.93f + 0.07f * Chance(x, y, 295)); p.rough = 0.95f; return p; }); return t; }},
		{"ItemFur", []{ Tile t; t.keepColor = true; t.Each([](int x, int y){ Pixel p; p.color = Scale({1, 1, 1}, 0.72f + 0.28f * Pick({{0.0f}, {0.4f}, {0.75f}, {1.0f}}, Chance(x, y / 2, 296)).r); p.rough = 0.98f; p.height = Chance(x, y / 2, 296); return p; }); return t; }},
		{"ItemMeat", []{ return Drawn({"................", "................", "......1111......", "....11333321....", "...1333322221...", "..133333222221..", "..13332244221...", "..1332244221....", "..122222221.....", "...12222110.....", "....111100......"}, {Hex(0x7a2020), Hex(0xa83434), Hex(0xd05a50), Hex(0xec8a7c), Hex(0xf8e4d8)}); }},
		{"ItemCookedMeat", []{ return Drawn({"................", "................", "......1111......", "....11333321....", "...1333322221...", "..133333222221..", "..13332244221...", "..1332244221....", "..122222221.....", "...12222110.....", "....111100......"}, {Hex(0x3f1f10), Hex(0x623218), Hex(0x8a4c26), Hex(0xb06c3a), Hex(0xe8d8c0)}); }},
		{"Wool", []{ Tile t = Ground({Hex(0xc8c4ba), Hex(0xd8d5cc), Hex(0xe6e3dc), Hex(0xf2f0ea)}, 297, 0.4f, 0.98f, 8); t.keepColor = true; return t; }},
	};
	for(const auto& [material, palette, metal, rough] : {std::tuple{std::string("Wood"), Palette{kWood[0], kWood[0], kWood[2], kWood[3]}, 0.0f, 0.75f}, {std::string("Stone"), Palette{kStone[0], Hex(0x4a4948), kStone[2], kStone[4]}, 0.0f, 0.85f}, {std::string("Iron"), Palette{kIron[0], kIron[0], kIron[2], kIron[4]}, 1.0f, 0.3f}, {std::string("Crystal"), Palette{kCrystal[0], kCrystal[0], kCrystal[2], kCrystal[4]}, 0.0f, 0.1f}})
		for(const char* kind : {"Pickaxe", "Axe", "Shovel", "Hoe", "Sword"}) list.push_back({"Item" + material + kind, [=]{ return Tool(kind, palette, metal, rough); }});
	const std::vector<std::string> heart{"................", "...kkk...kkk....", "..k111k.k111k...", ".k13321k22221k..", ".k13222222221k..", ".k12222222221k..", "..k122222221k...", "...k1222221k....", "....k12221k.....", ".....k121k......", "......k1k.......", ".......k........"};
	const std::vector<std::string> food{"................", "..........kkk...", ".........k111k..", "........k13321k.", ".......k133221k.", "......k1332221k.", "......k132221k..", "......k122221k..", ".....kk11111k...", "....kwkkkkkk....", "..kkwwk.........", ".kwwwk..........", ".kwwk...........", "..kk............"};
	const auto half = [](std::vector<std::string> rows, bool right){ for(std::string& row : rows) for(std::size_t x = 0; x < row.size(); ++x) if((x >= 7) != right && row[x] != '.' && row[x] != 'k') row[x] = 'e'; return rows; };
	const auto none = [](std::vector<std::string> rows){ for(std::string& row : rows) for(char& c : row) if(c != '.' && c != 'k') c = 'e'; return rows; };
	const std::map<char, Rgb> ink{{'k', Hex(0x16120f)}, {'e', Hex(0x3a302c)}, {'w', Hex(0xe8dcc0)}};
	const Palette red{Hex(0x7a1010), Hex(0xa81a1a), Hex(0xe02a2a), Hex(0xffa0a0)}, brown{Hex(0x5a3010), Hex(0x7c4818), Hex(0xb06c28), Hex(0xe0a45c)}, blue{Hex(0x1c4a8a), Hex(0x3a78c8), Hex(0x7ab4f0), Hex(0xe0f4ff)};
	const auto ui = [&](const std::string& name, const std::vector<std::string>& rows, const Palette& palette){ list.push_back({name, [=]{ return Drawn(rows, palette, ink); }}); };
	ui("UiHeart", heart, red); ui("UiHeartHalf", half(heart, false), red); ui("UiHeartEmpty", none(heart), red);
	ui("UiFood", food, brown); ui("UiFoodHalf", half(food, true), brown); ui("UiFoodEmpty", none(food), brown);
	ui("UiBubble", {"................", "................", ".....1111.......", "...112222111....", "..12332222221...", "..13322222221...", ".1232222222221..", ".1222222222221..", ".1222222222221..", "..12222222221...", "..12222222321...", "...112222111....", ".....1111......."}, blue);
	ui("UiFlame", {"................", ".......1........", "......121..1....", "......1221.11...", "..1..12221.121..", "..11.122221221..", "..121123322221..", ".1222233333221..", ".1223333443321..", ".1233344443321..", "..12334444321...", "...1233443321...", "....11111111...."}, {Hex(0x7a1a06), Hex(0xc23a0a), Hex(0xf07a18), Hex(0xffc040), Hex(0xfff0a0)});
	ui("UiArrow", {"................", "................", "................", "........11......", "........111.....", "..11111111111...", "..111111111111..", "..111111111111..", "..11111111111...", "........111.....", "........11......"}, {Hex(0xffffff), Hex(0xffffff)});
	return list;
}

// ---- 読み書き ----
ComPtr<IWICImagingFactory> g_factory;
bool SavePng(const std::filesystem::path& path, const std::vector<std::uint8_t>& bgra, UINT size = N){
	ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder; ComPtr<IWICBitmapFrameEncode> frame;
	WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
	return SUCCEEDED(g_factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) && SUCCEEDED(g_factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
		SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(size, size)) &&
		SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(frame->WritePixels(size, size * 4, size * size * 4, const_cast<BYTE*>(bgra.data()))) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
// 大きい画像の、見える所の平均の色 (リニア)。
std::optional<Rgb> Average(const std::filesystem::path& path){
	ComPtr<IWICBitmapDecoder> decoder; ComPtr<IWICBitmapFrameDecode> frame; ComPtr<IWICFormatConverter> converter;
	UINT w = 0, h = 0;
	if(FAILED(g_factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)) || FAILED(g_factory->CreateFormatConverter(&converter)) ||
		FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) || FAILED(converter->GetSize(&w, &h))) return std::nullopt;
	std::vector<std::uint8_t> data(static_cast<std::size_t>(w) * h * 4);
	if(FAILED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(data.size()), data.data()))) return std::nullopt;
	double sum[4]{};
	for(std::size_t n = 0; n < data.size(); n += 4 * 7){ if(data[n + 3] < 128) continue; for(std::size_t c = 0; c < 3; ++c) sum[c] += Linear(static_cast<float>(data[n + 2 - c]) / 255.0f); ++sum[3]; }
	if(sum[3] < 1) return std::nullopt;
	return Rgb{static_cast<float>(sum[0] / sum[3]), static_cast<float>(sum[1] / sum[3]), static_cast<float>(sum[2] / sum[3])};
}
void Match(Tile& t, const Rgb& target){
	Rgb mean{}; float count = 0;
	for(const Pixel& p : t.pixels) if(p.alpha > 0.5f){ mean.r += Linear(p.color.r); mean.g += Linear(p.color.g); mean.b += Linear(p.color.b); ++count; }
	if(count < 1) return;
	const auto fit = [&](float& c, float from, float to){ c = std::clamp(Display(Linear(c) * std::clamp(to * count / std::max(from, 1e-4f), 0.4f, 2.5f)), 0.0f, 1.0f); };
	for(Pixel& p : t.pixels){ fit(p.color.r, mean.r, target.r); fit(p.color.g, mean.g, target.g); fit(p.color.b, mean.b, target.b); }
}
constexpr const char* kRocks[]{"Granite", "Andesite", "Marble", "Basalt", "Limestone", "Slate", "Deepslate"};
// ---- 画面に出す絵 ----
constexpr UINT kIcon = 96;
void Plot(std::vector<std::uint8_t>& image, UINT x, UINT y, Rgb c, float alpha){
	std::uint8_t* at = &image[(static_cast<std::size_t>(y) * kIcon + x) * 4];
	const float rgb[3]{c.b, c.g, c.r};
	for(std::size_t n = 0; n < 3; ++n) at[n] = static_cast<std::uint8_t>(std::clamp(rgb[n], 0.0f, 1.0f) * 255.0f + 0.5f);
	at[3] = static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
}
Rgb Tinted(Rgb c, const Rgb& by, float shade){ return {Display(std::min(Linear(c.r) * by.r * shade, 1.0f)), Display(std::min(Linear(c.g) * by.g * shade, 1.0f)), Display(std::min(Linear(c.b) * by.b * shade, 1.0f))}; }
std::vector<std::uint8_t> Flat(const Tile& t, const Rgb& tint){
	std::vector<std::uint8_t> image(kIcon * kIcon * 4, 0);
	for(UINT y = 0; y < kIcon; ++y) for(UINT x = 0; x < kIcon; ++x){ const Pixel& p = t.At(static_cast<int>(x / 6), static_cast<int>(y / 6)); Plot(image, x, y, Tinted(p.color, tint, 1), p.alpha > 0.5f ? 1.0f : 0.0f); }
	return image;
}
std::vector<std::uint8_t> Solid(const Tile& top, const Tile& side, const Rgb& tint, bool holes){
	std::vector<std::uint8_t> image(kIcon * kIcon * 4, 0);
	for(UINT y = 0; y < kIcon; ++y) for(UINT x = 0; x < kIcon; ++x){
		const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f, a = (px - 48) / 41, b = (py - 4) / 20.5f;
		const auto put = [&](const Tile& t, float u, float v, float shade){ const Pixel& p = t.At(std::min(static_cast<int>(u * 16), 15), std::min(static_cast<int>(v * 16), 15)); Plot(image, x, y, Tinted(p.color, tint, holes && p.alpha < 0.5f ? shade * 0.3f : shade), 1); };
		const float u = (b + a) * 0.5f, v = (b - a) * 0.5f;
		if(u >= 0 && u < 1 && v >= 0 && v < 1){ put(top, u, v, 1.05f); continue; }
		const float across = px < 48 ? (px - 7) / 41 : (px - 48) / 41, edge = px < 48 ? 24.5f + 20.5f * across : 45 - 20.5f * across, down = (py - edge) / 46;
		if(across >= 0 && across < 1 && down >= 0 && down < 1) put(side, across, down, px < 48 ? 0.66f : 0.42f);
	}
	return image;
}
int Icons(const std::filesystem::path& repo, const std::map<std::string, Tile>& tiles){
	const std::filesystem::path out = repo / "Asset/Voxel/Icon";
	std::filesystem::create_directories(out);
	const YAML::Node items = YAML::LoadFile((repo / "Asset/Voxel/Default/Items.yaml").string())["items"];
	const voxel::Rules rules = voxel::RulesLoader::LoadFile(repo / "Asset/Voxel/Default/World.yaml");
	for(const std::string& error : rules.errors) std::printf("%s\n", error.c_str());
	int bad = 0, count = 0;
	const auto find = [&](const std::string& name) -> const Tile& { const auto found = tiles.find(name); if(found == tiles.end()){ ++bad; std::printf("no picture %s\n", name.c_str()); return tiles.begin()->second; } return found->second; };
	const auto save = [&](const std::string& name, const std::vector<std::uint8_t>& image){ ++count; if(!SavePng(out / (name + ".png"), image, kIcon)) ++bad; };
	for(std::size_t id = 1; id < rules.blocks.size(); ++id){
		const voxel::Block& block = rules.blocks[id];
		std::string top = block.top, side = block.side;
		if(block.shape == voxel::BlockShape::Liquid && block.light <= 0.0f) top = side = "Ice";
		if(top.empty()) top = side;
		if(side.empty()) side = top;
		const Rgb tint{block.color[0], block.color[1], block.color[2]};
		if(block.shape == voxel::BlockShape::Cross){ save(block.name, Flat(find(side), tint)); continue; }
		if(block.name == "glass"){ save(block.name, Flat(find("Glass"), {1, 1, 1})); continue; }
		std::vector<std::uint8_t> image = Solid(find(top), find(side), tint, block.shape == voxel::BlockShape::Leaves);
		if(!block.vein.empty()){
			// 岩の上に、色を掛けずに鉱脈を重ねる。
			const Tile& vein = find(block.vein);
			Tile mask = vein;
			for(Pixel& p : mask.pixels) p.color = p.alpha > 0.5f ? Rgb{1, 1, 1} : Rgb{0, 0, 0};
			const std::vector<std::uint8_t> ore = Solid(vein, vein, {1, 1, 1}, false), where = Solid(mask, mask, {1, 1, 1}, false);
			for(std::size_t n = 0; n < image.size(); n += 4) if(where[n] > 40) std::copy_n(&ore[n], 4, &image[n]);
		}
		save(block.name, image);
	}
	for(const auto& entry : items) if(entry.second["icon"]) save(entry.first.as<std::string>(), Flat(find(entry.second["icon"].as<std::string>()), {1, 1, 1}));
	for(const auto& [name, tile] : tiles) if(name.starts_with("Ui")) save(name, Flat(tile, {1, 1, 1}));
	std::printf("%d icons, %d wrong\n", count, bad);
	return bad;
}
} // namespace

int wmain(int argc, wchar_t** argv){
	if(argc < 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_factory)))) return 2;
	const std::filesystem::path repo = argv[1], out = repo / "Asset/Voxel/Pixel";
	std::filesystem::create_directories(out);
	std::vector<std::string> only;
	for(int n = 2; n < argc; ++n) only.push_back(std::filesystem::path(argv[n]).string());
	std::map<std::string, Tile> tiles;
	std::vector<std::string> order;
	for(const Entry& entry : Entries()){
		Tile t = entry.make();
		const bool rock = std::find(std::begin(kRocks), std::end(kRocks), entry.name) != std::end(kRocks);
		if(entry.name.starts_with("Work") && !entry.name.starts_with("Workbench")) Match(t, {0.4f, 0.4f, 0.4f});
		else if(!t.keepColor) for(const char* folder : {"Asset/Voxel/Texture", "Asset/Texture/Surface"}) if(const std::filesystem::path big = repo / folder / ((rock ? std::string("Rock") : entry.name) + ".png"); std::filesystem::exists(big)){ if(const auto mean = Average(big)) Match(t, *mean); break; }
		tiles[entry.name] = t;
		order.push_back(entry.name);
	}
	tiles["GrassSide"] = GrassSide(tiles["Dirt"], tiles["Grass"]); order.push_back("GrassSide");
	// 段でつながる草は、どの段も同じ茎の位置。
	const std::vector<int> reeds{3, 6, 8, 11, 13}, weeds{2, 6, 10, 13};
	for(const auto& [suffix, part] : {std::pair{"", Part::Single}, {"Root", Part::Root}, {"Middle", Part::Middle}, {"Tip", Part::Tip}}){
		tiles[std::string("PlantReed") + suffix] = Strands(reeds, part, Hex(0x5a7030), Hex(0x9cb055), false, 301, Hex(0x6b4424)); order.push_back(std::string("PlantReed") + suffix);
		tiles[std::string("PlantSeaweed") + suffix] = Strands(weeds, part, Hex(0x1d3f26), Hex(0x5c8f42), true, 302); order.push_back(std::string("PlantSeaweed") + suffix);
	}
	int failed = 0;
	std::vector<std::uint8_t> sheet;
	const UINT across = 12, cell = 40, wide = across * cell;
	sheet.assign(static_cast<std::size_t>(wide) * wide * 4, 40);
	for(std::size_t index = 0; index < order.size(); ++index){
		const std::string& name = order[index];
		const Tile& t = tiles[name];
		std::array<std::vector<std::uint8_t>, 4> images;
		bool glow = false;
		const auto push = [](std::vector<std::uint8_t>& to, float r, float g, float b, float a){ for(const float v : {b, g, r, a}) to.push_back(static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f)); };
		for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){
			const Pixel& p = t.At(x, y);
			push(images[0], p.color.r, p.color.g, p.color.b, p.alpha);
			const float dx = (t.At(x + 1, y).height - t.At(x - 1, y).height) * t.bump * 0.5f, dy = (t.At(x, y + 1).height - t.At(x, y - 1).height) * t.bump * 0.5f, length = std::sqrt(dx * dx + dy * dy + 1);
			push(images[1], 0.5f - dx / length * 0.5f, 0.5f + dy / length * 0.5f, 0.5f + 0.5f / length, 1);
			const float around = (t.At(x + 1, y).height + t.At(x - 1, y).height + t.At(x, y + 1).height + t.At(x, y - 1).height) * 0.25f;
			push(images[2], std::clamp(1.0f - (around - p.height) * 0.8f, 0.35f, 1.0f), p.rough, p.metal, 1);
			push(images[3], p.color.r * p.glow, p.color.g * p.glow, p.color.b * p.glow, 1);
			glow |= p.glow > 0;
			for(UINT j = 0; j < 2; ++j) for(UINT i = 0; i < 2; ++i){ const std::size_t at = ((index / across * cell + static_cast<UINT>(y) * 2 + j + 4) * wide + index % across * cell + static_cast<UINT>(x) * 2 + i + 4) * 4; const float a = name == "GrassSide" ? 1.0f : p.alpha; const float rgb[3]{p.color.b, p.color.g, p.color.r}; if(at + 3 < sheet.size()) for(std::size_t c = 0; c < 3; ++c) sheet[at + c] = static_cast<std::uint8_t>((rgb[c] * a + 0.35f * (1 - a)) * 255); }
		}
		for(std::size_t n = 3; n < sheet.size(); n += 4) sheet[n] = 255;
		if(!only.empty() && std::find(only.begin(), only.end(), name) == only.end()) continue;
		if(name.starts_with("Ui")) continue;           // 画面の印は Icon だけに書く
		const auto save = [&](const char* suffix, std::size_t n){ if(!SavePng(out / (name + suffix + ".png"), images[n])){ ++failed; std::printf("FAILED %s%s\n", name.c_str(), suffix); } };
		save("", 0);
		save("_normal", 1); save("_orm", 2);
		if(glow) save("_emissive", 3);
	}
	if(only.empty()) failed += Icons(repo, tiles);
	if(const wchar_t* path = _wgetenv(L"VOXEL_PIXEL_SHEET")) SavePng(path, sheet, wide);      // 確かめる用の一覧
	std::printf("%zu pictures, %d failed\n", order.size(), failed);
	return failed ? 1 : 0;
}
