// =======================================================================
// StandardViewGraph.h
//
// Player / Editor共通のBuiltin View構成をFrame Graphへ登録する。
//   GBuffer → Shadow → Deferred Lighting → Forward → Camera PostEffect → Overlay UI
// 各Builtin Passの間でRender FeatureのStageを呼ぶ（Rendering_Roadmap.md §4.3）。
// 実行順・描画内容はLegacy固定経路（PlayerPass / EditorPass::ExecuteLegacy）と同一。
// =======================================================================
#pragma once

#include <memory>

#include "Service/Graphics/GpuFrameTiming.h"
#include "RenderFrameGraph.h"
#include "RenderFrameView.h"

class GraphicsContext;
class RenderFrameGraphRuntime;
class ShadowMapPass;
class GBufferPass;
class LightingPass;
class ForwardPass;
class PostEffectPass;
class OverlayUIPass;
struct RenderPassContext;

struct StandardViewPasses {
	ShadowMapPass* shadow = nullptr;
	GBufferPass* gBuffer = nullptr;
	LightingPass* lighting = nullptr;
	ForwardPass* forward = nullptr;
	PostEffectPass* postEffect = nullptr;
	OverlayUIPass* overlay = nullptr;
};

struct StandardViewTimingGroups {
	GpuPassTimingScope gBuffer;
	GpuPassTimingScope shadow;
	GpuPassTimingScope lighting;
	GpuPassTimingScope forward;
	GpuPassTimingScope postEffect;
	GpuPassTimingScope overlay;
};

// Graph構築中・実行中に共有する状態（Pass Callbackが参照するので実行完了まで生存させる）。
struct StandardViewState {
	ID3D11RenderTargetView* postInitialRtv = nullptr;
};

// BeginView StageとBuiltin + Feature PassをGraphへ追加する。
// 呼出し側はこの後にView固有のTail Pass（Runtime 2D合成、PhysX Debug）を追加し、
// RunEndView → Compile → Execute → FinishStandardView の順で呼ぶ。
void BuildStandardViewGraph(
	RenderFrameGraph& graph,
	RenderFrameView& view,
	RenderPassContext& viewContext,
	const StandardViewPasses& passes,
	const StandardViewTimingGroups& timing,
	RenderFrameGraphRuntime& runtime,
	GraphicsContext* graphics,
	StandardViewState& state
);

void RunEndViewStage(RenderFrameGraph& graph, RenderFrameView& view, RenderFrameGraphRuntime& runtime);

// Graph実行後: Transient資源を指していた既存Passのポインタを戻す。
void FinishStandardView(const StandardViewPasses& passes);
