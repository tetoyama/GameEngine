// =======================================================================
// StandardViewGraph.cpp
// =======================================================================
#include "StandardViewGraph.h"

#include <algorithm>

#include "Shader/commonDefine.h"

#include "Graphics/graphicsContext.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/RenderPass/ShadowMap/ShadowMapPass.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferExtension.h"
#include "System/Render/RenderSystem/RenderPass/LightingPass/LightingPass.h"
#include "System/Render/RenderSystem/RenderPass/Forward/ForwardPass.h"
#include "System/Render/RenderSystem/RenderPass/PostEffect/PostEffectPass.h"
#include "System/Render/RenderSystem/RenderPass/OverlayUI/OverlayUIPass.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"

#include "RenderFeature.h"
#include "RenderFrameGraphRuntime.h"

namespace {

void BindExtensionInputs(ID3D11DeviceContext* context, const RenderFramePassContext& pass,
	const std::vector<RenderLightingInput>& inputs, bool unbind){
	for(const RenderLightingInput& input : inputs){
		ID3D11ShaderResourceView* srv = unbind ? nullptr : pass.SRV(input.resource);
		context->PSSetShaderResources(input.slot, 1, &srv);
	}
}

void RunStage(RenderStage stage, RenderFrameGraph& graph, RenderFrameView& view, RenderFrameGraphRuntime& runtime){
	RunRenderFeatureStage(runtime.Features(), runtime.DisabledFeatures(), stage, graph, view);
}

} // namespace

