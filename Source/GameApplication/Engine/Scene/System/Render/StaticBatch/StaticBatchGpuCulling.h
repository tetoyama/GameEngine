// =======================================================================
//
// StaticBatchGpuCulling.h
//
// GPU-driven StaticBatch culling on D3D11 (compute + DrawIndexedInstancedIndirect).
//
//   StaticBatchGpuCullingSettings   : CPU/GPU toggle (EngineConfig + CLI + ImGui)
//   StaticBatchGpuCullingResources  : per-device shared buffers (source
//                                     instances, per-instance bounds, compacted
//                                     output, indirect args) + compute shaders.
//                                     Owned by StaticBatchUploadSystem.
//   StaticBatchHzb                  : hierarchical max-depth pyramid.
//   StaticBatchGpuCullCounterReadback: frame-latent counter readback.
//   StaticBatchGpuDrivenViewState   : per main-view (Player / Editor GBuffer)
//                                     visibility history, HZB and counters.
//
// The CPU path (StaticBatchVisibleInstanceBuffer + per-view upload) remains
// the fallback and is selected with StaticBatchGpuCullingSettings::gpuCulling.
// See Docs/Architecture/Rendering.md "GPU-driven StaticBatch".
//
// =======================================================================
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "System/Render/Lod/MeshLod.h"
#include "System/Render/StaticBatch/StaticBatchClusters.h"

class ConfigService;
class SceneManager;
class RenderPacketFrameBuffer;
class StaticBatchGeometryBindingCache;

// -----------------------------------------------------------------------
// Settings
// -----------------------------------------------------------------------
struct StaticBatchGpuCullingSettings {
	// false: existing CPU visible-instance compaction + per-view upload.
	bool gpuCulling = true;
	// Main view: two-phase HZB occlusion culling (frustum only when false).
	bool occlusionCulling = true;
	// Shadow views: GPU frustum culling per light view (never HZB).
	bool shadowGpuCulling = true;
	// 細かい Mesh を塊ごとに選んで描く (StaticBatchClusters.h)。`--mesh-clusters off` で切る。
	bool clusters = true;
	// Debug: HZB mip visualization in the StaticBatch telemetry window.
	bool visualizeHzb = false;
	int visualizeHzbMip = 0;
};

namespace StaticBatchGpuCullingConfig {

StaticBatchGpuCullingSettings& Settings() noexcept;

// Seeds the toggles once from EngineConfig.Graphics (StaticBatchGpuCulling /
// StaticBatchOcclusionCulling), then applies the command line override
// `--static-batch-culling cpu|gpu|gpu-frustum`. Safe to call every frame.
void EnsureInitialized(const ConfigService* config);

// Writes the current toggles back into EngineConfig (ImGui changes persist).
void StoreToConfig(ConfigService* config);

// `--static-batch-stats`: print per-view counters / CPU submit time to
// stderr periodically (used by automated perf runs).
bool StatsLoggingEnabled();

} // namespace StaticBatchGpuCullingConfig

// -----------------------------------------------------------------------
// Counters (read back with 2+ frames of latency)
// -----------------------------------------------------------------------
struct StaticBatchGpuCullCounters {
	std::uint32_t tested = 0;
	std::uint32_t frustumCulled = 0;
	std::uint32_t occlusionCulled = 0;
	std::uint32_t drawnPhase1 = 0;
	std::uint32_t drawnPhase2 = 0;
	std::uint64_t frameSerial = 0;
	bool valid = false;

	std::uint32_t Drawn() const noexcept { return drawnPhase1 + drawnPhase2; }
};

class StaticBatchGpuCullCounterReadback {
public:
	static constexpr std::uint32_t CounterCount = 8;
	static constexpr std::size_t RingSize = 3;

	bool Ensure(ID3D11Device* device);
	void Release() noexcept {
		m_uav.Reset();
		m_buffer.Reset();
		for(auto& staging : m_staging) staging.Reset();
		m_stagingPending.fill(false);
		m_latest = {};
	}
	void Clear(ID3D11DeviceContext* context);
	// Copies this frame's counters into the ring and resolves any older
	// copies that the GPU already finished (D3D11_MAP_FLAG_DO_NOT_WAIT).
	void Resolve(ID3D11DeviceContext* context, std::uint64_t frameSerial);

	ID3D11UnorderedAccessView* Uav() const noexcept { return m_uav.Get(); }
	const StaticBatchGpuCullCounters& Latest() const noexcept { return m_latest; }

private:
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_buffer;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_uav;
	std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>, RingSize> m_staging;
	std::array<std::uint64_t, RingSize> m_stagingFrame{};
	std::array<bool, RingSize> m_stagingPending{};
	std::size_t m_writeIndex = 0;
	StaticBatchGpuCullCounters m_latest;
};

