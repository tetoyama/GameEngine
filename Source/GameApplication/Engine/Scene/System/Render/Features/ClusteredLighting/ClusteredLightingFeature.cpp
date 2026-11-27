// =======================================================================
//
// ClusteredLightingFeature.cpp
//
// =======================================================================
#include "ClusteredLightingFeature.h"

#include <cstdint>

#include "sceneManager.h"
#include "Graphics/graphicsContext.h"
#include "Resources/resourceService.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/shaderData.h"
#include "System/Render/Lighting/ClusteredLightGrid.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"

namespace {

ID3D11Buffer* AsBuffer(ID3D11Resource* resource) noexcept {
	// Frame-graph buffers are created as ID3D11Buffer (D3D11FrameGraphResources).
	return static_cast<ID3D11Buffer*>(resource);
}

} // namespace

bool ClusteredLightingFeature::IsEnabled(const RenderFrameView& view) const{
	(void)view;
	return m_ready && m_renderSystem &&
		ClusteredLightGrid::IsClusteringMode(m_renderSystem->GetClusteredLightingSettings().mode);
}

void ClusteredLightingFeature::Initialize(const RenderFeatureInitContext& init){
	m_renderSystem = init.renderSystem;
	m_context = init.context;
	m_device = init.device;
	m_views.clear();

	// Probe once so a missing .cso disables the feature (legacy light loop) instead of
	// moving lights into a buffer nobody shades.
	ClusteredLightCulling probe;
	m_ready = m_device && probe.Initialize(m_device);
	probe.Finalize();
	if(!m_ready) return;

	if(m_context && m_context->resource){
		m_fullscreenVS = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\LightingVS.cso");
		m_heatmapPS = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\ClusteredLightHeatmapPS.cso");
	}

	D3D11_BLEND_DESC blendDesc{};
	auto& rt = blendDesc.RenderTarget[0];
	rt.BlendEnable = TRUE;
	rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
	rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	rt.BlendOp = D3D11_BLEND_OP_ADD;
	rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
	rt.DestBlendAlpha = D3D11_BLEND_ONE;
	rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	m_device->CreateBlendState(&blendDesc, m_heatmapBlend.ReleaseAndGetAddressOf());

	D3D11_DEPTH_STENCIL_DESC depthDesc{};
	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	depthDesc.StencilEnable = FALSE;
	m_device->CreateDepthStencilState(&depthDesc, m_heatmapDepth.ReleaseAndGetAddressOf());
}

void ClusteredLightingFeature::Finalize(){
	for(auto& [name, state] : m_views){
		if(state) state->culling.Finalize();
	}
	m_views.clear();
	m_fullscreenVS.reset();
	m_heatmapPS.reset();
	m_heatmapBlend.Reset();
	m_heatmapDepth.Reset();
	m_ready = false;
}

ClusteredLightingFeature::ViewState* ClusteredLightingFeature::GetViewState(const std::string& viewName){
	auto it = m_views.find(viewName);
	if(it != m_views.end()) return it->second.get();
	auto state = std::make_unique<ViewState>();
	if(!state->culling.Initialize(m_device)) return nullptr;
	ViewState* raw = state.get();
	m_views.emplace(viewName, std::move(state));
	return raw;
}

void ClusteredLightingFeature::AddPasses(
	RenderStage stage,
	RenderFrameGraphBuilder& graph,
	RenderFrameView& view
){
	if(!view.passContext || !m_renderSystem) return;
	if(stage == RenderStage::BeforeLighting){
		AddCullingPasses(graph, view);
	}else if(stage == RenderStage::AfterLighting &&
		m_renderSystem->GetClusteredLightingSettings().showHeatmap){
		AddHeatmapPass(graph, view);
	}
}

