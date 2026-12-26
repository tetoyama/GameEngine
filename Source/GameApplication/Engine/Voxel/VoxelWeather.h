// =======================================================================
//
// VoxelWeather.h
//
// 場所ごとの天気と季節の式。Shader (VoxelWeather.hlsli)、Script、試験が同じ答えを使う。
//
//   天気の地図 : 雲と一緒に流れる 0..1 のむら。値の高い所ほど雲が厚く、storm (荒れ具合) が上がるほど広い範囲で降る。
//   季節       : year 0..1 = 春の初めから 1 年。0.25 夏、0.5 秋、0.75 冬。暑い土地ほど変わらない。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>

namespace voxel::weather {

inline float Smooth(float low, float high, float x) noexcept { x = std::clamp((x - low) / (high - low), 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
inline float Fraction(float x) noexcept { return x - std::floor(x); }
inline float Hash(float x, float y) noexcept {
	float a = Fraction(x * 0.1031f), b = Fraction(y * 0.1031f), c = a;
	const float d = a * (b + 33.33f) + b * (c + 33.33f) + c * (a + 33.33f);
	a += d; b += d; c += d;
	return Fraction((a + b) * c);
}
inline float Noise(float x, float y) noexcept {
	const float cx = std::floor(x), cy = std::floor(y);
	float u = x - cx, v = y - cy;
	u = u * u * (3.0f - 2.0f * u); v = v * v * (3.0f - 2.0f * v);
	const float low = Hash(cx, cy) + (Hash(cx + 1, cy) - Hash(cx, cy)) * u, high = Hash(cx, cy + 1) + (Hash(cx + 1, cy + 1) - Hash(cx, cy + 1)) * u;
	return low + (high - low) * v;
}

// ---- 天気
struct State { float cloudX = 0.0f, cloudZ = 0.0f, storm = 0.0f; };      // 雲の流れた距離 (m) と、荒れ具合
inline float Field(float x, float z, const State& s) noexcept {
	x -= s.cloudX; z -= s.cloudZ;
	return std::clamp((Noise(x / 640.0f, z / 640.0f) * 0.62f + Noise(x / 230.0f + 31.7f, z / 230.0f + 11.3f) * 0.38f - 0.5f) * 1.7f + 0.5f, 0.0f, 1.0f);
}
// その場所の雨 (雪) の強さ。湿った土地ほど広く、よく降り、乾いた土地には降らない。moisture: Moisture の値
inline float RainAt(float field, float storm, float moisture) noexcept {
	const float from = 1.02f - std::clamp(storm, 0.0f, 1.0f) * (0.84f + 0.7f * (moisture - 0.5f));
	return Smooth(from, from + 0.14f, field) * Smooth(0.1f, 0.24f, moisture);
}
// 頭の上の雲の厚さ 0..1。
inline float CloudAt(float field, float storm) noexcept { return Smooth(0.72f - 0.62f * storm, 1.0f - 0.42f * storm, field); }

// ---- 季節
inline constexpr float kSnowBelow = -0.1f;                                 // これより寒ければ、雨ではなく雪
inline float Seasonal(float temperature) noexcept { return Smooth(0.72f, 0.42f, temperature); }      // 季節の変わり方。暑い土地は 0
inline float Temperature(float temperature, float year) noexcept { return temperature + 0.55f * std::sin((year - 0.125f) * 6.2831853f) * (0.25f + 0.75f * Seasonal(temperature)); }
// その時の湿り気。暑い土地には四季の代わりに、夏の雨季と冬の乾季がある。
inline float Moisture(float humidity, float temperature, float year) noexcept { return std::clamp(humidity * (1.0f + 0.62f * (1.0f - Seasonal(temperature)) * std::sin((year - 0.125f) * 6.2831853f)), 0.0f, 1.0f); }
inline float SnowCover(float now) noexcept { return Smooth(-0.1f, -0.32f, now); }                    // now: その時の気温
inline float Autumn(float year) noexcept { return Smooth(0.47f, 0.6f, year) * (1.0f - Smooth(0.74f, 0.8f, year)); }
inline float Bare(float year) noexcept { return Smooth(0.66f, 0.77f, year) * (1.0f - Smooth(0.95f, 1.0f, year)); }
inline float LeafFall(float year) noexcept { return 0.06f + 0.94f * Smooth(0.52f, 0.62f, year) * (1.0f - Smooth(0.75f, 0.8f, year)); }
inline float Growth(float now) noexcept { return 0.15f + 0.85f * Smooth(-0.15f, 0.15f, now); }       // 作物の育つ速さ

} // namespace voxel::weather
