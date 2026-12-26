// =======================================================================
//
// VoxelFeature.cpp
//
// ブロックの世界 (Render Feature 契約: Rendering_Roadmap.md §4)。Player / Editor の両 View で動く。
//
//   AfterGBuffer  : Voxel            地面・木・草花・遠景を GBuffer へ描き足す (影は ShadowMapPass が呼ぶ)
//   AfterLighting : Voxel.ColorCopy  水の向こうの景色の写し
//                   Voxel.Water      水面。深度も書くので、この後の霧は水面までの距離で掛かる
//                   Voxel.Underwater カメラが水の中にある時のかすみ
//
// =======================================================================
#include <array>
#include <memory>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Scene/Component/voxelWorldComponent.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Voxel/voxelSystem.h"
#include "Scene/sceneManager.h"
#include "System/Render/Features/SceneLook/SceneLookRuntime.h"
#include "System/Render/Features/Voxel/VoxelRenderer.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"

namespace {

// 後の Pass は、混ぜ方などが前のままだと思っている。
class SavedState {
public:
	explicit SavedState(ID3D11DeviceContext* dc) : m_dc(dc){
		dc->OMGetBlendState(m_blend.GetAddressOf(), m_factor, &m_mask);
		dc->OMGetDepthStencilState(m_depth.GetAddressOf(), &m_stencil);
		dc->RSGetState(m_rasterizer.GetAddressOf());
		dc->IAGetPrimitiveTopology(&m_topology);
		dc->PSGetSamplers(0, 4, m_samplers[0].GetAddressOf());
	}
	~SavedState(){
		ID3D11ShaderResourceView* const none[7]{};
		m_dc->VSSetShaderResources(0, 6, none);
		m_dc->PSSetShaderResources(0, 7, none);
		m_dc->OMSetRenderTargets(0, nullptr, nullptr);
		m_dc->OMSetBlendState(m_blend.Get(), m_factor, m_mask);
		m_dc->OMSetDepthStencilState(m_depth.Get(), m_stencil);
		m_dc->RSSetState(m_rasterizer.Get());
		m_dc->IASetPrimitiveTopology(m_topology);
		m_dc->PSSetSamplers(0, 4, m_samplers[0].GetAddressOf());
	}
private:
	ID3D11DeviceContext* m_dc;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_blend;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depth;
	Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizer;
	std::array<Microsoft::WRL::ComPtr<ID3D11SamplerState>, 4> m_samplers;
	D3D11_PRIMITIVE_TOPOLOGY m_topology{};
	float m_factor[4]{};
	UINT m_mask = 0, m_stencil = 0;
};

struct VoxelDraw { VoxelRenderer* renderer; VoxelRenderer::ViewConstants constants; };
struct VoxelDraws { std::vector<VoxelDraw> items; };

// 空の光を読む準備と、描く先。
auto Begin(const CbSceneLook& look, UINT width, UINT height){
	return [constants = look, width, height](RenderFramePassContext& pass, FrameResourceHandle target, FrameResourceHandle depthTarget){
		ID3D11DeviceContext* dc = pass.Context();
		ID3D11RenderTargetView* rtv = pass.RTV(target);
		dc->OMSetRenderTargets(1, &rtv, depthTarget ? pass.DSV(depthTarget) : nullptr);
		const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
		dc->RSSetViewports(1, &viewport);
		SceneLookRuntime& runtime = SceneLookRuntime::Instance();
		runtime.Upload(dc, constants);
		ID3D11ShaderResourceView* const sky[] = {runtime.IrradianceSrv(), nullptr, runtime.SpecularSrv()};
		dc->PSSetShaderResources(SceneLookSlot_Irradiance, 1, &sky[0]);
		dc->PSSetShaderResources(SceneLookSlot_Specular, 1, &sky[2]);
	};
}

} // namespace

class VoxelFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "Voxel"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::AfterGBuffer) | RenderStageBit(RenderStage::AfterLighting); }
	// 草 (-100) より前。水は空と霧 (100) より前。
	int Order(RenderStage stage) const override { return stage == RenderStage::AfterGBuffer ? -120 : 50; }
	bool IsEnabled(const RenderFrameView& view) const override { return view.passContext && view.passContext->renderLayerVisibility[RenderLayer::Opaque3D]; }
	void Initialize(const RenderFeatureInitContext& context) override { m_context = context.context; }

	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		if(stage == RenderStage::AfterGBuffer) AddSolid(graph, view);
		else AddWater(graph, view);
	}

