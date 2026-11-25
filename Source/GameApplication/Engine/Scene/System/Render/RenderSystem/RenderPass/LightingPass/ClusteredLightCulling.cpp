// =======================================================================
//
// ClusteredLightCulling.cpp
//
// =======================================================================
#include "ClusteredLightCulling.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "sceneManager.h"
#include "Graphics/graphicsContext.h"
#include "Project/ProjectAssetPaths.h"
#include "Resources/resourceService.h"
#include "Resources/Data/pixelShaderData.h"
#include "System/Render/Lighting/ClusteredLightGrid.h"

#pragma comment(lib, "d3dcompiler.lib")

namespace {

template <typename T>
bool CreateStructuredBuffer(
	ID3D11Device* device,
	UINT elementCount,
	D3D11_USAGE usage,
	UINT bindFlags,
	UINT cpuAccess,
	Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer
){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = static_cast<UINT>(sizeof(T)) * elementCount;
	desc.Usage = usage;
	desc.BindFlags = bindFlags;
	desc.CPUAccessFlags = cpuAccess;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	desc.StructureByteStride = static_cast<UINT>(sizeof(T));
	return SUCCEEDED(device->CreateBuffer(&desc, nullptr, buffer.ReleaseAndGetAddressOf()));
}

bool CreateStagingCopy(
	ID3D11Device* device,
	ID3D11Buffer* source,
	Microsoft::WRL::ComPtr<ID3D11Buffer>& staging
){
	D3D11_BUFFER_DESC desc{};
	source->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	// Raw views need SRV/UAV binding; a staging copy only needs the same size.
	desc.MiscFlags &= ~static_cast<UINT>(D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
	return SUCCEEDED(device->CreateBuffer(&desc, nullptr, staging.ReleaseAndGetAddressOf()));
}

std::atomic<bool> g_clusteredLightingUnavailable{false};

} // namespace

bool ClusteredLightCulling::IsUnavailable() noexcept {
	return g_clusteredLightingUnavailable.load(std::memory_order_relaxed);
}

bool ClusteredLightCulling::Initialize(SceneManagerContext* context){
	m_context = context;
	m_device = context && context->graphics ? context->graphics->GetDevice() : nullptr;
	m_resourcesReady = m_device && CreateResources(m_device);
	if(!m_resourcesReady){
		// ShadowMapPass then keeps every light in CbPerFrame (legacy path).
		g_clusteredLightingUnavailable.store(true, std::memory_order_relaxed);
		OutputDebugStringA("[ClusteredLighting] resource creation failed; falling back to Off.\n");
		std::fprintf(stderr, "[ClusteredLighting] resource creation failed; falling back to Off.\n");
		std::fflush(stderr);
	}
	return m_resourcesReady;
}

void ClusteredLightCulling::Finalize(){
	m_cullingCS.Reset();
	m_heatmapPS.reset();
	m_heatmapBlend.Reset();
	m_heatmapDepth.Reset();
	m_constantBuffer.Reset();
	m_lightBuffer.Reset();
	m_lightSRV.Reset();
	m_gridBuffer.Reset();
	m_gridSRV.Reset();
	m_gridUAV.Reset();
	m_indexBuffer.Reset();
	m_indexSRV.Reset();
	m_indexUAV.Reset();
	m_statsBuffer.Reset();
	m_statsUAV.Reset();
	for(auto& staging : m_statsStaging){
		staging.Reset();
	}
	m_validateGridStaging.Reset();
	m_validateIndexStaging.Reset();
	m_resourcesReady = false;
	m_device = nullptr;
	m_context = nullptr;
}

bool ClusteredLightCulling::CreateResources(ID3D11Device* device){
	// ---- Compute shader ----
	ID3DBlob* csBlob = nullptr;
	HRESULT hr = D3DReadFileToBlob(
		project::ResolveAssetFsPath("Asset/Shader/ClusteredLightCullingCS.cso").c_str(),
		&csBlob
	);
	if(FAILED(hr) || !csBlob){
		OutputDebugStringA("[ClusteredLighting] Failed to load ClusteredLightCullingCS.cso\n");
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

	if(m_context && m_context->resource){
		m_heatmapPS = m_context->resource->Load<PixelShaderData>(
			"Asset\\Shader\\ClusteredLightHeatmapPS.cso"
		);
	}

	// ---- Constant buffer ----
	D3D11_BUFFER_DESC cbDesc{};
	cbDesc.ByteWidth = sizeof(CbClusteredLighting);
	cbDesc.Usage = D3D11_USAGE_DYNAMIC;
	cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	if(FAILED(device->CreateBuffer(&cbDesc, nullptr, m_constantBuffer.ReleaseAndGetAddressOf()))){
		return false;
	}

	// ---- Light buffer (CPU written every frame) ----
	if(!CreateStructuredBuffer<CLUSTER_LIGHT>(
		device,
		CLUSTER_LIGHT_MAX_COUNT,
		D3D11_USAGE_DYNAMIC,
		D3D11_BIND_SHADER_RESOURCE,
		D3D11_CPU_ACCESS_WRITE,
		m_lightBuffer)){
		return false;
	}

	// ---- Grid / index list (GPU written, or CPU uploaded in CPU mode) ----
	if(!CreateStructuredBuffer<DirectX::XMUINT2>(
		device,
		CLUSTER_COUNT,
		D3D11_USAGE_DEFAULT,
		D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
		0,
		m_gridBuffer)){
		return false;
	}
	if(!CreateStructuredBuffer<std::uint32_t>(
		device,
		CLUSTER_INDEX_CAPACITY,
		D3D11_USAGE_DEFAULT,
		D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
		0,
		m_indexBuffer)){
		return false;
	}

	auto makeBufferSRV = [&](ID3D11Buffer* buffer, UINT count,
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv){
		D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
		desc.Format = DXGI_FORMAT_UNKNOWN;
		desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		desc.Buffer.FirstElement = 0;
		desc.Buffer.NumElements = count;
		return SUCCEEDED(device->CreateShaderResourceView(buffer, &desc, srv.ReleaseAndGetAddressOf()));
	};
	auto makeBufferUAV = [&](ID3D11Buffer* buffer, UINT count,
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& uav){
		D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
		desc.Format = DXGI_FORMAT_UNKNOWN;
		desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		desc.Buffer.FirstElement = 0;
		desc.Buffer.NumElements = count;
		return SUCCEEDED(device->CreateUnorderedAccessView(buffer, &desc, uav.ReleaseAndGetAddressOf()));
	};

	if(!makeBufferSRV(m_lightBuffer.Get(), CLUSTER_LIGHT_MAX_COUNT, m_lightSRV)) return false;
	if(!makeBufferSRV(m_gridBuffer.Get(), CLUSTER_COUNT, m_gridSRV)) return false;
	if(!makeBufferUAV(m_gridBuffer.Get(), CLUSTER_COUNT, m_gridUAV)) return false;
	if(!makeBufferSRV(m_indexBuffer.Get(), CLUSTER_INDEX_CAPACITY, m_indexSRV)) return false;
	if(!makeBufferUAV(m_indexBuffer.Get(), CLUSTER_INDEX_CAPACITY, m_indexUAV)) return false;

	// ---- Stats (raw buffer for atomics) ----
	D3D11_BUFFER_DESC statsDesc{};
	statsDesc.ByteWidth = sizeof(std::uint32_t) * 4 * ((CLUSTER_STAT_COUNT + 3) / 4);
	statsDesc.Usage = D3D11_USAGE_DEFAULT;
	statsDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	statsDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
	if(FAILED(device->CreateBuffer(&statsDesc, nullptr, m_statsBuffer.ReleaseAndGetAddressOf()))){
		return false;
	}
	D3D11_UNORDERED_ACCESS_VIEW_DESC statsUavDesc{};
	statsUavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	statsUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	statsUavDesc.Buffer.FirstElement = 0;
	statsUavDesc.Buffer.NumElements = statsDesc.ByteWidth / 4;
	statsUavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	if(FAILED(device->CreateUnorderedAccessView(
		m_statsBuffer.Get(), &statsUavDesc, m_statsUAV.ReleaseAndGetAddressOf()))){
		return false;
	}
	for(auto& staging : m_statsStaging){
		if(!CreateStagingCopy(device, m_statsBuffer.Get(), staging)) return false;
	}

	// ---- Heatmap states ----
	D3D11_BLEND_DESC blendDesc{};
	auto& rt = blendDesc.RenderTarget[0];
	rt.BlendEnable = TRUE;
	rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
	rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	rt.BlendOp = D3D11_BLEND_OP_ADD;
	rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
	rt.DestBlendAlpha = D3D11_BLEND_ONE;
	rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	device->CreateBlendState(&blendDesc, m_heatmapBlend.ReleaseAndGetAddressOf());

	D3D11_DEPTH_STENCIL_DESC depthDesc{};
	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	depthDesc.StencilEnable = FALSE;
	device->CreateDepthStencilState(&depthDesc, m_heatmapDepth.ReleaseAndGetAddressOf());

	m_viewLights.reserve(CLUSTER_LIGHT_MAX_COUNT);
	return true;
}

void ClusteredLightCulling::Build(
	ID3D11DeviceContext* deviceContext,
	const ClusteredLightingSettings& settings,
	const std::vector<CLUSTER_LIGHT>& lights,
	std::uint32_t droppedLights,
	const DirectX::XMMATRIX& view,
	const DirectX::XMMATRIX& projection,
	const char* viewName
){
	++m_stats.frame;
	m_stats.requestedMode = settings.mode;
	m_stats.droppedLights = droppedLights;

	if(!m_resourcesReady || !deviceContext || settings.mode == CLUSTER_MODE_OFF){
		m_stats.activeMode = CLUSTER_MODE_OFF;
		m_stats.lightCount = 0;
		m_constants = CbClusteredLighting{};
		if(m_resourcesReady && deviceContext){
			UploadConstants(deviceContext);
			BindForPixelShader(deviceContext);
		}
		return;
	}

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
	// The froxel math assumes a perspective projection. Other projections keep the
	// clustered light buffer but skip culling.
	std::uint32_t mode = settings.mode;
	if(!params.perspective && mode != CLUSTER_MODE_BRUTE_FORCE){
		mode = CLUSTER_MODE_BRUTE_FORCE;
	}
	// Few lights: skip the grid. Validation still runs the GPU path so it can compare.
	if(!settings.validate && mode != CLUSTER_MODE_BRUTE_FORCE &&
		lightCount <= CLUSTER_BRUTE_FORCE_MAX_LIGHTS){
		mode = CLUSTER_MODE_BRUTE_FORCE;
	}
	if(lightCount == 0){
		// Nothing was moved out of CbPerFrame, so the legacy loop is exact.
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

	UploadLights(deviceContext, lightCount);
	UploadConstants(deviceContext);

	if(mode == CLUSTER_MODE_GPU){
		DispatchGpu(deviceContext);
		ReadBackGpuCounters(deviceContext);
		if(settings.validate && (m_stats.frame % 60u) == 1u){
			ValidateGpuGrid(deviceContext);
		}
	}else if(mode == CLUSTER_MODE_CPU){
		UploadCpuGrid(deviceContext);
	}else{
		// Brute force: every pixel visits every clustered light.
		m_stats.maxLightsPerCluster = lightCount;
		m_stats.overflowClusters = 0;
		m_stats.indexCount = 0;
		m_stats.droppedIndices = 0;
		m_stats.countersValid = true;
	}

	BindForPixelShader(deviceContext);

	if(settings.logStats && (m_stats.frame % 120u) == 1u){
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
}

void ClusteredLightCulling::UploadLights(
	ID3D11DeviceContext* deviceContext,
	std::uint32_t count
){
	if(count == 0) return;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(deviceContext->Map(m_lightBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))){
		std::memcpy(mapped.pData, m_viewLights.data(), sizeof(CLUSTER_LIGHT) * count);
		deviceContext->Unmap(m_lightBuffer.Get(), 0);
	}
}

void ClusteredLightCulling::UploadConstants(ID3D11DeviceContext* deviceContext){
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(deviceContext->Map(m_constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))){
		std::memcpy(mapped.pData, &m_constants, sizeof(m_constants));
		deviceContext->Unmap(m_constantBuffer.Get(), 0);
	}
}

void ClusteredLightCulling::DispatchGpu(ID3D11DeviceContext* deviceContext){
	// Grid / index SRVs may still be bound from the previous frame.
	UnbindPixelShader(deviceContext);

	const UINT zero[4] = {0, 0, 0, 0};
	deviceContext->ClearUnorderedAccessViewUint(m_statsUAV.Get(), zero);

	ID3D11Buffer* cb = m_constantBuffer.Get();
	ID3D11ShaderResourceView* srv = m_lightSRV.Get();
	ID3D11UnorderedAccessView* uavs[3] = {m_gridUAV.Get(), m_indexUAV.Get(), m_statsUAV.Get()};
	deviceContext->CSSetShader(m_cullingCS.Get(), nullptr, 0);
	deviceContext->CSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &cb);
	deviceContext->CSSetShaderResources(0, 1, &srv);
	deviceContext->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);

