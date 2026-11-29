// =======================================================================
// 
// RenderableEffect.cpp
// 
// =======================================================================
#include "RenderableEffect.h"
#include "Backends/convertMatrix.h"
#include "Graphics/graphicsContext.h"
#include "scene.h"
#include "sceneManager.h"
#include "../../RenderPass/RenderPassContext.h"
#include <Component/EffectComponent.h>
#include "Diagnostics/PerfCounters.h"
#include <chrono>
#include "Backends/ImGui/imgui.h"

void RenderableEffect::Execute(const RenderPassContext& ctx, const RenderPacket& packet){
	SceneContext* sceneContext = packet.bindings.sceneContext;
	if(!sceneContext) return;

	EffectComponent* effect = packet.bindings.effect;
	if(!effect) return;

	Effekseer::Matrix44 projection = ConvertXMMATRIXToMatrix44(ctx.projectionMatrix);
	Effekseer::Matrix44 view = ConvertXMMATRIXToMatrix44(ctx.viewMatrix);
	auto renderer = m_context->graphics->GetEffectRenderer();
	renderer->SetProjectionMatrix(projection);
	renderer->SetCameraMatrix(view);
	const auto start = std::chrono::steady_clock::now();
	renderer->BeginRendering();
	m_context->graphics->GetEffectManager()->DrawHandle(effect->m_Handle);
	renderer->EndRendering();

	// perf report用（Diagnostics/PerfCounters.h）。Frame内の合計をFrameごとに置き直す。
	static int s_frame = -1;
	static double s_drawMs = 0.0;
	const int frame = ImGui::GetFrameCount();
	if(frame != s_frame){
		s_frame = frame;
		s_drawMs = 0.0;
		renderer->ResetDrawCallCount();
	}
	s_drawMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	diagnostics::SetPerfCounter("effekseer.cpuDrawMs", s_drawMs);
	diagnostics::SetPerfCounter("effekseer.drawCalls", renderer->GetDrawCallCount());
}