// -----------------------------------------------------------------------
// HZB
// -----------------------------------------------------------------------
class StaticBatchHzb {
public:
	// Pyramid layout for a viewport: mip0 = ceil(viewport / 2) padded to
	// powers of two, full mip chain down to 1x1.
	static void ComputeLayout(
		std::uint32_t viewportWidth,
		std::uint32_t viewportHeight,
		std::uint32_t& mip0Width,
		std::uint32_t& mip0Height,
		std::uint32_t& mipCount
	) noexcept;
	// Uses an externally owned pyramid texture (frame graph
	// Persistent("GpuCulling.HZB")); per-mip views are rebuilt only when the
	// texture or viewport changes.
	bool Attach(
		ID3D11Device* device,
		ID3D11Texture2D* texture,
		std::uint32_t viewportWidth,
		std::uint32_t viewportHeight
	);
	void Release() noexcept;

	ID3D11ShaderResourceView* Srv() const noexcept { return m_srv.Get(); }
	std::uint32_t MipCount() const noexcept { return m_mipCount; }
	std::uint32_t Mip0Width() const noexcept { return m_mip0Width; }
	std::uint32_t Mip0Height() const noexcept { return m_mip0Height; }
	std::uint32_t ViewportWidth() const noexcept { return m_viewportWidth; }
	std::uint32_t ViewportHeight() const noexcept { return m_viewportHeight; }
	bool IsValid() const noexcept { return m_srv && m_mipCount > 0; }

	// Debug visualization output (RGBA8, HZB mip0 size).
	ID3D11ShaderResourceView* VisualizationSrv() const noexcept { return m_visualizeSrv.Get(); }

private:
	friend class StaticBatchGpuCullingResources;

	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;
	std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> m_mipSrvs;
	std::vector<Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>> m_mipUavs;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_visualizeTexture;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_visualizeSrv;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_visualizeUav;
	std::uint32_t m_viewportWidth = 0;
	std::uint32_t m_viewportHeight = 0;
	std::uint32_t m_mip0Width = 0;
	std::uint32_t m_mip0Height = 0;
	std::uint32_t m_mipCount = 0;
};

// -----------------------------------------------------------------------
// Shared per-device resources
// -----------------------------------------------------------------------
enum class StaticBatchGpuCullMode : std::uint32_t {
	FrustumOnly = 0,
	OcclusionPhase1 = 1,
	OcclusionPhase2 = 2
};

struct StaticBatchGpuCullDispatchDesc {
	StaticBatchGpuCullMode mode = StaticBatchGpuCullMode::FrustumOnly;
	// Plane = (normal.xyz, distance), identical to CullingFrustum.
	std::array<DirectX::XMFLOAT4, 6> frustumPlanes{};
	DirectX::XMFLOAT4X4 viewProjection{};
	// 0 = first args region, 1 = second args region (two-phase phase 2).
	std::uint32_t argsRegion = 0;
	ID3D11UnorderedAccessView* visibilityUav = nullptr;
	ID3D11UnorderedAccessView* countersUav = nullptr;
	const StaticBatchHzb* hzb = nullptr;
	// 塊の 1 回目の判定に使う、前の Frame の深度と、それを描いた時の行列。
	const StaticBatchHzb* previousHzb = nullptr;
	DirectX::XMFLOAT4X4 previousViewProjection{};
	// ISSUE-064: LOD 判定の視点 (Hard switch)。valid=false なら Level 0 / Preview Level。
	LodViewParams lod{};
	// これより小さいずれは、どこでも許す (World の長さ)。影の地図の画素より細かい形は要らない。
	float leastError = 0.0f;
};

struct StaticBatchGpuCullingTelemetry {
	std::uint64_t sourceRevision = 0;
	std::size_t instanceCount = 0;
	std::size_t groupCount = 0;
	std::size_t sourceUploadCount = 0;
	std::size_t boundsRefreshCount = 0;
	std::size_t unboundedInstanceCount = 0;
	std::size_t argsTemplateUploadCount = 0;
	std::size_t dispatchCount = 0;
	std::size_t indirectDrawCount = 0;
	bool shadersReady = false;
};

