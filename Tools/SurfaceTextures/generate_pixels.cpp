// =======================================================================
//
// generate_pixels.cpp
//
// 2D の見本 (Templates/PixelPlatformer) のドット絵を計算だけで作る。外部の画像は使わない。
//   tiles.png     16 x 16 のタイル、8 列 4 行
//   hero.png      24 x 24 のコマ、8 列 4 行 (Idle 0-3 / Run 8-15 / Jump 16 / Fall 17)
//   sky.png, mountains.png, hills.png   奥の景色 (mountains と hills は左右がつながる)
//
//   build_surfaces.ps1 -Pixels で Compile して実行する。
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
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace {

using Color = uint32_t;                       // 0xAARRGGBB。0 は透明
constexpr Color Rgb(uint32_t v){ return 0xff000000u | v; }

uint32_t Hash(int x, int y, uint32_t seed){
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}
float Chance(int x, int y, uint32_t seed){ return static_cast<float>(Hash(x, y, seed) & 0xffff) / 65536.0f; }

struct Image {
	int width, height;
	std::vector<Color> pixels;
	Image(int w, int h) : width(w), height(h), pixels(static_cast<size_t>(w) * static_cast<size_t>(h), 0u) {}
	bool Inside(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height; }
	Color Get(int x, int y) const { return Inside(x, y) ? pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] : 0u; }
	void Set(int x, int y, Color c){ if(Inside(x, y)) pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = c; }
	void Rect(int x, int y, int w, int h, Color c){ for(int j = 0; j < h; ++j) for(int i = 0; i < w; ++i) Set(x + i, y + j, c); }
	void Paste(const Image& from, int x, int y){
		for(int j = 0; j < from.height; ++j) for(int i = 0; i < from.width; ++i) if(from.Get(i, j)) Set(x + i, y + j, from.Get(i, j));
	}
	// 絵のまわりに 1 ドットの縁を付ける。
	void Outline(Color c){
		const Image old = *this;
		for(int y = 0; y < height; ++y) for(int x = 0; x < width; ++x){
			if(!old.Get(x, y) && (old.Get(x - 1, y) || old.Get(x + 1, y) || old.Get(x, y - 1) || old.Get(x, y + 1))) Set(x, y, c);
		}
	}
};

bool SavePng(const std::wstring& path, const Image& image){
	Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
	Microsoft::WRL::ComPtr<IWICStream> stream;
	Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
	Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
	WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
	const UINT w = static_cast<UINT>(image.width), h = static_cast<UINT>(image.height);
	const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
		SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
		SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
		SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
		SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
		SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, reinterpret_cast<BYTE*>(const_cast<Color*>(image.pixels.data())))) &&
		SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
	std::printf("%ls %s\n", path.c_str(), ok ? "ok" : "FAILED");
	return ok;
}

// ---- タイル ----

constexpr int T = 16;
constexpr Color kInk = Rgb(0x2b2137);
constexpr Color kSoil[4] = {Rgb(0x6b4138), Rgb(0x865542), Rgb(0x9c6a4c), Rgb(0x52302f)};
constexpr Color kLeaf[4] = {Rgb(0x2f7d4f), Rgb(0x4aa85a), Rgb(0x86cf5e), Rgb(0xc3e86f)};

