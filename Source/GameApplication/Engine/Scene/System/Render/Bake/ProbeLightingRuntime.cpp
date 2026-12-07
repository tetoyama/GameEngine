// =======================================================================
//
// ProbeLightingRuntime.cpp
//
// =======================================================================
#include "ProbeLightingRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <system_error>

#include <DirectXMath.h>

#include "BakedProbeFormat.h"
#include "LightingBakeRequest.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/LightProbeComponents.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"

namespace {

struct ProbeRef {
	SceneContext* context = nullptr;
	Entity entity{};
};

template<typename Component, typename Callback>
void ForEachProbe(SceneManager& sceneManager, Callback&& callback){
	for(auto& [name, scene] : sceneManager.GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component || context->contextID == 0) continue;
		for(const Entity entity : context->component->FindEntitiesWithComponent<Component>()){
			Component* component = context->component->GetComponent<Component>(entity);
			if(component) callback(*context, entity, *component);
		}
	}
}

void WorldPositionAndScale(SceneContext& context, Entity entity, DirectX::XMFLOAT3& position, DirectX::XMFLOAT3& scale){
	position = {0.0f, 0.0f, 0.0f};
	scale = {1.0f, 1.0f, 1.0f};
	const TransformComponent* transform = context.component->GetComponent<TransformComponent>(entity);
	if(!transform) return;
	const DirectX::XMMATRIX world = transform->CalculateWorldMatrix(transform, context.component);
	DirectX::XMVECTOR s{}, r{}, t{};
	DirectX::XMMatrixDecompose(&s, &r, &t, world);
	DirectX::XMStoreFloat3(&position, t);
	DirectX::XMStoreFloat3(&scale, s);
}

bool StatFile(const std::string& path, std::filesystem::file_time_type& time, std::uintmax_t& size){
	std::error_code ec;
	const std::filesystem::path file = project::ResolveAssetFsPath(path);
	time = std::filesystem::last_write_time(file, ec);
	if(ec) return false;
	size = std::filesystem::file_size(file, ec);
	return !ec;
}

} // namespace

ProbeLightingRuntime& ProbeLightingRuntime::Instance(){
	static ProbeLightingRuntime runtime;
	return runtime;
}

void ProbeLightingRuntime::Release(){
	m_constantBuffer.Reset();
	m_disabledBuffer.Reset();
	m_sampler.Reset();
	m_shBuffer.Reset();
	m_shSrv.Reset();
	m_cubeTexture.Reset();
	m_cubeSrv.Reset();
	m_device.Reset();
	m_stamps.clear();
	m_lightGroupSlots.clear();
	m_reflectionSlots.clear();
	m_constants = {};
	m_forceReload = true;
}

bool ProbeLightingRuntime::EnsureCommon(ID3D11Device* device){
	if(!device) return false;
	if(m_device.Get() != device){
		Release();
		m_device = device;
	}
	if(!m_constantBuffer){
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = sizeof(CbProbeLighting);
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if(FAILED(device->CreateBuffer(&desc, nullptr, m_constantBuffer.ReleaseAndGetAddressOf()))) return false;
		D3D11_SUBRESOURCE_DATA zero{&m_disabledConstants, 0, 0};
		if(FAILED(device->CreateBuffer(&desc, &zero, m_disabledBuffer.ReleaseAndGetAddressOf()))) return false;
	}
	if(!m_sampler){
		D3D11_SAMPLER_DESC desc{};
		desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		desc.MaxLOD = D3D11_FLOAT32_MAX;
		desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		if(FAILED(device->CreateSamplerState(&desc, m_sampler.ReleaseAndGetAddressOf()))) return false;
	}
	return true;
}

