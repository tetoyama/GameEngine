#include "EditorPass.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "../RenderPassContext.h"
#include "../../RenderTarget/renderTarget.h"
#include "../ShadowMap/ShadowMapPass.h"
#include "../GBuffer/GBufferPass.h"
#include "../LightingPass/LightingPass.h"
#include "../Forward/ForwardPass.h"
#include "../PostEffect/PostEffectPass.h"
#include "../OverlayUI/OverlayUIPass.h"
#include "../PhysXDebug/PhysXDebugPass.h"
#include "Graphics/graphicsContext.h"
#include "DebugTools/ImGuiSystem.h"
#include "Service/Graphics/mainRenderer.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraphRuntime.h"
#include "System/Render/RenderSystem/FrameGraph/StandardViewGraph.h"

void EditorPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context){
	m_renderSystem = renderSystem;
	m_context = context;
	shadowMapPass = new ShadowMapPass();
	shadowMapPass->Initialize(renderSystem, context);
	gBufferPass = new GBufferPass();
	gBufferPass->Initialize(renderSystem, context);
	lightingPass = new LightingPass();
	lightingPass->Initialize(renderSystem, context);
	forwardPass = new ForwardPass();
	forwardPass->Initialize(renderSystem, context);
	postEffectPass = new PostEffectPass();
	postEffectPass->Initialize(renderSystem, context);
	overlayUIPass = new OverlayUIPass();
	overlayUIPass->Initialize(renderSystem, context);
	physXDebugPass = new PhysXDebugPass();
	physXDebugPass->Initialize(renderSystem, context);
}

void EditorPass::Finalize(){
	postEffectPass->Finalize(); delete postEffectPass; postEffectPass = nullptr;
	overlayUIPass->Finalize(); delete overlayUIPass; overlayUIPass = nullptr;
	forwardPass->Finalize(); delete forwardPass; forwardPass = nullptr;
	lightingPass->Finalize(); delete lightingPass; lightingPass = nullptr;
	gBufferPass->Finalize(); delete gBufferPass; gBufferPass = nullptr;
	shadowMapPass->Finalize(); delete shadowMapPass; shadowMapPass = nullptr;
	physXDebugPass->Finalize(); delete physXDebugPass; physXDebugPass = nullptr;
}

void EditorPass::Execute(const RenderPassContext& context){
	RenderPassContext viewContext = context;
	viewContext.cullingViewKind = CullingViewKind::Editor;
	viewContext.cullingViewInstanceID = 0;
	m_renderSystem->PrepareRenderPacketView(viewContext);

	m_context->imgui->SetViewProjectionMatrix(viewContext.viewMatrix, viewContext.projectionMatrix);

	RenderFrameGraphRuntime* runtime = m_renderSystem->GetFrameGraphRuntime();
	if(runtime && runtime->UseFrameGraph()){
		ExecuteFrameGraph(viewContext, *runtime);
	}else{
		ExecuteLegacy(viewContext);
	}
	result = postEffectPass->resultSrv;
	if(runtime) runtime->CaptureViewResult("Editor", result);
}

