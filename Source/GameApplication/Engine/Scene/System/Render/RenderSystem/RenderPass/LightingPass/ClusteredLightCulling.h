// =======================================================================
//
// ClusteredLightCulling.h
//
// Per-view froxel light culling (D3D11). Owned by LightingPass; the Editor and
// Player views each have one. Build() runs once per view before the deferred
// lighting draws, and the result is bound for both the deferred and forward
// material shaders (b4 / t20-t22, see Shader/clusteredLightingDefine.h).
//
// =======================================================================
#pragma once

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"
#include "System/Render/Lighting/ClusteredLightingSettings.h"

struct SceneManagerContext;
struct PixelShaderData;
class GraphicsContext;

class ClusteredLightCulling {
public:
	struct Stats {
		std::uint32_t requestedMode = CLUSTER_MODE_GPU;
		std::uint32_t activeMode = CLUSTER_MODE_OFF;
		std::uint32_t lightCount = 0;
		std::uint32_t droppedLights = 0;        // over CLUSTER_LIGHT_MAX_COUNT
		std::uint32_t maxLightsPerCluster = 0;  // before the per-cluster cap
		std::uint32_t overflowClusters = 0;     // clusters over CLUSTER_MAX_LIGHTS_PER_CLUSTER
		std::uint32_t indexCount = 0;
		std::uint32_t droppedIndices = 0;
		bool countersValid = false;             // GPU counters lag a few frames
		std::uint64_t frame = 0;
		// Validation (GPU mode with settings.validate)
		bool validated = false;
		std::uint64_t validatedFrame = 0;
		std::uint32_t validationMismatchClusters = 0;
		std::uint32_t validationCpuIndexCount = 0;
	};

	bool Initialize(SceneManagerContext* context);

	// True after any view failed to create its culling resources (missing .cso,
	// device error). Light packing then stays on the legacy CbPerFrame path.
	static bool IsUnavailable() noexcept;
	void Finalize();

	// Uploads the lights, builds the grid for this view, and binds b4 / t20-t22
	// for pixel shaders. Lights are world-space; BoundsVS is filled here.
	void Build(
		ID3D11DeviceContext* deviceContext,
		const ClusteredLightingSettings& settings,
		const std::vector<CLUSTER_LIGHT>& lights,
		std::uint32_t droppedLights,
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& projection,
		const char* viewName
	);

	void BindForPixelShader(ID3D11DeviceContext* deviceContext) const;
	static void UnbindPixelShader(ID3D11DeviceContext* deviceContext);

	// Alpha-blended heatmap over the current render target. Expects the lighting
	// fullscreen VS and the GBuffer SRVs (t2 / t5) to be bound.
	void DrawHeatmap(
		ID3D11DeviceContext* deviceContext,
		GraphicsContext* graphicsContext,
		ID3D11RenderTargetView* target
	) const;

	const Stats& GetStats() const noexcept { return m_stats; }
	std::uint32_t ActiveMode() const noexcept { return m_stats.activeMode; }

private:
	bool CreateResources(ID3D11Device* device);
	void UploadLights(ID3D11DeviceContext* deviceContext, std::uint32_t count);
	void UploadConstants(ID3D11DeviceContext* deviceContext);
	void DispatchGpu(ID3D11DeviceContext* deviceContext);
	void UploadCpuGrid(ID3D11DeviceContext* deviceContext);
	void ReadBackGpuCounters(ID3D11DeviceContext* deviceContext);
	void ValidateGpuGrid(ID3D11DeviceContext* deviceContext);

	SceneManagerContext* m_context = nullptr;
	ID3D11Device* m_device = nullptr;

	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_cullingCS;
	std::shared_ptr<PixelShaderData> m_heatmapPS;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_heatmapBlend;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_heatmapDepth;

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_lightBuffer;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_lightSRV;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_gridBuffer;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_gridSRV;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_gridUAV;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_indexBuffer;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_indexSRV;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_indexUAV;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_statsBuffer;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_statsUAV;

	static constexpr std::size_t kStatsReadbackLatency = 3;
	std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>, kStatsReadbackLatency> m_statsStaging;
	std::array<bool, kStatsReadbackLatency> m_statsStagingPending{};
	std::size_t m_statsStagingCursor = 0;

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_validateGridStaging;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_validateIndexStaging;

	std::vector<CLUSTER_LIGHT> m_viewLights;
	CbClusteredLighting m_constants{};
	Stats m_stats{};
	bool m_resourcesReady = false;
};
