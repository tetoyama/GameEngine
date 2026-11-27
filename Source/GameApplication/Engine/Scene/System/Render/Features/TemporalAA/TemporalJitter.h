// =======================================================================
//
// TemporalJitter.h
//
// TAA用のサブピクセル投影ジッター。Device非依存の純粋関数だけを置く。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <DirectXMath.h>

namespace temporal {

// Halton列 (base >= 2) の index 番目 (1始まり) を [0, 1) で返す。
inline float Halton(std::uint32_t index, std::uint32_t base) noexcept {
	float fraction = 1.0f;
	float result = 0.0f;
	while(index > 0){
		fraction /= static_cast<float>(base);
		result += fraction * static_cast<float>(index % base);
		index /= base;
	}
	return result;
}

// 8 phase の Halton(2,3)。frameIndex は任意の連番。
inline constexpr std::uint32_t JitterPhaseCount = 8;

struct JitterOffset {
	// Pixel単位 (-0.5..0.5)。x は右、y は下を正とする (画面座標)。
	float pixelX = 0.0f;
	float pixelY = 0.0f;
};

inline JitterOffset HaltonJitter(std::uint64_t frameIndex) noexcept {
	const std::uint32_t index =
		static_cast<std::uint32_t>(frameIndex % JitterPhaseCount) + 1;
	JitterOffset offset;
	offset.pixelX = Halton(index, 2) - 0.5f;
	offset.pixelY = Halton(index, 3) - 0.5f;
	return offset;
}

// Projection行列 (DirectXの行ベクトル規約) へジッターを加える。
// 透視投影では clip.x += jitterNdcX * clip.w となるよう 3行目、
// 平行投影では clip.w == 1 なので 4行目へ加える。
inline DirectX::XMMATRIX ApplyProjectionJitter(
	DirectX::FXMMATRIX projection,
	const JitterOffset& offset,
	float width,
	float height
) noexcept {
	if(width <= 0.0f || height <= 0.0f) return projection;

	DirectX::XMFLOAT4X4 m{};
	DirectX::XMStoreFloat4x4(&m, projection);
	const float ndcX = 2.0f * offset.pixelX / width;
	// 画面座標の +y (下) は NDC の -y。
	const float ndcY = -2.0f * offset.pixelY / height;
	if(m._34 != 0.0f){
		m._31 += ndcX * m._34;
		m._32 += ndcY * m._34;
	} else {
		m._41 += ndcX * m._44;
		m._42 += ndcY * m._44;
	}
	return DirectX::XMLoadFloat4x4(&m);
}

} // namespace temporal
