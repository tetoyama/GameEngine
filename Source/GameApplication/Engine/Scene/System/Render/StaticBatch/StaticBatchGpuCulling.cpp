// =======================================================================
//
// StaticBatchGpuCulling.cpp
//
// =======================================================================
#include "StaticBatchGpuCulling.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

#include <Windows.h>
#include <shellapi.h>

#include "Config/configSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/CullingComponent.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketBuffer.h"
#include "System/Render/StaticBatch/StaticBatchGeometryBindingCache.h"
#include "System/Render/Lod/LodRuntime.h"

namespace {

constexpr std::uint32_t InstanceStride = 80;
constexpr std::uint32_t ArgsStride = 20;
constexpr std::uint32_t ArgsRegionCount = 2;
constexpr std::uint32_t DrawLevels = MeshLodLevels + 1;     // 組ごとの描画の数 (元の形 + 減らした段)
constexpr std::uint32_t CullThreadGroupSize = 64;
constexpr std::uint32_t HzbThreadGroupSize = 8;
constexpr std::uint32_t FlagAlwaysVisible = 1;
constexpr std::uint32_t FlagClustered = 2;                  // 塊で描くので、StaticBatchCullCS は飛ばす

constexpr const char* CullShaderPath = "Asset\\Shader\\StaticBatchCullCS.cso";
constexpr const char* HzbBuildShaderPath = "Asset\\Shader\\HZBBuildCS.cso";
constexpr const char* HzbVisualizeShaderPath = "Asset\\Shader\\HZBVisualizeCS.cso";

struct CullConstants {
	DirectX::XMFLOAT4 frustumPlanes[6];
	DirectX::XMFLOAT4 viewProjectionRows[4];
	std::uint32_t instanceCount;
	std::uint32_t cullMode;
	std::uint32_t argsGroupOffset;
	std::uint32_t hzbMipCount;
	float viewportSize[2];
	std::uint32_t hzbMip0Size[2];
	// ISSUE-064: xyz = Camera 位置、w = projectionScale (LodViewParams)。
	float lodCamera[4];
	// x = bias, y = orthographic, z = forcedLevel (-1 = なし), w = valid
	float lodParams[4];
	// x = 減らした形に許すずれ (画面の高さに対する割合、0 = 使わない)、y = どこでも許すずれ (World の長さ、塊だけ)
	float meshLod[4];
};
static_assert(sizeof(CullConstants) % 16 == 0);
static_assert(sizeof(CullConstants) == 240);

struct SmallConstants {
	std::uint32_t values[4];
};

bool LoadShaderFile(const char* path, std::vector<char>& output){
	std::ifstream file(project::ResolveAssetFsPath(path), std::ios::binary | std::ios::ate);
	if(!file) return false;
	const std::streamoff size = file.tellg();
	if(size <= 0) return false;
	output.resize(static_cast<std::size_t>(size));
	file.seekg(0, std::ios::beg);
	return static_cast<bool>(file.read(output.data(), size));
}

bool CreateComputeShader(
	ID3D11Device* device,
	const char* path,
	Microsoft::WRL::ComPtr<ID3D11ComputeShader>& shader
){
	std::vector<char> byteCode;
	if(!LoadShaderFile(path, byteCode)) return false;
	return SUCCEEDED(device->CreateComputeShader(
		byteCode.data(), byteCode.size(), nullptr, shader.ReleaseAndGetAddressOf()
	));
}

bool CreateConstantBuffer(
	ID3D11Device* device,
	std::uint32_t byteSize,
	Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer
){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = byteSize;
	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	return SUCCEEDED(device->CreateBuffer(&desc, nullptr, buffer.ReleaseAndGetAddressOf()));
}

template<typename T>
void WriteConstants(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const T& value){
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))){
		std::memcpy(mapped.pData, &value, sizeof(T));
		context->Unmap(buffer, 0);
	}
}

bool CreateRawUavBuffer(
	ID3D11Device* device,
	std::uint32_t byteSize,
	UINT extraBindFlags,
	UINT extraMiscFlags,
	const void* initialData,
	Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer,
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>* uav
){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = byteSize;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | extraBindFlags;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | extraMiscFlags;
	D3D11_SUBRESOURCE_DATA data{};
	data.pSysMem = initialData;
	if(FAILED(device->CreateBuffer(
		&desc, initialData ? &data : nullptr, buffer.ReleaseAndGetAddressOf()
	))){
		return false;
	}
	if(!uav) return true;

	D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
	uavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	uavDesc.Buffer.FirstElement = 0;
	uavDesc.Buffer.NumElements = byteSize / 4;
	uavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	return SUCCEEDED(device->CreateUnorderedAccessView(
		buffer.Get(), &uavDesc, uav->ReleaseAndGetAddressOf()
	));
}

std::size_t GrowCapacity(std::size_t current, std::size_t required){
	std::size_t capacity = (std::max)(current, std::size_t{64});
	while(capacity < required) capacity *= 2;
	return capacity;
}

std::uint32_t DivideRoundUp(std::uint32_t value, std::uint32_t divisor){
	return (value + divisor - 1) / divisor;
}

struct CommandLineFlags {
	std::wstring cullingMode;   // --static-batch-culling cpu|gpu|gpu-frustum
	bool statsLogging = false;  // --static-batch-stats
	bool clusters = true;       // --mesh-clusters off
};