class StaticBatchGpuCullingResources {
public:
	bool EnsureShaders(ID3D11Device* device);
	// Inline: StaticBatchUploadSystem (header-only, used by smoke tests) calls it.
	void Release() noexcept {
		m_cullShader.Reset();
		m_hzbBuildShader.Reset();
		m_hzbVisualizeShader.Reset();
		m_cullConstants.Reset();
		m_smallConstants.Reset();
		m_sourceInstances.Reset();
		m_sourceInstancesSrv.Reset();
		m_cullData.Reset();
		m_cullDataSrv.Reset();
		m_outputInstances.Reset();
		m_outputInstancesUav.Reset();
		m_args.Reset();
		m_argsUav.Reset();
		m_argsTemplate.Reset();
		m_clusters.Release();
		m_shadowCounters.Release();
		m_shadowFrameGeneration = 0;
		m_shadowArmedGeneration = 0;
		m_shadowViewCount = 0;
		m_lastShadowViewCount = 0;
		m_device.Reset();
		m_cpuCullData.clear();
		m_groupIndexCounts.clear();
		m_groupLods.clear();
		m_groupFirstInstances.clear();
		m_sourceRevision = 0;
		m_instanceCount = 0;
		m_groupCount = 0;
		m_instanceCapacity = 0;
		m_groupCapacity = 0;
		m_boundsPending = false;
		m_shaderLoadFailed = false;
		m_telemetry = {};
	}

	// Mirrors the StaticBatch source (instances + per-instance world AABB from
	// CullingComponent) into GPU buffers when the source revision changes, and
	// refreshes the indirect args template when group geometry readiness
	// changes. Returns false when the GPU path can not run this frame.
	bool Synchronize(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		const RenderPacketFrameBuffer& frame,
		SceneManager& sceneManager,
		const StaticBatchGeometryBindingCache& geometry
	);

	// Copies the zero-instance args template over both args regions.
	void ResetArgs(ID3D11DeviceContext* context);
	void Dispatch(ID3D11DeviceContext* context, const StaticBatchGpuCullDispatchDesc& desc);
	void BuildHzb(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depthSrv, StaticBatchHzb& hzb);
	void VisualizeHzb(ID3D11DeviceContext* context, StaticBatchHzb& hzb, std::uint32_t mip);

	// Binds the compacted output as instance stream (slot 1) and issues
	// DrawIndexedInstancedIndirect for one source group in one args region.
	// Pipeline, vertex slot 0 and the index buffer must already be bound.
	void DrawGroupIndirect(ID3D11DeviceContext* context, std::size_t groupIndex, std::uint32_t argsRegion);
	void UnbindInstanceStream(ID3D11DeviceContext* context);

	std::uint64_t SourceRevision() const noexcept { return m_sourceRevision; }
	std::size_t InstanceCount() const noexcept { return m_instanceCount; }
	std::size_t GroupCount() const noexcept { return m_groupCount; }
	// True for groups whose geometry index count is known (args can draw).
	bool IsGroupDrawable(std::size_t groupIndex) const noexcept {
		return groupIndex < m_groupIndexCounts.size() && m_groupIndexCounts[groupIndex] != 0;
	}
	// 塊で描く Group。Instance が 1 つでも GPU の経路で描く。
	bool IsGroupClustered(std::size_t groupIndex) const noexcept { return m_clusters.HasGroup(groupIndex); }
	StaticBatchClusterResources& Clusters() noexcept { return m_clusters; }
	const StaticBatchGpuCullingTelemetry& Telemetry() const noexcept { return m_telemetry; }
	void ResetFrameTelemetry() noexcept {
		m_telemetry.dispatchCount = 0;
		m_telemetry.indirectDrawCount = 0;
	}

	ID3D11Device* Device() const noexcept { return m_device.Get(); }

	// Shadow GPU culling only runs in frames armed by the GpuCulling feature
	// (so the legacy frame path keeps the CPU shadow path).
	void ArmShadowFrame(std::uint64_t frameGeneration) noexcept { m_shadowArmedGeneration = frameGeneration; }
	bool IsShadowArmed(std::uint64_t frameGeneration) const noexcept {
		return frameGeneration != 0 && m_shadowArmedGeneration == frameGeneration;
	}

	// Shadow views accumulate into one counter set per frame (all lights,
	// Player + Editor). BeginShadowFrame copies the previous frame's totals
	// to the readback ring and clears when the frame generation changes.
	void BeginShadowFrame(ID3D11DeviceContext* context, std::uint64_t frameGeneration);
	StaticBatchGpuCullCounterReadback& ShadowCounters() noexcept { return m_shadowCounters; }
	const StaticBatchGpuCullCounterReadback& ShadowCounters() const noexcept { return m_shadowCounters; }
	std::size_t ShadowViewCount() const noexcept { return m_lastShadowViewCount; }
	void CountShadowView() noexcept { ++m_shadowViewCount; }

private:
	bool CreateSourceBuffers(ID3D11Device* device);
	bool RefreshBounds(const RenderPacketFrameBuffer& frame, SceneManager& sceneManager, const StaticBatchGeometryBindingCache& geometry);
	void UploadArgsTemplate(ID3D11DeviceContext* context);

