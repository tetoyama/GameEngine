// =======================================================================
//
// ProbeLightingFeature.cpp
//
// ISSUE-064: Bake 済み Light / Reflection Probe を Deferred Lighting と Forward へ渡す Render Feature。
//   BeforeLighting: "ProbeLighting.Bind"   b5 / s4 を Bind、t23 / t24 を Lighting 入力に追加
//   AfterForward  : "ProbeLighting.Unbind" b5 を 0 の CB に戻す (Legacy 経路・Bake Capture に残さない)
// 資源の読み込みは ProbeLightingRuntime (RenderSystem::Draw の先頭で Synchronize)。
//
// =======================================================================
#include <d3d11.h>

#include "Shader/common.hlsl"
#include "Shader/probeLightingDefine.h"
#include "System/Render/Bake/ProbeLightingRuntime.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"

class ProbeLightingFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "ProbeLighting"; }
	RenderStageMask Stages() const override {
		return RenderStageBit(RenderStage::BeforeLighting) |
			RenderStageBit(RenderStage::AfterForward);
	}
	// Clustered Lighting (Order 0) の後。
	int Order(RenderStage) const override { return 10; }

	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		ProbeLightingRuntime* runtime = &ProbeLightingRuntime::Instance();
		if(stage == RenderStage::AfterForward){
			graph.AddPass("ProbeLighting.Unbind",
				[](RenderFramePassBuilder&){},
				[runtime](RenderFramePassContext& pass){ runtime->BindDisabled(pass.Context()); });
			return;
		}
		if(stage != RenderStage::BeforeLighting) return;

		graph.AddPass("ProbeLighting.Bind",
			[](RenderFramePassBuilder&){},
			[runtime](RenderFramePassContext& pass){ runtime->Bind(pass.Context()); });

		if(!runtime->HasProbes()) return;
		if(runtime->ShSrv()){
			RHI::D3D11FrameViews views;
			views.resource = runtime->ShBuffer();
			views.srv = runtime->ShSrv();
			view.AddLightingInput(ProbeSlot_SH, graph.Import("ProbeLighting.SH", views));
		}
		if(runtime->CubeSrv()){
			RHI::D3D11FrameViews views;
			views.resource = runtime->CubeTexture();
			views.srv = runtime->CubeSrv();
			view.AddLightingInput(ProbeSlot_ReflectionCubes, graph.Import("ProbeLighting.ReflectionCubes", views));
		}
	}
};

RENDER_FEATURE_REGISTER(ProbeLightingFeature);
