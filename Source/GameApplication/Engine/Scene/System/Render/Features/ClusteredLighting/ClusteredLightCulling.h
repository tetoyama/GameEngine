// =======================================================================
//
// ClusteredLightCulling.h
//
// Per-view froxel light culling (D3D11), driven by ClusteredLightingFeature.
// The light / grid / index / stats buffers belong to the frame graph
// (transient); this class owns only immutable state (compute shader, the b4
// constant buffer) and CPU readback staging.
//
// =======================================================================
#pragma once

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"
#include "System/Render/Lighting/ClusteredLightingSettings.h"

class ClusteredLightCulling {
public:
	// Views of the frame-graph buffers for this frame.
	struct Buffers {
		ID3D11Buffer* lights = nullptr;               // StructuredBuffer<CLUSTER_LIGHT>
		ID3D11ShaderResourceView* lightsSRV = nullptr;
		ID3D11Buffer* grid = nullptr;                 // StructuredBuffer<uint2>
		ID3D11UnorderedAccessView* gridUAV = nullptr;
		ID3D11Buffer* indices = nullptr;              // StructuredBuffer<uint>
		ID3D11UnorderedAccessView* indicesUAV = nullptr;
		ID3D11Buffer* stats = nullptr;                // Buffer<uint> (R32_UINT), CLUSTER_STAT_COUNT
		ID3D11UnorderedAccessView* statsUAV = nullptr;
	};

	bool Initialize(ID3D11Device* device);
	void Finalize();
	bool IsReady() const noexcept { return m_ready; }

	// CPU part: picks the effective mode, fills the constants and view-space bounds.
	void Prepare(
		const ClusteredLightingSettings& settings,
		const std::vector<CLUSTER_LIGHT>& lights,
		std::uint32_t droppedLights,
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& projection
	);

	// Uploads lights + constants (and the CPU grid in CPU mode), binds b4 for pixel shaders.
	void Upload(ID3D11DeviceContext* context, const Buffers& buffers);

	// GPU mode: builds the grid with the compute shader, reads counters back,
	// optionally validates against the CPU reference (stall).
	void Dispatch(ID3D11DeviceContext* context, const Buffers& buffers, bool validate);

	void LogStats(const char* viewName) const;

	ID3D11Buffer* ConstantBuffer() const noexcept { return m_constantBuffer.Get(); }
	std::uint32_t ActiveMode() const noexcept { return m_stats.activeMode; }
	const ClusteredLightingStats& GetStats() const noexcept { return m_stats; }

private:
	void ReadBackGpuCounters(ID3D11DeviceContext* context, ID3D11Buffer* stats);
	void ValidateGpuGrid(ID3D11DeviceContext* context, const Buffers& buffers);

	ID3D11Device* m_device = nullptr;
	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_cullingCS;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;

	static constexpr std::size_t kStatsReadbackLatency = 3;
	std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>, kStatsReadbackLatency> m_statsStaging;
	std::array<bool, kStatsReadbackLatency> m_statsStagingPending{};
	std::size_t m_statsStagingCursor = 0;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_validateGridStaging;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_validateIndexStaging;

	std::vector<CLUSTER_LIGHT> m_viewLights;
	CbClusteredLighting m_constants{};
	ClusteredLightingStats m_stats{};
	bool m_ready = false;
};
