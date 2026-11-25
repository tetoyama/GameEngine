// =======================================================================
// GBufferExtension.h
//
// Builtin GBuffer PassへのRender Feature用Hook（Rendering_Roadmap.md §4.6）。
// FeatureはRenderFrameViewのBlackboardへ実装を置く:
//     view.SetBlackboard<IGBufferStaticBatchSubmitter>(submitter);   // BeforeGBuffer以前
// Builtin GBuffer Passは実行時にBlackboardから取得し、CPU StaticBatch Submissionの代わりに呼ぶ。
// Hook面は意図的に小さく保つ（GBuffer Shader / Velocity変更と独立に安定させるため）。
// =======================================================================
#pragma once

#include <cstdint>
#include <d3d11.h>

class RenderPacketFrameBuffer;
class StaticBatchPacketReplacementSet;
struct RenderPassContext;

// GBuffer Pass内でStaticBatch描画に使える状態（GBuffer Execute中のみ有効）。
struct GBufferStaticBatchSubmitContext {
	const RenderPassContext* pass = nullptr;
	const RenderPacketFrameBuffer* packets = nullptr;
	// 置換したPacket（StaticBatchで描いたGroupの元Packet）を登録する。登録分は通常Packet描画から除外される。
	StaticBatchPacketReplacementSet* replacements = nullptr;
	ID3D11DeviceContext* context = nullptr;
	// GBuffer MRT（Albedo..Param + Velocity(任意)）とDepth。Submitter呼出時点でBind済み。
	ID3D11RenderTargetView* const* targets = nullptr;
	uint32_t targetCount = 0;
	ID3D11DepthStencilView* depth = nullptr;
	// 材質Stencil書込State。Stencil Refは GBufferMaterialStencilRef(shaderID) を使う。
	ID3D11DepthStencilState* materialStencilWriteState = nullptr;
};

class IGBufferStaticBatchSubmitter {
public:
	virtual ~IGBufferStaticBatchSubmitter() = default;
	// GBuffer Pass内、通常Packet描画の前に呼ばれる。
	// trueを返すとBuiltinのCPU StaticBatch Submissionを行わない（Feature側で描画済み）。
	// falseならCPU経路をそのまま実行する（Feature無効・資源未準備時のFallback）。
	// 呼出後、GBuffer PassはRegular PipelineとTarget / Stencil Stateを再Bindする。
	virtual bool SubmitStaticBatches(const GBufferStaticBatchSubmitContext& context) = 0;
};

// GBuffer Pass外（AfterGBuffer等のFeature Pass）でGBufferへ追加描画する時の材質Stencil Ref。
uint32_t GBufferMaterialStencilRef(uint64_t materialKey) noexcept;