	deviceContext->Dispatch(1, 1, CLUSTER_GRID_Z / CLUSTER_THREADS_Z);

	ID3D11UnorderedAccessView* nullUavs[3] = {};
	ID3D11ShaderResourceView* nullSrv = nullptr;
	ID3D11Buffer* nullCb = nullptr;
	deviceContext->CSSetUnorderedAccessViews(0, 3, nullUavs, nullptr);
	deviceContext->CSSetShaderResources(0, 1, &nullSrv);
	deviceContext->CSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &nullCb);
	deviceContext->CSSetShader(nullptr, nullptr, 0);
}

void ClusteredLightCulling::ReadBackGpuCounters(ID3D11DeviceContext* deviceContext){
	// Copy this frame's counters, read the oldest copy without stalling.
	const std::size_t writeSlot = m_statsStagingCursor;
	deviceContext->CopyResource(m_statsStaging[writeSlot].Get(), m_statsBuffer.Get());
	m_statsStagingPending[writeSlot] = true;
	m_statsStagingCursor = (m_statsStagingCursor + 1) % kStatsReadbackLatency;

	const std::size_t readSlot = m_statsStagingCursor;
	if(!m_statsStagingPending[readSlot]) return;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr = deviceContext->Map(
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
	deviceContext->Unmap(m_statsStaging[readSlot].Get(), 0);
	m_statsStagingPending[readSlot] = false;
}

void ClusteredLightCulling::UploadCpuGrid(ID3D11DeviceContext* deviceContext){
	UnbindPixelShader(deviceContext);

	ClusteredLightGrid::CpuGrid grid;
	ClusteredLightGrid::BuildCpu(m_constants, m_viewLights, grid);
	deviceContext->UpdateSubresource(m_gridBuffer.Get(), 0, nullptr, grid.ranges.data(), 0, 0);
	if(!grid.indices.empty()){
		D3D11_BOX box{};
		box.left = 0;
		box.right = static_cast<UINT>(grid.indices.size() * sizeof(std::uint32_t));
		box.top = 0;
		box.bottom = 1;
		box.front = 0;
		box.back = 1;
		deviceContext->UpdateSubresource(m_indexBuffer.Get(), 0, &box, grid.indices.data(), 0, 0);
	}
	m_stats.maxLightsPerCluster = grid.stats.maxLightsPerCluster;
	m_stats.overflowClusters = grid.stats.overflowClusters;
	m_stats.indexCount = grid.stats.indexCount;
	m_stats.droppedIndices = grid.stats.droppedIndices;
	m_stats.countersValid = true;
}

void ClusteredLightCulling::ValidateGpuGrid(ID3D11DeviceContext* deviceContext){
	if(!m_validateGridStaging && !CreateStagingCopy(m_device, m_gridBuffer.Get(), m_validateGridStaging)){
		return;
	}
	if(!m_validateIndexStaging && !CreateStagingCopy(m_device, m_indexBuffer.Get(), m_validateIndexStaging)){
		return;
	}
	deviceContext->CopyResource(m_validateGridStaging.Get(), m_gridBuffer.Get());
	deviceContext->CopyResource(m_validateIndexStaging.Get(), m_indexBuffer.Get());

	ClusteredLightGrid::CpuGrid reference;
	ClusteredLightGrid::BuildCpu(m_constants, m_viewLights, reference);

	D3D11_MAPPED_SUBRESOURCE gridMapped{};
	D3D11_MAPPED_SUBRESOURCE indexMapped{};
	if(FAILED(deviceContext->Map(m_validateGridStaging.Get(), 0, D3D11_MAP_READ, 0, &gridMapped))){
		return;
	}
	if(FAILED(deviceContext->Map(m_validateIndexStaging.Get(), 0, D3D11_MAP_READ, 0, &indexMapped))){
		deviceContext->Unmap(m_validateGridStaging.Get(), 0);
		return;
	}
	const auto* gpuRanges = static_cast<const DirectX::XMUINT2*>(gridMapped.pData);
	const auto* gpuIndices = static_cast<const std::uint32_t*>(indexMapped.pData);

	// Offsets differ (atomic order); compare each cluster's ordered light list.
	std::uint32_t mismatches = 0;
	for(std::uint32_t cluster = 0; cluster < CLUSTER_COUNT; ++cluster){
		const DirectX::XMUINT2 gpu = gpuRanges[cluster];
		const DirectX::XMUINT2 cpu = reference.ranges[cluster];
		bool same = gpu.y == cpu.y &&
			gpu.x + gpu.y <= CLUSTER_INDEX_CAPACITY;
		for(std::uint32_t i = 0; same && i < gpu.y; ++i){
			same = gpuIndices[gpu.x + i] == reference.indices[cpu.x + i];
		}
		if(!same) ++mismatches;
	}
	deviceContext->Unmap(m_validateIndexStaging.Get(), 0);
	deviceContext->Unmap(m_validateGridStaging.Get(), 0);

	m_stats.validated = true;
	m_stats.validatedFrame = m_stats.frame;
	m_stats.validationMismatchClusters = mismatches;
	m_stats.validationCpuIndexCount = reference.stats.indexCount;
}

void ClusteredLightCulling::BindForPixelShader(ID3D11DeviceContext* deviceContext) const{
	if(!m_resourcesReady || !deviceContext) return;
	ID3D11Buffer* cb = m_constantBuffer.Get();
	deviceContext->PSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &cb);
	if(m_stats.activeMode == CLUSTER_MODE_OFF) return;
	ID3D11ShaderResourceView* srvs[3] = {
		m_lightSRV.Get(),
		m_gridSRV.Get(),
		m_indexSRV.Get()
	};
	deviceContext->PSSetShaderResources(ClusterSlot_Lights, 3, srvs);
}

