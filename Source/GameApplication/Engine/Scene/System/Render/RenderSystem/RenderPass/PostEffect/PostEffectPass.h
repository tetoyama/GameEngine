// =======================================================================
// 
// PostEffectPass.h
// 
// =======================================================================
#pragma once

#include <d3d11.h>

#include "../IRenderPass.h"
#include "CameraPostEffectRuntimeStorage.h"

class GBufferPass;

// ポストエフェクト処理パス
class PostEffectPass : public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	void SetInputs(
		ID3D11ShaderResourceView* initialSRV,
		ID3D11RenderTargetView** initialRTV,
		GBufferPass* gBufferPass
	);

	// RenderFrameGraph の経路では PostGraphRenderer が描き、ここには結果だけを置く。
	void SetResult(ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rtv){
		m_graphRtv = rtv;
		resultSrv = srv;
		resultRtv = &m_graphRtv;
	}

	ID3D11ShaderResourceView* resultSrv = nullptr;
	ID3D11RenderTargetView** resultRtv = nullptr;

private:
	ID3D11ShaderResourceView* m_initialSRV = nullptr;
	ID3D11RenderTargetView** m_initialRTV = nullptr;
	GBufferPass* m_gBufferPass = nullptr;
	ID3D11RenderTargetView* m_graphRtv = nullptr;
	CameraPostEffectRuntimeStorage m_cameraRuntime;
};
