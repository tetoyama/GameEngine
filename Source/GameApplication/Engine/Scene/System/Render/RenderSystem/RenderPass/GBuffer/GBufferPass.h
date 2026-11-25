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
#include "System/Render/StaticBatch/StaticBatchModelPacketMaterial.h"
#include "System/Render/StaticBatch/StaticBatchVisibleInstanceBuffer.h"

class IRenderable;
class RenderPacketFrameBuffer;
class StaticBatchD3D11GeometryBinding;
class StaticBatchUploadSystem;
namespace RHI { class IRHIDevice; }
class StaticBatchPacketReplacementSet;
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
	// Frame GraphのVelocity Transient（RG16F）。設定されていればExecuteで0クリアし、
	// SV_Target6(kGBufferVelocitySlot)としてBindする。Legacy経路ではnullptr（Bindしない）。
	ID3D11RenderTargetView* velocityRtv = nullptr;

	ID3D11SamplerState* sampler = nullptr;

	// --- GPU-driven StaticBatch, called by Features/GpuCulling -------------
	// BeforeGBuffer: sync GPU source, phase-1 cull dispatch, arm this view.
	void BeginGpuDrivenStaticBatch(const RenderPassContext& context);
	// AfterGBuffer: build the HZB (graph Persistent texture) from depth.
	void BuildGpuDrivenHzb(
		ID3D11ShaderResourceView* depthSrv,
		ID3D11Texture2D* hzbTexture,
		std::uint32_t viewWidth,
		std::uint32_t viewHeight
	);
	// AfterGBuffer: phase-2 HZB cull + indirect draws into the GBuffer.
	void ExecuteGpuDrivenPhase2();

private:
	struct GpuDrawEntry {
		std::size_t groupIndex = 0;
		std::uint32_t sceneContextID = 0;
		const StaticBatchD3D11GeometryBinding* geometry = nullptr;
		StaticBatchModelMaterialState material;
	};
	struct GpuDrivenFrame {
		bool armed = false;
		bool occlusion = false;
		bool hzbBuilt = false;
		std::uint64_t generation = 0;
		double cpuMilliseconds = 0.0;
		StaticBatchUploadSystem* uploadSystem = nullptr;
		RHI::IRHIDevice* rhiDevice = nullptr;
		StaticBatchGpuCullDispatchDesc dispatch;
		std::vector<GpuDrawEntry> draws;
	};

	bool DrawGpuDrivenPhase1(
		const RenderPassContext& passContext,
		const RenderPacketFrameBuffer& packetBuffer,
		StaticBatchPacketReplacementSet& replacements
	);
	bool DrawGpuDrivenRegion(std::uint32_t region);
	void FinishGpuDrivenFrame();

	GpuDrivenFrame m_gpuFrame;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_materialStencilWriteState;
	StaticBatchVisibleInstanceBuffer m_staticBatchVisibleInstances;
	StaticBatchGpuInstanceBuffer m_staticBatchVisibleGpuInstances;
	StaticBatchGBufferSubmissionTelemetry m_staticBatchTelemetry;
	StaticBatchGpuDrivenViewState m_staticBatchGpuView;
	double m_staticBatchCpuMilliseconds = 0.0;
	double m_statsCpuAccumulator = 0.0;
	std::uint64_t m_statsFrameCount = 0;
};
