// =======================================================================
//
// StaticBatchGpuDrivenView.h
//
// Per-view (Player / Editor) GPU-driven StaticBatch frame, owned by the
// GpuCulling render feature and handed to the builtin GBuffer pass through
// the view blackboard as IGBufferStaticBatchSubmitter
// (RenderPass/GBuffer/GBufferExtension.h).
//
//   Begin()                 BeforeGBuffer  GpuCulling.Cull: sync, phase-1 CS
//   SubmitStaticBatches()   inside GBuffer phase-1 indirect draws
//   BuildHzb()              AfterGBuffer   GpuCulling.HZB
//   Phase2()                AfterGBuffer   GpuCulling.Phase2: HZB CS + draws
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <d3d11.h>

#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferExtension.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"
#include "System/Render/StaticBatch/StaticBatchModelPacketMaterial.h"

class GBufferPass;
class RenderSystem;
class StaticBatchD3D11GeometryBinding;
class StaticBatchUploadSystem;
struct SceneManagerContext;
namespace RHI { class IRHIDevice; }

struct StaticBatchGpuDrivenFrameStats {
	std::size_t submittedGroupCount = 0;
	std::size_t submittedInstanceCount = 0;
	std::size_t eligibleGroupCount = 0;
};

class StaticBatchGpuDrivenView final : public IGBufferStaticBatchSubmitter {
public:
	StaticBatchGpuDrivenView(
		std::string name,
		SceneManagerContext* context,
		RenderSystem* renderSystem,
		GBufferPass* gBuffer
	);

	void Begin(const RenderPassContext& passContext);
	bool SubmitStaticBatches(const GBufferStaticBatchSubmitContext& context) override;
	void BuildHzb(
		ID3D11ShaderResourceView* depthSrv,
		ID3D11Texture2D* hzbTexture,
		std::uint32_t viewWidth,
		std::uint32_t viewHeight
	);
	// Targets: GBuffer Albedo..Param (+ Velocity), SceneDepth DSV.
	void Phase2(
		ID3D11RenderTargetView* const* targets,
		std::uint32_t targetCount,
		ID3D11DepthStencilView* depth
	);
	void Release() noexcept;
	// Pass objects can be recreated (device reset, editor view rebuild).
	void Rebind(SceneManagerContext* context, RenderSystem* renderSystem, GBufferPass* gBuffer) noexcept {
		m_context = context;
		m_renderSystem = renderSystem;
		m_gBuffer = gBuffer;
	}

	const std::string& Name() const noexcept { return m_name; }
	const StaticBatchGpuDrivenViewState& State() const noexcept { return m_state; }
	const StaticBatchGpuDrivenFrameStats& Stats() const noexcept { return m_stats; }
	bool IsArmed() const noexcept { return m_frame.armed; }

private:
	struct DrawEntry {
		std::size_t groupIndex = 0;
		std::uint32_t sceneContextID = 0;
		const StaticBatchD3D11GeometryBinding* geometry = nullptr;
		StaticBatchModelMaterialState material;
	};
	struct Frame {
		bool armed = false;
		bool occlusion = false;
		bool hzbBuilt = false;
		std::uint64_t generation = 0;
		double cpuMilliseconds = 0.0;
		StaticBatchUploadSystem* uploadSystem = nullptr;
		RHI::IRHIDevice* rhiDevice = nullptr;
		StaticBatchGpuCullDispatchDesc dispatch;
		std::vector<DrawEntry> draws;
	};

	void DrawRegion(
		std::uint32_t region,
		ID3D11RenderTargetView* const* targets,
		std::uint32_t targetCount,
		ID3D11DepthStencilView* depth,
		ID3D11DepthStencilState* stencilState
	);
	void RestoreGBufferPipeline(ID3D11DeviceContext* context);
	void Finish();
	void LogStats();

	std::string m_name;
	SceneManagerContext* m_context = nullptr;
	RenderSystem* m_renderSystem = nullptr;
	GBufferPass* m_gBuffer = nullptr;
	Frame m_frame;
	StaticBatchGpuDrivenViewState m_state;
	StaticBatchGpuDrivenFrameStats m_stats;
	double m_statsCpuAccumulator = 0.0;
	std::uint64_t m_statsFrameCount = 0;
};

namespace StaticBatchGpuDriven {

// Views live for the process (feature-owned, one per view name); the
// telemetry UI looks them up by name.
StaticBatchGpuDrivenView* AcquireView(
	const std::string& name,
	SceneManagerContext* context,
	RenderSystem* renderSystem,
	GBufferPass* gBuffer
);
const StaticBatchGpuDrivenView* FindView(const std::string& name) noexcept;
void ReleaseViews() noexcept;

} // namespace StaticBatchGpuDriven
