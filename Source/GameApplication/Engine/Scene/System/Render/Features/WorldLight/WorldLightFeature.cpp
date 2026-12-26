// =======================================================================
//
// WorldLightFeature.cpp
//
// 場面全体の間接光 (Render Feature 契約: Rendering_Roadmap.md §4)。形と値の契約は Shader/worldLightDefine.h。
//
//   BeforeLighting : WorldLight.Update  場面を升目に塗り (影と同じ描画の経路)、点から光線を飛ばして光を集める
//                    WorldLight.Bind    b12 / s5 / t28-t30 を Lighting と Forward へ渡す
//   EndView        : WorldLight.Unbind
//
//   重い仕事は Frame に分ける: 升目は 1 方向ずつ、点は 1 枚 (32 x 32 点) ずつ。
//   見え始めと、カメラが遠くへ飛んだ時だけ、その場で全部作る。動く物は数 Frame で升目に反映される。
//   骨で動くモデルは塗らない (自分の升目で自分を暗くしないため)。
//   ブロックの世界 (VoxelWorldComponent) は、空の光を自分で持っているので使わない。
//
// =======================================================================
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "Project/ProjectAssetPaths.h"
#include "Graphics/graphicsContext.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/vertexShaderData.h"
#include "scene.h"
#include "sceneManager.h"
#include "Registry/componentRegistry.h"
#include "Component/modelRendererComponent.h"
#include "Component/voxelWorldComponent.h"
#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"
#include "Shader/sceneLookDefine.h"
#include "Shader/worldLightDefine.h"
#include "System/Render/Features/SceneLook/SceneLookRuntime.h"
#include "System/Render/Lighting/ClusteredLightingSettings.h"
#include "System/Render/Model/ModelMaterialPassRouting.h"
#include "System/Render/Culling/ShadowRenderPacketCullingView.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderQuality.h"
#include "System/Render/RenderSystem/renderSystem.h"

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace {

constexpr float kCell[WORLD_LIGHT_LEVELS] = {0.5f, 2.0f};       // m
constexpr float kSpacing[WORLD_LIGHT_LEVELS] = {1.0f, 4.0f};    // m
constexpr int kSnap = 8;                 // 升目の範囲はこの升目ごとに動かす
constexpr float kShift = 0.4f;           // 床や壁が来やすい切りの良い座標が、升目の境に乗らないようにずらす
constexpr int kProbes[3] = {WORLD_LIGHT_PROBES_X, WORLD_LIGHT_PROBES_Y, WORLD_LIGHT_PROBES_Z};
constexpr std::uint32_t kWarmFrames = 60;
constexpr std::uint32_t kPaintEvery = 4; // 塗る Frame の間隔。塗る回は光を集めるのを休む

struct Volume {
	struct Part { ComPtr<ID3D11Texture3D> texture; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11UnorderedAccessView> uav; };
	Part color, normal, emissive, blocks;
	XMFLOAT4 origin{};                   // xyz: 最小の角、w: 升目の大きさ
};

struct Level {
	Volume front, back;                  // 使っている物と、塗っている途中の物
	XMINT4 probeBase{};
	int slice = 0;
};

// 1 Frame の仕事。
struct Work { bool restart = false; std::vector<std::pair<int, int>> paint; };   // {段, 方向}

struct ViewState {
	Work work;
	std::array<Level, WORLD_LIGHT_LEVELS> levels;
	Volume::Part probes, scratch;        // scratch へ書いてから probes へ写す (同じ物は同時に読み書きできない)
	std::string scenes;
	std::uint64_t frame = 0;
	std::uint32_t age = 0;               // 作り直してからの Frame 数
	int step = 0;
	bool ready = false;
};

bool CreateVolume(ID3D11Device* device, UINT w, UINT h, UINT d, DXGI_FORMAT format, Volume::Part& part){
	D3D11_TEXTURE3D_DESC desc{};
	desc.Width = w;
	desc.Height = h;
	desc.Depth = d;
	desc.MipLevels = 1;
	desc.Format = format;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	return SUCCEEDED(device->CreateTexture3D(&desc, nullptr, part.texture.ReleaseAndGetAddressOf())) &&
		SUCCEEDED(device->CreateShaderResourceView(part.texture.Get(), nullptr, part.srv.ReleaseAndGetAddressOf())) &&
		SUCCEEDED(device->CreateUnorderedAccessView(part.texture.Get(), nullptr, part.uav.ReleaseAndGetAddressOf()));
}

} // namespace

class WorldLightFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "WorldLight"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::BeforeLighting) | RenderStageBit(RenderStage::EndView); }
	// Scene Look (Order 100) が b7 を渡した後。
	int Order(RenderStage) const override { return 110; }
	bool IsEnabled(const RenderFrameView& view) const override {
		return SceneLookRuntime::Instance().Active() && SceneLookRuntime::Instance().Look().worldGI > 0.001f &&
			render::CurrentQuality().worldLight && view.passContext && !m_failed;
	}
	void Initialize(const RenderFeatureInitContext& init) override {
		m_renderSystem = init.renderSystem;
		m_context = init.context;
		m_device = init.device;
	}
	void Finalize() override { *this = {}; }

	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		if(stage == RenderStage::EndView){
			graph.AddPass("WorldLight.Unbind", [](RenderFramePassBuilder&){}, [](RenderFramePassContext& pass){
				ID3D11Buffer* const none = nullptr;
				pass.Context()->PSSetConstantBuffers(WorldLightSlot_ConstantBuffer, 1, &none);
			});
			return;
		}
		if(stage != RenderStage::BeforeLighting || HasBlockWorld() || !EnsureShared()) return;
		ViewState& state = m_views[view.name];
		if(!EnsureView(state)) return;
		const RenderPassContext* context = view.passContext;
		const std::uint64_t frame = view.frameIndex;
		graph.AddPass("WorldLight.Update", [](RenderFramePassBuilder&){},
			[this, &state, context, frame](RenderFramePassContext& pass){ Update(pass.Context(), *pass.Graphics(), state, *context, frame); });
		graph.AddPass("WorldLight.Bind", [](RenderFramePassBuilder&){},
			[this](RenderFramePassContext& pass){
				pass.Context()->PSSetConstantBuffers(WorldLightSlot_ConstantBuffer, 1, m_constants.GetAddressOf());
				pass.Context()->PSSetSamplers(WorldLightSlot_Sampler, 1, m_clamp.GetAddressOf());
			});
		const auto import = [&](UINT slot, const char* name, const Volume::Part& part){
			RHI::D3D11FrameViews views;
			views.resource = part.texture.Get();
			views.srv = part.srv.Get();
			view.AddLightingInput(slot, graph.Import(name, views));
		};
		Plan(state, *context, frame);
		view.SetBlackboard<CbWorldLight>(std::make_shared<CbWorldLight>());     // 画面内の間接光へ、二重に足さないための印
		import(WorldLightSlot_Probes, "WorldLight.Probes", state.probes);
		import(WorldLightSlot_Voxels0, "WorldLight.Voxels0", state.levels[0].front.color);
		import(WorldLightSlot_Voxels1, "WorldLight.Voxels1", state.levels[1].front.color);
	}