const CommandLineFlags& ParseCommandLineFlags(){
	static CommandLineFlags flags;
	static bool parsed = false;
	if(parsed) return flags;
	parsed = true;
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if(!argv) return flags;
	for(int index = 0; index < argc; ++index){
		const std::wstring_view argument(argv[index]);
		if(argument == L"--static-batch-culling" && index + 1 < argc){
			flags.cullingMode = argv[++index];
		}else if(argument == L"--mesh-clusters" && index + 1 < argc){
			flags.clusters = std::wstring_view(argv[++index]) != L"off";
		}else if(argument == L"--static-batch-stats"){
			flags.statsLogging = true;
		}
	}
	LocalFree(argv);
	return flags;
}

bool g_settingsInitialized = false;

} // namespace

// =======================================================================
// Settings
// =======================================================================
namespace StaticBatchGpuCullingConfig {

StaticBatchGpuCullingSettings& Settings() noexcept {
	static StaticBatchGpuCullingSettings settings;
	return settings;
}

void EnsureInitialized(const ConfigService* config){
	if(g_settingsInitialized) return;
	g_settingsInitialized = true;
	StaticBatchGpuCullingSettings& settings = Settings();
	if(config){
		settings.gpuCulling = config->engineConfig.graphics.staticBatchGpuCulling;
		settings.occlusionCulling = config->engineConfig.graphics.staticBatchOcclusionCulling;
	}
	settings.clusters = ParseCommandLineFlags().clusters;
	const std::wstring& mode = ParseCommandLineFlags().cullingMode;
	if(!mode.empty()){
		if(mode == L"cpu"){
			settings.gpuCulling = false;
		}else if(mode == L"gpu"){
			settings.gpuCulling = true;
			settings.occlusionCulling = true;
		}else if(mode == L"gpu-frustum"){
			settings.gpuCulling = true;
			settings.occlusionCulling = false;
		}
	}
}

bool StatsLoggingEnabled(){
	return ParseCommandLineFlags().statsLogging;
}

void StoreToConfig(ConfigService* config){
	if(!config) return;
	config->engineConfig.graphics.staticBatchGpuCulling = Settings().gpuCulling;
	config->engineConfig.graphics.staticBatchOcclusionCulling = Settings().occlusionCulling;
}

} // namespace StaticBatchGpuCullingConfig

// =======================================================================
// Counter readback
// =======================================================================
bool StaticBatchGpuCullCounterReadback::Ensure(ID3D11Device* device){
	if(m_buffer) return true;
	if(!device) return false;
	const std::uint32_t zeros[CounterCount]{};
	if(!CreateRawUavBuffer(device, sizeof(zeros), 0, 0, zeros, m_buffer, &m_uav)){
		Release();
		return false;
	}
	for(auto& staging : m_staging){
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = sizeof(zeros);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device->CreateBuffer(&desc, nullptr, staging.ReleaseAndGetAddressOf()))){
			Release();
			return false;
		}
	}
	m_stagingPending.fill(false);
	return true;
}


void StaticBatchGpuCullCounterReadback::Clear(ID3D11DeviceContext* context){
	if(!m_uav) return;
	const UINT zero[4] = {0, 0, 0, 0};
	context->ClearUnorderedAccessViewUint(m_uav.Get(), zero);
}

void StaticBatchGpuCullCounterReadback::Resolve(
	ID3D11DeviceContext* context,
	std::uint64_t frameSerial
){
	if(!m_buffer) return;

	// Resolve finished older copies first (oldest frame wins the slot order).
	for(std::size_t offset = 1; offset <= RingSize; ++offset){
		const std::size_t index = (m_writeIndex + offset) % RingSize;
		if(!m_stagingPending[index]) continue;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		const HRESULT result = context->Map(
			m_staging[index].Get(), 0, D3D11_MAP_READ,
			D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped
		);
		if(result == DXGI_ERROR_WAS_STILL_DRAWING) continue;
		if(SUCCEEDED(result)){
			const std::uint32_t* values = static_cast<const std::uint32_t*>(mapped.pData);
			if(m_stagingFrame[index] >= m_latest.frameSerial){
				m_latest.tested = values[0];
				m_latest.frustumCulled = values[1];
				m_latest.occlusionCulled = values[2];
				m_latest.drawnPhase1 = values[3];
				m_latest.drawnPhase2 = values[4];
				m_latest.frameSerial = m_stagingFrame[index];
				m_latest.valid = true;
			}
			context->Unmap(m_staging[index].Get(), 0);
		}
		m_stagingPending[index] = false;
	}

	if(m_stagingPending[m_writeIndex]){
		// Ring full: drop the oldest unresolved copy.
		m_stagingPending[m_writeIndex] = false;
	}
	context->CopyResource(m_staging[m_writeIndex].Get(), m_buffer.Get());
	m_stagingFrame[m_writeIndex] = frameSerial;
	m_stagingPending[m_writeIndex] = true;
	m_writeIndex = (m_writeIndex + 1) % RingSize;
}