// Legacy固定経路（--legacy-frame / Render Graph UIでOFF）。Frame Graph移行前と同一。
void EditorPass::ExecuteLegacy(RenderPassContext& viewContext){
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();
	GpuPassTimingProfiler& profiler =
		m_context->renderer->GetGpuPassTimingProfiler();
	ID3D11DeviceContext* deviceContext = graphics->GetDeviceContext();

	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorGBuffer
		);
		gBufferPass->Execute(viewContext);
	}
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorShadow
		);
		shadowMapPass->Execute(viewContext);
	}

	graphics->SetPerCameraConstants(
		viewContext.CameraPosition,
		viewContext.viewMatrix,
		viewContext.projectionMatrix
	);
	lightingPass->SetTextureSlot(gBufferPass, shadowMapPass, graphics);
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorLighting
		);
		lightingPass->Execute(viewContext);
	}

	forwardPass->SetInputs(lightingPass, gBufferPass, shadowMapPass);
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorForward
		);
		forwardPass->Execute(viewContext);
	}

	ID3D11ShaderResourceView* initialSRV = lightingPass->pRenderTarget->srv.Get();
	ID3D11RenderTargetView** initialRTV = lightingPass->pRenderTarget->rtv.GetAddressOf();
	postEffectPass->SetInputs(initialSRV, initialRTV, gBufferPass);
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorPostEffect
		);
		postEffectPass->Execute(viewContext);
	}

	overlayUIPass->SetInputs(postEffectPass->resultRtv, lightingPass->pRenderTarget);
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorOverlay
		);
		overlayUIPass->Execute(viewContext);
	}

	graphics->GetDeviceContext()->OMSetRenderTargets(
		1,
		postEffectPass->resultRtv,
		gBufferPass->pDepthTarget->dsv.Get()
	);
	{
		ScopedGpuPassTiming timing(
			profiler,
			deviceContext,
			GpuPassTimingScope::EditorPhysicsDebug
		);
		physXDebugPass->Execute(viewContext);
	}
	ID3D11RenderTargetView* nullRTV[1] = {nullptr};
	graphics->GetDeviceContext()->OMSetRenderTargets(1, nullRTV, nullptr);
}

// Frame Graph経路。Builtin構成はStandardViewGraph、Editor固有のPhysX DebugはTail Pass。
void EditorPass::ExecuteFrameGraph(RenderPassContext& viewContext, RenderFrameGraphRuntime& runtime){
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();
	GpuPassTimingProfiler& profiler = m_context->renderer->GetGpuPassTimingProfiler();

	StandardViewPasses passes;
	passes.shadow = shadowMapPass;
	passes.gBuffer = gBufferPass;
	passes.lighting = lightingPass;
	passes.forward = forwardPass;
	passes.postEffect = postEffectPass;
	passes.overlay = overlayUIPass;
	const StandardViewTimingGroups timing{
		GpuPassTimingScope::EditorGBuffer,
		GpuPassTimingScope::EditorShadow,
		GpuPassTimingScope::EditorLighting,
		GpuPassTimingScope::EditorForward,
		GpuPassTimingScope::EditorPostEffect,
		GpuPassTimingScope::EditorOverlay
	};

	RenderFrameGraph graph(runtime, "Editor");
	RenderFrameView view;
	view.name = "Editor";
	StandardViewState state;
	BuildStandardViewGraph(graph, view, viewContext, passes, timing, runtime, graphics, state);

	const FrameResourceHandle postOutput = view.Get(FrameResource::PostOutput);
	const FrameResourceHandle sceneDepth = view.Get(FrameResource::SceneDepth);
	RenderPassContext* context = &viewContext;
	PostEffectPass* postEffect = postEffectPass;
	GBufferPass* gBuffer = gBufferPass;
	PhysXDebugPass* physXDebug = physXDebugPass;
	graph.AddPass("PhysXDebug",
		[&](RenderFramePassBuilder& builder){
			builder.WriteRenderTarget(postOutput);
			builder.WriteDepth(sceneDepth);
			builder.SetTimingGroup(GpuPassTimingScope::EditorPhysicsDebug);
		},
		[postEffect, gBuffer, physXDebug, context](RenderFramePassContext& pass){
			pass.Context()->OMSetRenderTargets(
				1,
				postEffect->resultRtv,
				gBuffer->pDepthTarget->dsv.Get()
			);
			physXDebug->Execute(*context);
			ID3D11RenderTargetView* nullRTV[1] = {nullptr};
			pass.Context()->OMSetRenderTargets(1, nullRTV, nullptr);
		});
	RunEndViewStage(graph, view, runtime);

	const bool executed = graph.Compile() && graph.Execute(graphics, &profiler);
	FinishStandardView(passes);
	runtime.PublishDebug(graph.BuildDebugSnapshot());
	if(!executed){
		ExecuteLegacy(viewContext);
	}
}

