// =======================================================================
//
// EffekseerFeature.cpp
//
// =======================================================================
#include "EffekseerFeature.h"

#include "System/Render/Features/SceneLook/SceneLookRuntime.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "sceneManager.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/renderEffectSystem.h"
#include "Diagnostics/PerfCounters.h"

namespace {

EffekseerMatrix ToMatrix(const DirectX::XMMATRIX& matrix){
	DirectX::XMFLOAT4X4 m;
	DirectX::XMStoreFloat4x4(&m, matrix);
	EffekseerMatrix result;
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.m[r][c] = m.m[r][c];
	return result;
}

} // namespace

EffekseerFeature::EffekseerFeature() = default;
EffekseerFeature::~EffekseerFeature() = default;

void EffekseerFeature::Initialize(const RenderFeatureInitContext& context){
	m_context = context.context;
	m_graphics = m_context ? m_context->graphics : nullptr;
}

void EffekseerFeature::Finalize(){
	m_graphics = nullptr;
	m_context = nullptr;
}

bool EffekseerFeature::IsEnabled(const RenderFrameView&) const {
	RenderEffectSystem* effects = m_graphics ? m_graphics->GetEffectSystem() : nullptr;
	return effects && effects->HasInstances();
}

void EffekseerFeature::PublishCounters(uint64_t frame, const EffekseerDrawStats& stats){
	if(frame != m_counterFrame){
		m_counterFrame = frame;
		m_frameDrawCalls = 0;
		m_frameDrawn = 0;
		m_frameCulled = 0;
		m_frameAllocations = 0;
		m_frameCpuMs = 0.0;
	}
	m_frameDrawCalls += stats.drawCalls;
	m_frameDrawn += stats.drawnHandles;
	m_frameCulled += stats.culledHandles;
	m_frameAllocations += stats.allocations;
	m_frameCpuMs += stats.cpuMs;
	// 同じFrameの最後のViewで合計になる。
	diagnostics::SetPerfCounter("effekseer.drawCalls", m_frameDrawCalls);
	diagnostics::SetPerfCounter("effekseer.drawnHandles", m_frameDrawn);
	diagnostics::SetPerfCounter("effekseer.culledHandles", m_frameCulled);
	diagnostics::SetPerfCounter("effekseer.cpuDrawMs", m_frameCpuMs);
	diagnostics::SetPerfCounter("effekseer.drawAllocs", m_frameAllocations);
}

void EffekseerFeature::AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view){
	if(stage != RenderStage::AfterForward || !view.passContext || !m_graphics) return;
	RenderEffectSystem* effects = m_graphics->GetEffectSystem();
	if(!effects || !effects->HasInstances()) return;

	const FrameResourceHandle color = view.Get(FrameResource::SceneColor);
	const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
	if(!color || !depth) return;

	const FrameResourceHandle depthCopy = graph.CreateTexture("Effekseer.SceneDepth",
		RHI::FrameResourceDesc::Depth(view.width, view.height, RHI::Format::D32_Float));
	const FrameResourceHandle background = graph.CreateTexture("Effekseer.Background",
		RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float));
	graph.AddCopyPass("Effekseer.CopyDepth", depth, depthCopy);
	graph.AddCopyPass("Effekseer.CopyBackground", color, background);

	EffekseerViewDraw draw;
	draw.view = ToMatrix(view.passContext->viewMatrix);
	draw.projection = ToMatrix(view.unjitteredProjection);   // TAA Jitterを掛けない
	draw.cameraPosition = {view.passContext->CameraPosition.x, view.passContext->CameraPosition.y, view.passContext->CameraPosition.z};
	draw.width = view.width;
	draw.height = view.height;
	draw.linearColor = SceneLookRuntime::Instance().Active();
	const uint64_t frame = view.frameIndex;

	graph.AddPass("Effekseer.Draw",
		[&](RenderFramePassBuilder& builder){
			builder.ReadTexture(depthCopy);
			builder.ReadTexture(background);
			builder.WriteRenderTarget(color);
			builder.WriteDepth(depth);
		},
		[this, effects, draw, color, depth, depthCopy, background, frame](RenderFramePassContext& pass) mutable {
			pass.SetRenderTarget(color, depth);
			EffekseerDrawStats stats;
			if(effects->Kind() == EffekseerRendererKind::RHI){
				// Frame Graph の RHI Bridge（D3D11 状態の退避・復元と Submit は Frame Graph 側）。
				draw.depthView = pass.RHIShaderView(depthCopy);
				draw.backgroundView = pass.RHIShaderView(background);
				stats = effects->RecordView(draw);
				if(effects->HasRecordedDraws()){
					if(RHI::IRHICommandList* list = pass.BeginRHI()){
						effects->SubmitUploads(*list);
						effects->SubmitDraws(*list);
						pass.EndRHI();
					}
				}
			} else{
				// DX11 Fallback（EffekseerRendererDX11 が自分で状態を退避・復元する）
				draw.nativeDepth = pass.SRV(depthCopy);
				draw.nativeBackground = pass.SRV(background);
				stats = effects->RecordView(draw);
			}
			PublishCounters(frame, stats);
		});
}

RENDER_FEATURE_REGISTER(EffekseerFeature);
