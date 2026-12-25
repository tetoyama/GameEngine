// =======================================================================
//
// generate_surfaces.cpp
//
// 同梱のタイル素材 (Asset/Texture/Surface/*.png) を計算だけで作る。外部の画像は使わない。
//   <Name>.png         色 (sRGB)
//   <Name>_normal.png  法線 (+Y = 画像の上)
//   <Name>_orm.png     R = AO, G = 粗さ, B = 金属
//   <Name>_emissive.png  光る所の色 (光る素材だけ)
// どれも上下左右がつながる。乱数は固定なので、同じソースからは同じ画像ができる。
//
//   build_surfaces.ps1 で Compile して実行する。
//
// =======================================================================
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace {

int N = 1024;   // 1 辺の画素数。--voxel では 512
constexpr float Pi = 3.14159265f;

struct Color { float r = 0, g = 0, b = 0; };
Color operator*(Color c, float s){ return { c.r * s, c.g * s, c.b * s }; }
Color operator+(Color a, Color b){ return { a.r + b.r, a.g + b.g, a.b + b.b }; }
Color Hex(uint32_t v){ return { ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f }; }
float Mix(float a, float b, float t){ return a + (b - a) * t; }
Color Mix(Color a, Color b, float t){ return { Mix(a.r, b.r, t), Mix(a.g, b.g, t), Mix(a.b, b.b, t) }; }
float Sat(float v){ return std::clamp(v, 0.0f, 1.0f); }
float Smooth(float a, float b, float x){ const float t = Sat((x - a) / (b - a)); return t * t * (3 - 2 * t); }
int Wrap(int v, int n){ v %= n; return v < 0 ? v + n : v; }

uint32_t HashInt(uint32_t x, uint32_t y, uint32_t seed){
	uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	h *= 2654435761u;
	return h ^ (h >> 15);
}
float Hash(int x, int y, uint32_t seed){ return HashInt(static_cast<uint32_t>(x), static_cast<uint32_t>(y), seed) / 4294967295.0f; }

// 周期 px, py の Value Noise (0..1)。u, v は 0..1。
float Noise(float u, float v, int px, int py, uint32_t seed){
	const float x = u * px, y = v * py;
	const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
	float fx = x - ix, fy = y - iy;
	fx = fx * fx * fx * (fx * (fx * 6 - 15) + 10);
	fy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
	const auto at = [&](int i, int j){ return Hash(Wrap(ix + i, px), Wrap(iy + j, py), seed); };
	return Mix(Mix(at(0, 0), at(1, 0), fx), Mix(at(0, 1), at(1, 1), fx), fy);
}
float Fbm(float u, float v, int period, int octaves, uint32_t seed, float gain = 0.5f){
	float sum = 0, amplitude = 1, total = 0;
	for(int i = 0; i < octaves; ++i){
		sum += Noise(u, v, period << i, period << i, seed + i * 17u) * amplitude;
		total += amplitude;
		amplitude *= gain;
	}
	return sum / total;
}
float Ridge(float u, float v, int period, int octaves, uint32_t seed){
	float sum = 0, amplitude = 1, total = 0;
	for(int i = 0; i < octaves; ++i){
		sum += (1 - std::fabs(Noise(u, v, period << i, period << i, seed + i * 31u) * 2 - 1)) * amplitude;
		total += amplitude;
		amplitude *= 0.5f;
	}
	return sum / total;
}

struct Cell { float d1 = 9, d2 = 9; int x = 0, y = 0; };
Cell Voronoi(float u, float v, int px, int py, uint32_t seed, float jitter = 0.85f){
	const float x = u * px, y = v * py;
	const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
	Cell cell;
	for(int j = -2; j <= 2; ++j) for(int i = -2; i <= 2; ++i){
		const int cx = Wrap(ix + i, px), cy = Wrap(iy + j, py);
		const float sx = ix + i + 0.5f + (Hash(cx, cy, seed) - 0.5f) * jitter;
		const float sy = iy + j + 0.5f + (Hash(cx, cy, seed + 1) - 0.5f) * jitter;
		const float d = std::hypot(x - sx, y - sy);
		if(d < cell.d1){ cell.d2 = cell.d1; cell.d1 = d; cell.x = cx; cell.y = cy; }
		else cell.d2 = std::min(cell.d2, d);
	}
	return cell;
}

struct Texel { Color color; float height = 0.5f, roughness = 0.8f, metallic = 0, ao = 1, alpha = 1; Color emissive; };

struct Surface {
	std::vector<Texel> texels = std::vector<Texel>(static_cast<size_t>(N) * N);
	Texel& At(int x, int y){ return texels[static_cast<size_t>(Wrap(y, N)) * N + Wrap(x, N)]; }
	void Fill(const std::function<Texel(float, float)>& f){
		std::vector<std::thread> threads;
		const int count = std::max(1u, std::thread::hardware_concurrency());
		for(int t = 0; t < count; ++t) threads.emplace_back([&, t]{
			for(int y = t; y < N; y += count) for(int x = 0; x < N; ++x) At(x, y) = f((x + 0.5f) / N, (y + 0.5f) / N);
		});
		for(std::thread& thread : threads) thread.join();
	}
};

bool SavePng(const std::wstring& path, const std::vector<uint8_t>& pixels, UINT channels = 3){
	Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
	Microsoft::WRL::ComPtr<IWICStream> stream;
	Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
	Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
	WICPixelFormatGUID format = channels == 4 ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
	return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
		SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
		SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
		SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
		SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(N, N)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
		SUCCEEDED(frame->WritePixels(N, N * channels, static_cast<UINT>(pixels.size()), const_cast<BYTE*>(pixels.data()))) &&
		SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

// strength: 高さ 1 が何 Texel ぶんの高さか。
bool Save(const std::wstring& folder, const std::wstring& name, Surface& surface, float strength, bool decal, bool material = false){
	// 高さの差から、くぼみほど暗い AO を足す (半径の違う 3 段の平均との差)。
	std::vector<float> height(surface.texels.size());
	for(size_t i = 0; i < height.size(); ++i) height[i] = surface.texels[i].height;
	std::vector<float> occlusion(height.size(), 0.0f);
	for(const int radius : { 4, 12, 32 }){
		std::vector<float> a(height.size()), b(height.size());
		const auto blur = [&](const std::vector<float>& in, std::vector<float>& out, bool horizontal){
			for(int y = 0; y < N; ++y){
				float sum = 0;
				for(int k = -radius; k <= radius; ++k) sum += horizontal ? in[static_cast<size_t>(y) * N + Wrap(k, N)] : in[static_cast<size_t>(Wrap(k, N)) * N + y];
				for(int x = 0; x < N; ++x){
					(horizontal ? out[static_cast<size_t>(y) * N + x] : out[static_cast<size_t>(x) * N + y]) = sum / (2 * radius + 1);
					const int add = Wrap(x + radius + 1, N), drop = Wrap(x - radius, N);
					sum += horizontal ? in[static_cast<size_t>(y) * N + add] - in[static_cast<size_t>(y) * N + drop]
						: in[static_cast<size_t>(add) * N + y] - in[static_cast<size_t>(drop) * N + y];
				}
			}
		};
		blur(height, a, true);
		blur(a, b, false);
		for(size_t i = 0; i < height.size(); ++i) occlusion[i] += std::max(b[i] - height[i], 0.0f) * strength / radius * 0.55f;
	}
	std::vector<uint8_t> color(surface.texels.size() * 3), normal(color.size()), orm(color.size());
	const auto byte = [](float v){ return static_cast<uint8_t>(Sat(v) * 255.0f + 0.5f); };
	for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){
		const size_t i = (static_cast<size_t>(y) * N + x) * 3;
		const Texel& t = surface.At(x, y);
		color[i] = byte(t.color.b); color[i + 1] = byte(t.color.g); color[i + 2] = byte(t.color.r);
		const auto h = [&](int dx, int dy){ return surface.At(x + dx, y + dy).height; };
		const float gx = (h(1, 0) - h(-1, 0)) * 0.375f + (h(1, 1) - h(-1, 1) + h(1, -1) - h(-1, -1)) * 0.0625f;
		const float gy = (h(0, 1) - h(0, -1)) * 0.375f + (h(1, 1) - h(1, -1) + h(-1, 1) - h(-1, -1)) * 0.0625f;
		float nx = -gx * strength, ny = gy * strength, nz = 1;
		const float length = std::sqrt(nx * nx + ny * ny + 1);
		nx /= length; ny /= length; nz /= length;
		normal[i] = byte(nz * 0.5f + 0.5f); normal[i + 1] = byte(ny * 0.5f + 0.5f); normal[i + 2] = byte(nx * 0.5f + 0.5f);
		orm[i] = byte(t.metallic); orm[i + 1] = byte(t.roughness);
		orm[i + 2] = byte(std::max(t.ao * std::exp(-occlusion[i / 3]), 0.05f));
	}
	std::vector<uint8_t> cutout;
	if(decal) for(size_t i = 0; i < surface.texels.size(); ++i){
		cutout.insert(cutout.end(), { color[i * 3], color[i * 3 + 1], color[i * 3 + 2], byte(surface.texels[i].alpha) });
	}
	const std::wstring base = folder + L"\\" + name;
	std::vector<uint8_t> glow;
	if(std::any_of(surface.texels.begin(), surface.texels.end(), [](const Texel& t){ return t.emissive.r + t.emissive.g + t.emissive.b > 0; })){
		for(const Texel& t : surface.texels) glow.insert(glow.end(), { byte(t.emissive.b), byte(t.emissive.g), byte(t.emissive.r) });
	}
	const bool ok = (material && decal ? SavePng(base + L".png", cutout, 4) && SavePng(base + L"_orm.png", orm) : decal ? SavePng(base + L".png", cutout, 4) : SavePng(base + L".png", color) && SavePng(base + L"_orm.png", orm)) &&
		SavePng(base + L"_normal.png", normal) &&
		(glow.empty() || SavePng(base + L"_emissive.png", glow));
	std::printf("%ls %s\n", name.c_str(), ok ? "ok" : "FAILED");
	return ok;
}

// ---- 素材 ----

void Grass(Surface& s){
	s.Fill([](float u, float v){
		Texel t;
		const float soil = Fbm(u, v, 8, 5, 11);
		t.color = Mix(Hex(0x2a2415), Hex(0x3c3a1c), soil);
		t.height = soil * 0.25f;
		t.roughness = 0.95f;
		return t;
	});
	// 葉を下から順に重ねて描く。
	const int blades = 90000;
	for(int i = 0; i < blades; ++i){
		const auto r = [&](int k){ return Hash(i, k, 77); };
		const float x0 = r(0) * N, y0 = r(1) * N;
		const float patch = Fbm(x0 / N, y0 / N, 3, 4, 5);
		const float angle = r(2) * 2 * Pi, length = Mix(16, 40, r(3)), bend = (r(4) - 0.5f) * 1.4f, width = Mix(1.1f, 2.2f, r(5));
		const float level = static_cast<float>(i) / blades;
		Color base = Mix(Mix(Hex(0x3f5a20), Hex(0x5f7d2c), r(6)), Mix(Hex(0x7d8a3a), Hex(0x8a8347), r(6)), Smooth(0.45f, 0.85f, patch) * 0.22f);
		if(r(7) < 0.035f) base = Hex(0x9a8b52);
		base = base * Mix(0.55f, 1.12f, level);
		float x = x0, y = y0;
		const int steps = static_cast<int>(length);
		for(int k = 0; k < steps; ++k){
			const float p = static_cast<float>(k) / steps;
			const float a = angle + bend * p;
			x += std::cos(a); y += std::sin(a);
			const float half = width * (1 - p * p * 0.85f);
			const float nx = -std::sin(a), ny = std::cos(a);
			for(float w = -half; w <= half; w += 0.6f){
				Texel& t = s.At(static_cast<int>(std::floor(x + nx * w)), static_cast<int>(std::floor(y + ny * w)));
				const float side = 1 - std::fabs(w) / (half + 0.4f);
				t.color = base * (0.78f + 0.34f * p + 0.12f * side);
				t.height = 0.25f + level * 0.5f + p * 0.18f + side * 0.07f;
				t.roughness = Mix(0.88f, 0.70f, p);
			}
		}
	}
	for(Texel& t : s.texels) t.ao = Mix(0.45f, 1.0f, Sat((t.height - 0.2f) * 1.8f));
}

void Dirt(Surface& s){
	s.Fill([](float u, float v){
		const float large = Fbm(u, v, 4, 6, 21), fine = Fbm(u, v, 64, 4, 22, 0.7f);
		Texel t;
		t.height = large * 0.45f + fine * 0.12f;
		t.color = Mix(Hex(0x4a3524), Hex(0x86684a), Sat(large * 1.3f - 0.15f)) * (0.82f + 0.36f * fine);
		t.roughness = 0.93f;
		const auto stones = [&](int period, uint32_t seed, float chance, float size, float lift){
			const float wx = u + (Fbm(u, v, period, 2, seed + 7) - 0.5f) * 0.6f / period, wy = v + (Fbm(u, v, period, 2, seed + 9) - 0.5f) * 0.6f / period;
			const Cell c = Voronoi(wx, wy, period, period, seed);
			if(Hash(c.x, c.y, seed + 3) > chance) return;
			const float radius = size * Mix(0.55f, 1.0f, Hash(c.x, c.y, seed + 4));
			const float body = 1 - c.d1 / radius;
			if(body <= 0) return;
			const float dome = std::sqrt(Sat(body * (2 - body)));
			t.height = std::max(t.height, large * 0.45f + dome * lift);
			const float tone = Hash(c.x, c.y, seed + 5);
			const Color stone = Mix(Hex(0x6b6055), Hex(0xa39684), tone) * (0.8f + 0.3f * fine);
			t.color = Mix(t.color, stone, Smooth(0.0f, 0.14f, body));
			t.roughness = Mix(t.roughness, 0.78f, Smooth(0.0f, 0.2f, body));
		};
		stones(48, 31, 0.35f, 0.36f, 0.10f);
		stones(20, 41, 0.28f, 0.40f, 0.22f);
		return t;
	});
}

void Concrete(Surface& s){
	s.Fill([](float u, float v){
		const float stain = Fbm(u, v, 3, 6, 51), grain = Fbm(u, v, 128, 3, 52, 0.8f), blotch = Fbm(u, v, 12, 4, 53);
		Texel t;
		t.height = 0.6f + (stain - 0.5f) * 0.18f + (grain - 0.5f) * 0.08f;
		t.color = Mix(Hex(0x8a8781), Hex(0xb3afa6), Sat(stain * 1.5f - 0.25f)) * (0.90f + 0.14f * grain + 0.06f * blotch);
		t.roughness = Mix(0.72f, 0.92f, Sat(blotch * 1.4f - 0.2f));
		// 気泡の跡
		const Cell c = Voronoi(u, v, 40, 40, 54);
		if(Hash(c.x, c.y, 55) < 0.30f){
			const float hole = 1 - c.d1 / Mix(0.05f, 0.16f, Hash(c.x, c.y, 56));
			if(hole > 0){
				t.height -= Smooth(0, 0.6f, hole) * 0.22f;
				t.color = t.color * Mix(1.0f, 0.72f, Smooth(0, 0.5f, hole));
			}
		}
		// 細いひび
		const float warp = Fbm(u, v, 6, 5, 57);
		const float crack = std::fabs(Noise(u + warp * 0.10f, v + warp * 0.07f, 3, 3, 58) - 0.5f);
		const float line = (1 - Smooth(0.0f, 0.006f, crack)) * Smooth(0.56f, 0.68f, Fbm(u, v, 4, 3, 59));
		t.height -= line * 0.30f;
		t.color = t.color * Mix(1.0f, 0.55f, line);
		return t;
	});
}

void Bricks(Surface& s){
	s.Fill([](float u, float v){
		constexpr int Columns = 6, Rows = 16;
		const float wobble = (Fbm(u, v, 32, 3, 61) - 0.5f);
		const float y = v * Rows + wobble * 0.10f;
		const int row = static_cast<int>(std::floor(y));
		const float x = u * Columns + (Wrap(row, 2) ? 0.5f : 0.0f) + wobble * 0.04f;
		const int column = static_cast<int>(std::floor(x));
		const int cx = Wrap(column, Columns), cy = Wrap(row, Rows);
		const float fx = x - column, fy = y - row;
		// 縦横の実寸をそろえた目地までの距離 (レンガの高さ = 1)
		const float ratio = static_cast<float>(Rows) / Columns;
		const float dx = std::min(fx, 1 - fx) * ratio, dy = std::min(fy, 1 - fy);
		const float edge = dx < 0.18f && dy < 0.18f ? 0.18f - std::hypot(0.18f - dx, 0.18f - dy) : std::min(dx, dy);
		const float grain = Fbm(u, v, 128, 3, 62, 0.75f), rough = Fbm(u, v, 24, 4, 63);
		const float brick = Smooth(0.055f, 0.115f, edge + (rough - 0.5f) * 0.045f);
		const float tone = Hash(cx, cy, 64), burnt = Hash(cx, cy, 65);
		Color color = Mix(Hex(0x8f4a34), Hex(0xb5674a), tone);
		if(burnt > 0.86f) color = Mix(color, Hex(0x5a3630), 0.7f);
		else if(burnt < 0.12f) color = Mix(color, Hex(0xc48f6b), 0.6f);
		color = color * (0.78f + 0.24f * grain + 0.22f * rough);
		const Color mortar = Mix(Hex(0x8d877c), Hex(0xb0a99b), Fbm(u, v, 48, 3, 66)) * (0.86f + 0.2f * grain);
		Texel t;
		t.color = Mix(mortar, color, brick);
		t.height = Mix(0.18f + grain * 0.07f, 0.62f + (tone - 0.5f) * 0.10f + rough * 0.14f + grain * 0.07f, brick);
		t.roughness = Mix(0.95f, 0.80f + 0.12f * rough, brick);
		return t;
	});
}

void WoodPlanks(Surface& s){
	s.Fill([](float u, float v){
		constexpr int Planks = 6;
		const float y = v * Planks;
		const int plank = static_cast<int>(std::floor(y));
		const int id = Wrap(plank, Planks);
		const float fy = y - plank;
		const float shift = Hash(id, 0, 71);
		const float along = u + shift;
		const float cut = std::fabs(std::fmod(along, 1.0f) - 0.5f);   // 板の継ぎ目 (1 枚に 1 か所)
		// 木目: 長手方向に引き伸ばした雑音で年輪を曲げる。
		const float bend = Noise(u, v, 3, Planks * 3, 72 + id) * 0.8f + Noise(u, v, 7, Planks * 5, 82 + id) * 0.35f;
		const float ring = std::fabs(std::fmod((fy * 3.2f + bend * 2.4f + shift * 7), 1.0f) * 2 - 1);
		const float fiber = Noise(u, v, 24, 512, 73) * 0.6f + Noise(u, v, 60, 1024, 74) * 0.4f;
		const float tone = Hash(id, 1, 75);
		Color color = Mix(Hex(0x7a5233), Hex(0xa87848), Sat(tone * 0.6f + ring * 0.35f + 0.05f));
		color = color * (0.78f + 0.30f * fiber) * Mix(0.86f, 1.06f, ring);
		const float gap = std::min(std::min(fy, 1 - fy) * 170.0f / 1.0f, cut * N * 1.0f);
		const float board = Smooth(1.0f, 5.0f, gap);
		Texel t;
		t.color = Mix(Hex(0x1c120a), color, board);
		t.height = Mix(0.10f, 0.60f + (tone - 0.5f) * 0.08f + ring * 0.05f + fiber * 0.10f, board);
		t.roughness = Mix(0.95f, 0.50f + 0.22f * (1 - ring) + 0.12f * fiber, board);
		// くぎ
		for(const float ny : { 0.2f, 0.8f }){
			const float d = std::hypot((cut - 0.022f) * N, (fy - ny) * N / Planks);
			if(d < 5.0f){
				t.color = Mix(Hex(0x3a3733), t.color, Smooth(3.4f, 5.0f, d));
				t.height -= (1 - Smooth(2.5f, 5.0f, d)) * 0.12f;
				t.metallic = 1 - Smooth(3.0f, 4.0f, d);
				t.roughness = Mix(0.5f, t.roughness, Smooth(3.0f, 5.0f, d));
			}
		}
		return t;
	});
}

void MetalPanel(Surface& s){
	s.Fill([](float u, float v){
		constexpr int Plates = 2;
		const float x = u * Plates, y = v * Plates;
		const int px = static_cast<int>(x), py = static_cast<int>(y);
		const float fx = (x - px) * N / Plates, fy = (y - py) * N / Plates, size = static_cast<float>(N) / Plates;
		const float edge = std::min(std::min(fx, size - fx), std::min(fy, size - fy));
		const float brushed = Noise(u, v, 8, 1024, 91) * 0.6f + Noise(u, v, 32, 1024, 92) * 0.4f;
		const float wear = Fbm(u, v, 6, 6, 93), grime = Fbm(u, v, 4, 5, 94);
		// 塗装。縁と、ところどころの擦れで地金が出る。
		const float exposed = Smooth(0.60f, 0.66f, wear + (1 - Smooth(4, 26, edge)) * 0.20f);
		const Color paint = Mix(Hex(0x5f6b74), Hex(0x75828b), Hash(px, py, 95)) * (0.92f + 0.10f * grime);
		const Color steel = Mix(Hex(0x9a9c9e), Hex(0xc4c5c6), brushed);
		Texel t;
		t.color = Mix(paint, steel, exposed);
		t.metallic = exposed;
		t.roughness = Mix(0.46f + 0.22f * grime, 0.30f + 0.20f * brushed, exposed);
		const float seam = Smooth(1.5f, 5.0f, edge);
		t.height = Mix(0.05f, 0.55f - exposed * 0.035f + brushed * 0.012f, seam);
		t.color = Mix(Hex(0x17191b), t.color, seam);
		t.roughness = Mix(0.9f, t.roughness, seam);
		t.metallic *= seam;
		// 角のボルト
		const float bx = std::min(fx, size - fx) - 30, by = std::min(fy, size - fy) - 30, d = std::hypot(bx, by);
		if(d < 14){
			const float head = Smooth(12, 10, d);
			t.height += head * 0.16f - (1 - Smooth(12, 14, d)) * (1 - head) * 0.08f;
			t.color = Mix(t.color, steel * 0.82f, head);
			t.metallic = Mix(t.metallic, 1, head);
			t.roughness = Mix(t.roughness, 0.38f, head);
			if(std::max(std::fabs(bx), std::fabs(by)) < 6 && std::min(std::fabs(bx), std::fabs(by)) < 1.6f) t.height -= 0.12f;
		}
		return t;
	});
}

void Tiles(Surface& s){
	s.Fill([](float u, float v){
		constexpr int Count = 4;
		const float x = u * Count, y = v * Count;
		const int px = static_cast<int>(x), py = static_cast<int>(y);
		const float size = static_cast<float>(N) / Count, fx = (x - px) * size, fy = (y - py) * size;
		const float edge = std::min(std::min(fx, size - fx), std::min(fy, size - fy));
		const float grain = Fbm(u, v, 96, 3, 101, 0.7f);
		const float tone = Hash(px, py, 102);
		// 大理石の筋
		const float ox = Hash(px, py, 103), oy = Hash(px, py, 104);
		const float warp = Fbm(u + ox, v + oy, 5, 5, 105);
		const float vein = 1 - Smooth(0.0f, 0.05f, std::fabs(Noise(u + ox + warp * 0.35f, v + oy + warp * 0.25f, 5, 5, 106) - 0.5f));
		const float tile = Smooth(4.0f, 8.0f, edge);
		Color color = Mix(Hex(0xd8d3c8), Hex(0xc3bcae), tone * 0.6f + warp * 0.4f);
		color = Mix(color, Hex(0x8f897d), vein * 0.35f);
		Texel t;
		t.color = Mix(Hex(0x6f6a62) * (0.85f + 0.3f * grain), color, tile);
		t.height = Mix(0.25f + grain * 0.08f, 0.60f + (tone - 0.5f) * 0.02f - (1 - Smooth(6.0f, 16.0f, edge)) * 0.05f, tile);
		t.roughness = Mix(0.92f, 0.16f + 0.16f * Fbm(u, v, 6, 5, 107), tile);
		return t;
	});
}

void Asphalt(Surface& s){
	s.Fill([](float u, float v){
		const float large = Fbm(u, v, 3, 5, 111), fine = Fbm(u, v, 128, 3, 112, 0.8f);
		const Cell c = Voronoi(u, v, 110, 110, 113);
		const float tone = Hash(c.x, c.y, 114);
		const float stone = Smooth(0.50f, 0.22f, c.d1) * (tone > 0.25f ? 1.0f : 0.35f);
		Texel t;
		t.color = Mix(Hex(0x2b2c2e), Mix(Hex(0x4a4b4d), Hex(0x85827c), tone * tone), stone * 0.75f) * (0.80f + 0.25f * fine + 0.22f * large);
		t.height = 0.35f + stone * 0.28f + fine * 0.10f + large * 0.08f;
		t.roughness = Mix(0.93f, 0.76f, stone * 0.8f) - Smooth(0.58f, 0.74f, large) * 0.10f;
		return t;
	});
}

void Rock(Surface& s){
	s.Fill([](float u, float v){
		const float wx = Fbm(u, v, 4, 5, 121) - 0.5f, wy = Fbm(u, v, 4, 5, 122) - 0.5f;
		const float a = u + wx * 0.22f, b = v + wy * 0.22f;
		const Cell c = Voronoi(a, b, 5, 7, 123, 0.95f);
		const float facet = Hash(c.x, c.y, 124);
		const float ridge = Ridge(a, b, 5, 6, 125), fine = Fbm(u, v, 48, 4, 126, 0.65f);
		const float crack = Smooth(0.0f, 0.10f, c.d2 - c.d1);
		Texel t;
		t.height = Mix(0.12f, 0.36f + facet * 0.22f + ridge * 0.26f, crack) + fine * 0.12f;
		const float tint = Fbm(u, v, 3, 5, 127);
		t.color = Mix(Mix(Hex(0x5d5a55), Hex(0x8f8a81), Sat(t.height * 1.3f - 0.1f)), Hex(0x80705a), Smooth(0.5f, 0.75f, tint) * 0.5f);
		t.color = t.color * (0.76f + 0.36f * fine) * Mix(0.55f, 1.0f, crack);
		t.roughness = 0.80f + 0.14f * fine;
		return t;
	});
}

void Cobblestone(Surface& s){
	s.Fill([](float u, float v){
		const float wx = (Fbm(u, v, 16, 3, 131) - 0.5f) * 0.022f, wy = (Fbm(u, v, 16, 3, 132) - 0.5f) * 0.022f;
		const Cell c = Voronoi(u + wx, v + wy, 10, 10, 133, 0.62f);
		const float fine = Fbm(u, v, 64, 4, 134, 0.65f), tone = Hash(c.x, c.y, 135);
		const float gap = c.d2 - c.d1;
		const float stone = Smooth(0.05f, 0.15f, gap);
		const float dome = std::sqrt(Smooth(0.03f, 0.60f, gap));
		Texel t;
		const Color rock = Mix(Mix(Hex(0x66635f), Hex(0x9b958b), tone), Hex(0x877460), Hash(c.x, c.y, 136) * 0.45f) * (0.78f + 0.34f * fine);
		const Color joint = Mix(Hex(0x3f382c), Hex(0x57603a), Smooth(0.45f, 0.65f, Fbm(u, v, 6, 4, 137))) * (0.75f + 0.5f * fine);
		t.color = Mix(joint, rock, stone);
		t.height = Mix(0.10f + fine * 0.10f, 0.30f + dome * 0.42f + (tone - 0.5f) * 0.12f + fine * 0.08f, stone);
		t.roughness = Mix(0.96f, 0.66f + 0.22f * fine, stone);
		return t;
	});
}

void Sand(Surface& s){
	s.Fill([](float u, float v){
		const float warp = Fbm(u, v, 3, 5, 141);
		const float phase = (v * 14 + (warp - 0.5f) * 5.0f) * 2 * Pi;
		const float ripple = std::pow(0.5f + 0.5f * std::sin(phase + 0.55f * std::sin(phase)), 1.3f);
		const float grain = Fbm(u, v, 256, 2, 142, 0.9f), large = Fbm(u, v, 4, 4, 143);
		Texel t;
		t.height = ripple * 0.34f + grain * 0.07f + large * 0.22f;
		t.color = Mix(Hex(0xb8986a), Hex(0xdcc196), Sat(ripple * 0.45f + large * 0.55f)) * (0.86f + 0.20f * grain);
		t.roughness = 0.90f;
		return t;
	});
}

// 積もった雪。重ね貼り (Mask: UpFacing) で物の上に載せるのにも使う。
void Snow(Surface& s){
	s.Fill([](float u, float v){
		const float drift = Fbm(u, v, 3, 4, 341), soft = Fbm(u, v, 14, 4, 342), grain = Fbm(u, v, 256, 2, 343, 0.9f);
		Texel t;
		t.height = drift * 0.45f + soft * 0.20f + grain * 0.05f;
		t.color = Mix(Hex(0xa9b6c6), Hex(0xd6dbe2), Sat(drift * 0.6f + soft * 0.6f)) * (0.96f + 0.05f * grain);
		t.roughness = 0.62f + 0.20f * grain;
		return t;
	});
}

// 重ね貼りの LayerMask の見本。R = 1 枚目、G = 2 枚目、B = 3 枚目の濃さ。
void SplatMask(Surface& s){
	s.Fill([](float u, float v){
		const auto patch = [&](uint32_t seed, float cut){ return Smooth(cut - 0.07f, cut + 0.07f, Fbm(u, v, 3, 6, seed)); };
		Texel t;
		t.color = { patch(351, 0.52f), patch(352, 0.58f), patch(353, 0.62f) };
		return t;
	});
}

// 配置の確認用。1 枚が 1 m 角になるように使う。
void Grid(Surface& s){
	s.Fill([](float u, float v){
		const auto line = [&](int count, float width){
			const auto axis = [&](float w){ const float f = std::fmod(w * count + 0.5f, 1.0f) - 0.5f; return std::fabs(f) * N / count; };
			return 1 - Smooth(width - 0.7f, width + 0.7f, std::min(axis(u), axis(v)));
		};
		const float major = line(1, 5.0f), minor = line(4, 1.6f);
		const bool checker = (static_cast<int>(u * 2) + static_cast<int>(v * 2)) % 2 == 0;
		Texel t;
		t.color = checker ? Hex(0x8b9097) : Hex(0x7f848b);
		t.color = Mix(t.color, Hex(0xa9afb7), minor * 0.7f);
		t.color = Mix(t.color, Hex(0xe4e8ec), major);
		t.color = t.color * (0.98f + 0.04f * Fbm(u, v, 128, 2, 151));
		t.height = 0.5f;
		t.roughness = 0.72f;
		return t;
	});
}

// ビルの外壁。1 枚が 48 m 角 (16 階)。窓ごとに明かりの有無と色が違い、_emissive.png が夜の窓明かりになる。
// frame = 窓の周りの壁の割合 (横, 縦)、lit = 明かりのつく割合、run = 同じ部屋として続く窓の数。
void Windows(Surface& s, int columns, float frameX, float frameY, float lit, int run, Color wall, uint32_t seed){
	s.Fill([=](float u, float v){
		constexpr int Floors = 16;
		const float x = u * columns, y = v * Floors;
		const int cx = static_cast<int>(x), cy = static_cast<int>(y);
		const float fx = x - cx, fy = y - cy, px = static_cast<float>(N) / columns, py = static_cast<float>(N) / Floors;
		const float edge = std::min((0.5f - frameX - std::fabs(fx - 0.5f)) * px, (0.5f - frameY - std::fabs(fy - 0.5f)) * py);
		const float glass = Smooth(-0.6f, 0.8f, edge);
		const float grime = Fbm(u, v, 12, 5, seed + 1);
		const int room = cx / run;
		const float busy = Hash(0, cy, seed + 2);                       // 階ごとの差。残業の階と真っ暗な階
		const bool on = Hash(room, cy, seed + 3) < lit * (0.35f + 1.3f * busy) || Hash(cx, cy, seed + 4) < lit * 0.18f;
		const float tone = Hash(room, cy, seed + 5), level = 0.35f + 0.65f * Hash(cx, cy, seed + 6);
		const Color lamp = tone < 0.55f ? Mix(Hex(0xffb765), Hex(0xffd9a0), tone / 0.55f) : tone < 0.88f ? Hex(0xffeed6) : Hex(0xa9cfff);
		// 部屋の中: 天井の近くが明るく、途中まで下ろしたブラインドや家具の影がある。
		const float inner = (fy - frameY) / (1 - 2 * frameY), blind = Hash(cx, cy, seed + 7) * 0.7f;
		float room3d = Mix(1.0f, 0.45f, Sat(inner)) * (inner < blind ? 0.72f : 1.0f);
		if(inner > 0.72f && Noise(u, v, columns * 5, Floors, seed + 8) > 0.5f) room3d *= 0.35f;
		Texel t;
		t.color = Mix(wall * (0.75f + 0.4f * grime), Hex(0x0b1018), glass);
		t.metallic = glass * 0.6f;
		t.roughness = Mix(0.82f, 0.10f, glass);
		t.height = Mix(0.6f, 0.4f, glass);
		if(on) t.emissive = lamp * (glass * level * room3d);
		return t;
	});
}
void WindowsOffice(Surface& s){ Windows(s, 16, 0.05f, 0.17f, 0.34f, 3, Hex(0x3a4048), 301); }
void WindowsHome(Surface& s){ Windows(s, 12, 0.24f, 0.25f, 0.42f, 1, Hex(0x6a625a), 331); }

// ---- デカール (Asset/Texture/Decal)。A = 不透明度。端は必ず透明にし、枠が見えないようにする ----

// 中心からの距離 (0 = 中心、1 = 辺)。雑音で輪郭を崩す。
float Blob(float u, float v, uint32_t seed, float ragged){
	return std::hypot(u - 0.5f, v - 0.5f) * 2 + (Fbm(u, v, 5, 6, seed) - 0.5f) * ragged;
}
float Border(float u, float v){ return Smooth(0.0f, 0.06f, std::min(std::min(u, 1 - u), std::min(v, 1 - v))); }

void Cracks(Surface& s){
	s.Fill([](float u, float v){
		const float wx = (Fbm(u, v, 6, 6, 201) - 0.5f) * 0.16f, wy = (Fbm(u, v, 6, 6, 202) - 0.5f) * 0.16f;
		const float distance = Blob(u, v, 203, 0.5f);
		// 中心ほど太く、外へ行くほど細くなって消える。
		const auto lines = [&](int period, uint32_t seed, float width){
			const Cell c = Voronoi(u + wx, v + wy, period, period, seed, 0.95f);
			return 1 - Smooth(width * 0.25f, width, (c.d2 - c.d1) / period);
		};
		const float fade = 1 - Smooth(0.35f, 0.95f, distance);
		const float main = lines(4, 204, Mix(0.001f, 0.011f, fade)), thin = lines(9, 205, Mix(0.0005f, 0.0045f, fade)) * Smooth(0.35f, 0.65f, Fbm(u, v, 5, 3, 206));
		const float line = Sat(std::max(main, thin * 0.8f)) * Smooth(0.0f, 0.25f, fade);
		const float dust = Smooth(0.0f, 0.5f, fade) * 0.18f * Fbm(u, v, 24, 4, 207);
		Texel t;
		t.color = Mix(Hex(0x4a443c), Hex(0x14110e), line);
		t.height = 0.6f - line * 0.45f;
		t.alpha = Sat(line * 0.92f + dust) * Border(u, v);
		return t;
	});
}

void Stain(Surface& s){
	s.Fill([](float u, float v){
		const float distance = Blob(u, v, 211, 0.9f), blotch = Fbm(u, v, 9, 6, 212, 0.6f), fine = Fbm(u, v, 96, 3, 213, 0.7f);
		const float body = 1 - Smooth(0.25f, 0.85f, distance);
		const float rim = Smooth(0.45f, 0.62f, distance) * (1 - Smooth(0.62f, 0.80f, distance));   // 乾いた縁は濃い
		Texel t;
		t.color = Mix(Hex(0x241c13), Hex(0x4a3b28), blotch) * (0.8f + 0.4f * fine);
		t.height = 0.5f;
		t.alpha = Sat(body * Smooth(0.25f, 0.7f, blotch) * 0.75f + rim * 0.35f * blotch) * Border(u, v);
		return t;
	});
}

void Puddle(Surface& s){
	s.Fill([](float u, float v){
		const float distance = Blob(u, v, 221, 1.1f);
		Texel t;
		t.color = Hex(0x15171a);
		// 水面はほぼ平ら。わずかなうねりで映り込みが揺れる。
		t.height = 0.5f + (Fbm(u, v, 7, 3, 222) - 0.5f) * 0.10f;
		t.alpha = (1 - Smooth(0.52f, 0.66f, distance)) * 0.92f * Border(u, v);
		return t;
	});
}

void Moss(Surface& s){
	s.Fill([](float u, float v){
		const float distance = Blob(u, v, 231, 1.2f), clump = Fbm(u, v, 14, 5, 232, 0.6f), fine = Fbm(u, v, 128, 3, 233, 0.8f);
		const float cover = Sat((1 - distance) * 1.5f + (clump - 0.5f) * 2.4f);
		Texel t;
		t.color = Mix(Hex(0x2c3a14), Hex(0x71843a), Sat(clump * 0.7f + fine * 0.45f)) * (0.7f + 0.5f * fine);
		t.height = 0.3f + cover * 0.3f + clump * 0.25f + fine * 0.18f;
		t.roughness = 0.95f;
		t.alpha = Smooth(0.30f, 0.50f, cover) * Border(u, v);
		return t;
	});
}

void Leaves(Surface& s){
	s.Fill([](float, float){
		Texel t;
		t.color = Hex(0x6a4a22);
		t.height = 0.2f;
		t.alpha = 0;
		return t;
	});
	for(int i = 0; i < 150; ++i){
		const auto r = [&](int k){ return Hash(i, k, 241); };
		// 中心に多く、縁へ行くほど少ない。
		const float angle = r(0) * 2 * Pi, distance = std::pow(r(1), 0.75f) * 0.40f * N;
		const float x0 = N * 0.5f + std::cos(angle) * distance, y0 = N * 0.5f + std::sin(angle) * distance;
		const float turn = r(2) * 2 * Pi, length = Mix(34, 62, r(3)), width = length * Mix(0.32f, 0.46f, r(4)), curl = (r(5) - 0.5f) * 0.5f;
		const Color base = Mix(Mix(Hex(0x8a5a22), Hex(0xb98a35), r(6)), Mix(Hex(0x6f3a1c), Hex(0x7d7a34), r(7)), r(8));
		const float c = std::cos(turn), sn = std::sin(turn);
		const int reach = static_cast<int>(length) + 2;
		for(int dy = -reach; dy <= reach; ++dy) for(int dx = -reach; dx <= reach; ++dx){
			const float along = (dx * c + dy * sn) / length;                       // -1..1
			if(std::fabs(along) >= 1) continue;
			const float across = (-dx * sn + dy * c) / width + curl * along * along;
			const float outline = (1 - along * along) * (1 - 0.35f * along);        // 先が細い葉の形
			const float inside = (outline - std::fabs(across)) * width;             // Texel
			if(inside <= 0) continue;
			const float vein = std::max(1 - Smooth(0.0f, 1.6f, std::fabs(across) * width), 0.6f * (1 - Smooth(0.0f, 0.10f, std::fabs(std::fmod(std::fabs(along * 5 - std::fabs(across) * 1.6f) + 0.5f, 1.0f) - 0.5f))));
			Texel& t = s.At(static_cast<int>(x0) + dx, static_cast<int>(y0) + dy);
			const float cover = Smooth(0.0f, 1.5f, inside);
			t.color = Mix(t.color, base * (0.72f + 0.35f * Hash(dx, dy, 242 + i) * 0.3f + 0.25f * (1 - std::fabs(across))) * Mix(1.0f, 0.72f, vein), cover);
			t.height = Mix(t.height, 0.45f + r(9) * 0.3f + std::fabs(across) * 0.15f - vein * 0.05f, cover);
			t.alpha = std::max(t.alpha, cover);
		}
	}
}

// 注意を促す斜めのしま。塗装の剥げつき。
void HazardStripes(Surface& s){
	s.Fill([](float u, float v){
		const float phase = std::fmod((u + v) * 5.0f, 1.0f);
		const float edge = std::min(std::fabs(phase - 0.5f), std::min(phase, 1 - phase)) * N / 5.0f / 1.414f;
		const float wear = Fbm(u, v, 10, 6, 251, 0.62f), grain = Fbm(u, v, 128, 2, 252);
		Texel t;
		t.color = Mix(Hex(0x6a5520), phase < 0.5f ? Hex(0xd9a21b) : Hex(0x1c1c1e), Smooth(0.0f, 1.5f, edge)) * (0.86f + 0.2f * grain);
		t.height = 0.6f;
		t.alpha = Smooth(0.33f, 0.40f, wear) * 0.96f * Smooth(0.0f, 0.004f, std::min(std::min(u, 1 - u), std::min(v, 1 - v)));
		return t;
	});
}

#include "voxel_blocks.inl"
} // namespace