Image Soil(int seed, bool left, bool right){
	Image t(T, T);
	for(int y = 0; y < T; ++y) for(int x = 0; x < T; ++x){
		// 2 x 2 の粒を散らす。
		const float n = Chance(x / 2, y / 2, static_cast<uint32_t>(seed));
		t.Set(x, y, kSoil[n < 0.12f ? 0 : n < 0.86f ? 1 : 2]);
	}
	for(const auto& [px, py] : {std::pair{3, 9}, {10, 12}, {11, 5}}){   // 小石
		if(Chance(px, py, static_cast<uint32_t>(seed) + 5) < 0.45f) continue;
		t.Rect(px, py, 3, 2, Rgb(0xb98b66));
		t.Rect(px, py + 1, 3, 1, kSoil[0]);
	}
	if(left){ t.Rect(0, 0, 1, T, kInk); t.Rect(1, 0, 1, T, kSoil[2]); }
	if(right){ t.Rect(T - 1, 0, 1, T, kInk); t.Rect(T - 2, 0, 1, T, kSoil[3]); }
	return t;
}
Image Turf(int seed, bool left, bool right){
	Image t = Soil(seed, left, right);
	for(int x = 0; x < T; ++x){
		const int depth = 5 + static_cast<int>(Chance(x / 2, 0, static_cast<uint32_t>(seed) + 9) * 4.0f);
		for(int y = 0; y < depth; ++y) t.Set(x, y, y == 0 ? kLeaf[3] : y < 3 ? kLeaf[2] : y < depth - 1 ? kLeaf[1] : kLeaf[0]);
		t.Set(x, depth, kSoil[3]);
	}
	if(left) for(int y = 1; y < T; ++y) t.Set(0, y, kInk);
	if(right) for(int y = 1; y < T; ++y) t.Set(T - 1, y, kInk);
	if(left) t.Set(0, 0, 0);
	if(right) t.Set(T - 1, 0, 0);
	return t;
}
Image Planks(){
	Image t(T, T);
	t.Rect(0, 0, T, 7, Rgb(0xb87a45));
	t.Rect(0, 0, T, 1, Rgb(0xe0aa62));
	t.Rect(0, 5, T, 1, Rgb(0x8a5636));
	t.Rect(0, 6, T, 1, kInk);
	t.Rect(7, 0, 1, 7, Rgb(0x8a5636));
	t.Set(3, 2, kInk);
	t.Set(12, 2, kInk);
	return t;
}
Image Bricks(){
	Image t(T, T);
	for(int y = 0; y < T; ++y) for(int x = 0; x < T; ++x){
		const int row = y / 4, shifted = (x + (row % 2) * 4) % 8;
		t.Set(x, y, y % 4 == 3 || shifted == 7 ? Rgb(0x4a4560) : y % 4 == 0 ? Rgb(0xa9a4c0) : Chance(x, y, 3) < 0.1f ? Rgb(0x77728f) : Rgb(0x8b86a5));
	}
	return t;
}
Image Coin(){
	Image t(T, T);
	for(int y = 0; y < T; ++y) for(int x = 0; x < T; ++x){
		const float d = std::hypot((static_cast<float>(x) - 7.5f) * 1.2f, static_cast<float>(y) - 7.5f);
		if(d < 5.4f) t.Set(x, y, d > 4.2f ? Rgb(0xe08a2e) : x < 8 ? Rgb(0xffe06b) : Rgb(0xffc53d));
	}
	t.Rect(7, 5, 2, 6, Rgb(0xe08a2e));
	t.Set(5, 5, Rgb(0xfffbd6));
	t.Set(5, 6, Rgb(0xfffbd6));
	t.Outline(kInk);
	return t;
}
Image Spikes(){
	Image t(T, T);
	for(int i = 0; i < 2; ++i) for(int y = 0; y < 10; ++y){
		const int half = y * 3 / 9, center = 3 + i * 8;
		for(int x = center - half; x <= center + 1 + half; ++x) t.Set(x, 6 + y, x <= center ? Rgb(0xe8ecf4) : Rgb(0x97a0ba));
	}
	t.Outline(kInk);
	return t;
}
Image FlagTop(){
	Image t(T, T);
	t.Rect(3, 2, 2, 14, Rgb(0xd9dbe8));
	t.Rect(3, 0, 2, 2, Rgb(0xffc53d));
	for(int x = 5; x < 15; ++x){
		const int wave = x < 9 ? 0 : 1, cut = (std::max)(0, x - 11);
		t.Rect(x, 2 + wave + cut, 1, (std::max)(8 - cut * 2, 1), x % 5 == 0 ? Rgb(0xc93c52) : Rgb(0xef5b62));
	}
	t.Outline(kInk);
	t.Rect(3, 15, 2, 1, Rgb(0xd9dbe8));
	return t;
}
Image FlagPole(){
	Image t(T, T);
	t.Rect(3, 0, 2, 13, Rgb(0xd9dbe8));
	t.Rect(1, 13, 6, 3, Rgb(0x8b86a5));
	t.Rect(1, 13, 6, 1, Rgb(0xc7c3da));
	t.Outline(kInk);
	t.Rect(3, 0, 2, 1, Rgb(0xd9dbe8));
	return t;
}
Image Tuft(int seed){
	Image t(T, T);
	for(int x = 1; x < 15; x += 2){
		const int height = 2 + static_cast<int>(Chance(x, 0, static_cast<uint32_t>(seed)) * 6.0f);
		for(int y = 0; y < height; ++y) t.Set(x + (y > 3 ? 1 : 0), 15 - y, kLeaf[(std::min)(y / 2 + 1, 3)]);
	}
	return t;
}
Image Flower(){
	Image t = Tuft(4);
	t.Rect(7, 8, 1, 8, kLeaf[0]);
	for(const auto& [x, y] : {std::pair{5, 6}, {9, 6}, {7, 4}, {7, 8}}) t.Rect(x - 1, y - 1, 2, 2, Rgb(0xff8fb3));
	t.Rect(6, 5, 2, 2, Rgb(0xffe06b));
	return t;
}
Image Crate(){
	Image t(T, T);
	t.Rect(0, 0, T, T, Rgb(0xb87a45));
	for(int y = 3; y < 13; ++y) if(y % 4 == 2) t.Rect(2, y, 12, 1, Rgb(0x8a5636));
	for(int i = 3; i < 13; ++i) t.Rect(i, 15 - i, 2, 1, Rgb(0xd99a58));
	for(int i = 0; i < T; ++i) for(const int edge : {0, 1, 2}){
		const Color c = edge == 0 ? kInk : edge == 1 ? Rgb(0xe0aa62) : Rgb(0x9c6440);
		if(i >= edge && i < T - edge){ t.Set(i, edge, c); t.Set(edge, i, c); t.Set(i, 15 - edge, c); t.Set(15 - edge, i, c); }
	}
	return t;
}
Image Sign(){
	Image t(T, T);
	t.Rect(7, 9, 2, 7, Rgb(0x8a5636));
	t.Rect(2, 2, 12, 8, Rgb(0xd99a58));
	t.Rect(2, 2, 12, 1, Rgb(0xf0c27c));
	t.Rect(4, 5, 5, 2, kInk);           // 右向きの矢印
	for(int i = 0; i < 3; ++i) t.Rect(9 + i, 4 + i, 1, 4 - i * 2 > 0 ? 4 - i * 2 : 1, kInk);
	t.Outline(kInk);
	return t;
}

