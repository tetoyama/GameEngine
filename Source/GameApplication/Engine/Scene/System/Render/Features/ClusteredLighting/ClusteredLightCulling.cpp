// =======================================================================
//
// ClusteredLightCulling.cpp
//
// =======================================================================
#include "ClusteredLightCulling.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "Project/ProjectAssetPaths.h"
#include "System/Render/Lighting/ClusteredLightGrid.h"

#pragma comment(lib, "d3dcompiler.lib")

namespace {

bool CreateStagingCopy(
	ID3D11Device* device,
	ID3D11Buffer* source,
	Microsoft::WRL::ComPtr<ID3D11Buffer>& staging
){
	if(!device || !source) return false;
	D3D11_BUFFER_DESC desc{};
	source->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	// Raw views need SRV/UAV binding; a staging copy only needs the same size.
	desc.MiscFlags &= ~static_cast<UINT>(D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
	return SUCCEEDED(device->CreateBuffer(&desc, nullptr, staging.ReleaseAndGetAddressOf()));
}

bool SameByteWidth(ID3D11Buffer* a, ID3D11Buffer* b){
	if(!a || !b) return false;
	D3D11_BUFFER_DESC da{};
	D3D11_BUFFER_DESC db{};
	a->GetDesc(&da);
	b->GetDesc(&db);
	return da.ByteWidth == db.ByteWidth;
}

} // namespace

bool ClusteredLightCulling::Initialize(ID3D11Device* device){
	m_device = device;
	m_ready = false;
	if(!device) return false;

	ID3DBlob* csBlob = nullptr;
	HRESULT hr = D3DReadFileToBlob(
		project::ResolveAssetFsPath("Asset/Shader/ClusteredLightCullingCS.cso").c_str(),
		&csBlob
	);
	if(FAILED(hr) || !csBlob){
		std::fprintf(stderr, "[ClusteredLighting] Failed to load ClusteredLightCullingCS.cso; feature disabled.\n");
		std::fflush(stderr);
		return false;
	}
	hr = device->CreateComputeShader(
		csBlob->GetBufferPointer(),
		csBlob->GetBufferSize(),
		nullptr,
		m_cullingCS.ReleaseAndGetAddressOf()
	);
	csBlob->Release();
	if(FAILED(hr)) return false;

	D3D11_BUFFER_DESC cbDesc{};
	cbDesc.ByteWidth = sizeof(CbClusteredLighting);
	cbDesc.Usage = D3D11_USAGE_DYNAMIC;
	cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	if(FAILED(device->CreateBuffer(&cbDesc, nullptr, m_constantBuffer.ReleaseAndGetAddressOf()))){
		return false;
	}

	m_viewLights.reserve(CLUSTER_LIGHT_MAX_COUNT);
	m_ready = true;
	return true;
}

void ClusteredLightCulling::Finalize(){
	m_cullingCS.Reset();
	m_constantBuffer.Reset();
	for(auto& staging : m_statsStaging){
		staging.Reset();
	}
	m_statsStagingPending = {};
	m_validateGridStaging.Reset();
	m_validateIndexStaging.Reset();
	m_ready = false;
	m_device = nullptr;
}

void ClusteredLightCulling::Prepare(
	const ClusteredLightingSettings& settings,
	const std::vector<CLUSTER_LIGHT>& lights,
	std::uint32_t droppedLights,
	const DirectX::XMMATRIX& view,
	const DirectX::XMMATRIX& projection
){
	++m_stats.frame;
	m_stats.requestedMode = settings.mode;
	m_stats.droppedLights = droppedLights;

	const std::uint32_t lightCount = static_cast<std::uint32_t>(
		(std::min)(lights.size(), static_cast<std::size_t>(CLUSTER_LIGHT_MAX_COUNT))
	);
	ClusteredLightGrid::ViewParams params = ClusteredLightGrid::MakeViewParams(
		view,
		projection,
		settings.mode,
		lightCount,
		settings.heatmapMaxLights
	);

	std::uint32_t mode = settings.mode;
	// The froxel math assumes a perspective projection.
	if(!params.perspective && mode != CLUSTER_MODE_BRUTE_FORCE){
		mode = CLUSTER_MODE_BRUTE_FORCE;
	}
	// Few lights: skip the grid. Validation still runs the GPU path so it can compare.
	if(!settings.validate && mode != CLUSTER_MODE_BRUTE_FORCE &&
		lightCount <= CLUSTER_BRUTE_FORCE_MAX_LIGHTS){
		mode = CLUSTER_MODE_BRUTE_FORCE;
	}
	if(lightCount == 0 || !m_ready){
		// Nothing was moved out of CbPerFrame (or nothing can be shaded): legacy loop only.
		mode = CLUSTER_MODE_OFF;
	}
	params.constants.ClusterMode = mode;
	m_constants = params.constants;
	m_stats.activeMode = mode;
	m_stats.lightCount = lightCount;

	m_viewLights.assign(lights.begin(), lights.begin() + lightCount);
	for(CLUSTER_LIGHT& light : m_viewLights){
		ClusteredLightGrid::ComputeViewBounds(light, view);
	}

	if(mode == CLUSTER_MODE_BRUTE_FORCE || mode == CLUSTER_MODE_OFF){
		m_stats.maxLightsPerCluster = lightCount;
		m_stats.overflowClusters = 0;
		m_stats.indexCount = 0;
		m_stats.droppedIndices = 0;
		m_stats.countersValid = true;
	}
}

void ClusteredLightCulling::Upload(ID3D11DeviceContext* context, const Buffers& buffers){
	if(!m_ready || !context) return;

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context->Map(m_constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))){
		std::memcpy(mapped.pData, &m_constants, sizeof(m_constants));
		context->Unmap(m_constantBuffer.Get(), 0);
	}
	// b4 stays bound through Deferred Lighting and Forward (ShadowMapPass clears it
	// on frames without clustered lighting).
	ID3D11Buffer* cb = m_constantBuffer.Get();
	context->PSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &cb);

	if(m_stats.activeMode == CLUSTER_MODE_OFF) return;

	if(buffers.lights && !m_viewLights.empty()){
		D3D11_BOX box{};
		box.right = static_cast<UINT>(m_viewLights.size() * sizeof(CLUSTER_LIGHT));
		box.bottom = 1;
		box.back = 1;
		context->UpdateSubresource(buffers.lights, 0, &box, m_viewLights.data(), 0, 0);
	}

	if(m_stats.activeMode == CLUSTER_MODE_CPU && buffers.grid && buffers.indices){
		ClusteredLightGrid::CpuGrid grid;
		ClusteredLightGrid::BuildCpu(m_constants, m_viewLights, grid);
		context->UpdateSubresource(buffers.grid, 0, nullptr, grid.ranges.data(), 0, 0);
		if(!grid.indices.empty()){
			D3D11_BOX box{};
			box.right = static_cast<UINT>(grid.indices.size() * sizeof(std::uint32_t));
			box.bottom = 1;
			box.back = 1;
			context->UpdateSubresource(buffers.indices, 0, &box, grid.indices.data(), 0, 0);
		}
		m_stats.maxLightsPerCluster = grid.stats.maxLightsPerCluster;
		m_stats.overflowClusters = grid.stats.overflowClusters;
		m_stats.indexCount = grid.stats.indexCount;
		m_stats.droppedIndices = grid.stats.droppedIndices;
		m_stats.countersValid = true;
	}
}