	struct InstanceCullData {
		DirectX::XMFLOAT3 boundsMin{};
		std::uint32_t groupIndex = 0;
		DirectX::XMFLOAT3 boundsMax{};
		std::uint32_t flags = 0;
		// ISSUE-064: LOD Group Member の Hard switch 範囲 (StaticBatchCullCS.hlsl と同じ配置)。
		DirectX::XMFLOAT3 lodCenter{};
		float lodSize = 0.0f;
		float lodMinHeight = -1.0f;
		float lodMaxHeight = 3.0e38f;
		std::uint32_t lodInfo = 0;   // levelMask | levelCount << 8。0 = LOD Group に属さない
		std::uint32_t lodPad = 0;
		// 自動で減らした段 (MeshLod.h) ごとの、World の長さでのずれ。段が無ければ負。
		float meshErrors[MeshLodLevels] = {-1.0f, -1.0f, -1.0f};
		std::uint32_t meshPad = 0;
	};
	static_assert(sizeof(InstanceCullData) == 80);

	Microsoft::WRL::ComPtr<ID3D11Device> m_device;
	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_cullShader;
	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_hzbBuildShader;
	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_hzbVisualizeShader;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_cullConstants;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_smallConstants;

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_sourceInstances;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_sourceInstancesSrv;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_cullData;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_cullDataSrv;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_outputInstances;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_outputInstancesUav;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_args;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_argsUav;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_argsTemplate;

	std::vector<InstanceCullData> m_cpuCullData;
	std::vector<std::uint32_t> m_groupIndexCounts;
	std::vector<MeshLodTable> m_groupLods;
	std::vector<std::uint32_t> m_groupFirstInstances;
	std::uint64_t m_sourceRevision = 0;
	std::uint64_t m_lodRevision = 0;
	std::size_t m_instanceCount = 0;
	std::size_t m_groupCount = 0;
	std::size_t m_instanceCapacity = 0;
	std::size_t m_groupCapacity = 0;
	StaticBatchClusterResources m_clusters;
	StaticBatchGpuCullCounterReadback m_shadowCounters;
	std::uint64_t m_shadowFrameGeneration = 0;
	std::uint64_t m_shadowArmedGeneration = 0;
	std::size_t m_shadowViewCount = 0;
	std::size_t m_lastShadowViewCount = 0;
	bool m_boundsPending = false;
	bool m_shaderLoadFailed = false;
	StaticBatchGpuCullingTelemetry m_telemetry;
};

// -----------------------------------------------------------------------
// Per main view state (one per GBufferPass instance)
// -----------------------------------------------------------------------
class StaticBatchGpuDrivenViewState {
public:
	// Re-creates the visibility history ("visible last frame", initialized to
	// visible so the first frame draws everything in phase 1) on source change.
	bool EnsureVisibility(ID3D11Device* device, std::uint64_t sourceRevision, std::size_t instanceCount);
	void InvalidateHistory() noexcept { m_visibilityRevision = 0; }
	void Release() noexcept;

	ID3D11UnorderedAccessView* VisibilityUav() const noexcept { return m_visibilityUav.Get(); }
	StaticBatchHzb& Hzb() noexcept { return m_hzb; }
	const StaticBatchHzb& Hzb() const noexcept { return m_hzb; }
	StaticBatchGpuCullCounterReadback& Counters() noexcept { return m_counters; }
	const StaticBatchGpuCullCounterReadback& Counters() const noexcept { return m_counters; }

	// CPU submit cost of the last GPU-driven execution (dispatch + draws).
	double lastCpuSubmitMilliseconds = 0.0;
	// Hzb() の中身を描いた時の行列。次の Frame の 1 回目の判定で使う。
	DirectX::XMFLOAT4X4 hzbViewProjection{};
	bool hzbHistory = false;
	bool lastFrameUsedGpuPath = false;
	bool lastFrameUsedOcclusion = false;
	std::size_t lastIndirectDrawCount = 0;

private:
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_visibility;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_visibilityUav;
	std::uint64_t m_visibilityRevision = 0;
	std::size_t m_visibilityCount = 0;
	StaticBatchHzb m_hzb;
	StaticBatchGpuCullCounterReadback m_counters;
};

namespace StaticBatchGpuCulling {

// Builds dispatch planes/matrix from a row-vector view-projection matrix and
// the CullingFrustum (from RenderPacketViewCulling::BuildFrustum).
template<typename Frustum>
inline void FillView(
	StaticBatchGpuCullDispatchDesc& desc,
	const Frustum& frustum,
	const DirectX::XMMATRIX& viewProjection
){
	for(std::size_t index = 0; index < desc.frustumPlanes.size(); ++index){
		desc.frustumPlanes[index] = DirectX::XMFLOAT4(
			frustum.planes[index].normal.x,
			frustum.planes[index].normal.y,
			frustum.planes[index].normal.z,
			frustum.planes[index].distance
		);
	}
	DirectX::XMStoreFloat4x4(&desc.viewProjection, viewProjection);
}

} // namespace StaticBatchGpuCulling