Image Tiles(){
	Image sheet(T * 8, T * 4);
	const std::vector<Image> tiles = {
		Turf(1, true, false), Turf(2, false, false), Turf(3, false, true), Soil(4, true, false), Soil(5, false, false), Soil(6, false, true), Planks(), Bricks(),
		Coin(), Spikes(), FlagTop(), FlagPole(), Tuft(1), Flower(), Crate(), Sign(),
		Turf(7, true, true), Soil(8, true, true), Turf(9, false, false), Soil(10, false, false), Tuft(2)};
	for(int i = 0; i < static_cast<int>(tiles.size()); ++i) sheet.Paste(tiles[static_cast<size_t>(i)], i % 8 * T, i / 8 * T);
	return sheet;
}

// ---- キャラクター ----

struct Pose { int bob = 0; int nearFoot = 0, farFoot = 0, nearLift = 0, farLift = 0; int arm = 0; int scarf = 0; bool blink = false; };

// 右向き。足の裏はコマの下から 1 ドット上。
Image Hero(const Pose& p){
	Image t(24, 24);
	const Color skin = Rgb(0xffd2a6), skinShade = Rgb(0xe5a17c), hair = Rgb(0x7a4a3a), hairLight = Rgb(0xa1664a);
	const Color coat = Rgb(0x3b7dd8), coatShade = Rgb(0x2b559e), coatLight = Rgb(0x6fb1f2), boots = Rgb(0x5a3a4a), scarf = Rgb(0xf2554f), scarfShade = Rgb(0xb93350);
	const int y = 3 + p.bob;
	const auto leg = [&](int hip, int foot, int lift, Color cloth, Color boot){
		const int bottom = 22 - lift;
		for(int i = y + 14; i <= bottom - 2; ++i){
			const int x = hip + foot * (i - (y + 14)) / (std::max)(bottom - 2 - (y + 14), 1);
			t.Rect(x, i, 3, 1, cloth);
		}
		t.Rect(hip + foot, bottom - 2, 4, 3, boot);
	};
	leg(10, p.farFoot, p.farLift, coatShade, Rgb(0x442b3b));
	// 奥の腕
	t.Rect(13 + p.arm, y + 10, 2, 4, coatShade);
	// なびくマフラー
	for(int i = 0; i < 6; ++i) t.Rect(6 - i, y + 8 + (p.scarf * i) / 3 + (i % 3 == 2 ? 1 : 0), 1, 3, i > 3 ? scarfShade : scarf);
	leg(9, p.nearFoot, p.nearLift, Rgb(0x34466f), boots);
	// 体
	t.Rect(8, y + 9, 7, 6, coat);
	t.Rect(8, y + 9, 1, 6, coatShade);
	t.Rect(12, y + 10, 2, 3, coatLight);
	t.Rect(8, y + 14, 7, 1, coatShade);
	// 頭
	t.Rect(7, y + 1, 10, 7, skin);
	t.Rect(7, y + 7, 10, 1, skinShade);
	t.Rect(7, y, 9, 3, hair);
	t.Rect(6, y + 1, 3, 5, hair);
	t.Rect(9, y, 5, 1, hairLight);
	t.Rect(14, y + 2, 2, 1, hair);
	t.Rect(9, y + 4, 1, 2, skinShade);
	if(p.blink) t.Rect(14, y + 5, 2, 1, kInk);
	else{ t.Rect(14, y + 4, 2, 2, kInk); t.Set(14, y + 4, Rgb(0xffffff)); }
	t.Set(12, y + 6, Rgb(0xff9f8a));
	// 首元と手前の腕
	t.Rect(7, y + 8, 9, 2, scarf);
	t.Rect(7, y + 9, 9, 1, scarfShade);
	t.Rect(10 - p.arm, y + 11, 2, 3, coatLight);
	t.Rect(10 - p.arm, y + 14, 2, 1, skin);
	t.Outline(kInk);
	return t;
}

