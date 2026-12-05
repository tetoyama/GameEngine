// =======================================================================
//
// EffekseerFeature.h
//
// Effekseer エフェクトの描画（Render Feature契約: Docs/Design/Rendering_Roadmap.md §4）。
// Player / Editor の両Viewで、AfterForward Stage の TemporalAA より後（Order 100）、
// Camera PostEffect Chain より前に描く。
//
//   Effekseer.CopyDepth       SceneDepth → Transient（Soft particle が読む。描画中は SceneDepth を DSV にするため）
//   Effekseer.CopyBackground  SceneColor → Transient（Distortion の背景）
//   Effekseer.Draw            SceneColor に加算 / 半透明合成。SceneDepth で深度テスト。
//
// TAA との関係: TAA Resolve の後に描くので、エフェクトは履歴に入らず Jitter もしない
// （投影は view.unjitteredProjection）。速度バッファにも書かない。粒子が速く動いても
// ゴースト / 尾引きが出ない代わりに、エフェクト自体は Temporal AA されない（柔らかいスプライトが主なので許容）。
// Bloom / Tonemap などの Post Effect はエフェクトにも掛かる。
//
// 実際の描画は RenderEffectSystem（RHI Renderer、`--effekseer-renderer dx11` で DX11 Fallback）。
// Feature は RHI と Frame Graph だけを使う: 資源は RenderFramePassContext::RHIShaderView、
// Command List と D3D11 状態の退避 / 復元は BeginRHI / EndRHI（Frame Graph 側の Glue）。
// Portable Player は同じ RenderEffectSystem を Source/Player/PlayerEffects.cpp から使う。
// 描画するエフェクトが無いFrameはPassを追加しない。
//
// =======================================================================
#pragma once

#include <cstdint>

#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"

class GraphicsContext;
class RenderEffectSystem;

class EffekseerFeature final : public IRenderFeature {
public:
	EffekseerFeature();
	~EffekseerFeature() override;

	const char* Name() const override { return "Effekseer"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::AfterForward); }
	// TemporalAA（Order 0）の Resolve より後。
	int Order(RenderStage) const override { return 100; }
	bool IsEnabled(const RenderFrameView& view) const override;

	void Initialize(const RenderFeatureInitContext& context) override;
	void Finalize() override;
	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override;

private:
	void PublishCounters(uint64_t frame, const struct EffekseerDrawStats& stats);

	SceneManagerContext* m_context = nullptr;
	GraphicsContext* m_graphics = nullptr;

	uint64_t m_counterFrame = ~0ull;
	uint32_t m_frameDrawCalls = 0;
	uint32_t m_frameDrawn = 0;
	uint32_t m_frameCulled = 0;
	uint32_t m_frameAllocations = 0;
	double m_frameCpuMs = 0.0;
};
