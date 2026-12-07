// =======================================================================
//
// SphericalHarmonics.h
//
// ISSUE-064: L2 (9 係数) の実球面調和関数。Light Probe の Bake と評価に使う。
// Engine / D3D11 非依存。HLSL 側 (Material/ProbeLighting.hlsli) と同じ基底・係数順。
//
//   係数順: Y00, Y1-1(y), Y10(z), Y11(x), Y2-2(xy), Y2-1(yz), Y20(3z^2-1), Y21(xz), Y22(x^2-y^2)
//   方向は World 空間 (左手系、そのままの x / y / z)。
//
//   Bake: Cubemap の放射輝度 L(ω) を射影 (c_i = Σ L Y_i dω)。
//   保存: 余弦畳み込み (Ramamoorthi & Hanrahan) 後に 1/π を掛けた値
//         = 「アルベド 1 の拡散面が法線 n で返す放射輝度」の係数。
//         Shader は Σ c_i Y_i(n) を Ambient (baseColor を掛ける前の色) としてそのまま使う。
//
// =======================================================================
#pragma once

#include <array>
#include <cmath>
#include <cstddef>

namespace SphericalHarmonics {

inline constexpr std::size_t CoefficientCount = 9;

struct Rgb {
	float r = 0.0f;
	float g = 0.0f;
	float b = 0.0f;
};

// RGB 9 係数。
struct L2 {
	std::array<Rgb, CoefficientCount> c{};
};

inline std::array<float, CoefficientCount> Basis(float x, float y, float z) noexcept {
	return {
		0.282095f,
		0.488603f * y,
		0.488603f * z,
		0.488603f * x,
		1.092548f * x * y,
		1.092548f * y * z,
		0.315392f * (3.0f * z * z - 1.0f),
		1.092548f * x * z,
		0.546274f * (x * x - y * y)
	};
}

// 放射輝度 1 サンプルを重み (立体角) 付きで加算する。
inline void Accumulate(L2& sh, float x, float y, float z, Rgb radiance, float weight) noexcept {
	const auto basis = Basis(x, y, z);
	for(std::size_t i = 0; i < CoefficientCount; ++i){
		const float w = basis[i] * weight;
		sh.c[i].r += radiance.r * w;
		sh.c[i].g += radiance.g * w;
		sh.c[i].b += radiance.b * w;
	}
}

inline void Scale(L2& sh, float scale) noexcept {
	for(Rgb& value : sh.c){
		value.r *= scale;
		value.g *= scale;
		value.b *= scale;
	}
}

// 放射輝度の係数 → 拡散反射 (アルベド 1) の放射輝度の係数。
// 余弦ローブ A_l = (π, 2π/3, π/4) を掛けて π で割る = (1, 2/3, 1/4)。
inline void ConvolveCosineOverPi(L2& sh) noexcept {
	static constexpr float band[CoefficientCount] = {
		1.0f,
		2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f,
		0.25f, 0.25f, 0.25f, 0.25f, 0.25f
	};
	for(std::size_t i = 0; i < CoefficientCount; ++i){
		sh.c[i].r *= band[i];
		sh.c[i].g *= band[i];
		sh.c[i].b *= band[i];
	}
}

inline Rgb Evaluate(const L2& sh, float x, float y, float z) noexcept {
	const auto basis = Basis(x, y, z);
	Rgb result;
	for(std::size_t i = 0; i < CoefficientCount; ++i){
		result.r += sh.c[i].r * basis[i];
		result.g += sh.c[i].g * basis[i];
		result.b += sh.c[i].b * basis[i];
	}
	return result;
}

// Cube 面 texel (x, y) の方向 (D3D の TextureCube と同じ規約、y は下向き) と立体角。
//   face: 0 +X, 1 -X, 2 +Y, 3 -Y, 4 +Z, 5 -Z
inline void CubeTexelDirection(
	std::size_t face, std::size_t x, std::size_t y, std::size_t size,
	float& dx, float& dy, float& dz, float* solidAngle = nullptr
) noexcept {
	const float u = 2.0f * (static_cast<float>(x) + 0.5f) / static_cast<float>(size) - 1.0f;
	const float v = 2.0f * (static_cast<float>(y) + 0.5f) / static_cast<float>(size) - 1.0f;
	switch(face){
		case 0: dx = 1.0f; dy = -v; dz = -u; break;
		case 1: dx = -1.0f; dy = -v; dz = u; break;
		case 2: dx = u; dy = 1.0f; dz = v; break;
		case 3: dx = u; dy = -1.0f; dz = -v; break;
		case 4: dx = u; dy = -v; dz = 1.0f; break;
		default: dx = -u; dy = -v; dz = -1.0f; break;
	}
	const float lengthSquared = dx * dx + dy * dy + dz * dz;
	const float inverseLength = 1.0f / std::sqrt(lengthSquared);
	dx *= inverseLength;
	dy *= inverseLength;
	dz *= inverseLength;
	if(solidAngle){
		const float texel = 2.0f / static_cast<float>(size);
		*solidAngle = texel * texel / (lengthSquared * std::sqrt(lengthSquared));
	}
}

// RGBA float の 6 面 (各 size*size*4、面順は上記) を L2 へ射影し、保存形式 (余弦畳み込み / π) にする。
template<typename FaceAccessor>
inline L2 ProjectCubemap(std::size_t size, FaceAccessor&& texel){
	L2 sh;
	float totalWeight = 0.0f;
	for(std::size_t face = 0; face < 6; ++face){
		for(std::size_t y = 0; y < size; ++y){
			for(std::size_t x = 0; x < size; ++x){
				float dx = 0.0f, dy = 0.0f, dz = 0.0f, weight = 0.0f;
				CubeTexelDirection(face, x, y, size, dx, dy, dz, &weight);
				Accumulate(sh, dx, dy, dz, texel(face, x, y), weight);
				totalWeight += weight;
			}
		}
	}
	// 離散化の誤差を除く (全立体角 = 4π に正規化)。
	if(totalWeight > 0.0f){
		Scale(sh, 4.0f * 3.14159265358979f / totalWeight);
	}
	ConvolveCosineOverPi(sh);
	return sh;
}

} // namespace SphericalHarmonics