Image HeroSheet(){
	Image sheet(24 * 8, 24 * 4);
	const auto put = [&](int frame, const Pose& pose){ sheet.Paste(Hero(pose), frame % 8 * 24, frame / 8 * 24); };
	for(int i = 0; i < 4; ++i) put(i, {.bob = i == 1 || i == 2 ? 1 : 0, .nearFoot = -1, .farFoot = 2, .scarf = i % 2, .blink = i == 3});
	for(int i = 0; i < 8; ++i){
		const float phase = static_cast<float>(i) / 8.0f * 6.2831853f;
		const auto foot = [&](float at){ return static_cast<int>(std::lround(std::cos(at) * 4.0f)); };
		const auto lift = [&](float at){ return static_cast<int>(std::lround((std::max)(0.0f, -std::sin(at)) * 3.0f)); };
		put(8 + i, {.bob = i % 4 == 1 || i % 4 == 2 ? 0 : 1, .nearFoot = foot(phase), .farFoot = foot(phase + 3.1415927f),
			.nearLift = lift(phase), .farLift = lift(phase + 3.1415927f), .arm = static_cast<int>(std::lround(std::cos(phase) * 2.0f)), .scarf = i % 2 ? -1 : 0});
	}
	put(16, {.bob = 0, .nearFoot = 2, .farFoot = -3, .nearLift = 3, .farLift = 0, .arm = 2, .scarf = 3});
	put(17, {.bob = 0, .nearFoot = 3, .farFoot = -2, .nearLift = 1, .farLift = 2, .arm = -2, .scarf = -4});
	return sheet;
}

// ---- 景色 (320 x 180) ----

Image Sky(){
	Image t(320, 180);
	const Color bands[] = {Rgb(0x4b7fd6), Rgb(0x5f97e2), Rgb(0x7bb1ec), Rgb(0x9bcbf3), Rgb(0xbfe1f6), Rgb(0xe0f0ee), Rgb(0xf8ecd2)};
	for(int y = 0; y < 180; ++y) for(int x = 0; x < 320; ++x){
		// 色の境目は市松模様で混ぜる。
		const float at = static_cast<float>(y) / 180.0f * 6.0f;
		const int band = static_cast<int>(at);
		const float rest = at - static_cast<float>(band);
		t.Set(x, y, bands[(std::min)(band + (rest > 0.8f || (rest > 0.55f && (x + y) % 2 == 0) || (rest > 0.4f && x % 4 == 0 && y % 4 == 0) ? 1 : 0), 6)]);
	}
	const auto cloud = [&](int cx, int cy, int size, uint32_t seed){
		for(int i = 0; i < 5; ++i){
			const int r = size / 3 + static_cast<int>(Chance(i, 1, seed) * static_cast<float>(size) * 0.35f) - std::abs(i - 2) * size / 12;
			const int x0 = cx + (i - 2) * size / 2;
			for(int y = -r; y <= 0; ++y) for(int x = -r; x <= r; ++x){
				if(x * x + y * y > r * r) continue;
				t.Set(x0 + x, cy + y, y > -r / 3 ? Rgb(0xd5e8f6) : Rgb(0xffffff));
			}
		}
	};
	cloud(62, 52, 26, 1);
	cloud(208, 36, 34, 2);
	cloud(282, 78, 20, 3);
	cloud(130, 86, 16, 4);
	return t;
}