void BuildStandardViewGraph(
	RenderFrameGraph& graph,
	RenderFrameView& view,
	RenderPassContext& viewContext,
	const StandardViewPasses& passes,
	const StandardViewTimingGroups& timing,
	RenderFrameGraphRuntime& runtime,
	GraphicsContext* graphics,
	StandardViewState& state
){
	view.passContext = &viewContext;
	view.unjitteredProjection = viewContext.projectionMatrix;
	view.width = static_cast<uint32_t>((std::max)(1.0f, viewContext.screenSize.x));
	view.height = static_cast<uint32_t>((std::max)(1.0f, viewContext.screenSize.y));
	view.frameIndex = runtime.FrameIndex();

	RunStage(RenderStage::BeginView, graph, view, runtime);

	GBufferPass* gBuffer = passes.gBuffer;
	ShadowMapPass* shadow = passes.shadow;
	LightingPass* lighting = passes.lighting;
	ForwardPass* forward = passes.forward;
	PostEffectPass* postEffect = passes.postEffect;
	OverlayUIPass* overlay = passes.overlay;

	// Pass所有の既存Render Target。GBuffer / LightingはExecute内でView SizeへResizeするため、
	// 先にResizeしてからImportし、Graphが正しいViewを保持するようにする。
	// （Resizeは同サイズなら何もしない。Legacy経路と同じく各Pass Executeでも呼ばれる）
	for(RenderTarget* target : gBuffer->pRenderTargets){
		if(target) target->Resize(viewContext.screenSize, graphics);
	}
	if(gBuffer->pDepthTarget) gBuffer->pDepthTarget->Resize(viewContext.screenSize, graphics);
	if(lighting->pRenderTarget) lighting->pRenderTarget->Resize(viewContext.screenSize, graphics);

	static constexpr FrameResource kGBufferResources[GBufferSlot_Max] = {
		FrameResource::GBufferAlbedo,
		FrameResource::GBufferNormal,
		FrameResource::GBufferPosition,
		FrameResource::GBufferMaterial,
		FrameResource::GBufferEmissive,
		FrameResource::GBufferParam
	};
	for(int slot = 0; slot < GBufferSlot_Max; ++slot){
		RenderTarget* target = slot < static_cast<int>(gBuffer->pRenderTargets.size())
			? gBuffer->pRenderTargets[slot] : nullptr;
		view.Set(kGBufferResources[slot], graph.ImportRenderTarget(FrameResourceName(kGBufferResources[slot]), target));
	}
	view.Set(FrameResource::SceneDepth, graph.ImportRenderTarget("SceneDepth", gBuffer->pDepthTarget));
	{
		// Lighting RT（COLOR型）は色とDepthで別Texture。Hazardを正しく扱うため2資源に分ける。
		RenderTarget* sceneColor = lighting->pRenderTarget;
		RHI::D3D11FrameViews colorViews;
		RHI::D3D11FrameViews depthViews;
		if(sceneColor){
			colorViews.resource = sceneColor->tex.Get();
			colorViews.srv = sceneColor->srv.Get();
			colorViews.rtv = sceneColor->rtv.Get();
			colorViews.width = static_cast<uint32_t>(sceneColor->size.x);
			colorViews.height = static_cast<uint32_t>(sceneColor->size.y);
			depthViews.dsv = sceneColor->dsv.Get();
			if(depthViews.dsv){
				Microsoft::WRL::ComPtr<ID3D11Resource> depthResource;
				depthViews.dsv->GetResource(depthResource.GetAddressOf());
				depthViews.resource = depthResource.Get();   // 所有はRenderTargetが保持
			}
			depthViews.width = colorViews.width;
			depthViews.height = colorViews.height;
		}
		const FrameResourceHandle color = graph.Import("SceneColor", colorViews);
		view.Set(FrameResource::SceneColor, color);
		view.Set(FrameResource::SceneColorDepth, graph.Import("SceneColorDepth", depthViews));
	}
	const FrameResourceHandle builtinSceneColor = view.Get(FrameResource::SceneColor);
	view.Set(FrameResource::ShadowAtlas, graph.CreateTexture("ShadowAtlas",
		RHI::FrameResourceDesc::Depth(SHADOWMAP_SIZE, SHADOWMAP_SIZE, RHI::Format::D32_Float)));
	view.Set(FrameResource::PostOutput, graph.Import("PostOutput", {}));
	// Velocity（RG16F）。GBuffer PassがSV_Target6として0クリアしてBindする。
	// 書くのはVelocity対応Shader（TAA Feature）のみ。未書込Pixelは0 = Camera MotionはDepthから再構成する。
	view.Set(FrameResource::Velocity, graph.CreateTexture("Velocity",
		RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RG16_Float)));

	RenderPassContext* context = &viewContext;

	// ---------------- GBuffer ----------------
	RunStage(RenderStage::BeforeGBuffer, graph, view, runtime);
	{
		const FrameResourceHandle velocity = view.Get(FrameResource::Velocity);
		graph.AddPass("GBuffer",
			[&](RenderFramePassBuilder& builder){
				for(FrameResource resource : kGBufferResources) builder.WriteRenderTarget(view.Get(resource));
				builder.WriteRenderTarget(velocity);
				builder.WriteDepth(view.Get(FrameResource::SceneDepth));
				builder.SetTimingGroup(timing.gBuffer);
			},
			[gBuffer, context, velocity, viewPtr = &view](RenderFramePassContext& pass){
				gBuffer->velocityRtv = pass.RTV(velocity);
				// FeatureがBeforeGBuffer以前にBlackboardへ置いたHook（GBufferExtension.h）。
				gBuffer->staticBatchSubmitter = viewPtr->GetBlackboard<IGBufferStaticBatchSubmitter>();
				gBuffer->Execute(*context);
				gBuffer->staticBatchSubmitter = nullptr;
				gBuffer->velocityRtv = nullptr;
			});
	}
	RunStage(RenderStage::AfterGBuffer, graph, view, runtime);

	// ---------------- Shadow ----------------
	const FrameResourceHandle shadowAtlas = view.Get(FrameResource::ShadowAtlas);
	graph.AddPass("Shadow",
		[&](RenderFramePassBuilder& builder){
			builder.WriteDepth(shadowAtlas);
			builder.SetTimingGroup(timing.shadow);
		},
		[shadow, context, shadowAtlas, runtimePtr = &runtime, debugKey = view.name + "/ShadowAtlas"](RenderFramePassContext& pass){
			shadow->shadowRenderTarget = pass.LegacyTarget(shadowAtlas);
			runtimePtr->SetDebugTexture(debugKey, pass.SRV(shadowAtlas));
			shadow->Execute(*context);
		});
	RunStage(RenderStage::AfterShadow, graph, view, runtime);

	// ---------------- Deferred Lighting ----------------
	RunStage(RenderStage::BeforeLighting, graph, view, runtime);
	{
		const std::vector<RenderLightingInput> extensionInputs = view.LightingInputs();
		graph.AddPass("Lighting",
			[&](RenderFramePassBuilder& builder){
				for(FrameResource resource : kGBufferResources) builder.ReadTexture(view.Get(resource));
				builder.ReadTexture(shadowAtlas);
				// 材質Stencil TestのためGBuffer DepthをDSV（読取）としてBindする。
				builder.ReadDepth(view.Get(FrameResource::SceneDepth));
				builder.WriteRenderTarget(builtinSceneColor);
				for(const RenderLightingInput& input : extensionInputs) builder.ReadTexture(input.resource);
				builder.SetTimingGroup(timing.lighting);
			},
			[lighting, gBuffer, shadow, graphics, context, extensionInputs](RenderFramePassContext& pass){
				graphics->SetPerCameraConstants(
					context->CameraPosition,
					context->viewMatrix,
					context->projectionMatrix
				);
				lighting->SetTextureSlot(gBuffer, shadow, graphics);
				BindExtensionInputs(pass.Context(), pass, extensionInputs, false);
				lighting->Execute(*context);
				BindExtensionInputs(pass.Context(), pass, extensionInputs, true);
			});
	}
	RunStage(RenderStage::AfterLighting, graph, view, runtime);

	// ---------------- Forward ----------------
	{
		const FrameResourceHandle sceneColor = view.Get(FrameResource::SceneColor);
		const std::vector<RenderLightingInput> extensionInputs = view.LightingInputs();
		graph.AddPass("Forward",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(shadowAtlas);
				builder.WriteRenderTarget(sceneColor);
				builder.WriteDepth(view.Get(FrameResource::SceneDepth));
				for(const RenderLightingInput& input : extensionInputs) builder.ReadTexture(input.resource);
				builder.SetTimingGroup(timing.forward);
			},
			[forward, lighting, gBuffer, shadow, context, sceneColor, builtinSceneColor, extensionInputs](RenderFramePassContext& pass){
				forward->SetInputs(lighting, gBuffer, shadow);
				// FeatureがAfterLightingでSceneColorを差し替えた場合、ForwardPassが参照する
				// Lighting RTをこのPassの間だけ差し替える（ForwardPassはLighting RTへ描く実装のため）。
				RenderTarget* savedTarget = lighting->pRenderTarget;
				if(sceneColor != builtinSceneColor){
					if(RenderTarget* replaced = pass.LegacyTarget(sceneColor)){
						replaced->dsv = savedTarget ? savedTarget->dsv : nullptr;
						lighting->pRenderTarget = replaced;
					}
				}
				BindExtensionInputs(pass.Context(), pass, extensionInputs, false);
				forward->Execute(*context);
				BindExtensionInputs(pass.Context(), pass, extensionInputs, true);
				lighting->pRenderTarget = savedTarget;
			});
	}
	RunStage(RenderStage::AfterForward, graph, view, runtime);

	// ---------------- Camera PostEffect Chain ----------------
	{
		const FrameResourceHandle sceneColor = view.Get(FrameResource::SceneColor);
		const FrameResourceHandle postOutput = view.Get(FrameResource::PostOutput);
		StandardViewState* sharedState = &state;
		graph.AddPass("PostEffect",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(sceneColor);
				for(FrameResource resource : kGBufferResources) builder.ReadTexture(view.Get(resource));
				builder.ReadTexture(view.Get(FrameResource::SceneDepth));
				builder.WriteRenderTarget(postOutput);
				builder.SetTimingGroup(timing.postEffect);
			},
			[postEffect, lighting, gBuffer, context, sceneColor, builtinSceneColor, postOutput, sharedState](RenderFramePassContext& pass){
				ID3D11RenderTargetView** initialRtv = nullptr;
				ID3D11ShaderResourceView* initialSrv = nullptr;
				if(sceneColor == builtinSceneColor && lighting->pRenderTarget){
					initialSrv = lighting->pRenderTarget->srv.Get();
					initialRtv = lighting->pRenderTarget->rtv.GetAddressOf();
				}
				else{
					initialSrv = pass.SRV(sceneColor);
					sharedState->postInitialRtv = pass.RTV(sceneColor);
					initialRtv = &sharedState->postInitialRtv;
				}
				postEffect->SetInputs(initialSrv, initialRtv, gBuffer);
				postEffect->Execute(*context);

				RHI::D3D11FrameViews output;
				output.srv = postEffect->resultSrv;
				output.rtv = postEffect->resultRtv ? *postEffect->resultRtv : nullptr;
				if(output.srv){
					Microsoft::WRL::ComPtr<ID3D11Resource> resource;
					output.srv->GetResource(resource.GetAddressOf());
					output.resource = resource.Get();   // 所有はPostEffect Runtime / Lighting RT
					Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
					if(resource && SUCCEEDED(resource.As(&texture))){
						D3D11_TEXTURE2D_DESC desc{};
						texture->GetDesc(&desc);
						output.width = desc.Width;
						output.height = desc.Height;
					}
				}
				pass.UpdateImportedViews(postOutput, output);
			});
	}
	RunStage(RenderStage::AfterPostProcess, graph, view, runtime);

	// ---------------- Overlay UI ----------------
	{
		const FrameResourceHandle postOutput = view.Get(FrameResource::PostOutput);
		const FrameResourceHandle sceneColorDepth = view.Get(FrameResource::SceneColorDepth);
		graph.AddPass("OverlayUI",
			[&](RenderFramePassBuilder& builder){
				builder.WriteRenderTarget(postOutput);
				builder.WriteDepth(sceneColorDepth);
				builder.SetTimingGroup(timing.overlay);
			},
			[overlay, postEffect, lighting, context](RenderFramePassContext&){
				overlay->SetInputs(postEffect->resultRtv, lighting->pRenderTarget);
				overlay->Execute(*context);
			});
	}
}

void RunEndViewStage(RenderFrameGraph& graph, RenderFrameView& view, RenderFrameGraphRuntime& runtime){
	RunStage(RenderStage::EndView, graph, view, runtime);
}

void FinishStandardView(const StandardViewPasses& passes){
	// Transient Atlasは次のGraph（別View）で再利用されるため、ポインタを残さない。
	if(passes.shadow) passes.shadow->shadowRenderTarget = nullptr;
	if(passes.gBuffer){
		passes.gBuffer->velocityRtv = nullptr;
		passes.gBuffer->staticBatchSubmitter = nullptr;
	}
}