int wmain(int argc, wchar_t** argv){
	if(argc < 2){
		std::printf("usage: generate_surfaces <output folder> [--decals] [name...]\n");
		return 2;
	}
	if(FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
	const struct { const wchar_t* name; void (*make)(Surface&); float strength; bool decal = false; } kSurfaces[] = {
		{ L"Grass", Grass, 9.0f }, { L"Dirt", Dirt, 34.0f }, { L"Concrete", Concrete, 12.0f }, { L"Bricks", Bricks, 16.0f },
		{ L"WoodPlanks", WoodPlanks, 9.0f }, { L"MetalPanel", MetalPanel, 10.0f }, { L"Tiles", Tiles, 9.0f }, { L"Asphalt", Asphalt, 7.0f },
		{ L"Rock", Rock, 40.0f }, { L"Cobblestone", Cobblestone, 40.0f }, { L"Sand", Sand, 26.0f }, { L"Grid", Grid, 1.0f }, { L"Snow", Snow, 14.0f }, { L"SplatMask", SplatMask, 1.0f },
		{ L"WindowsOffice", WindowsOffice, 4.0f }, { L"WindowsHome", WindowsHome, 5.0f },
		{ L"Cracks", Cracks, 14.0f, true }, { L"Stain", Stain, 1.0f, true }, { L"Puddle", Puddle, 6.0f, true }, { L"Moss", Moss, 14.0f, true },
		{ L"Leaves", Leaves, 10.0f, true }, { L"HazardStripes", HazardStripes, 1.0f, true },
	};
	if(argc > 2 && _wcsicmp(argv[2], L"--voxel") == 0){
		N = 512;
		bool ok = true;
		for(const VoxelEntry& entry : kVoxelBlocks){
			bool wanted = argc == 3;
			for(int i = 3; i < argc; ++i) wanted |= _wcsicmp(argv[i], entry.name) == 0;
			if(!wanted) continue;
			Surface surface;
			entry.make(surface);
			ok &= Save(argv[1], entry.name, surface, entry.strength, entry.cutout || entry.make == VoxelGrassSide, true);
		}
		return ok ? 0 : 1;
	}
	const bool decals = argc > 2 && _wcsicmp(argv[2], L"--decals") == 0;
	const int names = decals ? 3 : 2;
	bool ok = true;
	for(const auto& entry : kSurfaces){
		if(entry.decal != decals) continue;
		bool wanted = argc == names;
		for(int i = names; i < argc; ++i) wanted |= _wcsicmp(argv[i], entry.name) == 0;
		if(!wanted) continue;
		Surface surface;
		entry.make(surface);
		ok &= Save(argv[1], entry.name, surface, entry.strength, entry.decal);
	}
	return ok ? 0 : 1;
}
