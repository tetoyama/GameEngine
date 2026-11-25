// =======================================================================
//
// GpuCullingFeature.cpp
//
// =======================================================================
#include "GpuCullingFeature.h"

#include <array>
#include <memory>

#include "sceneManager.h"
#include "Config/configSystem.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/EditorView/EditorPass.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/RenderPass/PlayerView/PlayerPass.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"
#include "System/Render/StaticBatch/StaticBatchGpuDrivenView.h"

void GpuCullingFeature::Initialize(const RenderFeatureInitContext& context){
	m_renderSystem = context.renderSystem;
	m_context = context.context;
}

void GpuCullingFeature::Finalize(){
	StaticBatchGpuDriven::ReleaseViews();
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
	StaticBatchGpuDrivenView* gpuView =
		StaticBatchGpuDriven::AcquireView(view.name, m_context, m_renderSystem, gBuffer);
	const GpuPassTimingScope timingGroup = view.name == "Editor"
		? GpuPassTimingScope::EditorGBuffer
		: GpuPassTimingScope::PlayerGBuffer;

	if(stage == RenderStage::BeforeGBuffer){
		// The builtin GBuffer pass calls the submitter for the phase-1
		// indirect draws (GBufferExtension.h). Non-owning: the view object
		// lives in StaticBatchGpuDriven for the process.
		view.SetBlackboard<IGBufferStaticBatchSubmitter>(
			std::shared_ptr<IGBufferStaticBatchSubmitter>(gpuView, [](IGBufferStaticBatchSubmitter*){})
		);
		// Uses only feature-owned buffers (no graph resources), so it declares
		// nothing and is never culled.
		graph.AddPass("GpuCulling.Cull",
			[timingGroup](RenderFramePassBuilder& builder){
				builder.SetTimingGroup(timingGroup);
			},
			[gpuView, passContext](RenderFramePassContext&){
				gpuView->Begin(*passContext);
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
		[depth, hzb, timingGroup](RenderFramePassBuilder& builder){
			builder.SetTimingGroup(timingGroup);
			builder.ReadTexture(depth);
			builder.ReadWriteUAV(hzb);
		},
		[gpuView, depth, hzb, viewWidth, viewHeight](RenderFramePassContext& pass){
			ID3D11Texture2D* texture = nullptr;
			if(ID3D11Resource* resource = pass.Resource(hzb)){
				resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
			}
			gpuView->BuildHzb(pass.SRV(depth), texture, viewWidth, viewHeight);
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
	std::array<FrameResourceHandle, 6> gBufferTargets{};
	for(std::size_t index = 0; index < gBufferTargets.size(); ++index){
		gBufferTargets[index] = view.Get(kGBufferResources[index]);
	}
	graph.AddPass("GpuCulling.Phase2",
		[gBufferTargets, depth, hzb, velocity, timingGroup](RenderFramePassBuilder& builder){
			builder.SetTimingGroup(timingGroup);
			builder.ReadTexture(hzb);
			for(FrameResourceHandle target : gBufferTargets){
				builder.WriteRenderTarget(target);
			}
			builder.WriteRenderTarget(velocity);
			builder.WriteDepth(depth);
		},
		[gpuView, gBufferTargets, depth, velocity](RenderFramePassContext& pass){
			// Same MRT layout as the builtin GBuffer pass: slot 6 = Velocity.
			ID3D11RenderTargetView* targets[7] = {};
			std::uint32_t targetCount = 0;
			for(FrameResourceHandle target : gBufferTargets){
				targets[targetCount++] = pass.RTV(target);
			}
			if(velocity){
				if(ID3D11RenderTargetView* velocityRtv = pass.RTV(velocity)){
					targets[targetCount++] = velocityRtv;
				}
			}
			gpuView->Phase2(targets, targetCount, pass.DSV(depth));
		});
}

RENDER_FEATURE_REGISTER(GpuCullingFeature);
