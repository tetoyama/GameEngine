// =======================================================================
//
// BakedProbeFormat.h
//
// ISSUE-064: Bake 結果の資産ファイル形式と CPU 側 Cubemap 処理 (Engine / D3D11 非依存)。
//
//   .lprobe (Light Probe Group)
//     "GELP" | u32 version(1) | u32 dims[3] | u32 probeCount | f32 boundsMin[3] | f32 boundsMax[3]
//     | f32 sh[probeCount][9][3]   (SphericalHarmonics.h の保存形式。probe 順は x 最内 → y → z)
//   .rprobe (Reflection Probe)
//     "GERP" | u32 version(1) | u32 faceSize | u32 mipCount | f32 capturePosition[3] | u32 format(1 = RGBA16F)
//     | u16 half[face 0..5][mip 0..mipCount-1][size*size*4]   (D3D11 Cube の subresource 順)
//
//   どちらも Little Endian。AssetDatabase は拡張子を問わず .meta と GUID を付ける。
//   Scene は Component の BakedData (パス) で参照し、保存時に GUID 参照へ変換される。
//
//   ISSUE-071 (Lightmap) は同じ流れ (Bake → 資産ファイル → AssetDatabase.Refresh → Component が参照)
//   で .lmap を足す想定。CubemapFace / Half 変換 / Prefilter はここを再利用できる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "SphericalHarmonics.h"