void ProbeLightingRuntime::Synchronize(SceneManager& sceneManager, ID3D11Device* device, ID3D11DeviceContext* context){
	if(!EnsureCommon(device) || !context) return;

	// 参照ファイルの一覧 (パス + 更新時刻 + サイズ)。変わったら読み直す。
	std::vector<FileStamp> stamps;
	auto collect = [&](const std::string& path){
		FileStamp stamp;
		stamp.path = path;
		StatFile(path, stamp.time, stamp.size);
		stamps.push_back(std::move(stamp));
	};
	ForEachProbe<LightProbeGroupComponent>(sceneManager, [&](SceneContext&, Entity, LightProbeGroupComponent& probe){
		if(probe.enabled && !probe.bakedData.empty()) collect(probe.bakedData);
	});
	ForEachProbe<ReflectionProbeComponent>(sceneManager, [&](SceneContext&, Entity, ReflectionProbeComponent& probe){
		if(probe.enabled && !probe.bakedData.empty()) collect(probe.bakedData);
	});
	if(m_forceReload || stamps != m_stamps){
		m_stamps = std::move(stamps);
		m_forceReload = false;
		Rebuild(sceneManager, device, context);
	}

	// 毎 Frame: Component の値 (Intensity / Blend / Box) と Settings を反映する。
	CbProbeLighting constants{};
	const bool baking = LightingBakeRequest::IsBaking();
	constants.ProbeGlobalIntensity = m_settings.lightProbeIntensity;
	constants.ReflectionGlobalIntensity = m_settings.reflectionIntensity;
	if(m_settings.lightProbesEnabled && !baking && m_shSrv){
		for(const LightGroupSlot& slot : m_lightGroupSlots){
			if(constants.LightProbeGroupCount >= PROBE_MAX_LIGHT_GROUPS) break;
			SceneContext* scene = sceneManager.GetContextFromID(slot.sceneContextID);
			if(!scene || !scene->component) continue;
			const Entity entity(static_cast<std::uint32_t>(slot.entity), static_cast<std::uint32_t>(slot.entity >> 32));
			const LightProbeGroupComponent* probe = scene->component->GetComponent<LightProbeGroupComponent>(entity);
			if(!probe || !probe->enabled) continue;
			LIGHT_PROBE_GROUP& group = constants.LightProbeGroups[constants.LightProbeGroupCount++];
			group.BoundsMin = {slot.boundsMin[0], slot.boundsMin[1], slot.boundsMin[2], static_cast<float>(slot.firstProbe)};
			group.BoundsMax = {slot.boundsMax[0], slot.boundsMax[1], slot.boundsMax[2], (std::max)(probe->blendDistance, 0.0f)};
			group.Params = {(std::max)(probe->intensity, 0.0f), 0.0f, 0.0f, 0.0f};
			group.Dims = {slot.dims[0], slot.dims[1], slot.dims[2], 0u};
		}
	}
	if(m_settings.reflectionProbesEnabled && !baking && m_cubeSrv){
		for(const ReflectionSlot& slot : m_reflectionSlots){
			if(constants.ReflectionProbeCount >= PROBE_MAX_REFLECTION_PROBES) break;
			SceneContext* scene = sceneManager.GetContextFromID(slot.sceneContextID);
			if(!scene || !scene->component) continue;
			const Entity entity(static_cast<std::uint32_t>(slot.entity), static_cast<std::uint32_t>(slot.entity >> 32));
			const ReflectionProbeComponent* probe = scene->component->GetComponent<ReflectionProbeComponent>(entity);
			if(!probe || !probe->enabled) continue;
			DirectX::XMFLOAT3 position{}, scale{};
			WorldPositionAndScale(*scene, entity, position, scale);
			const float hx = std::fabs(probe->boxSize.x * scale.x) * 0.5f;
			const float hy = std::fabs(probe->boxSize.y * scale.y) * 0.5f;
			const float hz = std::fabs(probe->boxSize.z * scale.z) * 0.5f;
			REFLECTION_PROBE& out = constants.ReflectionProbes[constants.ReflectionProbeCount++];
			out.PositionIntensity = {slot.capturePosition[0], slot.capturePosition[1], slot.capturePosition[2], (std::max)(probe->intensity, 0.0f)};
			out.BoxMin = {position.x - hx, position.y - hy, position.z - hz, (std::max)(probe->blendDistance, 0.0f)};
			out.BoxMax = {position.x + hx, position.y + hy, position.z + hz, probe->boxProjection ? 1.0f : 0.0f};
			out.Params = {static_cast<float>(slot.slice), static_cast<float>(m_cubeMipCount), 0.0f, 0.0f};
		}
	}
	if(std::memcmp(&constants, &m_constants, sizeof(constants)) != 0){
		m_constants = constants;
		context->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, &m_constants, 0, 0);
	}
}

