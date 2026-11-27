// =======================================================================
//
// ClusteredLightingFeature.h
//
// Render Feature (Docs/Design/Rendering_Roadmap.md §4) for clustered
// local-light culling.
//   BeforeLighting: "ClusteredLighting.Upload" (lights, constants, CPU grid)
//                   "ClusteredLighting.Cull"   (compute grid build, counters)
//                   -> view.AddLightingInput(t20 lights / t21 grid / t22 indices)
//   AfterLighting : "ClusteredLighting.Heatmap" (debug overlay, optional)
// Light gathering stays in ShadowMapPass; it moves local lights into the
// clustered buffer only when this feature requested it for the view
// (ClusteredLightViewFrame), so --legacy-frame keeps the old light loop.
//
// =======================================================================
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <string>

#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "ClusteredLightCulling.h"

struct PixelShaderData;
struct VertexShaderData;

class ClusteredLightingFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "ClusteredLighting"; }
	RenderStageMask Stages() const override {
		return RenderStageBit(RenderStage::BeforeLighting) |
			RenderStageBit(RenderStage::AfterLighting);
	}
	bool IsEnabled(const RenderFrameView& view) const override;
	void Initialize(const RenderFeatureInitContext& init) override;
	void Finalize() override;
	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override;

private:
	struct ViewState {
		ClusteredLightCulling culling;
	};

	ViewState* GetViewState(const std::string& viewName);
	void AddCullingPasses(RenderFrameGraphBuilder& graph, RenderFrameView& view);
	void AddHeatmapPass(RenderFrameGraphBuilder& graph, RenderFrameView& view);

	RenderSystem* m_renderSystem = nullptr;
	SceneManagerContext* m_context = nullptr;
	ID3D11Device* m_device = nullptr;
	bool m_ready = false;

	std::map<std::string, std::unique_ptr<ViewState>> m_views;

	std::shared_ptr<VertexShaderData> m_fullscreenVS;
	std::shared_ptr<PixelShaderData> m_heatmapPS;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_heatmapBlend;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_heatmapDepth;
};