void ClusteredLightingFeature::AddCullingPasses(RenderFrameGraphBuilder& graph, RenderFrameView& view){
	ViewState* state = GetViewState(view.name);
	if(!state) return;

	// Graph construction happens before the Shadow pass executes, so this reaches
	// ShadowMapPass in time for this frame's light packing.
	const CullingViewKind viewKind = view.passContext->cullingViewKind;
	m_renderSystem->GetClusteredLightViewFrame(viewKind).requested = true;

	const FrameResourceHandle lights = graph.CreateBuffer(
		"ClusteredLighting.Lights",
		RHI::FrameResourceDesc::StructuredBuffer(
			sizeof(CLUSTER_LIGHT), CLUSTER_LIGHT_MAX_COUNT, RHI::FrameResourceUsage::ShaderResource));
	const FrameResourceHandle grid = graph.CreateBuffer(
		"ClusteredLighting.Grid",
		RHI::FrameResourceDesc::StructuredBuffer(sizeof(DirectX::XMUINT2), CLUSTER_COUNT));
	const FrameResourceHandle indices = graph.CreateBuffer(
		"ClusteredLighting.Indices",
		RHI::FrameResourceDesc::StructuredBuffer(sizeof(std::uint32_t), CLUSTER_INDEX_CAPACITY));
	// Typed R32_UINT buffer (structuredStride 0) for the atomics.
	const FrameResourceHandle stats = graph.CreateBuffer(
		"ClusteredLighting.Stats",
		RHI::FrameResourceDesc::StructuredBuffer(0, CLUSTER_STAT_COUNT, RHI::FrameResourceUsage::UnorderedAccess));

	RenderSystem* renderSystem = m_renderSystem;
	RenderPassContext* passContext = view.passContext;
	const std::string viewName = view.name;

	graph.AddPass("ClusteredLighting.Upload",
		[&](RenderFramePassBuilder& builder){
			builder.CopyDest(lights);
			builder.CopyDest(grid);
			builder.CopyDest(indices);
		},
		[state, renderSystem, passContext, viewKind, lights, grid, indices](RenderFramePassContext& pass){
			ClusteredLightViewFrame& frame = renderSystem->GetClusteredLightViewFrame(viewKind);
			static const std::vector<CLUSTER_LIGHT> kNone;
			state->culling.Prepare(
				renderSystem->GetClusteredLightingSettings(),
				frame.active ? frame.lights : kNone,
				frame.active ? frame.droppedLights : 0u,
				passContext->viewMatrix,
				passContext->projectionMatrix
			);
			ClusteredLightCulling::Buffers buffers;
			buffers.lights = AsBuffer(pass.Resource(lights));
			buffers.grid = AsBuffer(pass.Resource(grid));
			buffers.indices = AsBuffer(pass.Resource(indices));
			state->culling.Upload(pass.Context(), buffers);
		});

	graph.AddPass("ClusteredLighting.Cull",
		[&](RenderFramePassBuilder& builder){
			builder.ReadBuffer(lights);
			builder.ReadWriteUAV(grid);
			builder.ReadWriteUAV(indices);
			builder.ReadWriteUAV(stats);
		},
		[state, renderSystem, viewKind, viewName, lights, grid, indices, stats](RenderFramePassContext& pass){
			const ClusteredLightingSettings& settings = renderSystem->GetClusteredLightingSettings();
			ClusteredLightCulling::Buffers buffers;
			buffers.lights = AsBuffer(pass.Resource(lights));
			buffers.lightsSRV = pass.SRV(lights);
			buffers.grid = AsBuffer(pass.Resource(grid));
			buffers.gridUAV = pass.UAV(grid);
			buffers.indices = AsBuffer(pass.Resource(indices));
			buffers.indicesUAV = pass.UAV(indices);
			buffers.stats = AsBuffer(pass.Resource(stats));
			buffers.statsUAV = pass.UAV(stats);
			state->culling.Dispatch(pass.Context(), buffers, settings.validate);

			const ClusteredLightingStats& result = state->culling.GetStats();
			renderSystem->GetClusteredLightViewFrame(viewKind).stats = result;
			if(settings.logStats && (result.frame % 120u) == 1u){
				state->culling.LogStats(viewName.c_str());
			}
		});

	view.AddLightingInput(LightingInputSlot_ClusterLights, lights);
	view.AddLightingInput(LightingInputSlot_ClusterGrid, grid);
	view.AddLightingInput(LightingInputSlot_ClusterIndices, indices);
}