void ProbeLightingRuntime::Rebuild(SceneManager& sceneManager, ID3D11Device* device, ID3D11DeviceContext* context){
	(void)context;
	m_lightGroupSlots.clear();
	m_reflectionSlots.clear();
	m_shBuffer.Reset();
	m_shSrv.Reset();
	m_cubeTexture.Reset();
	m_cubeSrv.Reset();
	m_shProbeCount = 0;
	m_cubeMipCount = 0;

	// ---- Light Probe Groups -> 1 本の StructuredBuffer<float4> ----
	std::vector<DirectX::XMFLOAT4> coefficients;
	ForEachProbe<LightProbeGroupComponent>(sceneManager, [&](SceneContext& scene, Entity entity, LightProbeGroupComponent& probe){
		probe.runtimeStatus.clear();
		if(!probe.enabled || probe.bakedData.empty()){
			probe.runtimeStatus = probe.bakedData.empty() ? "Not baked" : "Disabled";
			return;
		}
		if(m_lightGroupSlots.size() >= PROBE_MAX_LIGHT_GROUPS){
			probe.runtimeStatus = "Skipped: too many probe groups (max 8)";
			return;
		}
		BakedProbe::LightProbeData data;
		std::string error;
		if(!BakedProbe::ReadLightProbes(project::ResolveAssetFsPath(probe.bakedData), data, &error)){
			probe.runtimeStatus = "Load failed: " + error;
			return;
		}
		if(m_shProbeCount + data.probes.size() > PROBE_MAX_SH_PROBES){
			probe.runtimeStatus = "Skipped: probe budget exceeded";
			return;
		}
		LightGroupSlot slot;
		slot.sceneContextID = scene.contextID;
		slot.entity = entity.GetPackedValue();
		for(int axis = 0; axis < 3; ++axis){
			slot.boundsMin[axis] = data.boundsMin[axis];
			slot.boundsMax[axis] = data.boundsMax[axis];
			slot.dims[axis] = data.dims[axis];
		}
		slot.firstProbe = m_shProbeCount;
		for(const SphericalHarmonics::L2& sh : data.probes){
			for(const SphericalHarmonics::Rgb& c : sh.c){
				coefficients.push_back({c.r, c.g, c.b, 0.0f});
			}
		}
		m_shProbeCount += static_cast<std::uint32_t>(data.probes.size());
		m_lightGroupSlots.push_back(slot);
		probe.runtimeStatus = "Loaded " + std::to_string(data.probes.size()) + " probes";
	});
	if(!coefficients.empty()){
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = static_cast<UINT>(coefficients.size() * sizeof(DirectX::XMFLOAT4));
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		desc.StructureByteStride = sizeof(DirectX::XMFLOAT4);
		D3D11_SUBRESOURCE_DATA init{coefficients.data(), 0, 0};
		if(SUCCEEDED(device->CreateBuffer(&desc, &init, m_shBuffer.ReleaseAndGetAddressOf()))){
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
			srv.Format = DXGI_FORMAT_UNKNOWN;
			srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srv.Buffer.NumElements = static_cast<UINT>(coefficients.size());
			device->CreateShaderResourceView(m_shBuffer.Get(), &srv, m_shSrv.ReleaseAndGetAddressOf());
		}
		if(!m_shSrv) m_lightGroupSlots.clear();
	}

	// ---- Reflection Probes -> TextureCubeArray (全 Probe 同じ解像度。最初の Probe に合わせる) ----
	std::vector<BakedProbe::ReflectionProbeData> cubes;
	std::uint32_t faceSize = 0;
	ForEachProbe<ReflectionProbeComponent>(sceneManager, [&](SceneContext& scene, Entity entity, ReflectionProbeComponent& probe){
		probe.runtimeStatus.clear();
		if(!probe.enabled || probe.bakedData.empty()){
			probe.runtimeStatus = probe.bakedData.empty() ? "Not baked" : "Disabled";
			return;
		}
		if(cubes.size() >= PROBE_MAX_REFLECTION_PROBES){
			probe.runtimeStatus = "Skipped: too many reflection probes (max 8)";
			return;
		}
		BakedProbe::ReflectionProbeData data;
		std::string error;
		if(!BakedProbe::ReadReflectionProbe(project::ResolveAssetFsPath(probe.bakedData), data, &error)){
			probe.runtimeStatus = "Load failed: " + error;
			return;
		}
		if(faceSize == 0){
			faceSize = data.faceSize;
			m_cubeMipCount = data.mipCount;
		}else if(data.faceSize != faceSize || data.mipCount != m_cubeMipCount){
			probe.runtimeStatus = "Skipped: resolution differs from the first reflection probe";
			return;
		}
		ReflectionSlot slot;
		slot.sceneContextID = scene.contextID;
		slot.entity = entity.GetPackedValue();
		for(int axis = 0; axis < 3; ++axis) slot.capturePosition[axis] = data.capturePosition[axis];
		slot.slice = static_cast<std::uint32_t>(cubes.size());
		m_reflectionSlots.push_back(slot);
		cubes.push_back(std::move(data));
		probe.runtimeStatus = "Loaded " + std::to_string(faceSize) + "px cubemap";
	});
	if(!cubes.empty()){
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = faceSize;
		desc.Height = faceSize;
		desc.MipLevels = m_cubeMipCount;
		desc.ArraySize = static_cast<UINT>(cubes.size() * 6);
		desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
		std::vector<D3D11_SUBRESOURCE_DATA> init;
		init.reserve(cubes.size() * 6 * m_cubeMipCount);
		for(const BakedProbe::ReflectionProbeData& cube : cubes){
			// D3D11 の subresource 順 = array slice (face) ごとに mip 0..n。ファイルと同じ。
			for(std::uint32_t face = 0; face < 6; ++face){
				for(std::uint32_t mip = 0; mip < m_cubeMipCount; ++mip){
					const std::uint32_t size = (std::max)(1u, faceSize >> mip);
					const auto& sub = cube.subresources[face * m_cubeMipCount + mip];
					init.push_back({sub.data(), size * 4u * static_cast<UINT>(sizeof(std::uint16_t)), 0});
				}
			}
		}
		if(SUCCEEDED(device->CreateTexture2D(&desc, init.data(), m_cubeTexture.ReleaseAndGetAddressOf()))){
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
			srv.Format = desc.Format;
			srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
			srv.TextureCubeArray.MipLevels = m_cubeMipCount;
			srv.TextureCubeArray.NumCubes = static_cast<UINT>(cubes.size());
			device->CreateShaderResourceView(m_cubeTexture.Get(), &srv, m_cubeSrv.ReleaseAndGetAddressOf());
		}
		if(!m_cubeSrv) m_reflectionSlots.clear();
	}
}

void ProbeLightingRuntime::Bind(ID3D11DeviceContext* context){
	if(!context || !m_constantBuffer) return;
	ID3D11Buffer* buffer = m_constantBuffer.Get();
	context->PSSetConstantBuffers(ProbeSlot_ConstantBuffer, 1, &buffer);
	ID3D11SamplerState* sampler = m_sampler.Get();
	context->PSSetSamplers(ProbeSlot_Sampler, 1, &sampler);
}

void ProbeLightingRuntime::BindDisabled(ID3D11DeviceContext* context){
	if(!context || !m_disabledBuffer) return;
	ID3D11Buffer* buffer = m_disabledBuffer.Get();
	context->PSSetConstantBuffers(ProbeSlot_ConstantBuffer, 1, &buffer);
}
