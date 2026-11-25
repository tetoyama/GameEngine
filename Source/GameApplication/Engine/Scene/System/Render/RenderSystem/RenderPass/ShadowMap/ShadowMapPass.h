// =======================================================================
// 
// ShadowMapPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"
#include "Graphics/mainRenderer.h"
#include <d3d11.h>
#include <cstdint>
#include <memory>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"

class IRenderable;
struct RenderTarget;
struct PixelShaderData;

// シャドウマップ生成パス
class ShadowMapPass : public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	std::shared_ptr<PixelShaderData> m_RenderablePixelShader;

	std::vector<IRenderable*> renderables;
	RenderTarget* shadowRenderTarget = nullptr;
	ID3D11SamplerState* shadowSampler = nullptr;
	ID3D11RasterizerState* depthClampRS = nullptr;
	ID3D11RasterizerState* perspectiveShadowRS = nullptr;

	// Clustered local lights gathered with the packed CbPerFrame list (world space).
	// Empty when clustered lighting is Off. Consumed by LightingPass for this view.
	const std::vector<CLUSTER_LIGHT>& GetClusterLights() const noexcept { return m_clusterLights; }
	std::uint32_t GetDroppedClusterLights() const noexcept { return m_droppedClusterLights; }

private:
	std::vector<CLUSTER_LIGHT> m_clusterLights;
	std::uint32_t m_droppedClusterLights = 0;

	void RenderShadowScene(const RenderPassContext& ctx);
};
