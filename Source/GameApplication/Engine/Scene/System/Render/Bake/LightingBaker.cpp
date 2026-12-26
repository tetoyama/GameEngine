// =======================================================================
//
// LightingBaker.cpp
//
// =======================================================================
#include "LightingBaker.h"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <string_view>

#include <d3d11.h>
#include <wrl/client.h>

#include "ProbeLightingRuntime.h"
#include "SphericalHarmonics.h"
#include "Assets/AssetDatabase.h"
#include "DebugTools/debugSystem.h"
#include "Graphics/graphicsContext.h"
#include "Project/ProjectPaths.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/CameraComponent.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/LightProbeComponents.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "System/Render/Lod/LodRuntime.h"
#include "System/Render/RenderSystem/renderLayer.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/RenderPass/PlayerView/PlayerPass.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"

namespace LightingBaker {
namespace {

// D3D TextureCube の面順と同じ向き (SphericalHarmonics::CubeTexelDirection と一致することを確認済み)。
struct FaceBasis {
	DirectX::XMFLOAT3 look;
	DirectX::XMFLOAT3 up;
};
constexpr FaceBasis kFaces[6] = {
	{{ 1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
	{{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
	{{ 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
	{{ 0.0f,-1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
	{{ 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
	{{ 0.0f, 0.0f,-1.0f}, {0.0f, 1.0f, 0.0f}},
};

// --bake-lighting: 起動後この Frame 数だけ待ってから Bake する (Asset 読み込み・Bounds 計算の完了待ち)。
int g_commandLineBakeDelay = -1;

std::string SanitizeFileName(std::string name){
	for(char& c : name){
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		if(!ok) c = '_';
	}
	if(name.empty()) name = "Unnamed";
	return name;
}

std::string SceneFolderName(const std::string& sceneKey){
	return SanitizeFileName(project::PathToUtf8(project::PathFromEngineString(sceneKey).stem()));
}

std::string EntityLabel(SceneContext& scene, Entity entity){
	const NameComponent* name = scene.component->GetComponent<NameComponent>(entity);
	std::string label = name ? SanitizeFileName(name->name) : std::string("Entity");
	return label + "_" + std::to_string(entity.GetIndex());
}

void WorldPositionAndScale(SceneContext& scene, Entity entity, DirectX::XMFLOAT3& position, DirectX::XMFLOAT3& scale){
	position = {0.0f, 0.0f, 0.0f};
	scale = {1.0f, 1.0f, 1.0f};
	const TransformComponent* transform = scene.component->GetComponent<TransformComponent>(entity);
	if(!transform) return;
	const DirectX::XMMATRIX world = transform->CalculateWorldMatrix(transform, scene.component);
	DirectX::XMVECTOR s{}, r{}, t{};
	DirectX::XMMatrixDecompose(&s, &r, &t, world);
	DirectX::XMStoreFloat3(&position, t);
	DirectX::XMStoreFloat3(&scale, s);
}

bool ReadBackFace(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source,
	std::uint32_t size, BakedProbe::CubeFace& face){
	D3D11_TEXTURE2D_DESC desc{};
	source->GetDesc(&desc);
	if(desc.Width < size || desc.Height < size || desc.SampleDesc.Count != 1) return false;
	D3D11_TEXTURE2D_DESC stagingDesc = desc;
	stagingDesc.Width = size;
	stagingDesc.Height = size;
	stagingDesc.MipLevels = 1;
	stagingDesc.ArraySize = 1;
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.BindFlags = 0;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	stagingDesc.MiscFlags = 0;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
	if(FAILED(device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf()))) return false;
	D3D11_BOX box{0, 0, 0, size, size, 1};
	context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &box);
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

	face.size = size;
	face.rgba.assign(static_cast<std::size_t>(size) * size * 4, 0.0f);
	bool supported = true;
	for(std::uint32_t y = 0; y < size && supported; ++y){
		const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch;
		for(std::uint32_t x = 0; x < size; ++x){
			float* out = face.Texel(x, y);
			switch(desc.Format){
			case DXGI_FORMAT_R16G16B16A16_FLOAT: {
				const auto* texel = reinterpret_cast<const std::uint16_t*>(row) + x * 4;
				for(int k = 0; k < 4; ++k) out[k] = BakedProbe::HalfToFloat(texel[k]);
				break;
			}
			case DXGI_FORMAT_R32G32B32A32_FLOAT: {
				const auto* texel = reinterpret_cast<const float*>(row) + x * 4;
				for(int k = 0; k < 4; ++k) out[k] = texel[k];
				break;
			}
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: {
				const std::uint8_t* texel = row + x * 4;
				for(int k = 0; k < 4; ++k) out[k] = static_cast<float>(texel[k]) / 255.0f;
				break;
			}
			default:
				supported = false;
				break;
			}
			// NaN / Inf は 0 (SH や Prefilter に広げない)。
			for(int k = 0; k < 4; ++k){
				if(!std::isfinite(out[k])) out[k] = 0.0f;
			}
			out[3] = 1.0f;
		}
	}
	context->Unmap(staging.Get(), 0);
	return supported;
}

// 既に BakedData がパス (同じ拡張子) なら同じファイルへ上書きする (参照と GUID を保つ)。
// 空か別形式なら Asset/Baked/<Scene>/<Name>_<Index><ext>。
std::string LogicalPathFor(const std::string& sceneKey, SceneContext& scene, Entity entity, const char* extension,
	const std::string& current){
	const std::string ext(extension);
	if(current.size() > ext.size() && current.find("..") == std::string::npos &&
		!std::filesystem::path(current).is_absolute()){
		std::string tail = current.substr(current.size() - ext.size());
		for(char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if(tail == ext) return current;
	}
	return "Asset/Baked/" + SceneFolderName(sceneKey) + "/" + EntityLabel(scene, entity) + extension;
}

} // namespace

bool CaptureCube(
	PlayerPass& pass,
	SceneManagerContext& context,
	const bool* renderLayers,
	const DirectX::XMFLOAT3& position,
	const CaptureSettings& settings,
	BakedProbe::Cubemap& cube
){
	GraphicsContext* graphics = context.graphics;
	if(!graphics) return false;
	ID3D11Device* device = graphics->GetDevice();
	ID3D11DeviceContext* deviceContext = graphics->GetDeviceContext();

	bool layers[RenderLayer::MaxRenderLayer];
	for(int index = 0; index < RenderLayer::MaxRenderLayer; ++index){
		layers[index] = renderLayers ? renderLayers[index] : true;
	}
	layers[RenderLayer::OverlayUI] = false;

	cube.faceSize = settings.faceSize;
	cube.mipCount = 1;
	for(std::uint32_t face = 0; face < 6; ++face){
		cube.faces[face].assign(1, {});

		// 仮 Camera (90°、正方形)。CSM が CameraComponent の FOV / Clip を読むため実体を渡す。
		CameraComponent camera;
		camera.FOV = DirectX::XM_PIDIV2;
		camera.NearClip = settings.nearClip;
		camera.FarClip = settings.farClip;
		const DirectX::XMVECTOR eye = DirectX::XMVectorSet(position.x, position.y, position.z, 1.0f);
		const DirectX::XMVECTOR look = DirectX::XMLoadFloat3(&kFaces[face].look);
		const DirectX::XMVECTOR up = DirectX::XMLoadFloat3(&kFaces[face].up);
		camera.viewMatrix = DirectX::XMMatrixLookToLH(eye, look, up);
		TransformComponent transform;
		transform.position = Vector3(position.x, position.y, position.z);

		CameraEntityData cameraData;
		cameraData.cameraComponent = &camera;
		cameraData.transformComponent = &transform;
		const float size = static_cast<float>(settings.faceSize);
		RenderPassContext viewContext(RenderPhase::PHASE_GBUFFER, layers, cameraData, Vector2(size, size));
		viewContext.cullingViewKind = CullingViewKind::Custom;
		viewContext.cullingViewInstanceID = 0;

		ProbeLightingRuntime::Instance().BindDisabled(deviceContext);
		RenderTarget* target = pass.RenderCapture(viewContext);
		if(!target || !target->tex) return false;
		if(!ReadBackFace(device, deviceContext, target->tex.Get(), settings.faceSize, cube.faces[face][0])){
			return false;
		}
	}
	return true;
}

bool WriteBakedAsset(
	const std::string& logicalPath,
	const std::function<bool(const std::string& absolutePath, std::string* error)>& write,
	std::string* error
){
	const std::filesystem::path absolute = project::ResolveProjectPath(logicalPath);
	if(!write(absolute.string(), error)) return false;
	if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		// .meta (GUID) を作る。Scene 保存時に BakedData のパスが GUID 参照へ変換される。
		database->Refresh(true);
	}
	return true;
}

namespace {

Result Bake(LightingBakeRequest::Scope scope, PlayerPass& pass, SceneManagerContext& context, const bool* renderLayers){
	Result result;
	const auto start = std::chrono::steady_clock::now();
	const bool bakeLight = (static_cast<std::uint32_t>(scope) & static_cast<std::uint32_t>(LightingBakeRequest::Scope::LightProbes)) != 0;
	const bool bakeReflection = (static_cast<std::uint32_t>(scope) & static_cast<std::uint32_t>(LightingBakeRequest::Scope::ReflectionProbes)) != 0;
	if(!context.sceneManager) return result;

	LightingBakeRequest::Instance().baking = true;
	for(auto& [sceneKey, scene] : context.sceneManager->GetActiveScenes()){
		if(!scene) continue;
		SceneContext* sceneContext = scene->GetSceneContext();
		if(!sceneContext || !sceneContext->component) continue;
		ComponentRegistry& components = *sceneContext->component;

		// Reflection を先に Bake すると Light Probe の Capture に反射が入らない (Probe 適用は Bake 中 OFF)。
		if(bakeReflection){
			for(const Entity entity : components.FindEntitiesWithComponent<ReflectionProbeComponent>()){
				ReflectionProbeComponent* probe = components.GetComponent<ReflectionProbeComponent>(entity);
				if(!probe || !probe->enabled) continue;
				DirectX::XMFLOAT3 position{}, scale{};
				WorldPositionAndScale(*sceneContext, entity, position, scale);
				CaptureSettings settings;
				settings.faceSize = static_cast<std::uint32_t>((std::clamp)(probe->resolution, 16, 256));
				BakedProbe::Cubemap cube;
				if(!CaptureCube(pass, context, renderLayers, position, settings, cube)){
					++result.failures;
					probe->runtimeStatus = "Bake failed: capture";
					continue;
				}
				BakedProbe::PrefilterMips(cube, BakedProbe::MipCountFor(cube.faceSize));
				const float capture[3] = {position.x, position.y, position.z};
				const BakedProbe::ReflectionProbeData data = BakedProbe::EncodeReflectionProbe(cube, capture);
				const std::string logical = LogicalPathFor(sceneKey, *sceneContext, entity, ".rprobe", probe->bakedData);
				std::string error;
				if(!WriteBakedAsset(logical, [&](const std::string& path, std::string* e){
					return BakedProbe::WriteReflectionProbe(path, data, e);
				}, &error)){
					++result.failures;
					probe->runtimeStatus = "Bake failed: " + error;
					continue;
				}
				probe->bakedData = logical;
				++result.reflectionProbes;
			}
		}

		if(bakeLight){
			for(const Entity entity : components.FindEntitiesWithComponent<LightProbeGroupComponent>()){
				LightProbeGroupComponent* probe = components.GetComponent<LightProbeGroupComponent>(entity);
				if(!probe || !probe->enabled) continue;
				probe->ClampDims();
				DirectX::XMFLOAT3 center{}, scale{};
				WorldPositionAndScale(*sceneContext, entity, center, scale);
				BakedProbe::LightProbeData data;
				data.dims[0] = static_cast<std::uint32_t>(probe->dimsX);
				data.dims[1] = static_cast<std::uint32_t>(probe->dimsY);
				data.dims[2] = static_cast<std::uint32_t>(probe->dimsZ);
				const float half[3] = {
					std::fabs(probe->size.x * scale.x) * 0.5f,
					std::fabs(probe->size.y * scale.y) * 0.5f,
					std::fabs(probe->size.z * scale.z) * 0.5f
				};
				const float c[3] = {center.x, center.y, center.z};
				for(int axis = 0; axis < 3; ++axis){
					data.boundsMin[axis] = c[axis] - half[axis];
					data.boundsMax[axis] = c[axis] + half[axis];
				}
				data.probes.reserve(data.ExpectedCount());
				CaptureSettings settings;
				settings.faceSize = 16;
				bool failed = false;
				// Probe 順は x 最内 → y → z (ProbeLighting.hlsli の index と同じ)。
				for(std::uint32_t z = 0; z < data.dims[2] && !failed; ++z){
					for(std::uint32_t y = 0; y < data.dims[1] && !failed; ++y){
						for(std::uint32_t x = 0; x < data.dims[0] && !failed; ++x){
							const std::uint32_t index[3] = {x, y, z};
							DirectX::XMFLOAT3 position{};
							float* p = &position.x;
							for(int axis = 0; axis < 3; ++axis){
								// Cell 中心 (ProbeLighting.hlsli と同じ配置)。
								const float t = (static_cast<float>(index[axis]) + 0.5f) / static_cast<float>(data.dims[axis]);
								p[axis] = data.boundsMin[axis] + (data.boundsMax[axis] - data.boundsMin[axis]) * t;
							}
							BakedProbe::Cubemap cube;
							if(!CaptureCube(pass, context, renderLayers, position, settings, cube)){
								failed = true;
								break;
							}
							data.probes.push_back(SphericalHarmonics::ProjectCubemap(cube.faceSize,
								[&](std::size_t face, std::size_t tx, std::size_t ty){
									const float* texel = cube.faces[face][0].Texel(
										static_cast<std::uint32_t>(tx), static_cast<std::uint32_t>(ty));
									return SphericalHarmonics::Rgb{texel[0], texel[1], texel[2]};
								}));
						}
					}
				}
				if(failed){
					++result.failures;
					probe->runtimeStatus = "Bake failed: capture";
					continue;
				}
				const std::string logical = LogicalPathFor(sceneKey, *sceneContext, entity, ".lprobe", probe->bakedData);
				std::string error;
				if(!WriteBakedAsset(logical, [&](const std::string& path, std::string* e){
					return BakedProbe::WriteLightProbes(path, data, e);
				}, &error)){
					++result.failures;
					probe->runtimeStatus = "Bake failed: " + error;
					continue;
				}
				probe->bakedData = logical;
				++result.lightProbeGroups;
				result.lightProbes += static_cast<std::uint32_t>(data.probes.size());
			}
		}
	}
	LightingBakeRequest::Instance().baking = false;
	ProbeLightingRuntime::Instance().Invalidate();

	result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	result.message = "Lighting bake: " + std::to_string(result.lightProbeGroups) + " light probe group(s) / " +
		std::to_string(result.lightProbes) + " probes, " + std::to_string(result.reflectionProbes) +
		" reflection probe(s), " + std::to_string(result.failures) + " failure(s), " +
		std::to_string(static_cast<long long>(result.milliseconds)) + " ms";
	return result;
}

} // namespace

void ProcessPending(PlayerPass* pass, SceneManagerContext& context, const bool* renderLayers){
	ApplyCommandLineOnce();
	if(g_commandLineBakeDelay > 0){
		if(--g_commandLineBakeDelay == 0){
			LightingBakeRequest::Request(LightingBakeRequest::Scope::All);
		}
	}
	const LightingBakeRequest::Scope scope = LightingBakeRequest::Take();
	if(scope == LightingBakeRequest::Scope::None) return;
	if(!pass){
		LightingBakeRequest::Instance().lastMessage = "Lighting bake: no player pass";
		return;
	}
	const Result result = Bake(scope, *pass, context, renderLayers);
	LightingBakeRequest::State& state = LightingBakeRequest::Instance();
	state.lastMessage = result.message;
	++state.completedCount;
	if(context.debug){
		if(result.failures == 0) context.debug->LOG_INFO(result.message.c_str());
		else context.debug->LOG_WARNING(result.message.c_str());
	}
}

void ApplyCommandLineOnce(){
	static bool applied = false;
	if(applied) return;
	applied = true;

	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if(!argv) return;
	LodGlobalParams& lod = LodRuntime::Settings();
	ProbeLightingSettings& probes = ProbeLightingRuntime::Instance().Settings();
	for(int index = 0; index < argc; ++index){
		const std::wstring_view arg(argv[index]);
		const std::wstring_view value = index + 1 < argc ? std::wstring_view(argv[index + 1]) : std::wstring_view();
		if(arg == L"--bake-lighting"){
			g_commandLineBakeDelay = 5;
		}else if(arg == L"--lod" && !value.empty()){
			if(value == L"off"){
				lod.enabled = false;
			}else if(value == L"on"){
				lod.enabled = true;
			}else if(value.rfind(L"force=", 0) == 0){
				lod.forcedLevel = _wtoi(std::wstring(value.substr(6)).c_str());
			}
		}else if(arg == L"--lod-bias" && !value.empty()){
			lod.bias = (std::max)(0.01f, static_cast<float>(_wtof(std::wstring(value).c_str())));
		}else if(arg == L"--mesh-lod" && !value.empty()){
			lod.meshError = value == L"off" ? 0.0f : static_cast<float>(_wtof(std::wstring(value).c_str())) / 1080.0f;
		}else if(arg == L"--probes" && value == L"off"){
			probes.lightProbesEnabled = false;
			probes.reflectionProbesEnabled = false;
		}
	}
	LocalFree(argv);
}

} // namespace LightingBaker
