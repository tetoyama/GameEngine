// =======================================================================
// 
// ShadowMapPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"
#include "Graphics/mainRenderer.h"
#include <d3d11.h>
#include <memory>
#include <vector>

class IRenderable;
struct RenderTarget;
struct PixelShaderData;
struct VertexShaderData;

// シャドウマップ生成パス
class ShadowMapPass : public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	std::shared_ptr<PixelShaderData> m_RenderablePixelShader;
	std::shared_ptr<VertexShaderData> m_RenderableVertexShader;

	std::vector<IRenderable*> renderables;
	// 現在のFrameで使うAtlas。Frame GraphがTransient資源を設定し、実行後にnullptrへ戻す。
	// nullptrのままExecuteされた場合（Legacy経路）は自前Atlasを使う。
	RenderTarget* shadowRenderTarget = nullptr;
	RenderTarget* EnsureOwnedShadowTarget();
	ID3D11SamplerState* shadowSampler = nullptr;
	ID3D11RasterizerState* depthClampRS = nullptr;
	ID3D11RasterizerState* perspectiveShadowRS = nullptr;

private:
	std::unique_ptr<RenderTarget> m_ownedShadowTarget;
	void RenderShadowScene(const RenderPassContext& ctx);
};