namespace BakedProbe {

inline constexpr std::uint32_t LightProbeVersion = 1;
inline constexpr std::uint32_t ReflectionProbeVersion = 1;
inline constexpr std::uint32_t ReflectionFormatRgba16F = 1;

// ---------------------------------------------------------------- half
inline std::uint16_t FloatToHalf(float value) noexcept {
	std::uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	const std::uint32_t sign = (bits >> 16) & 0x8000u;
	std::uint32_t magnitude = bits & 0x7fffffffu;
	if(magnitude >= 0x7f800000u){
		// Inf / NaN → 最大値に丸める (HDR の外れ値で Shader を壊さない)。
		return static_cast<std::uint16_t>(sign | 0x7bffu);
	}
	if(magnitude >= 0x477fe000u) return static_cast<std::uint16_t>(sign | 0x7bffu);
	if(magnitude < 0x38800000u){
		// Subnormal / 0。
		if(magnitude < 0x33000000u) return static_cast<std::uint16_t>(sign);
		const std::uint32_t exponent = magnitude >> 23;
		const std::uint32_t mantissa = (magnitude & 0x7fffffu) | 0x800000u;
		const std::uint32_t shift = 126u - exponent;
		std::uint32_t half = mantissa >> shift;
		if((mantissa >> (shift - 1u)) & 1u) ++half;
		return static_cast<std::uint16_t>(sign | half);
	}
	magnitude += 0xc8000000u;  // 指数の再バイアス (127 → 15)
	magnitude += 0x0fffu + ((magnitude >> 13) & 1u);
	return static_cast<std::uint16_t>(sign | (magnitude >> 13));
}

inline float HalfToFloat(std::uint16_t half) noexcept {
	const std::uint32_t sign = (static_cast<std::uint32_t>(half) & 0x8000u) << 16;
	std::uint32_t exponent = (half >> 10) & 0x1fu;
	std::uint32_t mantissa = half & 0x3ffu;
	std::uint32_t bits = 0;
	if(exponent == 0){
		if(mantissa == 0){
			bits = sign;
		}else{
			exponent = 1;
			while((mantissa & 0x400u) == 0){
				mantissa <<= 1;
				--exponent;
			}
			mantissa &= 0x3ffu;
			bits = sign | ((exponent + 112u) << 23) | (mantissa << 13);
		}
	}else if(exponent == 31){
		bits = sign | 0x7f800000u | (mantissa << 13);
	}else{
		bits = sign | ((exponent + 112u) << 23) | (mantissa << 13);
	}
	float value = 0.0f;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

// ---------------------------------------------------------------- cubemap (CPU)
// RGBA float の 1 面。
struct CubeFace {
	std::uint32_t size = 0;
	std::vector<float> rgba;   // size * size * 4

	float* Texel(std::uint32_t x, std::uint32_t y) noexcept { return &rgba[(static_cast<std::size_t>(y) * size + x) * 4]; }
	const float* Texel(std::uint32_t x, std::uint32_t y) const noexcept { return &rgba[(static_cast<std::size_t>(y) * size + x) * 4]; }
};

// 6 面 × mip。
struct Cubemap {
	std::uint32_t faceSize = 0;
	std::uint32_t mipCount = 0;
	// faces[face][mip]
	std::array<std::vector<CubeFace>, 6> faces;
};

// 方向 → 面と UV (0..1)。SphericalHarmonics::CubeTexelDirection の逆。
inline void DirectionToFace(float x, float y, float z, std::uint32_t& face, float& u, float& v) noexcept {
	const float ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
	float sc = 0.0f, tc = 0.0f, ma = 1.0f;
	if(ax >= ay && ax >= az){
		ma = ax;
		if(x >= 0.0f){ face = 0; sc = -z; tc = -y; }
		else{ face = 1; sc = z; tc = -y; }
	}else if(ay >= az){
		ma = ay;
		if(y >= 0.0f){ face = 2; sc = x; tc = z; }
		else{ face = 3; sc = x; tc = -z; }
	}else{
		ma = az;
		if(z >= 0.0f){ face = 4; sc = x; tc = -y; }
		else{ face = 5; sc = -x; tc = -y; }
	}
	ma = (std::max)(ma, 1.0e-8f);
	u = (sc / ma) * 0.5f + 0.5f;
	v = (tc / ma) * 0.5f + 0.5f;
}

// 面内 Bilinear (面の境界は Clamp)。
inline void SampleFace(const CubeFace& face, float u, float v, float out[4]) noexcept {
	const float fx = std::clamp(u * static_cast<float>(face.size) - 0.5f, 0.0f, static_cast<float>(face.size - 1));
	const float fy = std::clamp(v * static_cast<float>(face.size) - 0.5f, 0.0f, static_cast<float>(face.size - 1));
	const std::uint32_t x0 = static_cast<std::uint32_t>(fx);
	const std::uint32_t y0 = static_cast<std::uint32_t>(fy);
	const std::uint32_t x1 = (std::min)(x0 + 1, face.size - 1);
	const std::uint32_t y1 = (std::min)(y0 + 1, face.size - 1);
	const float tx = fx - static_cast<float>(x0);
	const float ty = fy - static_cast<float>(y0);
	const float* a = face.Texel(x0, y0);
	const float* b = face.Texel(x1, y0);
	const float* c = face.Texel(x0, y1);
	const float* d = face.Texel(x1, y1);
	for(int k = 0; k < 4; ++k){
		const float top = a[k] + (b[k] - a[k]) * tx;
		const float bottom = c[k] + (d[k] - c[k]) * tx;
		out[k] = top + (bottom - top) * ty;
	}
}

inline void SampleCube(const Cubemap& cube, std::uint32_t mip, float x, float y, float z, float out[4]) noexcept {
	std::uint32_t face = 0;
	float u = 0.0f, v = 0.0f;
	DirectionToFace(x, y, z, face, u, v);
	SampleFace(cube.faces[face][mip], u, v, out);
}

inline std::uint32_t MipCountFor(std::uint32_t size) noexcept {
	std::uint32_t count = 1;
	while(size > 1){
		size >>= 1;
		++count;
	}
	return count;
}

// mip0 (faces[f][0]) から下位 mip を作る。mip m は Roughness m / (mipCount-1) の GGX ローブで
// 1 つ上の mip を畳み込む (N = V = R 近似、Shader は Roughness から mip を選ぶ)。
inline void PrefilterMips(Cubemap& cube, std::uint32_t mipCount, std::uint32_t sampleCount = 48){
	cube.mipCount = (std::max)(1u, mipCount);
	for(std::uint32_t face = 0; face < 6; ++face) cube.faces[face].resize(cube.mipCount);
	for(std::uint32_t mip = 1; mip < cube.mipCount; ++mip){
		const std::uint32_t size = (std::max)(1u, cube.faceSize >> mip);
		const float roughness = static_cast<float>(mip) / static_cast<float>(cube.mipCount - 1);
		const float alpha = (std::max)(roughness * roughness, 1.0e-3f);
		for(std::uint32_t face = 0; face < 6; ++face){
			CubeFace& target = cube.faces[face][mip];
			target.size = size;
			target.rgba.assign(static_cast<std::size_t>(size) * size * 4, 0.0f);
			for(std::uint32_t y = 0; y < size; ++y){
				for(std::uint32_t x = 0; x < size; ++x){
					float nx = 0.0f, ny = 0.0f, nz = 0.0f;
					SphericalHarmonics::CubeTexelDirection(face, x, y, size, nx, ny, nz);
					// 接空間
					float ux = 0.0f, uy = 1.0f, uz = 0.0f;
					if(std::fabs(ny) > 0.999f){ ux = 1.0f; uy = 0.0f; }
					float tx = uy * nz - uz * ny, ty = uz * nx - ux * nz, tz = ux * ny - uy * nx;
					const float tl = 1.0f / std::sqrt(tx * tx + ty * ty + tz * tz);
					tx *= tl; ty *= tl; tz *= tl;
					const float bx = ny * tz - nz * ty, by = nz * tx - nx * tz, bz = nx * ty - ny * tx;

					float sum[4] = {};
					float weightSum = 0.0f;
					for(std::uint32_t i = 0; i < sampleCount; ++i){
						// Hammersley + GGX 重点サンプリング (固定列 = 決定的)。
						std::uint32_t bits = i;
						bits = (bits << 16u) | (bits >> 16u);
						bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
						bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
						bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
						bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
						const float e1 = (static_cast<float>(i) + 0.5f) / static_cast<float>(sampleCount);
						const float e2 = static_cast<float>(bits) * 2.3283064365386963e-10f;
						const float phi = 2.0f * 3.14159265f * e1;
						const float cosTheta = std::sqrt((1.0f - e2) / (1.0f + (alpha * alpha - 1.0f) * e2));
						const float sinTheta = std::sqrt((std::max)(0.0f, 1.0f - cosTheta * cosTheta));
						const float hx = std::cos(phi) * sinTheta, hy = std::sin(phi) * sinTheta, hz = cosTheta;
						const float wx = tx * hx + bx * hy + nx * hz;
						const float wy = ty * hx + by * hy + ny * hz;
						const float wz = tz * hx + bz * hy + nz * hz;
						// L = reflect(-V, H) with V = N
						const float vdoth = nx * wx + ny * wy + nz * wz;
						const float lx = 2.0f * vdoth * wx - nx;
						const float ly = 2.0f * vdoth * wy - ny;
						const float lz = 2.0f * vdoth * wz - nz;
						const float ndotl = nx * lx + ny * ly + nz * lz;
						if(ndotl <= 0.0f) continue;
						float sample[4];
						SampleCube(cube, mip - 1, lx, ly, lz, sample);
						for(int k = 0; k < 4; ++k) sum[k] += sample[k] * ndotl;
						weightSum += ndotl;
					}
					float* out = target.Texel(x, y);
					if(weightSum > 0.0f){
						for(int k = 0; k < 4; ++k) out[k] = sum[k] / weightSum;
					}else{
						SampleCube(cube, mip - 1, nx, ny, nz, out);
					}
				}
			}
		}
	}
}

// ---------------------------------------------------------------- file IO
struct LightProbeData {
	std::uint32_t dims[3] = {0, 0, 0};
	float boundsMin[3] = {0.0f, 0.0f, 0.0f};
	float boundsMax[3] = {0.0f, 0.0f, 0.0f};
	std::vector<SphericalHarmonics::L2> probes;

	std::size_t ExpectedCount() const noexcept {
		return static_cast<std::size_t>(dims[0]) * dims[1] * dims[2];
	}
};

namespace detail {
template<typename T>
inline void Write(std::ofstream& out, const T& value){ out.write(reinterpret_cast<const char*>(&value), sizeof(T)); }
template<typename T>
inline bool Read(std::ifstream& in, T& value){ return static_cast<bool>(in.read(reinterpret_cast<char*>(&value), sizeof(T))); }
} // namespace detail

inline bool WriteLightProbes(const std::filesystem::path& path, const LightProbeData& data, std::string* error = nullptr){
	if(data.probes.size() != data.ExpectedCount() || data.probes.empty()){
		if(error) *error = "probe count does not match dims";
		return false;
	}
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if(!out){
		if(error) *error = "cannot open for writing";
		return false;
	}
	out.write("GELP", 4);
	detail::Write(out, LightProbeVersion);
	for(std::uint32_t d : data.dims) detail::Write(out, d);
	detail::Write(out, static_cast<std::uint32_t>(data.probes.size()));
	for(float v : data.boundsMin) detail::Write(out, v);
	for(float v : data.boundsMax) detail::Write(out, v);
	for(const SphericalHarmonics::L2& sh : data.probes){
		for(const SphericalHarmonics::Rgb& c : sh.c){
			detail::Write(out, c.r);
			detail::Write(out, c.g);
			detail::Write(out, c.b);
		}
	}
	return static_cast<bool>(out);
}

inline bool ReadLightProbes(const std::filesystem::path& path, LightProbeData& data, std::string* error = nullptr){
	std::ifstream in(path, std::ios::binary);
	if(!in){
		if(error) *error = "cannot open";
		return false;
	}
	char magic[4] = {};
	std::uint32_t version = 0, count = 0;
	if(!in.read(magic, 4) || std::memcmp(magic, "GELP", 4) != 0 || !detail::Read(in, version) ||
		version != LightProbeVersion){
		if(error) *error = "not a light probe file (or unsupported version)";
		return false;
	}
	for(std::uint32_t& d : data.dims) if(!detail::Read(in, d)) return false;
	if(!detail::Read(in, count)) return false;
	for(float& v : data.boundsMin) if(!detail::Read(in, v)) return false;
	for(float& v : data.boundsMax) if(!detail::Read(in, v)) return false;
	if(count != data.ExpectedCount() || count == 0 || count > (1u << 20)){
		if(error) *error = "probe count does not match dims";
		return false;
	}
	data.probes.assign(count, {});
	for(SphericalHarmonics::L2& sh : data.probes){
		for(SphericalHarmonics::Rgb& c : sh.c){
			if(!detail::Read(in, c.r) || !detail::Read(in, c.g) || !detail::Read(in, c.b)){
				if(error) *error = "truncated";
				return false;
			}
		}
	}
	return true;
}

struct ReflectionProbeData {
	std::uint32_t faceSize = 0;
	std::uint32_t mipCount = 0;
	float capturePosition[3] = {0.0f, 0.0f, 0.0f};
	// subresource 順 (face * mipCount + mip) の RGBA16F。
	std::vector<std::vector<std::uint16_t>> subresources;
};

inline ReflectionProbeData EncodeReflectionProbe(const Cubemap& cube, const float capturePosition[3]){
	ReflectionProbeData data;
	data.faceSize = cube.faceSize;
	data.mipCount = cube.mipCount;
	for(int k = 0; k < 3; ++k) data.capturePosition[k] = capturePosition[k];
	data.subresources.reserve(static_cast<std::size_t>(6) * cube.mipCount);
	for(std::uint32_t face = 0; face < 6; ++face){
		for(std::uint32_t mip = 0; mip < cube.mipCount; ++mip){
			const CubeFace& source = cube.faces[face][mip];
			std::vector<std::uint16_t> halves(source.rgba.size());
			for(std::size_t i = 0; i < halves.size(); ++i){
				halves[i] = FloatToHalf((i % 4) == 3 ? 1.0f : (std::max)(0.0f, source.rgba[i]));
			}
			data.subresources.push_back(std::move(halves));
		}
	}
	return data;
}

inline bool WriteReflectionProbe(const std::filesystem::path& path, const ReflectionProbeData& data, std::string* error = nullptr){
	if(data.faceSize == 0 || data.mipCount == 0 ||
		data.subresources.size() != static_cast<std::size_t>(6) * data.mipCount){
		if(error) *error = "invalid cubemap";
		return false;
	}
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if(!out){
		if(error) *error = "cannot open for writing";
		return false;
	}
	out.write("GERP", 4);
	detail::Write(out, ReflectionProbeVersion);
	detail::Write(out, data.faceSize);
	detail::Write(out, data.mipCount);
	for(float v : data.capturePosition) detail::Write(out, v);
	detail::Write(out, ReflectionFormatRgba16F);
	for(const std::vector<std::uint16_t>& sub : data.subresources){
		out.write(reinterpret_cast<const char*>(sub.data()), static_cast<std::streamsize>(sub.size() * sizeof(std::uint16_t)));
	}
	return static_cast<bool>(out);
}

inline bool ReadReflectionProbe(const std::filesystem::path& path, ReflectionProbeData& data, std::string* error = nullptr){
	std::ifstream in(path, std::ios::binary);
	if(!in){
		if(error) *error = "cannot open";
		return false;
	}
	char magic[4] = {};
	std::uint32_t version = 0, format = 0;
	if(!in.read(magic, 4) || std::memcmp(magic, "GERP", 4) != 0 || !detail::Read(in, version) ||
		version != ReflectionProbeVersion){
		if(error) *error = "not a reflection probe file (or unsupported version)";
		return false;
	}
	if(!detail::Read(in, data.faceSize) || !detail::Read(in, data.mipCount)) return false;
	for(float& v : data.capturePosition) if(!detail::Read(in, v)) return false;
	if(!detail::Read(in, format) || format != ReflectionFormatRgba16F ||
		data.faceSize == 0 || data.faceSize > 2048 || data.mipCount == 0 ||
		data.mipCount > MipCountFor(data.faceSize)){
		if(error) *error = "unsupported cubemap layout";
		return false;
	}
	data.subresources.clear();
	for(std::uint32_t face = 0; face < 6; ++face){
		for(std::uint32_t mip = 0; mip < data.mipCount; ++mip){
			const std::uint32_t size = (std::max)(1u, data.faceSize >> mip);
			std::vector<std::uint16_t> sub(static_cast<std::size_t>(size) * size * 4);
			if(!in.read(reinterpret_cast<char*>(sub.data()), static_cast<std::streamsize>(sub.size() * sizeof(std::uint16_t)))){
				if(error) *error = "truncated";
				return false;
			}
			data.subresources.push_back(std::move(sub));
		}
	}
	return true;
}

} // namespace BakedProbe