void ClusteredLightingFeature::AddHeatmapPass(RenderFrameGraphBuilder& graph, RenderFrameView& view){
	if(!m_fullscreenVS || !m_fullscreenVS->m_VertexShader || !m_heatmapPS || !m_heatmapPS->m_PixelShader){
		return;
	}
	ViewState* state = GetViewState(view.name);
	if(!state) return;

	FrameResourceHandle grid;
	for(const RenderLightingInput& input : view.LightingInputs()){
		if(input.slot == LightingInputSlot_ClusterGrid) grid = input.resource;
	}
	if(!grid) return;

	const FrameResourceHandle sceneColor = view.Get(FrameResource::SceneColor);
	const FrameResourceHandle position = view.Get(FrameResource::GBufferPosition);
	const FrameResourceHandle param = view.Get(FrameResource::GBufferParam);
	if(!sceneColor || !position || !param) return;

	VertexShaderData* vs = m_fullscreenVS.get();
	PixelShaderData* ps = m_heatmapPS.get();
	ID3D11BlendState* blend = m_heatmapBlend.Get();
	ID3D11DepthStencilState* depth = m_heatmapDepth.Get();

	graph.AddPass("ClusteredLighting.Heatmap",
		[&](RenderFramePassBuilder& builder){
			builder.ReadTexture(position);
			builder.ReadTexture(param);
			builder.ReadBuffer(grid);
			builder.WriteRenderTarget(sceneColor);
		},
		[state, vs, ps, blend, depth, sceneColor, position, param, grid](RenderFramePassContext& pass){
			if(state->culling.ActiveMode() == CLUSTER_MODE_OFF) return;
			ID3D11DeviceContext* context = pass.Context();

			// GraphicsContext caches its blend mode, so restore the exact previous state.
			Microsoft::WRL::ComPtr<ID3D11BlendState> previousBlend;
			float previousBlendFactor[4] = {};
			UINT previousSampleMask = 0xffffffffu;
			context->OMGetBlendState(previousBlend.GetAddressOf(), previousBlendFactor, &previousSampleMask);
			Microsoft::WRL::ComPtr<ID3D11DepthStencilState> previousDepth;
			UINT previousStencilRef = 0;
			context->OMGetDepthStencilState(previousDepth.GetAddressOf(), &previousStencilRef);

			pass.SetRenderTarget(sceneColor);
			ID3D11ShaderResourceView* positionSRV = pass.SRV(position);
			ID3D11ShaderResourceView* paramSRV = pass.SRV(param);
			ID3D11ShaderResourceView* gridSRV = pass.SRV(grid);
			context->PSSetShaderResources(LightingSlot_GPosition, 1, &positionSRV);
			context->PSSetShaderResources(LightingSlot_GParam, 1, &paramSRV);
			context->PSSetShaderResources(LightingInputSlot_ClusterGrid, 1, &gridSRV);
			ID3D11Buffer* cb = state->culling.ConstantBuffer();
			context->PSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &cb);

			const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
			context->OMSetBlendState(blend, blendFactor, 0xffffffffu);
			context->OMSetDepthStencilState(depth, 0);
			context->VSSetShader(vs->m_VertexShader.Get(), nullptr, 0);
			context->IASetInputLayout(vs->m_VertexLayout.Get());
			context->PSSetShader(ps->m_PixelShader.Get(), nullptr, 0);
			pass.Graphics()->DrawQuad();

			ID3D11ShaderResourceView* nullSRV = nullptr;
			context->PSSetShaderResources(LightingSlot_GPosition, 1, &nullSRV);
			context->PSSetShaderResources(LightingSlot_GParam, 1, &nullSRV);
			context->PSSetShaderResources(LightingInputSlot_ClusterGrid, 1, &nullSRV);
			context->OMSetBlendState(previousBlend.Get(), previousBlendFactor, previousSampleMask);
			context->OMSetDepthStencilState(previousDepth.Get(), previousStencilRef);
		});
}

RENDER_FEATURE_REGISTER(ClusteredLightingFeature);
