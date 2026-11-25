// TAA投影ジッターの純粋契約。
//  - Halton(2,3) 8 phase がすべて (-0.5, 0.5) のPixel範囲で互いに異なる
//  - ApplyProjectionJitter 後、投影した点が指定Pixelだけ画面上でずれる (+x右, +y下)
//  - 透視投影と平行投影の両方で成立する
#include <cassert>
#include <cmath>
#include <cstdio>

#include <DirectXMath.h>

#include "Engine/Scene/System/Render/RenderSystem/RenderPass/TemporalAA/TemporalJitter.h"

using namespace DirectX;

namespace {

bool Near(float a, float b, float epsilon = 1e-4f){
	return std::fabs(a - b) <= epsilon;
}

// ワールド点を投影し、Pixel座標 (左上原点, +y下) を返す。
XMFLOAT2 ToPixel(FXMVECTOR point, CXMMATRIX viewProjection, float width, float height){
	XMVECTOR clip = XMVector4Transform(point, viewProjection);
	const float w = XMVectorGetW(clip);
	const float ndcX = XMVectorGetX(clip) / w;
	const float ndcY = XMVectorGetY(clip) / w;
	return XMFLOAT2((ndcX * 0.5f + 0.5f) * width, (0.5f - ndcY * 0.5f) * height);
}

void CheckShift(CXMMATRIX projection, float width, float height){
	const XMVECTOR point = XMVectorSet(0.7f, -0.3f, 6.0f, 1.0f);
	for(std::uint64_t frame = 0; frame < temporal::JitterPhaseCount; ++frame){
		const temporal::JitterOffset offset = temporal::HaltonJitter(frame);
		const XMMATRIX jittered =
			temporal::ApplyProjectionJitter(projection, offset, width, height);
		const XMFLOAT2 base = ToPixel(point, projection, width, height);
		const XMFLOAT2 moved = ToPixel(point, jittered, width, height);
		assert(Near(moved.x - base.x, offset.pixelX, 1e-3f));
		assert(Near(moved.y - base.y, offset.pixelY, 1e-3f));
	}
}

} // namespace

int main(){
	assert(Near(temporal::Halton(1, 2), 0.5f));
	assert(Near(temporal::Halton(2, 2), 0.25f));
	assert(Near(temporal::Halton(3, 2), 0.75f));
	assert(Near(temporal::Halton(1, 3), 1.0f / 3.0f));
	assert(Near(temporal::Halton(2, 3), 2.0f / 3.0f));

	for(std::uint64_t a = 0; a < temporal::JitterPhaseCount; ++a){
		const temporal::JitterOffset offset = temporal::HaltonJitter(a);
		assert(offset.pixelX > -0.5f && offset.pixelX < 0.5f);
		assert(offset.pixelY > -0.5f && offset.pixelY < 0.5f);
		for(std::uint64_t b = a + 1; b < temporal::JitterPhaseCount; ++b){
			const temporal::JitterOffset other = temporal::HaltonJitter(b);
			assert(!(Near(offset.pixelX, other.pixelX) && Near(offset.pixelY, other.pixelY)));
		}
	}
	// 周期性: phase数ごとに同じ列を繰り返す。
	assert(Near(temporal::HaltonJitter(3).pixelX,
		temporal::HaltonJitter(3 + temporal::JitterPhaseCount).pixelX));

	const float width = 1280.0f;
	const float height = 720.0f;
	CheckShift(XMMatrixPerspectiveFovLH(1.0f, width / height, 0.1f, 1000.0f), width, height);
	CheckShift(XMMatrixOrthographicLH(20.0f, 11.25f, 0.1f, 100.0f), width, height);

	// 不正な解像度では行列を変えない。
	const XMMATRIX projection = XMMatrixPerspectiveFovLH(1.0f, 1.0f, 0.1f, 10.0f);
	const XMMATRIX unchanged = temporal::ApplyProjectionJitter(
		projection, temporal::HaltonJitter(1), 0.0f, 720.0f);
	XMFLOAT4X4 a{}, b{};
	XMStoreFloat4x4(&a, projection);
	XMStoreFloat4x4(&b, unchanged);
	assert(Near(a._31, b._31) && Near(a._32, b._32));

	std::puts("TemporalJitterSmokeTest passed");
	return 0;
}
