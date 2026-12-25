// =======================================================================
//
// VoxelNoise.h
//
// 地形生成の乱数とノイズ (std のみ)。同じ種と座標なら、どのスレッドでも、どの順に呼んでも同じ値。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace voxel {

inline std::uint64_t Mix(std::uint64_t value) noexcept {
	value ^= value >> 30; value *= 0xbf58476d1ce4e5b9ull;
	value ^= value >> 27; value *= 0x94d049bb133111ebull;
	return value ^ (value >> 31);
}
inline std::uint64_t Hash(std::uint64_t seed, std::int64_t x, std::int64_t z) noexcept {
	return Mix(seed ^ (static_cast<std::uint64_t>(x) * 0x9e3779b97f4a7c15ull) ^ Mix(static_cast<std::uint64_t>(z) + 0x632be59bd9b4e019ull));
}
inline std::uint64_t Hash(std::uint64_t seed, std::int64_t x, std::int64_t y, std::int64_t z) noexcept { return Hash(Hash(seed, x, z), y, 0x51ed); }
inline float Unit(std::uint64_t hash) noexcept { return static_cast<float>(hash >> 40) * (1.0f / 16777216.0f); }   // 0..1 (1 は含まない)

class Random {
public:
	explicit Random(std::uint64_t seed) noexcept : m_state(Mix(seed + 0x9e3779b97f4a7c15ull)){}
	std::uint64_t Next() noexcept { m_state += 0x9e3779b97f4a7c15ull; return Mix(m_state); }
	float Value() noexcept { return Unit(Next()); }
	float Range(float low, float high) noexcept { return low + (high - low) * Value(); }
	int Int(int low, int high) noexcept { return high <= low ? low : low + static_cast<int>(Next() % static_cast<std::uint64_t>(high - low + 1)); }   // 両端を含む
	bool Chance(float chance) noexcept { return Value() < chance; }
private:
	std::uint64_t m_state;
};

inline float Lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }
inline float Saturate(float value) noexcept { return (std::clamp)(value, 0.0f, 1.0f); }
inline float SmoothStep(float low, float high, float value) noexcept {
	const float t = Saturate((value - low) / (high - low));
	return t * t * (3.0f - 2.0f * t);
}

// 勾配ノイズ。およそ -1..1。
inline float Noise(std::uint64_t seed, double x, double z) noexcept {
	const double fx = std::floor(x), fz = std::floor(z);
	const auto ix = static_cast<std::int64_t>(fx), iz = static_cast<std::int64_t>(fz);
	const float u = static_cast<float>(x - fx), v = static_cast<float>(z - fz);
	const auto corner = [&](int dx, int dz){
		static constexpr float kGradient[16][2] = {{1, 0}, {0.924f, 0.383f}, {0.707f, 0.707f}, {0.383f, 0.924f}, {0, 1}, {-0.383f, 0.924f}, {-0.707f, 0.707f}, {-0.924f, 0.383f},
			{-1, 0}, {-0.924f, -0.383f}, {-0.707f, -0.707f}, {-0.383f, -0.924f}, {0, -1}, {0.383f, -0.924f}, {0.707f, -0.707f}, {0.924f, -0.383f}};
		const float* gradient = kGradient[Hash(seed, ix + dx, iz + dz) >> 60];
		return gradient[0] * (u - static_cast<float>(dx)) + gradient[1] * (v - static_cast<float>(dz));
	};
	const float sx = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f), sz = v * v * v * (v * (v * 6.0f - 15.0f) + 10.0f);
	return 1.41f * Lerp(Lerp(corner(0, 0), corner(1, 0), sx), Lerp(corner(0, 1), corner(1, 1), sx), sz);
}

inline float Noise(std::uint64_t seed, double x, double y, double z) noexcept {
	const double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
	const auto ix = static_cast<std::int64_t>(fx), iy = static_cast<std::int64_t>(fy), iz = static_cast<std::int64_t>(fz);
	const float u = static_cast<float>(x - fx), v = static_cast<float>(y - fy), w = static_cast<float>(z - fz);
	const auto corner = [&](int dx, int dy, int dz){
		const std::uint64_t hash = Hash(seed, ix + dx, iy + dy, iz + dz) >> 60;
		const float a = u - static_cast<float>(dx), b = v - static_cast<float>(dy), c = w - static_cast<float>(dz);
		const float p = hash < 8 ? a : b;
		const float q = hash < 4 ? b : (hash == 12 || hash == 14) ? a : c;
		return ((hash & 1) ? -p : p) + ((hash & 2) ? -q : q);
	};
	const auto smooth = [](float t){ return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
	const float sx = smooth(u), sy = smooth(v), sz = smooth(w);
	return Lerp(
		Lerp(Lerp(corner(0, 0, 0), corner(1, 0, 0), sx), Lerp(corner(0, 1, 0), corner(1, 1, 0), sx), sy),
		Lerp(Lerp(corner(0, 0, 1), corner(1, 0, 1), sx), Lerp(corner(0, 1, 1), corner(1, 1, 1), sx), sy), sz);
}

// 重ねたノイズ。段ごとに少し回して、格子の向きが見えないようにする。
inline float Fbm(std::uint64_t seed, double x, double z, int octaves, float gain = 0.5f) noexcept {
	float sum = 0.0f, amplitude = 1.0f, total = 0.0f;
	for(int octave = 0; octave < octaves; ++octave){
		sum += Noise(seed + static_cast<std::uint64_t>(octave) * 1013u, x, z) * amplitude;
		total += amplitude;
		amplitude *= gain;
		const double rx = (x * 0.8 - z * 0.6) * 2.03 + 17.3;
		z = (x * 0.6 + z * 0.8) * 2.03 - 9.1;
		x = rx;
	}
	return sum / total;
}

// 尾根のノイズ (0..1)。高い所の尾根ほど細かい段が強く出る。
inline float Ridged(std::uint64_t seed, double x, double z, int octaves) noexcept {
	float sum = 0.0f, amplitude = 0.5f, weight = 1.0f;
	for(int octave = 0; octave < octaves; ++octave){
		const float noise = Noise(seed + static_cast<std::uint64_t>(octave) * 7919u, x, z);
		float ridge = 1.03f - std::sqrt(noise * noise + 0.0025f);   // 尾根の先を少し丸める
		ridge *= ridge * weight;
		sum += ridge * amplitude;
		weight = Saturate(ridge * 1.8f);
		amplitude *= 0.5f;
		const double rx = (x * 0.8 - z * 0.6) * 2.03 + 5.7;
		z = (x * 0.6 + z * 0.8) * 2.03 + 23.9;
		x = rx;
	}
	return sum;
}

} // namespace voxel
