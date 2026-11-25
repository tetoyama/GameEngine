// =======================================================================
// 
// GBufferPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"

#include <d3d11.h>
#include <memory>
#include <vector>
#include <wrl/client.h>

#include "System/Render/RenderSystem/RenderPacket/StaticBatchGpuInstanceBuffer.h"
#include "System/Render/StaticBatch/StaticBatchGBufferSubmissionTelemetry.h"
#include "System/Render/StaticBatch/StaticBatchVisibleInstanceBuffer.h"

class IRenderable;
class IGBufferStaticBatchSubmitter;
struct RenderTarget;

struct PixelShaderData;
struct VertexShaderData;

// ジオメトリバッファ (GBuffer) への書き込みパス
// Velocity MRTのSlot（SV_Target6）。HLSL側の定義はVelocityを書くShaderの所有者が追加する
// （Shader/commonDefine.hはRuntime Shader Cacheのキーなので、変更はShader変更と同時に行う）。
inline constexpr unsigned kGBufferVelocitySlot = 6;

class GBufferPass : public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	const StaticBatchGBufferSubmissionTelemetry&
	GetStaticBatchTelemetry() const noexcept {
		return m_staticBatchTelemetry;
	}

	// Renderables
	std::vector<IRenderable*> renderables;

	std::shared_ptr<PixelShaderData> m_GBufferPixelShader;
	std::shared_ptr<VertexShaderData> m_GBufferVertexShader;

	// GBuffer targets
	std::vector<RenderTarget*> pRenderTargets;
	RenderTarget* pDepthTarget = nullptr;
	// Frame GraphのVelocity Transient（RG16F）。設定されていればExecuteで0クリアし、
	// SV_Target6(kGBufferVelocitySlot)としてBindする。Legacy経路ではnullptr（Bindしない）。
	ID3D11RenderTargetView* velocityRtv = nullptr;
	// Render Feature Hook（GBufferExtension.h）。Frame GraphがView Blackboardの
	// IGBufferStaticBatchSubmitterをExecute中だけ設定する。Legacy経路ではnullptr。
	IGBufferStaticBatchSubmitter* staticBatchSubmitter = nullptr;
	// GBuffer Pass外のFeature Pass（AfterGBuffer等）がGBufferへ追加描画するための材質Stencil State。
	ID3D11DepthStencilState* MaterialStencilWriteState() const noexcept {
		return m_materialStencilWriteState.Get();
	}

	ID3D11SamplerState* sampler = nullptr;

private:
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_materialStencilWriteState;
	StaticBatchVisibleInstanceBuffer m_staticBatchVisibleInstances;
	StaticBatchGpuInstanceBuffer m_staticBatchVisibleGpuInstances;
	StaticBatchGBufferSubmissionTelemetry m_staticBatchTelemetry;
};
