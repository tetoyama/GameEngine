// =======================================================================
// 
// renderTarget.h
// 
// =======================================================================
#pragma once
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <d3d11.h>
#include <wrl/client.h>
#include "Backends/myVector2.h"

class GraphicsContext;

// レンダーターゲットの種別を定義する列挙型
enum RenderTargetType
{
	RENDERTARGET_TYPE_COLOR,
	RENDERTARGET_TYPE_COLOR_UNORM,
	RENDERTARGET_TYPE_COLOR_NO_DSV,
	RENDERTARGET_TYPE_DEPTH,
	RENDERTARGET_TYPE_UINT4,
	// Scene の座標。16bit の小数では、原点から 500 m で 50 cm 刻みになって影や光が崩れるので 32bit で持つ。
	RENDERTARGET_TYPE_POSITION,
};

struct PickResult {
	union {
		float    f[4];  // FLOAT用
		uint32_t u[4];  // UINT用
		uint8_t  b[4];  // UNORM(Byte)用
	};

	PickResult(){
		memset(this, 0, sizeof(PickResult));
	}
};

// テクスチャ・ビューを持つレンダーターゲット
struct RenderTarget {

	RenderTarget(const Vector2& _size, GraphicsContext* _graphicsContext,const RenderTargetType& type);
	// Frame GraphがPool資源をRenderTarget互換で見せるための空構築（資源は生成しない）。
	RenderTarget() = default;

	Microsoft::WRL::ComPtr<ID3D11Texture2D>				tex = nullptr;
	Microsoft::WRL::ComPtr<ID3D11RenderTargetView>		rtv = nullptr;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>	srv = nullptr;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilView>		dsv = nullptr;

	Vector2 size = Vector2(-1, -1);
	RenderTargetType type = RENDERTARGET_TYPE_COLOR;

	void Resize(const Vector2& _size, GraphicsContext* _graphicsContext);

	void Clear(ID3D11DeviceContext* ctx, const float clearColor[4]) const;

	PickResult Pick(const Vector2& uv, GraphicsContext* graphicsContext);
};