// 左右がつながる稜線。
float Ridge(int x, std::initializer_list<std::pair<int, float>> waves, float phase){
	float y = 0.0f;
	for(const auto& [cycles, height] : waves) y += std::sin(static_cast<float>(x) / 320.0f * 6.2831853f * static_cast<float>(cycles) + phase * static_cast<float>(cycles)) * height;
	return y;
}
Image Mountains(){
	Image t(320, 180);
	for(int x = 0; x < 320; ++x){
		// 折れ線の山。
		const auto peak = [](int at, int period, int height){ const int p = ((at % period) + period) % period; return height - std::abs(p - period / 2) * height * 2 / period; };
		const int distant = 104 - peak(x + 20, 160, 46) - peak(x, 64, 12), nearer = 128 - peak(x + 90, 80, 34) - peak(x + 7, 32, 8);
		for(int y = distant; y < 180; ++y){
			const bool snow = y < distant + 7 + static_cast<int>(Hash(x / 3, 0, 4) % 5) && distant < 78;
			t.Set(x, y, snow ? Rgb(0xf3f7ff) : (x + y) % 9 < 2 ? Rgb(0x8299cc) : Rgb(0x8ea6d6));
		}
		for(int y = nearer; y < 180; ++y) t.Set(x, y, y == nearer ? Rgb(0x7c8fc4) : (x * 2 + y) % 11 < 3 ? Rgb(0x5f74ab) : Rgb(0x6a80b7));
	}
	return t;
}
Image Hills(){
	Image t(320, 180);
	for(int x = 0; x < 320; ++x){
		const int back = 128 + static_cast<int>(Ridge(x, {{2, 9.0f}, {5, 3.0f}}, 0.7f)), front = 150 + static_cast<int>(Ridge(x, {{3, 7.0f}, {4, 4.0f}}, 2.1f));
		for(int y = back; y < 180; ++y) t.Set(x, y, y < back + 2 ? Rgb(0x8fd0a0) : Chance(x / 3, y / 2, 8) < 0.12f ? Rgb(0x5fae8a) : Rgb(0x6dbb92));
		for(int y = front; y < 180; ++y) t.Set(x, y, y < front + 2 ? Rgb(0x79c47a) : Chance(x / 3, y / 2, 9) < 0.14f ? Rgb(0x3f8f6c) : Rgb(0x4b9d73));
	}
	// 奥の丘の木。
	for(int i = 0; i < 17; ++i){
		const int x = static_cast<int>(Hash(i, 0, 21) % 320), base = 130 + static_cast<int>(Ridge(x, {{2, 9.0f}, {5, 3.0f}}, 0.7f)), r = 5 + static_cast<int>(Hash(i, 1, 21) % 5);
		for(int dy = -r * 2; dy <= 0; ++dy){
			const int half = r * (dy + r * 2) / (r * 2) * 3 / 4 + (dy % 4 == 0 ? 1 : 0);
			for(int dx = -half; dx <= half; ++dx) t.Set((x + dx + 320) % 320, base + dy, dx < 0 ? Rgb(0x57a37f) : Rgb(0x458a70));
		}
	}
	for(int i = 0; i < 12; ++i){   // 手前の丸い茂み
		const int x = static_cast<int>(Hash(i, 0, 33) % 320), base = 156 + static_cast<int>(Ridge(x, {{3, 7.0f}, {4, 4.0f}}, 2.1f)), r = 5 + static_cast<int>(Hash(i, 1, 33) % 6);
		for(int dy = -r; dy <= r; ++dy) for(int dx = -r; dx <= r; ++dx) if(dx * dx + dy * dy <= r * r) t.Set((x + dx + 320) % 320, base + dy, dx + dy < -r / 2 ? Rgb(0x5fb277) : dx + dy > r / 2 ? Rgb(0x2f7558) : Rgb(0x3f8f66));
	}
	return t;
}

} // namespace

int wmain(int argc, wchar_t** argv){
	if(argc < 2) return 2;
	if(FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
	const std::wstring out = std::wstring(argv[1]) + L"\\";
	const bool ok = SavePng(out + L"tiles.png", Tiles()) & SavePng(out + L"hero.png", HeroSheet()) & SavePng(out + L"sky.png", Sky()) &
		SavePng(out + L"mountains.png", Mountains()) & SavePng(out + L"hills.png", Hills());
	return ok ? 0 : 1;
}