private:
	bool HasBlockWorld() const {
		if(!m_context || !m_context->sceneManager) return true;
		for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			if(!scene->GetSceneContext()->component->FindEntitiesWithComponent<VoxelWorldComponent>().empty()) return true;
		}
		return false;
	}

	bool EnsureShared(){
		if(m_trace) return true;
		m_failed = true;       // 失敗した時は毎 Frame 作り直さず、使わないまま描く
		if(!m_device || !m_context || !m_context->resource || !m_renderSystem) return false;
		m_vertex = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\commonVS.cso");
		m_paint = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\WorldLightVoxelPS.cso");
		ComPtr<ID3DBlob> blob;
		if(!m_vertex || !m_paint || !m_vertex->m_VertexShader || !m_paint->m_PixelShader ||
			FAILED(D3DReadFileToBlob(project::ResolveAssetFsPath("Asset/Shader/WorldLightTraceCS.cso").c_str(), blob.GetAddressOf()))){
			std::fprintf(stderr, "[WorldLight] shaders are missing; the scene-wide indirect light is off\n");
			return false;
		}
		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = sizeof(CbWorldLight);
		buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if(FAILED(m_device->CreateBuffer(&buffer, nullptr, m_constants.ReleaseAndGetAddressOf()))) return false;
		buffer = {};
		buffer.ByteWidth = sizeof(CLUSTER_LIGHT) * WORLD_LIGHT_MAX_LIGHTS;
		buffer.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		buffer.StructureByteStride = sizeof(CLUSTER_LIGHT);
		if(FAILED(m_device->CreateBuffer(&buffer, nullptr, m_lights.ReleaseAndGetAddressOf())) ||
			FAILED(m_device->CreateShaderResourceView(m_lights.Get(), nullptr, m_lightsSrv.ReleaseAndGetAddressOf()))) return false;
		D3D11_SAMPLER_DESC sampler{};
		sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sampler.MaxLOD = D3D11_FLOAT32_MAX;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		if(FAILED(m_device->CreateSamplerState(&sampler, m_clamp.ReleaseAndGetAddressOf()))) return false;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		if(FAILED(m_device->CreateSamplerState(&sampler, m_wrap.ReleaseAndGetAddressOf()))) return false;
		D3D11_RASTERIZER_DESC raster{};
		raster.FillMode = D3D11_FILL_SOLID;
		raster.CullMode = D3D11_CULL_NONE;
		raster.DepthClipEnable = TRUE;
		if(FAILED(m_device->CreateRasterizerState(&raster, m_raster.ReleaseAndGetAddressOf()))) return false;
		if(FAILED(m_device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, m_trace.ReleaseAndGetAddressOf()))) return false;
		m_failed = false;
		return true;
	}

	bool EnsureView(ViewState& state){
		if(state.scratch.uav) return true;
		constexpr UINT n = WORLD_LIGHT_VOXELS;
		bool good = true;
		for(Level& level : state.levels) for(Volume* volume : {&level.front, &level.back}){
			good = good && CreateVolume(m_device, n, n, n, DXGI_FORMAT_R8G8B8A8_UNORM, volume->color) &&
				CreateVolume(m_device, n, n, n, DXGI_FORMAT_R8G8B8A8_SNORM, volume->normal) &&
				CreateVolume(m_device, n, n, n, DXGI_FORMAT_R11G11B10_FLOAT, volume->emissive) &&
				CreateVolume(m_device, n / WORLD_LIGHT_BLOCK, n / WORLD_LIGHT_BLOCK, n / WORLD_LIGHT_BLOCK, DXGI_FORMAT_R8_UNORM, volume->blocks);
		}
		for(Volume::Part* part : {&state.probes, &state.scratch}){
			good = good && CreateVolume(m_device, WORLD_LIGHT_PROBES_X * 4, WORLD_LIGHT_PROBES_Y * WORLD_LIGHT_LEVELS, WORLD_LIGHT_PROBES_Z,
				DXGI_FORMAT_R16G16B16A16_FLOAT, *part);
		}
		if(!good){
			std::fprintf(stderr, "[WorldLight] not enough video memory; the scene-wide indirect light is off\n");
			m_failed = true;
			m_views.clear();
		}
		return good;
	}

	// 升目の表と裏は、読む側へ渡す前 (Graph を組む時) に入れ替える。
	void Plan(ViewState& state, const RenderPassContext& view, std::uint64_t frame){
		state.work = {};
		std::string scenes;
		for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) scenes += name + '\n';
		const XMINT4 base = ProbeBase(view, 0), old = state.levels[0].probeBase;
		state.work.restart = !state.ready || scenes != state.scenes || frame > state.frame + 30 ||
			std::abs(base.x - old.x) >= kProbes[0] || std::abs(base.y - old.y) >= kProbes[1] || std::abs(base.z - old.z) >= kProbes[2];
		state.scenes = std::move(scenes);
		state.frame = frame;
		if(state.work.restart){
			state.ready = true;
			state.age = 0;
			state.step = 0;
			for(Level& level : state.levels) level.slice = 0;
			for(int level = 0; level < WORLD_LIGHT_LEVELS; ++level) for(int axis = 0; axis < 3; ++axis) state.work.paint.push_back({level, axis});
		}
		else if(++state.age % kPaintEvery == 0){
			state.work.paint.push_back({state.step / 3, state.step % 3});
			state.step = (state.step + 1) % (3 * WORLD_LIGHT_LEVELS);
		}
		// 塗り終わる段は、先に入れ替えておく (塗るのは入れ替えた後の表)。
		for(const auto& [level, axis] : state.work.paint) if(axis == 2) std::swap(state.levels[level].front, state.levels[level].back);
	}

	static XMINT4 ProbeBase(const RenderPassContext& view, int level){
		const auto base = [&](float camera, int count){ return static_cast<int>(std::floor(camera / kSpacing[level])) - count / 2; };
		return {base(view.CameraPosition.x, kProbes[0]), base(view.CameraPosition.y, kProbes[1]), base(view.CameraPosition.z, kProbes[2]), 0};
	}

	// 回ごとの向き。偏りの少ない数列から作る一様な回転 (Shoemake 1992)。32 回で一巡する。
	static XMFLOAT4 Rotation(int turn){
		const auto halton = [n = turn % 32 + 1](int base){
			float value = 0, share = 1;
			for(int rest = n; rest > 0; rest /= base) value += (share /= static_cast<float>(base)) * static_cast<float>(rest % base);
			return value;
		};
		const float a = halton(2), b = halton(3) * XM_2PI, c = halton(5) * XM_2PI;
		return {std::sqrt(1 - a) * std::sin(b), std::sqrt(1 - a) * std::cos(b), std::sqrt(a) * std::sin(c), std::sqrt(a) * std::cos(c)};
	}

	void Upload(ID3D11DeviceContext* dc, const CbWorldLight& constants){ dc->UpdateSubresource(m_constants.Get(), 0, nullptr, &constants, 0, 0); }

	void Update(ID3D11DeviceContext* dc, GraphicsContext& graphics, ViewState& state, const RenderPassContext& view, std::uint64_t){
		CbWorldLight constants{};
		constants.WorldLightProbeSpacing = {kSpacing[0], kSpacing[1], 0, 0};

		ID3D11ShaderResourceView* const noInputs[3]{};
		dc->PSSetShaderResources(WorldLightSlot_Probes, 3, noInputs);
		for(const auto& [index, axis] : state.work.paint){
			Level& level = state.levels[index];
			// 3 方向目で表に回った物へ塗る。それまでは裏にある。
			Volume& target = axis == 2 || state.work.restart ? level.front : level.back;
			if(axis == 0){
				const float size = kCell[index] * kSnap;
				const auto corner = [&](float camera){ return std::floor(camera / size + 0.5f) * size - kCell[index] * (WORLD_LIGHT_VOXELS / 2 + kShift); };
				target.origin = {corner(view.CameraPosition.x), corner(view.CameraPosition.y), corner(view.CameraPosition.z), kCell[index]};
				const float clear[4]{};
				for(const Volume::Part* part : {&target.color, &target.normal, &target.emissive, &target.blocks}) dc->ClearUnorderedAccessViewFloat(part->uav.Get(), clear);
			}
			constants.WorldLightLevel = static_cast<uint>(index);
			constants.WorldLightVoxelOrigin[index] = target.origin;
			Upload(dc, constants);
			Paint(dc, graphics, target, view, index, axis);
		}

		for(int level = 0; level < WORLD_LIGHT_LEVELS; ++level) constants.WorldLightVoxelOrigin[level] = state.levels[level].front.origin;
		constants.WorldLightCount = UploadLights(dc, view);

		// 動いた分だけ範囲をずらし、新しく入った点を先に作る。
		struct Box { int level; XMINT4 minimum, size; float blend; int turn; };
		std::vector<Box> boxes;
		for(int index = 0; index < WORLD_LIGHT_LEVELS; ++index){
			Level& level = state.levels[index];
			const XMINT4 old = level.probeBase, now = ProbeBase(view, index);
			level.probeBase = now;
			constants.WorldLightProbeBase[index] = now;
			if(state.work.restart) continue;
			const int from[3] = {old.x, old.y, old.z}, to[3] = {now.x, now.y, now.z};
			for(int axis = 0; axis < 3; ++axis){
				const int moved = (std::clamp)(to[axis] - from[axis], -kProbes[axis], kProbes[axis]);
				if(moved == 0) continue;
				int minimum[3] = {to[0], to[1], to[2]}, size[3] = {kProbes[0], kProbes[1], kProbes[2]};
				if(moved > 0) minimum[axis] += kProbes[axis] - moved;
				size[axis] = std::abs(moved);
				boxes.push_back({index, {minimum[0], minimum[1], minimum[2], 0}, {size[0], size[1], size[2], 0}, 1.0f, level.slice / kProbes[1]});
			}
		}
		const auto slice = [&](int index){
			Level& level = state.levels[index];
			const int turn = level.slice / kProbes[1], y = (level.slice++ * 7) % kProbes[1];      // 上下に飛び飛びに
			// 初めのうちは全部の回の平均。最初の 2 回は、跳ね返りの元がまだ無いので数えない。
			boxes.push_back({index, {level.probeBase.x, level.probeBase.y + y, level.probeBase.z, 0}, {kProbes[0], 1, kProbes[2], 0},
				(std::max)(1.0f / static_cast<float>((std::max)(turn - 1, 1)), 0.1f), turn});
		};
		if(state.work.restart){
			const float clear[4]{};
			dc->ClearUnorderedAccessViewFloat(state.scratch.uav.Get(), clear);
			dc->CopyResource(state.probes.texture.Get(), state.scratch.texture.Get());
			for(int turn = 0; turn < 2; ++turn) for(int index = WORLD_LIGHT_LEVELS - 1; index >= 0; --index) for(int y = 0; y < kProbes[1]; ++y) slice(index);
		}
		else if(state.work.paint.empty()){
			const int count = state.age < kWarmFrames ? 4 : 1;
			for(int n = 0; n < count; ++n) slice((m_turn++ % 3) == 2 ? 1 : 0);
		}

		constants.WorldLightIntensity = SceneLookRuntime::Instance().Look().worldGI;
		ComPtr<ID3D11Buffer> lights, look;
		dc->PSGetConstantBuffers(0, 1, lights.GetAddressOf());
		dc->PSGetConstantBuffers(SceneLookSlot_ConstantBuffer, 1, look.GetAddressOf());
		dc->CSSetConstantBuffers(0, 1, lights.GetAddressOf());
		dc->CSSetConstantBuffers(SceneLookSlot_ConstantBuffer, 1, look.GetAddressOf());
		dc->CSSetConstantBuffers(WorldLightSlot_ConstantBuffer, 1, m_constants.GetAddressOf());
		dc->CSSetSamplers(0, 1, m_wrap.GetAddressOf());
		dc->CSSetSamplers(WorldLightSlot_Sampler, 1, m_clamp.GetAddressOf());
		dc->CSSetShader(m_trace.Get(), nullptr, 0);
		const Volume& fine = state.levels[0].front;
		const Volume& wide = state.levels[1].front;
		ID3D11ShaderResourceView* const surfaces[7] = {fine.normal.srv.Get(), wide.normal.srv.Get(), fine.emissive.srv.Get(), wide.emissive.srv.Get(),
			m_lightsSrv.Get(), fine.blocks.srv.Get(), wide.blocks.srv.Get()};
		ID3D11ShaderResourceView* const sky = SceneLookRuntime::Instance().DrawsSky() ? SceneLookRuntime::Instance().IrradianceSrv() : nullptr;
		ID3D11ShaderResourceView* const read[3] = {state.probes.srv.Get(), fine.color.srv.Get(), wide.color.srv.Get()};
		dc->CSSetShaderResources(0, 7, surfaces);
		dc->CSSetShaderResources(SceneLookSlot_Irradiance, 1, &sky);
		ID3D11UnorderedAccessView* const none = nullptr;
		for(const Box& box : boxes){
			constants.WorldLightLevel = static_cast<uint>(box.level);
			constants.WorldLightTraceMin = box.minimum;
			constants.WorldLightTraceSize = box.size;
			constants.WorldLightBlend = box.blend;
			constants.WorldLightRotation = Rotation(box.turn);
			Upload(dc, constants);
			dc->CSSetShaderResources(WorldLightSlot_Probes, 3, read);
			dc->CSSetUnorderedAccessViews(0, 1, state.scratch.uav.GetAddressOf(), nullptr);
			dc->Dispatch((box.size.x + WORLD_LIGHT_GROUP - 1) / WORLD_LIGHT_GROUP, box.size.y, (box.size.z + WORLD_LIGHT_GROUP - 1) / WORLD_LIGHT_GROUP);
			dc->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
			dc->CopyResource(state.probes.texture.Get(), state.scratch.texture.Get());
		}
		ID3D11ShaderResourceView* const empty[7]{};
		dc->CSSetShaderResources(0, 7, empty);
		dc->CSSetShaderResources(SceneLookSlot_Irradiance, 1, empty);
		dc->CSSetShaderResources(WorldLightSlot_Probes, 3, empty);
		dc->CSSetShader(nullptr, nullptr, 0);
		Upload(dc, constants);
	}

	std::uint32_t UploadLights(ID3D11DeviceContext* dc, const RenderPassContext& view){
		std::vector<CLUSTER_LIGHT> lights = m_renderSystem->GetClusteredLightViewFrame(view.cullingViewKind).lights;
		const auto distance = [&](const CLUSTER_LIGHT& light){
			const float x = light.PositionWS.x - view.CameraPosition.x, y = light.PositionWS.y - view.CameraPosition.y, z = light.PositionWS.z - view.CameraPosition.z;
			return std::sqrt(x * x + y * y + z * z) - light.Range;
		};
		const std::size_t count = (std::min)(lights.size(), static_cast<std::size_t>(WORLD_LIGHT_MAX_LIGHTS));
		if(lights.size() > count) std::partial_sort(lights.begin(), lights.begin() + count, lights.end(), [&](const CLUSTER_LIGHT& a, const CLUSTER_LIGHT& b){ return distance(a) < distance(b); });
		if(count == 0) return 0;
		const D3D11_BOX box{0, 0, 0, static_cast<UINT>(count * sizeof(CLUSTER_LIGHT)), 1, 1};
		dc->UpdateSubresource(m_lights.Get(), 0, &box, lights.data(), 0, 0);
		return static_cast<std::uint32_t>(count);
	}

	// 1 方向から見た場面を升目へ書く。
	void Paint(ID3D11DeviceContext* dc, GraphicsContext& graphics, const Volume& target, const RenderPassContext& main, int level, int axis){
		const RenderPacketFrameBuffer& buffer = m_renderSystem->GetRenderPacketBuffer();
		if(!buffer.IsReady()) return;
		RenderPassContext view = main;
		view.passPhase = RenderPhase::PHASE_SHADOW;
		view.surfaceColor = true;
		view.meshLodError = target.origin.w * 0.1f;
		const float size = target.origin.w * WORLD_LIGHT_VOXELS;
		const XMVECTOR centre = XMVectorSet(target.origin.x + size * 0.5f, target.origin.y + size * 0.5f, target.origin.z + size * 0.5f, 1);
		const XMVECTOR direction = XMVectorSet(axis == 0, axis == 1, axis == 2, 0);
		const XMVECTOR eye = centre - direction * (size * 0.5f);
		view.viewMatrix = XMMatrixLookToLH(eye, direction, axis == 1 ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0));
		view.projectionMatrix = XMMatrixOrthographicLH(size, size, 0.0f, size);
		XMStoreFloat4(&view.CameraPosition, eye);
		graphics.SetPerCameraConstants(view.CameraPosition, view.viewMatrix, view.projectionMatrix);

		UINT viewports = 1;
		D3D11_VIEWPORT before{};
		dc->RSGetViewports(&viewports, &before);
		constexpr float kPixels = WORLD_LIGHT_VOXELS * 2.0f;      // 斜めの面に穴が空かないよう、升目より細かく描く
		const D3D11_VIEWPORT viewport{0, 0, kPixels, kPixels, 0, 1};
		dc->RSSetViewports(1, &viewport);
		dc->RSSetState(m_raster.Get());
		ID3D11UnorderedAccessView* const outputs[4] = {target.color.uav.Get(), target.normal.uav.Get(), target.emissive.uav.Get(), target.blocks.uav.Get()};
		dc->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 4, outputs, nullptr);
		dc->VSSetShader(m_vertex->m_VertexShader.Get(), nullptr, 0);
		dc->IASetInputLayout(m_vertex->m_VertexLayout.Get());
		dc->PSSetShader(m_paint->m_PixelShader.Get(), nullptr, 0);
		dc->PSSetConstantBuffers(WorldLightSlot_ConstantBuffer, 1, m_constants.GetAddressOf());

		RenderPacketCullingView culling = ShadowRenderPacketCullingView::Build(view, main.cullingViewKind, main.cullingViewInstanceID,
			static_cast<std::uint32_t>(1000 + level * 3 + axis), true);
		culling.depthClipEnabled = true;
		culling.lod = LodRuntime::MakeView(main.CameraPosition, main.projectionMatrix);
		m_renderSystem->PrepareRenderPacketView(culling);
		for(const RenderPacket& packet : buffer.Packets()){
			if(packet.layer != RenderLayer::Opaque3D || !view.renderLayerVisibility[RenderLayer::Opaque3D]) continue;
			if(packet.kind == RenderPacketKind::Model){
				if(!packet.bindings.modelRenderer || !packet.bindings.modelRenderer->blendedAnimations.empty() || !ModelMaterialPassRouting::ShouldSubmitGBuffer(packet)) continue;
			}
			else if(packet.kind != RenderPacketKind::Terrain) continue;
			if(!m_renderSystem->ShouldRenderPacket(culling, packet)) continue;
			if(IRenderable* renderable = m_renderSystem->GetRenderableForPacketKind(packet.kind)) renderable->Execute(view, packet);
		}

		dc->OMSetRenderTargets(0, nullptr, nullptr);
		dc->RSSetState(nullptr);
		if(viewports) dc->RSSetViewports(1, &before);
		dc->PSSetShader(nullptr, nullptr, 0);
		graphics.SetBlendMode(BlendMode::None);
		graphics.SetDepthMode(DepthMode::Write);
	}

	RenderSystem* m_renderSystem = nullptr;
	SceneManagerContext* m_context = nullptr;
	ID3D11Device* m_device = nullptr;
	bool m_failed = false;
	std::uint32_t m_turn = 0;
	std::map<std::string, ViewState> m_views;
	std::shared_ptr<VertexShaderData> m_vertex;
	std::shared_ptr<PixelShaderData> m_paint;
	ComPtr<ID3D11ComputeShader> m_trace;
	ComPtr<ID3D11Buffer> m_constants, m_lights;
	ComPtr<ID3D11ShaderResourceView> m_lightsSrv;
	ComPtr<ID3D11SamplerState> m_clamp, m_wrap;
	ComPtr<ID3D11RasterizerState> m_raster;
};

RENDER_FEATURE_REGISTER(WorldLightFeature);
