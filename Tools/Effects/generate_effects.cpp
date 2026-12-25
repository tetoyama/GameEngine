// =======================================================================
//
// generate_effects.cpp
//
// 同梱のエフェクト (Asset/Effect/Basic/*.efkefc) と、その画像 (Texture/*.png) を計算だけで作る。
//   Spark    火花が飛び散る (命中)            Burst    閃光・火花・煙・輪 (爆発、花火)
//   Sparkle  光の粒が舞い上がる (獲得、消去)  Dust     土ぼこり (着地、衝突)
//   Muzzle   短い閃光 (発射)                  Ring     広がる輪 (着地、ダッシュ)
//   Firework 花火 (勝ち、達成)
//   Trail    動く物の後ろに残る光 (ずっと)    Fire     たき火 (ずっと)
//   Smoke    立ちのぼる煙 (ずっと)
// 大きさは Entity の Scale で変える。Scale 1 で直径 2〜4 m。
//
// 書く形式は Effekseer の version 13。読む側は Backends/Effekseer の LoadBody / LoadParameter で、
// 並びはそこに書いてある順。値の組は最大・最小の順、時間の単位は 1/60 秒。
//
//   build_effects.ps1 が Compile して実行する。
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
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace {

constexpr float Pi = 3.14159265f;

struct Writer {
	std::string bytes;
	template<class T> void Put(T value){ bytes.append(reinterpret_cast<const char*>(&value), sizeof(value)); }
	void Int(int32_t v){ Put(v); }
	void Float(float v){ Put(v); }
	void Tag(const char* fourcc){ bytes.append(fourcc, 4); }
	void Text(const std::string& ascii){   // 終端込みの文字数 + UTF-16
		Int(static_cast<int32_t>(ascii.size()) + 1);
		for(const char c : ascii) Put(static_cast<char16_t>(c));
		Put(char16_t{});
	}
};

struct V { float x = 0, y = 0, z = 0; };
struct Range { float low = 0, high = 0; Range(float v = 0) : low(v), high(v){} Range(float a, float b) : low(a), high(b){} };
struct Box { V low, high; Box(V v = {}) : low(v), high(v){} Box(V a, V b) : low(a), high(b){} };
struct Rgba { uint8_t r = 255, g = 255, b = 255, a = 255; };
struct Shades { Rgba low, high; Shades(Rgba v = {}) : low(v), high(v){} Shades(Rgba a, Rgba b) : low(a), high(b){} };   // 粒ごとにこの間の色

enum class Look { Sprite = 2, Ring = 4 };
enum class Blend { Alpha = 1, Add = 2 };
enum class Facing { Camera = 0, Fixed = 2, Rolled = 3, AlongMotion = 4 };
constexpr int kForever = 100000000;
constexpr int kNoTexture = -1;

struct Node {
	Look look = Look::Sprite;
	int texture = kNoTexture;
	Blend blend = Blend::Add;
	Facing facing = Facing::Rolled;
	int count = 1;
	Range life{ 30 }, interval{ 0.01f }, delay{ 0 };
	bool follow = false;           // 出た後も Entity と一緒に動く
	float radius = 0;              // 出る球の半径
	Range climb{ Pi * 0.17f, Pi * 0.83f };   // 向き: 真上からの角度。上下の端まで入れると、そこへ集まって見える
	Range speed{ 0 };              // 球の外向き (m / 1/60 秒)
	Range brake{ 0 };              // 外向きの加速 (負なら減速)
	float gravity = 0;             // 下向き
	Range size{ 1 }, sizeEnd{ 1 };
	V shape{ 1, 1, 1 };            // 縦横の比
	bool easeOut = false;          // 大きさが、初めに速く変わる
	Shades color, colorEnd;
	float fadeIn = 0, fadeOut = 0;
	float tilt = 0;                // X 軸まわり (Fixed の輪を寝かせる)
	float spin = 0;
	float inner = 0.8f;            // 輪の内側の半径 (外側は 1)
	int order = 0;
};
struct Effect { const char* name; std::vector<Node> nodes; };

void Pair(Writer& w, Range r){ w.Float(r.high); w.Float(r.low); }
void Vec(Writer& w, V v){ w.Float(v.x); w.Float(v.y); w.Float(v.z); }
void Pair(Writer& w, Box b){ Vec(w, b.high); Vec(w, b.low); }
void Put(Writer& w, Rgba c){ w.Put(c.r); w.Put(c.g); w.Put(c.b); w.Put(c.a); }
void Put(Writer& w, Shades s){ w.Put(uint8_t{ 0 }); w.Put(uint8_t{ 0 }); Put(w, s.high); Put(w, s.low); }
void Linear(Writer& w){ w.Float(0); w.Float(0); w.Float(1); }

void WriteNode(Writer& w, const Node& n){
	constexpr int kNone = 0x7ffffffe;
	w.Int(static_cast<int>(n.look));
	w.Int(1);    // 描く
	w.Int(-1);   // 描く順の指定なし

	w.Int(52);   // 共通: 個数、親との結び付き、寿命
	w.Int(n.count);
	const int bind = n.follow ? 2 : 1;
	w.Int(bind); w.Int(bind); w.Int(bind);
	w.Int(1); w.Int(0); w.Int(0);   // 寿命で消える。親が消えても残る
	w.Int(static_cast<int>(n.life.high)); w.Int(static_cast<int>(n.life.low));
	Pair(w, n.interval);
	Pair(w, n.delay);

	// 位置: 球の外向きが +Y になる座標で動く
	w.Int(1); w.Int(72);
	Pair(w, Box{});
	Pair(w, Box{ { 0, n.speed.low, 0 }, { 0, n.speed.high, 0 } });
	Pair(w, Box{ { 0, n.brake.low, 0 }, { 0, n.brake.high, 0 } });
	if(n.gravity != 0){ w.Int(1); w.Int(12); Vec(w, { 0, -n.gravity, 0 }); }
	else{ w.Int(0); w.Int(0); }

	// 回転
	if(n.look == Look::Ring){
		if(n.tilt != 0){ w.Int(0); w.Int(12); Vec(w, { n.tilt, 0, 0 }); }
		else w.Int(kNone);
	} else if(n.facing == Facing::Rolled){
		w.Int(1); w.Int(72);
		Pair(w, Box{ {}, { 0, 0, 2 * Pi } });
		Pair(w, Box{ { 0, 0, -n.spin }, { 0, 0, n.spin } });
		Pair(w, Box{});
	} else w.Int(kNone);

	// 大きさ
	if(n.facing == Facing::AlongMotion || n.look == Look::Ring || n.size.low != n.size.high || n.sizeEnd.low != n.sizeEnd.high || n.size.low != 1 || n.sizeEnd.low != 1){
		const auto sized = [&](Range r){ return Box{ { r.low * n.shape.x, r.low * n.shape.y, r.low }, { r.high * n.shape.x, r.high * n.shape.y, r.high } }; };
		w.Int(2); w.Int(60);
		Pair(w, sized(n.size));
		Pair(w, sized(n.sizeEnd));
		if(n.easeOut){ w.Float(1); w.Float(-3); w.Float(3); }
		else Linear(w);
	} else w.Int(kNone);

	// 出る所
	if(n.radius > 0 || n.speed.high != 0){
		w.Int(1); w.Int(1);
		Pair(w, Range{ n.radius * 0.5f, n.radius });
		Pair(w, n.climb);
		Pair(w, Range{ 0, 2 * Pi });
	} else{
		w.Int(0); w.Int(0);
		Pair(w, Box{});
	}
	w.Float(0); w.Int(0); w.Int(0); w.Int(0); w.Int(n.order); w.Float(0);   // 奥行き

	// 描き方
	w.Int(n.texture);
	w.Int(static_cast<int>(n.blend));
	w.Int(1); w.Int(1);   // 補間あり、端で止める
	w.Int(1); w.Int(0);   // 奥行きを見る、書かない
	w.Int(n.fadeIn > 0); if(n.fadeIn > 0){ w.Float(n.fadeIn); Linear(w); }
	w.Int(n.fadeOut > 0); if(n.fadeOut > 0){ w.Float(n.fadeOut); Linear(w); }
	w.Int(0);             // UV
	w.Int(0);             // 親の色を受け継がない
	w.Int(0); w.Float(0); // ゆがみなし

	w.Int(static_cast<int>(n.look));
	w.Int(0);
	w.Int(static_cast<int>(n.facing));
	if(n.look == Look::Sprite){
		w.Int(2); Put(w, n.color); Put(w, n.colorEnd); Linear(w);
		w.Int(0);
		w.Int(0);
		for(const float v : { -0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f }) w.Float(v);
	} else{
		w.Int(48);
		w.Int(0); w.Float(360);
		w.Int(0); w.Float(1); w.Float(0);
		w.Int(0); w.Float(n.inner); w.Float(0);
		w.Int(0); w.Float(0.6f);
		const Rgba c = n.color.high, clear{ c.r, c.g, c.b, 0 };
		w.Int(0); Put(w, clear);
		w.Int(0); Put(w, c);
		w.Int(0); Put(w, clear);
	}
	w.Int(0);   // 音なし
	w.Int(0);   // 子なし
}

const char* const kTextures[] = { "Glow", "Spark", "Smoke", "Star" };
enum { Glow, Spark, Smoke, Star };

bool WriteEffect(const std::filesystem::path& folder, Effect effect){
	// 使う画像だけを並べる。
	std::vector<std::string> images;
	std::vector<int> slots(std::size(kTextures), -1);
	for(Node& node : effect.nodes){
		if(node.texture < 0) continue;
		int& slot = slots[node.texture];
		if(slot < 0){ slot = static_cast<int>(images.size()); images.push_back(std::string("Texture/") + kTextures[node.texture] + ".png"); }
		node.texture = slot;
	}
	Writer info;
	info.Int(1500);
	info.Int(static_cast<int>(images.size()));
	for(const std::string& image : images) info.Text(image);
	for(int i = 0; i < 5; ++i) info.Int(0);

	Writer body;
	body.Tag("SKFE"); body.Int(13);
	body.Int(static_cast<int>(images.size()));
	for(const std::string& image : images) body.Text(image);
	for(int i = 0; i < 4; ++i) body.Int(0);   // 法線、ゆがみ、音、モデル
	body.Int(0); body.Int(0);                 // 描く順
	body.Float(1); body.Int(-1); body.Int(0); // 拡大率、乱数は毎回変える、Culling なし
	body.Int(-1); body.Int(static_cast<int>(effect.nodes.size()));
	for(const Node& node : effect.nodes) WriteNode(body, node);

	Writer file;
	file.Tag("EFKE"); file.Int(0);
	file.Tag("INFO"); file.Int(static_cast<int>(info.bytes.size())); file.bytes += info.bytes;
	file.Tag("BIN_"); file.Int(static_cast<int>(body.bytes.size())); file.bytes += body.bytes;
	std::ofstream out(folder / (std::string(effect.name) + ".efkefc"), std::ios::binary);
	out.write(file.bytes.data(), static_cast<std::streamsize>(file.bytes.size()));
	std::printf("%s.efkefc %zu bytes, %zu nodes\n", effect.name, file.bytes.size(), effect.nodes.size());
	return out.good();
}

std::vector<Effect> Effects(){
	const Rgba white{ 255, 250, 235, 255 }, gold{ 255, 200, 90, 255 }, orange{ 255, 120, 30, 255 }, red{ 200, 40, 10, 0 };
	const Node sparks{ .texture = Spark, .facing = Facing::AlongMotion, .count = 30, .life = { 16, 34 }, .radius = 0.1f, .speed = { 0.05f, 0.13f }, .brake = -0.0012f,
		.gravity = 0.0022f, .size = { 0.7f, 1.2f }, .sizeEnd = 0.25f, .shape = { 0.17f, 0.7f, 1 }, .color = { gold, white }, .colorEnd = { red, orange }, .fadeOut = 10 };
	const Node flash{ .texture = Glow, .life = 9, .size = 1.2f, .sizeEnd = 3.2f, .easeOut = true, .color = white, .colorEnd = Rgba{ 255, 140, 50, 0 } };
	const Node puffs{ .texture = Smoke, .blend = Blend::Alpha, .count = 9, .life = { 34, 58 }, .radius = 0.25f, .speed = { 0.012f, 0.032f }, .brake = -0.0003f, .size = { 0.5f, 0.9f },
		.sizeEnd = { 1.6f, 2.4f }, .easeOut = true, .color = { Rgba{ 84, 78, 74, 150 }, Rgba{ 90, 84, 80, 200 } }, .colorEnd = Rgba{ 60, 58, 58, 0 }, .fadeIn = 4, .spin = 0.02f };

	Node burstSparks = sparks;
	burstSparks.count = 54; burstSparks.speed = { 0.07f, 0.21f }; burstSparks.brake = -0.0022f; burstSparks.life = { 26, 58 }; burstSparks.gravity = 0.0016f;
	Node burstFlash = flash;
	burstFlash.size = 2; burstFlash.sizeEnd = 6; burstFlash.life = 12;
	const Node fireball{ .texture = Smoke, .count = 10, .life = { 14, 26 }, .radius = 0.3f, .speed = { 0.03f, 0.07f }, .brake = -0.001f, .size = { 0.7f, 1.1f }, .sizeEnd = { 1.8f, 2.5f },
		.easeOut = true, .color = { orange, gold }, .colorEnd = red, .spin = 0.05f };
	const Node wave{ .look = Look::Ring, .facing = Facing::Camera, .life = 20, .size = 0.4f, .sizeEnd = 2.8f, .easeOut = true, .color = Rgba{ 255, 205, 150, 150 }, .fadeOut = 16, .inner = 0.88f };

	const Node motes{ .texture = Glow, .count = 26, .life = { 28, 56 }, .interval = 0.3f, .radius = 0.6f, .speed = { 0.012f, 0.045f }, .brake = -0.0005f, .gravity = -0.0006f, .size = { 0.25f, 0.55f }, .sizeEnd = 0.08f,
		.color = { Rgba{ 90, 200, 255, 255 }, Rgba{ 255, 240, 170, 255 } }, .colorEnd = { Rgba{ 60, 120, 255, 255 }, Rgba{ 255, 170, 240, 255 } }, .fadeOut = 16 };
	const Node stars{ .texture = Star, .count = 11, .life = { 18, 36 }, .interval = 1.2f, .radius = 0.9f, .size = { 0.7f, 1.4f }, .sizeEnd = 0.05f, .color = { Rgba{ 190, 235, 255, 255 }, Rgba{ 255, 250, 220, 255 } },
		.colorEnd = Rgba{ 160, 200, 255, 0 }, .fadeIn = 5, .spin = 0.03f };

	const Node dust{ .texture = Smoke, .blend = Blend::Alpha, .count = 13, .life = { 26, 52 }, .radius = 0.3f, .climb = { Pi * 0.3f, Pi * 0.52f }, .speed = { 0.018f, 0.05f }, .brake = -0.0008f,
		.gravity = -0.0002f, .size = { 0.3f, 0.6f }, .sizeEnd = { 1.0f, 1.7f }, .easeOut = true, .color = { Rgba{ 170, 153, 128, 120 }, Rgba{ 178, 161, 136, 180 } }, .colorEnd = Rgba{ 176, 160, 138, 0 }, .fadeIn = 3, .spin = 0.02f };
	const Node grit{ .texture = Glow, .blend = Blend::Alpha, .count = 14, .life = { 20, 38 }, .radius = 0.2f, .climb = { 0.1f, Pi * 0.42f }, .speed = { 0.04f, 0.09f }, .gravity = 0.004f, .size = { 0.05f, 0.12f },
		.sizeEnd = 0.04f, .color = { Rgba{ 96, 80, 62, 255 }, Rgba{ 150, 130, 104, 255 } }, .colorEnd = Rgba{ 110, 94, 76, 255 }, .fadeOut = 8 };

	Node bloom = sparks;   // 花火。色は粒ごとに変わる
	bloom.count = 90; bloom.radius = 0.2f; bloom.speed = { 0.13f, 0.19f }; bloom.brake = -0.0028f; bloom.life = { 40, 70 }; bloom.gravity = 0.0008f;
	bloom.color = { Rgba{ 255, 90, 70, 255 }, Rgba{ 255, 240, 255, 255 } }; bloom.colorEnd = { Rgba{ 60, 90, 200, 0 }, Rgba{ 255, 200, 255, 60 } }; bloom.fadeOut = 20;
	Node twinkle = stars;
	twinkle.count = 26; twinkle.radius = 3.2f; twinkle.delay = 16; twinkle.interval = 0.6f;

	Node muzzleFlash = flash;
	muzzleFlash.life = 5; muzzleFlash.size = 0.6f; muzzleFlash.sizeEnd = 1.7f;
	const Node glint{ .texture = Star, .life = 6, .size = 1.9f, .sizeEnd = 0.7f, .color = white, .colorEnd = orange };
	Node muzzleSparks = sparks;
	muzzleSparks.count = 7; muzzleSparks.life = { 7, 14 }; muzzleSparks.size = { 0.35f, 0.6f };

	const Node ring{ .look = Look::Ring, .facing = Facing::Camera, .life = 24, .size = 0.3f, .sizeEnd = 2.0f, .easeOut = true, .color = Rgba{ 150, 225, 255, 235 }, .fadeOut = 20, .inner = 0.72f };
	const Node halo{ .texture = Glow, .life = 16, .size = 0.8f, .sizeEnd = 2.6f, .easeOut = true, .color = Rgba{ 120, 200, 255, 170 }, .colorEnd = Rgba{ 60, 130, 255, 0 } };

	const Node trail{ .texture = Glow, .count = kForever, .life = { 34, 44 }, .interval = 0.5f, .radius = 0.06f, .speed = { 0.0f, 0.004f }, .size = { 1.0f, 1.25f }, .sizeEnd = 0.12f,
		.color = { Rgba{ 70, 185, 255, 150 }, Rgba{ 110, 215, 255, 190 } }, .colorEnd = Rgba{ 120, 80, 255, 40 } };
	const Node trailMotes{ .texture = Star, .count = kForever, .life = { 20, 44 }, .interval = 5.0f, .radius = 0.3f, .speed = { 0.002f, 0.012f }, .size = { 0.15f, 0.34f }, .sizeEnd = 0.02f, .color = Rgba{ 220, 245, 255, 255 },
		.colorEnd = Rgba{ 160, 160, 255, 0 }, .fadeIn = 4, .spin = 0.04f };

	const Node flame{ .texture = Smoke, .count = kForever, .life = { 24, 44 }, .interval = 1.1f, .radius = 0.34f, .climb = { 0, Pi * 0.28f }, .speed = { 0.026f, 0.052f }, .gravity = -0.0005f, .size = { 0.9f, 1.4f }, .sizeEnd = 0.12f,
		.color = { Rgba{ 255, 110, 26, 110 }, Rgba{ 255, 170, 60, 150 } }, .colorEnd = Rgba{ 190, 30, 5, 0 }, .fadeIn = 6, .spin = 0.05f };
	const Node core{ .texture = Glow, .count = kForever, .life = { 14, 24 }, .interval = 3.0f, .radius = 0.1f, .climb = { 0, Pi * 0.2f }, .speed = { 0.012f, 0.026f }, .size = { 1.1f, 1.5f }, .sizeEnd = 0.3f, .color = Rgba{ 255, 200, 110, 130 },
		.colorEnd = Rgba{ 255, 90, 20, 0 }, .fadeIn = 5 };
	const Node embers{ .texture = Glow, .count = kForever, .life = { 40, 80 }, .interval = { 5, 12 }, .radius = 0.25f, .climb = { 0, Pi * 0.22f }, .speed = { 0.02f, 0.045f }, .size = { 0.04f, 0.09f }, .sizeEnd = 0.02f, .color = gold, .colorEnd = red };

	const Node smoke{ .texture = Smoke, .blend = Blend::Alpha, .count = kForever, .life = { 90, 150 }, .interval = 7, .radius = 0.2f, .climb = { 0, Pi * 0.1f }, .speed = { 0.014f, 0.024f }, .size = { 0.45f, 0.7f }, .sizeEnd = { 1.9f, 2.8f },
		.color = { Rgba{ 108, 107, 106, 120 }, Rgba{ 114, 113, 112, 160 } }, .colorEnd = Rgba{ 150, 150, 152, 0 }, .fadeIn = 16, .spin = 0.008f };

	return {
		{ "Spark", { flash, sparks } }, { "Burst", { puffs, fireball, burstFlash, burstSparks, wave } }, { "Firework", { flash, bloom, twinkle } }, { "Sparkle", { motes, stars } }, { "Dust", { dust, grit } },
		{ "Muzzle", { muzzleFlash, glint, muzzleSparks } }, { "Ring", { halo, ring } }, { "Trail", { trail, trailMotes } }, { "Fire", { flame, core, embers } }, { "Smoke", { smoke } },
	};
}

// ---- 画像: 白と透明度だけ。色はエフェクトが付ける ----

float Hash(int x, int y, uint32_t seed){
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return static_cast<float>(h ^ (h >> 16)) / 4294967295.0f;
}
float Noise(float x, float y, uint32_t seed){
	const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
	float fx = x - ix, fy = y - iy;
	fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
	return std::lerp(std::lerp(Hash(ix, iy, seed), Hash(ix + 1, iy, seed), fx), std::lerp(Hash(ix, iy + 1, seed), Hash(ix + 1, iy + 1, seed), fx), fy);
}
float Fbm(float x, float y, uint32_t seed){
	float sum = 0, weight = 0.5f;
	for(int i = 0; i < 5; ++i, x *= 2, y *= 2, weight *= 0.5f) sum += Noise(x, y, seed + i) * weight;
	return sum / 0.96875f;
}
float Fall(float distance){ const float v = std::clamp(1 - distance, 0.0f, 1.0f); return v * v * (3 - 2 * v); }   // 縁で 0

float Shape(int texture, float x, float y){   // x, y は -1..1
	const float r = std::sqrt(x * x + y * y);
	switch(texture){
	case Glow: return Fall(r) * (0.35f + 0.65f * std::exp(-r * r * 9));
	case Spark: return Fall(std::abs(y)) * std::exp(-x * x * 14) * Fall(std::abs(x));
	case Smoke:{
		const float lump = Fbm(x * 2.2f + 7, y * 2.2f + 3, 41), edge = Fbm(x * 3.1f + 19, y * 3.1f + 11, 77);
		return std::clamp(Fall(r / (0.62f + 0.55f * edge)) * (0.35f + 1.1f * lump), 0.0f, 1.0f) * Fall(r * r * r);
	}
	default:{
		const float cross = std::exp(-std::abs(x) * 26) * Fall(std::abs(y)) + std::exp(-std::abs(y) * 26) * Fall(std::abs(x));
		return std::clamp(cross * 0.9f + std::exp(-r * r * 40), 0.0f, 1.0f) * Fall(r * 0.9f);
	}
	}
}

bool SavePng(const std::filesystem::path& path, const std::function<float(float, float)>& alpha){
	using Microsoft::WRL::ComPtr;
	constexpr UINT N = 128;
	std::vector<uint8_t> pixels(N * N * 4, 255);
	for(UINT y = 0; y < N; ++y) for(UINT x = 0; x < N; ++x)
		pixels[(y * N + x) * 4 + 3] = static_cast<uint8_t>(std::lround(255 * std::clamp(alpha((x + 0.5f) / N * 2 - 1, (y + 0.5f) / N * 2 - 1), 0.0f, 1.0f)));
	ComPtr<IWICImagingFactory> factory;
	ComPtr<IWICStream> stream;
	ComPtr<IWICBitmapEncoder> encoder;
	ComPtr<IWICBitmapFrameEncode> frame;
	WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
	return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
		SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
		SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
		SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(N, N)) &&
		SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(frame->WritePixels(N, N * 4, static_cast<UINT>(pixels.size()), pixels.data())) &&
		SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

} // namespace

int wmain(int argc, wchar_t** argv){
	if(argc != 2){ std::fputs("usage: generate_effects <Asset/Effect/Basic>\n", stderr); return 2; }
	const std::filesystem::path folder = argv[1];
	std::filesystem::create_directories(folder / "Texture");
	if(FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
	bool ok = true;
	for(int i = 0; i < static_cast<int>(std::size(kTextures)); ++i)
		ok &= SavePng(folder / "Texture" / (std::string(kTextures[i]) + ".png"), [i](float x, float y){ return Shape(i, x, y); });
	for(const Effect& effect : Effects()) ok &= WriteEffect(folder, effect);
	return ok ? 0 : 1;
}
