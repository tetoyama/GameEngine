// =======================================================================
//
// GpuCullingFeature.cpp
//
// =======================================================================
#include "GpuCullingFeature.h"

#include "sceneManager.h"
#include "Config/configSystem.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/EditorView/EditorPass.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/RenderPass/PlayerView/PlayerPass.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"

void GpuCullingFeature::Initialize(const RenderFeatureInitContext& context){
	m_renderSystem = context.renderSystem;
	m_context = context.context;
}

GBufferPass* GpuCullingFeature::FindGBuffer(const RenderFrameView& view) const {
	if(!m_renderSystem) return nullptr;
	if(view.name == "Player" && m_renderSystem->m_PlayerPass){
		return m_renderSystem->m_PlayerPass->gBufferPass.get();
	}
	if(view.name == "Editor" && m_renderSystem->m_EditorPass){
		return m_renderSystem->m_EditorPass->gBufferPass;
	}
	return nullptr;
}

bool GpuCullingFeature::IsEnabled(const RenderFrameView& view) const {
	StaticBatchGpuCullingConfig::EnsureInitialized(m_context ? m_context->config : nullptr);
	return StaticBatchGpuCullingConfig::Settings().gpuCulling &&
		view.passContext != nullptr &&
		FindGBuffer(view) != nullptr;
}

void GpuCullingFeature::AddPasses(
	RenderStage stage,
	RenderFrameGraphBuilder& graph,
	RenderFrameView& view
){
	GBufferPass* gBuffer = FindGBuffer(view);
	RenderPassContext* passContext = view.passContext;
	if(!gBuffer || !passContext) return;
	const StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	// Feature passes are timed by the graph under their own names
	// ("<View>/GpuCulling.*", see --render-graph-report). They are not put in
	// the fixed GBuffer timing group: a group scope is not additive.
	if(stage == RenderStage::BeforeGBuffer){
		// Uses only feature-owned buffers (no graph resources), so it declares
		// nothing and is never culled. Arms GBufferPass for this frame.
		graph.AddPass("GpuCulling.Cull",
			[](RenderFramePassBuilder&){},
			[gBuffer, passContext](RenderFramePassContext&){
				gBuffer->BeginGpuDrivenStaticBatch(*passContext);
			});
		return;
	}

	if(stage != RenderStage::AfterGBuffer) return;
	if(!settings.occlusionCulling && !settings.visualizeHzb) return;

	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t mipCount = 0;
	StaticBatchHzb::ComputeLayout(view.width, view.height, width, height, mipCount);
	const FrameResourceHandle hzb = graph.Persistent(
		"GpuCulling.HZB",
		RHI::FrameResourceDesc::Texture(
			width, height, RHI::Format::R32_Float,
			RHI::FrameResourceUsage::ShaderResource | RHI::FrameResourceUsage::UnorderedAccess,
			static_cast<uint16_t>(mipCount)
		)
	);
	const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
	const std::uint32_t viewWidth = view.width;
	const std::uint32_t viewHeight = view.height;

	graph.AddPass("GpuCulling.HZB",
		[depth, hzb](RenderFramePassBuilder& builder){
			builder.ReadTexture(depth);
			builder.ReadWriteUAV(hzb);
		},
		[gBuffer, depth, hzb, viewWidth, viewHeight](RenderFramePassContext& pass){
			ID3D11Texture2D* texture = nullptr;
			if(ID3D11Resource* resource = pass.Resource(hzb)){
				resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
			}
			gBuffer->BuildGpuDrivenHzb(pass.SRV(depth), texture, viewWidth, viewHeight);
			if(texture) texture->Release();
		});

	if(!settings.occlusionCulling) return;

	static constexpr FrameResource kGBufferResources[] = {
		FrameResource::GBufferAlbedo,
		FrameResource::GBufferNormal,
		FrameResource::GBufferPosition,
		FrameResource::GBufferMaterial,
		FrameResource::GBufferEmissive,
		FrameResource::GBufferParam
	};
	const FrameResourceHandle velocity = view.Get(FrameResource::Velocity);
	graph.AddPass("GpuCulling.Phase2",
		[&view, depth, hzb, velocity](RenderFramePassBuilder& builder){
			builder.ReadTexture(hzb);
			for(FrameResource resource : kGBufferResources){
				builder.WriteRenderTarget(view.Get(resource));
			}
			builder.WriteRenderTarget(velocity);
			builder.WriteDepth(depth);
		},
		[gBuffer, velocity](RenderFramePassContext& pass){
			gBuffer->velocityRtv = velocity ? pass.RTV(velocity) : nullptr;
			gBuffer->ExecuteGpuDrivenPhase2();
			gBuffer->velocityRtv = nullptr;
		});
}

RENDER_FEATURE_REGISTER(GpuCullingFeature);
