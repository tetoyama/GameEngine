// =======================================================================
// 
// GBufferPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"

#include <d3d11.h>
#include <functional>
#include <memory>
#include <vector>
#include <wrl/client.h>

#include "System/Render/RenderSystem/RenderPacket/StaticBatchGpuInstanceBuffer.h"
#include "System/Render/StaticBatch/StaticBatchGBufferSubmissionTelemetry.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"
#include "System/Render/StaticBatch/StaticBatchVisibleInstanceBuffer.h"

class IRenderable;
class RenderPacketFrameBuffer;
class StaticBatchPacketReplacementSet;
struct RenderTarget;

struct PixelShaderData;
struct VertexShaderData;

// ジオメトリバッファ (GBuffer) への書き込みパス
class GBufferPass : public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	const StaticBatchGBufferSubmissionTelemetry&
	GetStaticBatchTelemetry() const noexcept {
		return m_staticBatchTelemetry;
	}

	// GPU-driven StaticBatch state for this view (visibility history, HZB,
	// counters). Valid only while the GPU culling path is active.
	const StaticBatchGpuDrivenViewState& GetStaticBatchGpuView() const noexcept {
		return m_staticBatchGpuView;
	}
	// CPU time spent on StaticBatch selection + submission in the last
	// Execute (either path; excludes ordinary packets).
	double GetStaticBatchCpuMilliseconds() const noexcept {
		return m_staticBatchCpuMilliseconds;
	}

	// Renderables
	std::vector<IRenderable*> renderables;

	std::shared_ptr<PixelShaderData> m_GBufferPixelShader;
	std::shared_ptr<VertexShaderData> m_GBufferVertexShader;

	// GBuffer targets
	std::vector<RenderTarget*> pRenderTargets;
	RenderTarget* pDepthTarget = nullptr;

	ID3D11SamplerState* sampler = nullptr;

private:
	// GPU-driven StaticBatch (compute culling + indirect draws). Returns
	// false when the GPU path is disabled or unavailable; the caller then
	// runs the CPU path. When it returns true it has also drawn the
	// ordinary packets through drawOrdinaryPackets.
	bool ExecuteGpuDrivenStaticBatch(
		const RenderPassContext& passContext,
		const RenderPacketFrameBuffer& packetBuffer,
		StaticBatchPacketReplacementSet& replacements,
		const std::function<void()>& restoreOrdinaryState,
		const std::function<void()>& drawOrdinaryPackets
	);

	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_materialStencilWriteState;
	StaticBatchVisibleInstanceBuffer m_staticBatchVisibleInstances;
	StaticBatchGpuInstanceBuffer m_staticBatchVisibleGpuInstances;
	StaticBatchGBufferSubmissionTelemetry m_staticBatchTelemetry;
	StaticBatchGpuDrivenViewState m_staticBatchGpuView;
	double m_staticBatchCpuMilliseconds = 0.0;
	double m_statsCpuAccumulator = 0.0;
	std::uint64_t m_statsFrameCount = 0;
};