private:
	void AddSolid(RenderFrameGraph& graph, RenderFrameView& view){
		VoxelSystem* system = m_context && m_context->systemRegistry ? m_context->systemRegistry->GetSystem<VoxelSystem>() : nullptr;
		if(!system) return;
		auto draws = std::make_shared<VoxelDraws>();
		for(const VoxelSystem::Visible& item : system->Prepare(*view.passContext, view.name == "Editor" ? 1 : 0, view.frameIndex)){
			if(view.name == "Player" && view.height) item.world->renderer->SetAspect(static_cast<float>(view.width) / static_cast<float>(view.height));
			draws->items.push_back({item.world->renderer.get(), item.world->renderer->MakeConstants(*view.passContext, *item.settings, item.contextID, item.world->entity.GetIndex(), view.width, view.height, *item.world->streamer)});
		}
		if(draws->items.empty()) return;
		view.SetBlackboard<VoxelDraws>(draws);

		static constexpr FrameResource kTargets[] = {FrameResource::GBufferAlbedo, FrameResource::GBufferNormal, FrameResource::GBufferPosition,
			FrameResource::GBufferMaterial, FrameResource::GBufferEmissive, FrameResource::GBufferParam};
		std::array<FrameResourceHandle, 6> targets;
		for(std::size_t n = 0; n < 6; ++n) targets[n] = view.Get(kTargets[n]);
		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		graph.AddPass("Voxel",
			[&](RenderFramePassBuilder& builder){
				for(const FrameResourceHandle target : targets) builder.WriteRenderTarget(target);
				builder.WriteDepth(depth);
			},
			[draws, targets, depth, width = view.width, height = view.height](RenderFramePassContext& pass){
				ID3D11DeviceContext* dc = pass.Context();
				const SavedState saved(dc);
				ID3D11RenderTargetView* views[6];
				for(std::size_t n = 0; n < 6; ++n) views[n] = pass.RTV(targets[n]);
				dc->OMSetRenderTargets(6, views, pass.DSV(depth));
				const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
				dc->RSSetViewports(1, &viewport);
				for(const VoxelDraw& draw : draws->items) draw.renderer->DrawGBuffer(dc, draw.constants);
			});
	}

	static void AddWater(RenderFrameGraph& graph, RenderFrameView& view){
		const VoxelDraws* found = view.GetBlackboard<VoxelDraws>();
		const CbSceneLook* look = view.GetBlackboard<CbSceneLook>();
		if(!found || !look) return;
		auto draws = std::make_shared<VoxelDraws>();
		bool wet = false;
		for(const VoxelDraw& draw : found->items) if(draw.renderer->HasWater()){
			draws->items.push_back(draw);
			wet |= draw.constants.waterColor.w > 0.0f;
		}
		if(draws->items.empty()) return;
		const FrameResourceHandle color = view.Get(FrameResource::SceneColor), depth = view.Get(FrameResource::SceneDepth), position = view.Get(FrameResource::GBufferPosition);
		const FrameResourceHandle copy = graph.CreateTexture("Voxel.Color", RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float));
		graph.AddCopyPass("Voxel.ColorCopy", color, copy);
		const auto begin = Begin(*look, view.width, view.height);
		graph.AddPass("Voxel.Water",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(copy);
				builder.ReadTexture(position);
				builder.WriteRenderTarget(color);
				builder.WriteDepth(depth);
			},
			[draws, begin, color, depth, copy, position](RenderFramePassContext& pass){
				const SavedState saved(pass.Context());
				begin(pass, color, depth);
				for(const VoxelDraw& draw : draws->items) draw.renderer->DrawWater(pass.Context(), draw.constants, pass.SRV(copy), pass.SRV(position));
			});
		if(!wet) return;
		graph.AddPass("Voxel.Underwater",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(depth);
				builder.WriteRenderTarget(color);
			},
			[draws, begin, color, depth](RenderFramePassContext& pass){
				const SavedState saved(pass.Context());
				begin(pass, color, {});
				for(const VoxelDraw& draw : draws->items) if(draw.constants.waterColor.w > 0.0f) draw.renderer->DrawUnderwater(pass.Context(), draw.constants, pass.SRV(depth));
			});
	}

	SceneManagerContext* m_context = nullptr;
};

// 空と霧の後に重ねる物: 雲と、降る物。
class VoxelSkyFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "VoxelSky"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::AfterLighting); }
	int Order(RenderStage) const override { return 110; }
	bool IsEnabled(const RenderFrameView& view) const override { return view.passContext && view.passContext->renderLayerVisibility[RenderLayer::Opaque3D]; }
	void AddPasses(RenderStage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		const VoxelDraws* found = view.GetBlackboard<VoxelDraws>();
		const CbSceneLook* look = view.GetBlackboard<CbSceneLook>();
		if(!found || !look) return;
		auto clouds = std::make_shared<VoxelDraws>(), rains = std::make_shared<VoxelDraws>();
		for(const VoxelDraw& draw : found->items){
			if(draw.constants.waterColor.w > 0.0f) continue;
			if(VoxelRenderer::HasClouds(draw.constants)) clouds->items.push_back(draw);
			if(VoxelRenderer::HasRain(draw.constants) || VoxelRenderer::HasLeaves(draw.constants)) rains->items.push_back(draw);
		}
		const FrameResourceHandle color = view.Get(FrameResource::SceneColor), depth = view.Get(FrameResource::SceneDepth);
		const auto begin = Begin(*look, view.width, view.height);
		if(!clouds->items.empty()) graph.AddPass("Voxel.Clouds",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(depth);
				builder.WriteRenderTarget(color);
			},
			[clouds, begin, color, depth](RenderFramePassContext& pass){
				const SavedState saved(pass.Context());
				begin(pass, color, {});
				for(const VoxelDraw& draw : clouds->items) draw.renderer->DrawClouds(pass.Context(), draw.constants, pass.SRV(depth));
			});
		if(!rains->items.empty()) graph.AddPass("Voxel.Rain",
			[&](RenderFramePassBuilder& builder){
				builder.WriteRenderTarget(color);
				builder.WriteDepth(depth);
			},
			[rains, begin, color, depth](RenderFramePassContext& pass){
				const SavedState saved(pass.Context());
				begin(pass, color, depth);
				for(const VoxelDraw& draw : rains->items) draw.renderer->DrawRain(pass.Context(), draw.constants);
			});
	}
};

RENDER_FEATURE_REGISTER(VoxelFeature);
RENDER_FEATURE_REGISTER(VoxelSkyFeature);