void ClusteredLightCulling::UnbindPixelShader(ID3D11DeviceContext* deviceContext){
	if(!deviceContext) return;
	ID3D11ShaderResourceView* nullSrvs[3] = {};
	deviceContext->PSSetShaderResources(ClusterSlot_Lights, 3, nullSrvs);
	ID3D11Buffer* nullCb = nullptr;
	deviceContext->PSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &nullCb);
}

void ClusteredLightCulling::DrawHeatmap(
	ID3D11DeviceContext* deviceContext,
	GraphicsContext* graphicsContext,
	ID3D11RenderTargetView* target
) const{
	if(!m_resourcesReady || !deviceContext || !graphicsContext || !target) return;
	if(m_stats.activeMode == CLUSTER_MODE_OFF) return;
	if(!m_heatmapPS || !m_heatmapPS->m_PixelShader) return;

	// GraphicsContext caches its blend mode, so restore the exact previous state.
	Microsoft::WRL::ComPtr<ID3D11BlendState> previousBlend;
	float previousBlendFactor[4] = {};
	UINT previousSampleMask = 0xffffffffu;
	deviceContext->OMGetBlendState(
		previousBlend.GetAddressOf(),
		previousBlendFactor,
		&previousSampleMask
	);
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> previousDepth;
	UINT previousStencilRef = 0;
	deviceContext->OMGetDepthStencilState(previousDepth.GetAddressOf(), &previousStencilRef);

	BindForPixelShader(deviceContext);
	deviceContext->OMSetRenderTargets(1, &target, nullptr);
	const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	deviceContext->OMSetBlendState(m_heatmapBlend.Get(), blendFactor, 0xffffffffu);
	deviceContext->OMSetDepthStencilState(m_heatmapDepth.Get(), 0);
	deviceContext->PSSetShader(m_heatmapPS->m_PixelShader.Get(), nullptr, 0);
	graphicsContext->DrawQuad();
	deviceContext->OMSetBlendState(previousBlend.Get(), previousBlendFactor, previousSampleMask);
	deviceContext->OMSetDepthStencilState(previousDepth.Get(), previousStencilRef);
}