// =======================================================================
// HZB
// =======================================================================
void StaticBatchHzb::ComputeLayout(
	std::uint32_t viewportWidth,
	std::uint32_t viewportHeight,
	std::uint32_t& mip0Width,
	std::uint32_t& mip0Height,
	std::uint32_t& mipCount
) noexcept {
	// Mip0 is half resolution, padded to powers of two so the D3D11 floor
	// mip chain halves exactly: level L texel t then covers depth pixels
	// [t * 2^(L+1), (t+1) * 2^(L+1)) for every level (see HZBBuildCS.hlsl).
	auto nextPowerOfTwo = [](std::uint32_t value){
		std::uint32_t result = 1;
		while(result < value) result <<= 1;
		return result;
	};
	mip0Width = nextPowerOfTwo((std::max)(1u, (viewportWidth + 1) / 2));
	mip0Height = nextPowerOfTwo((std::max)(1u, (viewportHeight + 1) / 2));
	mipCount = 1;
	for(std::uint32_t size = (std::max)(mip0Width, mip0Height); size > 1; size >>= 1){
		++mipCount;
	}
}

bool StaticBatchHzb::Attach(
	ID3D11Device* device,
	ID3D11Texture2D* texture,
	std::uint32_t viewportWidth,
	std::uint32_t viewportHeight
){
	if(!device || !texture || viewportWidth == 0 || viewportHeight == 0) return false;
	if(m_texture.Get() == texture && viewportWidth == m_viewportWidth &&
		viewportHeight == m_viewportHeight && m_srv){
		return true;
	}
	Release();

	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t mipCount = 0;
	ComputeLayout(viewportWidth, viewportHeight, width, height, mipCount);
	D3D11_TEXTURE2D_DESC desc{};
	texture->GetDesc(&desc);
	if(desc.Width != width || desc.Height != height || desc.MipLevels != mipCount ||
		(desc.BindFlags & D3D11_BIND_UNORDERED_ACCESS) == 0 ||
		(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0){
		return false;
	}
	m_texture = texture;

	D3D11_SHADER_RESOURCE_VIEW_DESC fullDesc{};
	fullDesc.Format = DXGI_FORMAT_R32_FLOAT;
	fullDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	fullDesc.Texture2D.MostDetailedMip = 0;
	fullDesc.Texture2D.MipLevels = mipCount;
	if(FAILED(device->CreateShaderResourceView(texture, &fullDesc, m_srv.ReleaseAndGetAddressOf()))){
		Release();
		return false;
	}

	m_mipSrvs.resize(mipCount);
	m_mipUavs.resize(mipCount);
	for(std::uint32_t mip = 0; mip < mipCount; ++mip){
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MostDetailedMip = mip;
		srvDesc.Texture2D.MipLevels = 1;
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = DXGI_FORMAT_R32_FLOAT;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		uavDesc.Texture2D.MipSlice = mip;
		if(FAILED(device->CreateShaderResourceView(
				texture, &srvDesc, m_mipSrvs[mip].ReleaseAndGetAddressOf())) ||
			FAILED(device->CreateUnorderedAccessView(
				texture, &uavDesc, m_mipUavs[mip].ReleaseAndGetAddressOf()))){
			Release();
			return false;
		}
	}

	// Debug visualization output (owned here: debug-only, not a frame resource).
	D3D11_TEXTURE2D_DESC visualizeDesc{};
	visualizeDesc.Width = width;
	visualizeDesc.Height = height;
	visualizeDesc.MipLevels = 1;
	visualizeDesc.ArraySize = 1;
	visualizeDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	visualizeDesc.SampleDesc.Count = 1;
	visualizeDesc.Usage = D3D11_USAGE_DEFAULT;
	visualizeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	if(FAILED(device->CreateTexture2D(&visualizeDesc, nullptr, m_visualizeTexture.ReleaseAndGetAddressOf())) ||
		FAILED(device->CreateShaderResourceView(m_visualizeTexture.Get(), nullptr, m_visualizeSrv.ReleaseAndGetAddressOf())) ||
		FAILED(device->CreateUnorderedAccessView(m_visualizeTexture.Get(), nullptr, m_visualizeUav.ReleaseAndGetAddressOf()))){
		Release();
		return false;
	}

	m_viewportWidth = viewportWidth;
	m_viewportHeight = viewportHeight;
	m_mip0Width = width;
	m_mip0Height = height;
	m_mipCount = mipCount;
	return true;
}

void StaticBatchHzb::Release() noexcept {
	m_texture.Reset();
	m_srv.Reset();
	m_mipSrvs.clear();
	m_mipUavs.clear();
	m_visualizeTexture.Reset();
	m_visualizeSrv.Reset();
	m_visualizeUav.Reset();
	m_viewportWidth = 0;
	m_viewportHeight = 0;
	m_mip0Width = 0;
	m_mip0Height = 0;
	m_mipCount = 0;
}

// =======================================================================
// Shared resources
// =======================================================================
bool StaticBatchGpuCullingResources::EnsureShaders(ID3D11Device* device){
	if(!device) return false;
	if(m_device && m_device.Get() != device){
		Release();
	}
	if(m_cullShader && m_hzbBuildShader && m_hzbVisualizeShader &&
		m_cullConstants && m_smallConstants){
		return true;
	}
	if(m_shaderLoadFailed) return false;
	m_device = device;
	if(!CreateComputeShader(device, CullShaderPath, m_cullShader) ||
		!CreateComputeShader(device, HzbBuildShaderPath, m_hzbBuildShader) ||
		!CreateComputeShader(device, HzbVisualizeShaderPath, m_hzbVisualizeShader) ||
		!CreateConstantBuffer(device, sizeof(CullConstants), m_cullConstants) ||
		!CreateConstantBuffer(device, sizeof(SmallConstants), m_smallConstants)){
		OutputDebugStringA("StaticBatchGpuCulling: compute shader load failed; GPU culling disabled.\n");
		m_shaderLoadFailed = true;
		m_cullShader.Reset();
		m_hzbBuildShader.Reset();
		m_hzbVisualizeShader.Reset();
		return false;
	}
	m_telemetry.shadersReady = true;
	return true;
}

bool StaticBatchGpuCullingResources::CreateSourceBuffers(ID3D11Device* device){
	const std::size_t instanceCapacity = GrowCapacity(m_instanceCapacity, m_instanceCount);
	const std::size_t groupCapacity = GrowCapacity(m_groupCapacity, m_groupCount);
	if(m_sourceInstances && instanceCapacity == m_instanceCapacity &&
		groupCapacity == m_groupCapacity){
		return true;
	}
	const std::size_t maxInstances = 0x7fffffffu / (InstanceStride * ArgsRegionCount * DrawLevels);
	if(instanceCapacity > maxInstances) return false;

	m_instanceCapacity = 0;
	m_groupCapacity = 0;

	// Source instances: raw SRV (ByteAddressBuffer), copied by the cull CS.
	{
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = static_cast<UINT>(instanceCapacity * InstanceStride);
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
		if(FAILED(device->CreateBuffer(&desc, nullptr, m_sourceInstances.ReleaseAndGetAddressOf()))){
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_R32_TYPELESS;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
		srvDesc.BufferEx.NumElements = desc.ByteWidth / 4;
		srvDesc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
		if(FAILED(device->CreateShaderResourceView(
			m_sourceInstances.Get(), &srvDesc, m_sourceInstancesSrv.ReleaseAndGetAddressOf()))){
			return false;
		}
	}
	// Per-instance bounds: structured SRV.
	{
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = static_cast<UINT>(instanceCapacity * sizeof(InstanceCullData));
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		desc.StructureByteStride = sizeof(InstanceCullData);
		if(FAILED(device->CreateBuffer(&desc, nullptr, m_cullData.ReleaseAndGetAddressOf()))){
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.NumElements = static_cast<UINT>(instanceCapacity);
		if(FAILED(device->CreateShaderResourceView(
			m_cullData.Get(), &srvDesc, m_cullDataSrv.ReleaseAndGetAddressOf()))){
			return false;
		}
	}
	// Compacted output: raw UAV written by the CS, read as instance VB slot 1.
	// Two regions (phase 1 / phase 2), each with every group's full range for every mesh LOD.
	if(!CreateRawUavBuffer(
		device,
		static_cast<std::uint32_t>(instanceCapacity * InstanceStride * ArgsRegionCount * DrawLevels),
		D3D11_BIND_VERTEX_BUFFER, 0, nullptr,
		m_outputInstances, &m_outputInstancesUav)){
		return false;
	}
	// Indirect args (5 uints per mesh LOD per group per region) + identical template.
	std::vector<std::uint32_t> zeros(groupCapacity * ArgsRegionCount * DrawLevels * 5, 0);
	if(!CreateRawUavBuffer(
		device,
		static_cast<std::uint32_t>(groupCapacity * ArgsStride * ArgsRegionCount * DrawLevels),
		0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, zeros.data(),
		m_args, &m_argsUav) ||
		!CreateRawUavBuffer(
		device,
		static_cast<std::uint32_t>(groupCapacity * ArgsStride * ArgsRegionCount * DrawLevels),
		0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, zeros.data(),
		m_argsTemplate, nullptr)){
		return false;
	}

	m_instanceCapacity = instanceCapacity;
	m_groupCapacity = groupCapacity;
	return true;
}

bool StaticBatchGpuCullingResources::RefreshBounds(
	const RenderPacketFrameBuffer& frame,
	SceneManager& sceneManager,
	const StaticBatchGeometryBindingCache& geometry
){
	const StaticBatchInstanceDataBuffer& source = frame.StaticBatchInstances();
	const std::span<const StaticBatchInstanceGroup> groups = source.Groups();
	const std::span<const StaticBatchInstanceData> instances = source.Instances();
	m_cpuCullData.resize(instances.size());

	std::size_t unbounded = 0;
	SceneContext* cachedContext = nullptr;
	std::uint32_t cachedContextID = 0;
	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		const StaticBatchD3D11GeometryBinding* binding = geometry.FindByGroupIndex(groupIndex);
		const MeshLodTable lods = binding && binding->IsReady() && binding->GeometryResourceKey() == group.key.geometryKey ? binding->Lods() : MeshLodTable{};
		for(std::size_t offset = 0; offset < group.instanceCount; ++offset){
			const std::size_t index = group.firstInstance + offset;
			if(index >= instances.size()) return false;
			const StaticBatchInstanceData& instance = instances[index];
			InstanceCullData& data = m_cpuCullData[index];
			data.groupIndex = static_cast<std::uint32_t>(groupIndex);
			data.flags = FlagAlwaysVisible;
			data.boundsMin = {};
			data.boundsMax = {};
			data.lodCenter = {};
			data.lodSize = 0.0f;
			data.lodMinHeight = -1.0f;
			data.lodMaxHeight = 3.0e38f;
			data.lodInfo = 0;
			const float scale = lods.count > 0 ? MeshLodMath::MaxScale(instance.worldMatrix.data()) : 0.0f;
			for(std::uint32_t level = 0; level < MeshLodLevels; ++level){
				data.meshErrors[level] = level < lods.count ? lods.levels[level].error * scale : -1.0f;
			}
			const std::uint32_t clustered = m_clusters.HasGroup(groupIndex) ? FlagClustered : 0u;
			data.flags |= clustered;

			if(!cachedContext || cachedContextID != instance.sceneContextID){
				cachedContext = sceneManager.GetContextFromID(instance.sceneContextID);
				cachedContextID = instance.sceneContextID;
			}
			// Same contract as CullingVisibilityBuilder::ShouldRender: no
			// CullingComponent or no valid bounds => always rendered.
			if(cachedContext && cachedContext->component && instance.entityIndex != 0){
				const Entity entity(instance.entityIndex, instance.entityGeneration);
				LodRuntime::GpuMemberRange lod;
				if(LodRuntime::ResolveGpuMember(instance.sceneContextID, entity, lod)){
					data.lodCenter = {lod.center[0], lod.center[1], lod.center[2]};
					data.lodSize = lod.size;
					data.lodMinHeight = lod.minHeight;
					data.lodMaxHeight = lod.maxHeight;
					data.lodInfo = (lod.levelMask & 0xffu) | ((lod.levelCount & 0xffu) << 8);
				}
				const CullingComponent* culling =
					cachedContext->component->GetComponent<CullingComponent>(entity);
				if(culling && culling->boundsValid && culling->worldBounds.IsValid()){
					data.boundsMin = {culling->worldBounds.min.x, culling->worldBounds.min.y, culling->worldBounds.min.z};
					data.boundsMax = {culling->worldBounds.max.x, culling->worldBounds.max.y, culling->worldBounds.max.z};
					data.flags = clustered;
				}else if(culling){
					// CullingComponent without bounds yet: retry next frame.
					++unbounded;
				}
			}
		}
	}
	m_boundsPending = unbounded != 0;
	m_lodRevision = LodRuntime::Revision();
	m_telemetry.unboundedInstanceCount = unbounded;
	++m_telemetry.boundsRefreshCount;
	return true;
}

void StaticBatchGpuCullingResources::UploadArgsTemplate(ID3D11DeviceContext* context){
	std::vector<std::uint32_t> args(m_groupCapacity * ArgsRegionCount * DrawLevels * 5, 0);
	for(std::uint32_t region = 0; region < ArgsRegionCount; ++region){
		for(std::size_t group = 0; group < m_groupCount; ++group){
			for(std::uint32_t level = 0; level < DrawLevels; ++level){
				const MeshLodRange lod = level == 0 ? MeshLodRange{0, m_groupIndexCounts[group]} : m_groupLods[group].levels[level - 1];
				std::uint32_t* entry = &args[((region * m_groupCapacity + group) * DrawLevels + level) * 5];
				entry[0] = lod.indexCount;
				entry[1] = 0;
				entry[2] = lod.firstIndex;
				entry[3] = 0;
				entry[4] = m_groupFirstInstances[group] +
					(region * DrawLevels + level) * static_cast<std::uint32_t>(m_instanceCapacity);
			}
		}
	}
	context->UpdateSubresource(m_argsTemplate.Get(), 0, nullptr, args.data(), 0, 0);
	++m_telemetry.argsTemplateUploadCount;
}

bool StaticBatchGpuCullingResources::Synchronize(
	ID3D11Device* device,
	ID3D11DeviceContext* context,
	const RenderPacketFrameBuffer& frame,
	SceneManager& sceneManager,
	const StaticBatchGeometryBindingCache& geometry
){
	if(!EnsureShaders(device) || !context) return false;
	const StaticBatchInstanceDataBuffer& source = frame.StaticBatchInstances();
	if(!source.IsValid() || source.IsOverflowed() || source.Instances().empty()){
		return false;
	}

	bool argsDirty = false;
	if(source.SourceRevision() != m_sourceRevision || !m_sourceInstances){
		m_instanceCount = source.Instances().size();
		m_groupCount = source.Groups().size();
		if(!CreateSourceBuffers(device)){
			m_sourceRevision = 0;
			return false;
		}
		if(!RefreshBounds(frame, sceneManager, geometry)){
			m_sourceRevision = 0;
			return false;
		}
		const std::span<const std::byte> bytes = std::as_bytes(source.Instances());
		D3D11_BOX box{0, 0, 0, static_cast<UINT>(bytes.size()), 1, 1};
		context->UpdateSubresource(m_sourceInstances.Get(), 0, &box, bytes.data(), 0, 0);
		D3D11_BOX cullBox{0, 0, 0, static_cast<UINT>(m_cpuCullData.size() * sizeof(InstanceCullData)), 1, 1};
		context->UpdateSubresource(m_cullData.Get(), 0, &cullBox, m_cpuCullData.data(), 0, 0);

		m_groupFirstInstances.resize(m_groupCount);
		for(std::size_t group = 0; group < m_groupCount; ++group){
			m_groupFirstInstances[group] =
				static_cast<std::uint32_t>(source.Groups()[group].firstInstance);
		}
		m_groupIndexCounts.assign(m_groupCount, 0);
		m_groupLods.assign(m_groupCount, {});
		m_sourceRevision = source.SourceRevision();
		++m_telemetry.sourceUploadCount;
		argsDirty = true;
	}else if(m_boundsPending || m_lodRevision != LodRuntime::Revision()){
		// ISSUE-064: LOD Group の構成 / 閾値 / 中心が変わったときも Instance データを作り直す。
		if(RefreshBounds(frame, sceneManager, geometry)){
			D3D11_BOX cullBox{0, 0, 0, static_cast<UINT>(m_cpuCullData.size() * sizeof(InstanceCullData)), 1, 1};
			context->UpdateSubresource(m_cullData.Get(), 0, &cullBox, m_cpuCullData.data(), 0, 0);
		}
	}

	// Geometry bindings become ready asynchronously; refresh index counts.
	for(std::size_t group = 0; group < m_groupCount; ++group){
		const StaticBatchD3D11GeometryBinding* binding = geometry.FindByGroupIndex(group);
		const std::uint32_t indexCount =
			binding && binding->IsReady() &&
			binding->GeometryResourceKey() == source.Groups()[group].key.geometryKey
				? binding->IndexCount()
				: 0;
		if(m_groupIndexCounts[group] != indexCount){
			m_groupIndexCounts[group] = indexCount;
			m_groupLods[group] = indexCount != 0 ? binding->Lods() : MeshLodTable{};
			if(m_groupLods[group].count > 0) m_boundsPending = true;     // ずれの表も作り直す (次の Frame)
			argsDirty = true;
		}
	}
	if(argsDirty){
		UploadArgsTemplate(context);
		std::vector<StaticBatchClusterResources::GroupInput> groups(m_groupCount);
		for(std::size_t group = 0; group < m_groupCount; ++group){
			if(!StaticBatchGpuCullingConfig::Settings().clusters || m_groupIndexCounts[group] == 0) continue;
			groups[group] = { m_groupLods[group].clusters, static_cast<std::uint32_t>(source.Groups()[group].instanceCount) };
		}
		if(m_clusters.Synchronize(device, groups)) m_boundsPending = true;     // FlagClustered を付け直す (次の Frame)
	}

	m_telemetry.sourceRevision = m_sourceRevision;
	m_telemetry.instanceCount = m_instanceCount;
	m_telemetry.groupCount = m_groupCount;
	return true;
}

void StaticBatchGpuCullingResources::ResetArgs(ID3D11DeviceContext* context){
	if(m_args && m_argsTemplate){
		context->CopyResource(m_args.Get(), m_argsTemplate.Get());
	}
}

void StaticBatchGpuCullingResources::Dispatch(
	ID3D11DeviceContext* context,
	const StaticBatchGpuCullDispatchDesc& desc
){
	if(!m_cullShader || m_instanceCount == 0) return;

	CullConstants constants{};
	for(std::size_t index = 0; index < 6; ++index){
		constants.frustumPlanes[index] = desc.frustumPlanes[index];
	}
	constants.viewProjectionRows[0] = {desc.viewProjection._11, desc.viewProjection._12, desc.viewProjection._13, desc.viewProjection._14};
	constants.viewProjectionRows[1] = {desc.viewProjection._21, desc.viewProjection._22, desc.viewProjection._23, desc.viewProjection._24};
	constants.viewProjectionRows[2] = {desc.viewProjection._31, desc.viewProjection._32, desc.viewProjection._33, desc.viewProjection._34};
	constants.viewProjectionRows[3] = {desc.viewProjection._41, desc.viewProjection._42, desc.viewProjection._43, desc.viewProjection._44};
	constants.instanceCount = static_cast<std::uint32_t>(m_instanceCount);
	constants.cullMode = static_cast<std::uint32_t>(desc.mode);
	constants.argsGroupOffset = desc.argsRegion * static_cast<std::uint32_t>(m_groupCapacity);
	if(desc.hzb && desc.hzb->IsValid()){
		constants.hzbMipCount = desc.hzb->MipCount();
		constants.viewportSize[0] = static_cast<float>(desc.hzb->ViewportWidth());
		constants.viewportSize[1] = static_cast<float>(desc.hzb->ViewportHeight());
		constants.hzbMip0Size[0] = desc.hzb->Mip0Width();
		constants.hzbMip0Size[1] = desc.hzb->Mip0Height();
	}
	const LodGlobalParams& lodSettings = LodRuntime::Settings();
	constants.lodCamera[0] = desc.lod.cameraPosition[0];
	constants.lodCamera[1] = desc.lod.cameraPosition[1];
	constants.lodCamera[2] = desc.lod.cameraPosition[2];
	constants.lodCamera[3] = desc.lod.projectionScale;
	constants.lodParams[0] = lodSettings.bias;
	constants.lodParams[1] = desc.lod.orthographic ? 1.0f : 0.0f;
	constants.lodParams[2] = static_cast<float>(
		lodSettings.forcedLevel >= 0 ? lodSettings.forcedLevel : (lodSettings.enabled ? -1 : 0));
	constants.lodParams[3] = desc.lod.valid ? 1.0f : 0.0f;
	constants.meshLod[0] = desc.lod.valid && lodSettings.enabled ? lodSettings.meshError : 0.0f;
	constants.meshLod[1] = desc.leastError;
	WriteConstants(context, m_cullConstants.Get(), constants);

	// The output stream may still be bound as an instance VB from a draw.
	UnbindInstanceStream(context);

	ID3D11ShaderResourceView* srvs[3] = {
		m_cullDataSrv.Get(),
		m_sourceInstancesSrv.Get(),
		desc.hzb ? desc.hzb->Srv() : nullptr
	};
	ID3D11UnorderedAccessView* uavs[4] = {
		m_outputInstancesUav.Get(),
		m_argsUav.Get(),
		desc.visibilityUav,
		desc.countersUav
	};
	ID3D11Buffer* constantsBuffer = m_cullConstants.Get();
	context->CSSetShader(m_cullShader.Get(), nullptr, 0);
	context->CSSetConstantBuffers(0, 1, &constantsBuffer);
	context->CSSetShaderResources(0, 3, srvs);
	context->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
	context->Dispatch(DivideRoundUp(static_cast<std::uint32_t>(m_instanceCount), CullThreadGroupSize), 1, 1);

	ID3D11ShaderResourceView* nullSrvs[3] = {};
	ID3D11UnorderedAccessView* nullUavs[4] = {};
	context->CSSetShaderResources(0, 3, nullSrvs);
	context->CSSetUnorderedAccessViews(0, 4, nullUavs, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
	++m_telemetry.dispatchCount;
	if(!m_clusters.Active()) return;

	const bool second = desc.mode == StaticBatchGpuCullMode::OcclusionPhase2;
	const StaticBatchHzb* hzb = desc.mode == StaticBatchGpuCullMode::FrustumOnly ? nullptr : second ? desc.hzb : desc.previousHzb;
	if(hzb && !hzb->IsValid()) hzb = nullptr;
	if(second && !hzb) return;
	if(hzb && !second){
		const DirectX::XMFLOAT4X4& m = desc.previousViewProjection;
		constants.viewProjectionRows[0] = {m._11, m._12, m._13, m._14};
		constants.viewProjectionRows[1] = {m._21, m._22, m._23, m._24};
		constants.viewProjectionRows[2] = {m._31, m._32, m._33, m._34};
		constants.viewProjectionRows[3] = {m._41, m._42, m._43, m._44};
		constants.hzbMipCount = hzb->MipCount();
		constants.viewportSize[0] = static_cast<float>(hzb->ViewportWidth());
		constants.viewportSize[1] = static_cast<float>(hzb->ViewportHeight());
		constants.hzbMip0Size[0] = hzb->Mip0Width();
		constants.hzbMip0Size[1] = hzb->Mip0Height();
		WriteConstants(context, m_cullConstants.Get(), constants);
	}
	StaticBatchClusterCullDesc clusters;
	clusters.occlusion = hzb != nullptr;
	clusters.secondPhase = second;
	clusters.region = desc.argsRegion;
	clusters.instanceCount = static_cast<std::uint32_t>(m_instanceCount);
	clusters.viewConstants = m_cullConstants.Get();
	clusters.cullData = m_cullDataSrv.Get();
	clusters.sourceInstances = m_sourceInstancesSrv.Get();
	clusters.hzb = hzb ? hzb->Srv() : nullptr;
	m_clusters.Cull(context, clusters);
}

void StaticBatchGpuCullingResources::BuildHzb(
	ID3D11DeviceContext* context,
	ID3D11ShaderResourceView* depthSrv,
	StaticBatchHzb& hzb
){
	if(!m_hzbBuildShader || !hzb.IsValid() || !depthSrv) return;
	ID3D11Buffer* constantsBuffer = m_smallConstants.Get();
	context->CSSetShader(m_hzbBuildShader.Get(), nullptr, 0);
	context->CSSetConstantBuffers(0, 1, &constantsBuffer);

	std::uint32_t sourceWidth = hzb.ViewportWidth();
	std::uint32_t sourceHeight = hzb.ViewportHeight();
	for(std::uint32_t mip = 0; mip < hzb.MipCount(); ++mip){
		const std::uint32_t width = (std::max)(1u, hzb.Mip0Width() >> mip);
		const std::uint32_t height = (std::max)(1u, hzb.Mip0Height() >> mip);
		SmallConstants constants{{sourceWidth, sourceHeight, width, height}};
		WriteConstants(context, m_smallConstants.Get(), constants);
		ID3D11ShaderResourceView* source = mip == 0 ? depthSrv : hzb.m_mipSrvs[mip - 1].Get();
		ID3D11UnorderedAccessView* destination = hzb.m_mipUavs[mip].Get();
		context->CSSetShaderResources(0, 1, &source);
		context->CSSetUnorderedAccessViews(0, 1, &destination, nullptr);
		context->Dispatch(
			DivideRoundUp(width, HzbThreadGroupSize),
			DivideRoundUp(height, HzbThreadGroupSize),
			1
		);
		ID3D11ShaderResourceView* nullSrv = nullptr;
		ID3D11UnorderedAccessView* nullUav = nullptr;
		context->CSSetShaderResources(0, 1, &nullSrv);
		context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
		sourceWidth = width;
		sourceHeight = height;
	}
	context->CSSetShader(nullptr, nullptr, 0);
}

void StaticBatchGpuCullingResources::VisualizeHzb(
	ID3D11DeviceContext* context,
	StaticBatchHzb& hzb,
	std::uint32_t mip
){
	if(!m_hzbVisualizeShader || !hzb.IsValid() || !hzb.m_visualizeUav) return;
	SmallConstants constants{{hzb.Mip0Width(), hzb.Mip0Height(), mip, hzb.MipCount()}};
	WriteConstants(context, m_smallConstants.Get(), constants);
	ID3D11Buffer* constantsBuffer = m_smallConstants.Get();
	ID3D11ShaderResourceView* source = hzb.Srv();
	ID3D11UnorderedAccessView* destination = hzb.m_visualizeUav.Get();
	context->CSSetShader(m_hzbVisualizeShader.Get(), nullptr, 0);
	context->CSSetConstantBuffers(0, 1, &constantsBuffer);
	context->CSSetShaderResources(0, 1, &source);
	context->CSSetUnorderedAccessViews(0, 1, &destination, nullptr);
	context->Dispatch(
		DivideRoundUp(hzb.Mip0Width(), HzbThreadGroupSize),
		DivideRoundUp(hzb.Mip0Height(), HzbThreadGroupSize),
		1
	);
	ID3D11ShaderResourceView* nullSrv = nullptr;
	ID3D11UnorderedAccessView* nullUav = nullptr;
	context->CSSetShaderResources(0, 1, &nullSrv);
	context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
}

void StaticBatchGpuCullingResources::DrawGroupIndirect(
	ID3D11DeviceContext* context,
	std::size_t groupIndex,
	std::uint32_t argsRegion
){
	if(!m_args || groupIndex >= m_groupCount) return;
	if(m_clusters.HasGroup(groupIndex)){
		m_clusters.Draw(context, groupIndex, argsRegion, m_sourceInstancesSrv.Get());
		++m_telemetry.indirectDrawCount;
		return;
	}
	ID3D11Buffer* stream = m_outputInstances.Get();
	const UINT stride = InstanceStride;
	const UINT offset = 0;
	context->IASetVertexBuffers(1, 1, &stream, &stride, &offset);
	const std::size_t argsIndex = (argsRegion * m_groupCapacity + groupIndex) * DrawLevels;
	const std::uint32_t draws = 1 + m_groupLods[groupIndex].count;
	for(std::uint32_t level = 0; level < draws; ++level){
		context->DrawIndexedInstancedIndirect(m_args.Get(), static_cast<UINT>((argsIndex + level) * ArgsStride));
	}
	m_telemetry.indirectDrawCount += draws;
}

void StaticBatchGpuCullingResources::UnbindInstanceStream(ID3D11DeviceContext* context){
	ID3D11Buffer* nullBuffer = nullptr;
	const UINT zero = 0;
	context->IASetVertexBuffers(1, 1, &nullBuffer, &zero, &zero);
}

// =======================================================================
// Per view state
// =======================================================================
bool StaticBatchGpuDrivenViewState::EnsureVisibility(
	ID3D11Device* device,
	std::uint64_t sourceRevision,
	std::size_t instanceCount
){
	if(m_visibility && m_visibilityRevision == sourceRevision &&
		m_visibilityCount == instanceCount){
		return true;
	}
	if(!device || instanceCount == 0) return false;
	// All ones: the first frame after a source change draws every in-frustum
	// instance in phase 1, so nothing can pop in late.
	std::vector<std::uint32_t> ones(instanceCount, 1u);
	if(!CreateRawUavBuffer(
		device,
		static_cast<std::uint32_t>(instanceCount * sizeof(std::uint32_t)),
		0, 0, ones.data(), m_visibility, &m_visibilityUav)){
		m_visibility.Reset();
		m_visibilityUav.Reset();
		m_visibilityRevision = 0;
		return false;
	}
	m_visibilityRevision = sourceRevision;
	m_visibilityCount = instanceCount;
	return true;
}

void StaticBatchGpuDrivenViewState::Release() noexcept {
	m_visibility.Reset();
	m_visibilityUav.Reset();
	m_visibilityRevision = 0;
	m_visibilityCount = 0;
	m_hzb.Release();
	hzbHistory = false;
	m_counters.Release();
}

void StaticBatchGpuCullingResources::BeginShadowFrame(
	ID3D11DeviceContext* context,
	std::uint64_t frameGeneration
){
	if(!m_device || !m_shadowCounters.Ensure(m_device.Get())) return;
	if(frameGeneration == m_shadowFrameGeneration) return;
	if(m_shadowFrameGeneration != 0){
		m_shadowCounters.Resolve(context, m_shadowFrameGeneration);
	}
	m_shadowCounters.Clear(context);
	m_shadowFrameGeneration = frameGeneration;
	m_lastShadowViewCount = m_shadowViewCount;
	m_shadowViewCount = 0;
}