void ClusteredLightCulling::Dispatch(
	ID3D11DeviceContext* context,
	const Buffers& buffers,
	bool validate
){
	if(!m_ready || !context || m_stats.activeMode != CLUSTER_MODE_GPU) return;
	if(!buffers.lightsSRV || !buffers.gridUAV || !buffers.indicesUAV || !buffers.statsUAV) return;

	const UINT zero[4] = {0, 0, 0, 0};
	context->ClearUnorderedAccessViewUint(buffers.statsUAV, zero);

	ID3D11Buffer* cb = m_constantBuffer.Get();
	ID3D11ShaderResourceView* srv = buffers.lightsSRV;
	ID3D11UnorderedAccessView* uavs[3] = {buffers.gridUAV, buffers.indicesUAV, buffers.statsUAV};
	context->CSSetShader(m_cullingCS.Get(), nullptr, 0);
	context->CSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &cb);
	context->CSSetShaderResources(0, 1, &srv);
	context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);

	context->Dispatch(1, 1, CLUSTER_GRID_Z / CLUSTER_THREADS_Z);

	ID3D11UnorderedAccessView* nullUavs[3] = {};
	ID3D11ShaderResourceView* nullSrv = nullptr;
	ID3D11Buffer* nullCb = nullptr;
	context->CSSetUnorderedAccessViews(0, 3, nullUavs, nullptr);
	context->CSSetShaderResources(0, 1, &nullSrv);
	context->CSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &nullCb);
	context->CSSetShader(nullptr, nullptr, 0);

	ReadBackGpuCounters(context, buffers.stats);
	if(validate && (m_stats.frame % 60u) == 1u){
		ValidateGpuGrid(context, buffers);
	}
}

void ClusteredLightCulling::ReadBackGpuCounters(ID3D11DeviceContext* context, ID3D11Buffer* stats){
	if(!stats) return;
	// Copy this frame's counters, read the oldest copy without stalling.
	const std::size_t writeSlot = m_statsStagingCursor;
	if(!SameByteWidth(m_statsStaging[writeSlot].Get(), stats) &&
		!CreateStagingCopy(m_device, stats, m_statsStaging[writeSlot])){
		return;
	}
	context->CopyResource(m_statsStaging[writeSlot].Get(), stats);
	m_statsStagingPending[writeSlot] = true;
	m_statsStagingCursor = (m_statsStagingCursor + 1) % kStatsReadbackLatency;

	const std::size_t readSlot = m_statsStagingCursor;
	if(!m_statsStagingPending[readSlot] || !m_statsStaging[readSlot]) return;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr = context->Map(
		m_statsStaging[readSlot].Get(),
		0,
		D3D11_MAP_READ,
		D3D11_MAP_FLAG_DO_NOT_WAIT,
		&mapped
	);
	if(hr == DXGI_ERROR_WAS_STILL_DRAWING || FAILED(hr)) return;
	const std::uint32_t* values = static_cast<const std::uint32_t*>(mapped.pData);
	m_stats.maxLightsPerCluster = values[CLUSTER_STAT_MAX_LIGHTS];
	m_stats.overflowClusters = values[CLUSTER_STAT_OVERFLOW_CLUSTERS];
	m_stats.indexCount = (std::min)(
		values[CLUSTER_STAT_INDEX_COUNT],
		static_cast<std::uint32_t>(CLUSTER_INDEX_CAPACITY)
	);
	m_stats.droppedIndices = values[CLUSTER_STAT_DROPPED_INDICES];
	m_stats.countersValid = true;
	context->Unmap(m_statsStaging[readSlot].Get(), 0);
	m_statsStagingPending[readSlot] = false;
}

void ClusteredLightCulling::ValidateGpuGrid(ID3D11DeviceContext* context, const Buffers& buffers){
	if(!buffers.grid || !buffers.indices) return;
	if(!SameByteWidth(m_validateGridStaging.Get(), buffers.grid) &&
		!CreateStagingCopy(m_device, buffers.grid, m_validateGridStaging)){
		return;
	}
	if(!SameByteWidth(m_validateIndexStaging.Get(), buffers.indices) &&
		!CreateStagingCopy(m_device, buffers.indices, m_validateIndexStaging)){
		return;
	}
	context->CopyResource(m_validateGridStaging.Get(), buffers.grid);
	context->CopyResource(m_validateIndexStaging.Get(), buffers.indices);

	ClusteredLightGrid::CpuGrid reference;
	ClusteredLightGrid::BuildCpu(m_constants, m_viewLights, reference);

	D3D11_MAPPED_SUBRESOURCE gridMapped{};
	D3D11_MAPPED_SUBRESOURCE indexMapped{};
	if(FAILED(context->Map(m_validateGridStaging.Get(), 0, D3D11_MAP_READ, 0, &gridMapped))){
		return;
	}
	if(FAILED(context->Map(m_validateIndexStaging.Get(), 0, D3D11_MAP_READ, 0, &indexMapped))){
		context->Unmap(m_validateGridStaging.Get(), 0);
		return;
	}
	const auto* gpuRanges = static_cast<const DirectX::XMUINT2*>(gridMapped.pData);
	const auto* gpuIndices = static_cast<const std::uint32_t*>(indexMapped.pData);

	// Offsets differ (atomic order); compare each cluster's ordered light list.
	std::uint32_t mismatches = 0;
	for(std::uint32_t cluster = 0; cluster < CLUSTER_COUNT; ++cluster){
		const DirectX::XMUINT2 gpu = gpuRanges[cluster];
		const DirectX::XMUINT2 cpu = reference.ranges[cluster];
		bool same = gpu.y == cpu.y && gpu.x + gpu.y <= CLUSTER_INDEX_CAPACITY;
		for(std::uint32_t i = 0; same && i < gpu.y; ++i){
			same = gpuIndices[gpu.x + i] == reference.indices[cpu.x + i];
		}
		if(!same) ++mismatches;
	}
	context->Unmap(m_validateIndexStaging.Get(), 0);
	context->Unmap(m_validateGridStaging.Get(), 0);

	m_stats.validated = true;
	m_stats.validatedFrame = m_stats.frame;
	m_stats.validationMismatchClusters = mismatches;
	m_stats.validationCpuIndexCount = reference.stats.indexCount;
}

void ClusteredLightCulling::LogStats(const char* viewName) const{
	std::fprintf(
		stderr,
		"[ClusteredLighting] view=%s mode=%s lights=%u droppedLights=%u "
		"maxPerCluster=%u overflowClusters=%u indices=%u droppedIndices=%u "
		"countersValid=%d validated=%d mismatchClusters=%u\n",
		viewName ? viewName : "?",
		ClusteredLightingModeName::ToString(m_stats.activeMode),
		m_stats.lightCount,
		m_stats.droppedLights,
		m_stats.maxLightsPerCluster,
		m_stats.overflowClusters,
		m_stats.indexCount,
		m_stats.droppedIndices,
		m_stats.countersValid ? 1 : 0,
		m_stats.validated ? 1 : 0,
		m_stats.validationMismatchClusters
	);
	std::fflush(stderr);
}
