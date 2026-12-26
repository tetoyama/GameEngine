// =======================================================================
//
// GrassFeature.cpp
//
// 草 (Render Feature 契約: Rendering_Roadmap.md §4)。Player / Editor の両 View で動く。
//
//   AfterGBuffer : Grass   GrassComponent の地面に生えた草を GBuffer へ描き足す
//
//   カメラの周りの 8 m 四方の区画ごとに、生える場所を CPU で 1 度だけ決めて (GrassScatter.h) 使い回す。
//   地面か、上に載った物が変わった区画だけを作り直す。ライト・影・AO は後の Pass がいつも通り計算する。
//
// =======================================================================
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Graphics/graphicsContext.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/resourceService.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/characterControllerComponent.h"
#include "Scene/Component/colliderComponent.h"
#include "Scene/Component/grassComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/terrainComponent.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Component/transformComponent.h"
#include "System/Render/Culling/ModelCullingBoundsProvider.h"
#include "System/Render/Features/Grass/GrassScatter.h"
#include "System/Render/PostGraph/PostGraphRenderer.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferExtension.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/RenderQuality.h"
#include "System/Render/Terrain/TerrainMeshBuilder.h"
#include "scene.h"
#include "sceneManager.h"

using namespace DirectX;

namespace {

constexpr UINT kConstantSlot = 8;        // Grass.hlsli
constexpr size_t kMaxPushers = 8;
constexpr float kChunkSize = 8.0f;
constexpr int kChunkCells = 80;          // 10 cm の升目
constexpr size_t kChunksPerFrame = 6;    // 歩いて新しく見えた区画を作る数
constexpr uint64_t kKeepFrames = 240;

struct CbGrass {
	XMFLOAT4X4 viewProjection;
	XMFLOAT4 camera, wind, shape, rootColor, tipColor, groundColor, lod;
	XMUINT4 object, counts;
	XMFLOAT4 pushers[kMaxPushers];
};
static_assert(sizeof(CbGrass) % 16 == 0);

struct Box {
	XMFLOAT3 low{ FLT_MAX, FLT_MAX, FLT_MAX }, high{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
	void Add(const XMFLOAT3& p){
		low = { (std::min)(low.x, p.x), (std::min)(low.y, p.y), (std::min)(low.z, p.z) };
		high = { (std::max)(high.x, p.x), (std::max)(high.y, p.y), (std::max)(high.z, p.z) };
	}
	bool Valid() const { return low.x <= high.x; }
	bool OverlapsXZ(float x, float z, float size) const { return high.x >= x && low.x <= x + size && high.z >= z && low.z <= z + size; }
};

// 地面か、上に載った物 1 つ。三角形は区画を作る時にだけ読む。
struct Shape {
	std::vector<ModelMeshGeometryCpuData> owned;    // Terrain から作った面
	std::shared_ptr<ModelData> model;
	XMFLOAT4X4 world{};
	Box bounds;
	uint64_t content = 0;       // 形だけ (位置を含まない)
	uint64_t signature = 0;
	uint64_t entity = 0;

	// 物理が書き戻した位置には、止まっている物でもごく小さい計算誤差が乗る。それは動いたとみなさない。
	bool SamePlace(const Shape& other) const {
		for(int row = 0; row < 4; ++row) for(int column = 0; column < 4; ++column){
			if(std::fabs(world.m[row][column] - other.world.m[row][column]) > 0.001f) return false;
		}
		return true;
	}

	const std::vector<ModelMeshGeometryCpuData>& Meshes() const { return model ? model->MeshGeometry : owned; }

	template<typename Triangle>
	void ForEach(Triangle&& triangle) const {
		const XMMATRIX matrix = XMLoadFloat4x4(&world);
		std::vector<grass::Point> points;
		for(const ModelMeshGeometryCpuData& mesh : Meshes()){
			points.resize(mesh.vertices.size());
			for(size_t i = 0; i < points.size(); ++i){
				XMFLOAT3 p;
				XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&mesh.vertices[i].Position), matrix));
				points[i] = { p.x, p.y, p.z };
			}
			for(size_t i = 0; i + 2 < mesh.indices.size(); i += 3){
				const uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
				if(a < points.size() && b < points.size() && c < points.size()) triangle(points[a], points[b], points[c]);
			}
		}
	}
};

struct Chunk {
	Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
	UINT count = 0;
	Box bounds;
	uint64_t signature = 0;     // 作った時の、地面と物の様子
	uint64_t lastUsed = 0;
};

struct Lawn {
	Shape ground;
	std::vector<Shape> blockers;
	std::unordered_set<uint64_t> movers;       // 遊んでいる間に動いた物。もう避けない
	std::map<std::pair<int, int>, Chunk> chunks;
	uint64_t settings = 0;      // 生える場所に関わる設定
	uint64_t nextSurvey = 0, lastSeen = 0;
	uint32_t surveys = 0;
	bool playing = false;
};

struct LawnDraw {
	CbGrass constants{};
	UINT stencil = 0;
	std::shared_ptr<TextureData> groundTexture;   // 遠くの草を地面の平均の色へ寄せる
	std::vector<XMFLOAT4> pushers;
	struct Part { Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view; UINT count = 0; float segments = 1.0f; Box bounds; };
	std::vector<Part> parts;
};

void Combine(uint64_t& hash, uint64_t value){ hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2); }
void Combine(uint64_t& hash, float value){ uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); Combine(hash, uint64_t{ bits }); }

// 箱の角が全部、画面の同じ側の外にある。
bool Outside(const Box& box, FXMMATRIX viewProjection){
	int outside[5] = {};
	for(int corner = 0; corner < 8; ++corner){
		XMFLOAT4 clip;
		XMStoreFloat4(&clip, XMVector4Transform(XMVectorSet(corner & 1 ? box.high.x : box.low.x, corner & 2 ? box.high.y : box.low.y,
			corner & 4 ? box.high.z : box.low.z, 1.0f), viewProjection));
		outside[0] += clip.x < -clip.w;
		outside[1] += clip.x > clip.w;
		outside[2] += clip.y < -clip.w;
		outside[3] += clip.y > clip.w;
		outside[4] += clip.z < 0.0f;
	}
	return std::any_of(std::begin(outside), std::end(outside), [](int count){ return count == 8; });
}

float DistanceTo(const Box& box, const XMFLOAT4& camera){
	const float x = (std::max)({ box.low.x - camera.x, 0.0f, camera.x - box.high.x });
	const float y = (std::max)({ box.low.y - camera.y, 0.0f, camera.y - box.high.y });
	const float z = (std::max)({ box.low.z - camera.z, 0.0f, camera.z - box.high.z });
	return std::sqrt(x * x + y * y + z * z);
}

} // namespace

class GrassFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "Grass"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::AfterGBuffer); }
	// 深度から作る物 (カメラの速度、深度の階層) とデカールより先。
	int Order(RenderStage) const override { return -100; }
	bool IsEnabled(const RenderFrameView& view) const override {
		return view.passContext && view.passContext->renderLayerVisibility[RenderLayer::Opaque3D];
	}

	void Initialize(const RenderFeatureInitContext& context) override { m_context = context.context; }
	void Finalize() override {
		m_lawns.clear();
		m_vertexShader.reset();
		m_pixelShader.reset();
		m_constants.Reset();
		m_depth.Reset();
		m_rasterizer.Reset();
		m_ready = m_failed = false;
	}

	void AddPasses(RenderStage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		auto draws = std::make_shared<std::vector<LawnDraw>>();
		Collect(view, *draws);
		if(draws->empty()) return;

		static constexpr FrameResource kTargets[] = { FrameResource::GBufferAlbedo, FrameResource::GBufferNormal, FrameResource::GBufferPosition,
			FrameResource::GBufferMaterial, FrameResource::GBufferEmissive, FrameResource::GBufferParam };
		std::vector<FrameResourceHandle> targets;
		for(const FrameResource target : kTargets) targets.push_back(view.Get(target));
		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		graph.AddPass("Grass",
			[&](RenderFramePassBuilder& builder){
				for(const FrameResourceHandle target : targets) builder.WriteRenderTarget(target);
				builder.WriteDepth(depth);
			},
			[this, draws, targets, depth, width = view.width, height = view.height](RenderFramePassContext& pass){
				ID3D11RenderTargetView* rtvs[6];
				for(int i = 0; i < 6; ++i) rtvs[i] = pass.RTV(targets[i]);
				Draw(pass.Context(), *draws, rtvs, pass.DSV(depth), width, height);
			});
	}

private:
	void Collect(const RenderFrameView& view, std::vector<LawnDraw>& draws){
		if(!m_context || !m_context->sceneManager) return;
		const uint64_t frame = view.frameIndex;
		for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
			if(!context || !context->component) continue;
			ComponentRegistry& components = *context->component;
			for(const Entity entity : components.FindEntitiesWithComponent<GrassComponent>()){
				const GrassComponent* component = components.GetComponent<GrassComponent>(entity);
				if(!component || !component->enabled || component->density <= 0.0f || component->height <= 0.0f || component->viewDistance <= 0.0f) continue;
				if(components.HasComponent<DisabledComponent>(entity) || components.HasComponent<HiddenComponent>(entity)) continue;
				if(!EnsureResources()) return;
				Lawn& lawn = m_lawns[{ context->contextID, entity.GetPackedValue() }];
				lawn.lastSeen = frame;
				if(frame >= lawn.nextSurvey){
					// 置き方の変化は、編集中はすぐ、遊んでいる間はゆっくり調べる。
					const bool stopped = m_context->sceneManager->State == SceneManagerState::Stopped;
					Survey(lawn, components, entity, !stopped);
					lawn.nextSurvey = frame + (stopped || lawn.surveys < 6 ? 20 : 120);
				}
				AddLawn(view, lawn, *component, components, entity, context->contextID, draws);
			}
		}
		for(auto it = m_lawns.begin(); it != m_lawns.end();) it = it->second.lastSeen + kKeepFrames < frame ? m_lawns.erase(it) : std::next(it);
	}

	static bool MakeShape(ComponentRegistry& components, Entity entity, bool ground, Shape& shape, const Shape* previous){
		const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
		if(!transform) return false;
		const ModelRendererComponent* renderer = components.GetComponent<ModelRendererComponent>(entity);
		const TerrainComponent* terrain = ground ? components.GetComponent<TerrainComponent>(entity) : nullptr;
		XMStoreFloat4x4(&shape.world, transform->CalculateWorldMatrix(transform, &components));
		shape.entity = shape.content = entity.GetPackedValue();
		if(terrain && !terrain->HeightMap.empty()){
			Combine(shape.content, TerrainMeshBuilder::ComputeSignature(terrain->Scale, terrain->HeightMap));
		}else if(renderer && renderer->model && !renderer->model->MeshGeometry.empty() &&
			!(renderer->model->AiScene && ModelCullingBoundsProvider::HasSkinnedMesh(*renderer->model->AiScene))){
			shape.model = renderer->model;
			Combine(shape.content, reinterpret_cast<uintptr_t>(shape.model.get()));
			Combine(shape.content, shape.model->GetGeometryRevision());
		}else{
			return false;
		}
		if(previous && previous->content == shape.content && previous->SamePlace(shape)){
			shape = *previous;
			return true;
		}
		shape.signature = shape.content;
		for(const auto& row : shape.world.m) for(const float value : row) Combine(shape.signature, value);
		if(!shape.model){
			ModelMeshGeometryCpuData mesh;
			if(!TerrainMeshBuilder::Build(terrain->Scale, terrain->HeightMap, mesh.vertices, mesh.indices)) return false;
			shape.owned.push_back(std::move(mesh));
		}
		const XMMATRIX world = XMLoadFloat4x4(&shape.world);
		for(const ModelMeshGeometryCpuData& mesh : shape.Meshes()) for(const VERTEX_3D& vertex : mesh.vertices){
			XMFLOAT3 p;
			XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&vertex.Position), world));
			shape.bounds.Add(p);
		}
		return shape.bounds.Valid();
	}

	static void Survey(Lawn& lawn, ComponentRegistry& components, Entity entity, bool playing){
		if(playing != lawn.playing){
			lawn.movers.clear();
			lawn.surveys = 0;
		}
		const bool compare = playing && lawn.surveys > 0;
		lawn.playing = playing;
		++lawn.surveys;
		Shape ground;
		if(!MakeShape(components, entity, true, ground, &lawn.ground)){
			lawn.ground = {};
			lawn.blockers.clear();
			return;
		}
		lawn.ground = std::move(ground);

		std::vector<Shape> blockers;
		std::unordered_map<uint64_t, const Shape*> known;
		for(const Shape& blocker : lawn.blockers) known.emplace(blocker.entity, &blocker);
		for(const Entity other : components.FindEntitiesWithComponent<ModelRendererComponent>()){
			if(other == entity || components.HasComponent<DisabledComponent>(other) || components.HasComponent<HiddenComponent>(other)) continue;
			if(lawn.movers.contains(other.GetPackedValue()) || components.HasComponent<CharacterControllerComponent>(other)) continue;
			if(const ColliderComponent* collider = components.GetComponent<ColliderComponent>(other); collider && collider->isDynamic) continue;
			const auto found = known.find(other.GetPackedValue());
			const Shape* previous = found == known.end() ? nullptr : found->second;
			Shape shape;
			if(!MakeShape(components, other, false, shape, previous)) continue;
			if(compare && previous && !previous->SamePlace(shape)){
				lawn.movers.insert(other.GetPackedValue());
				continue;
			}
			blockers.push_back(std::move(shape));
		}
		lawn.blockers = std::move(blockers);
	}

	void AddLawn(const RenderFrameView& view, Lawn& lawn, const GrassComponent& component, ComponentRegistry& components, Entity entity,
		uint32_t contextID, std::vector<LawnDraw>& draws){
		if(!lawn.ground.bounds.Valid()) return;
		const RenderPassContext& pass = *view.passContext;
		const XMFLOAT4 camera = pass.CameraPosition;
		const render::QualityState& quality = render::QualityState::Instance();
		const int level = quality.launchOverride >= 0 ? quality.launchOverride : static_cast<int>(quality.level);
		const float viewDistance = (std::min)(component.viewDistance, 200.0f) * (level == 0 ? 0.6f : level == 1 ? 0.8f : 1.0f);
		const float density = (std::min)(component.density, 400.0f);

		uint64_t settings = lawn.ground.signature;
		for(const float value : { density, component.maxSlope, component.clearance }) Combine(settings, value);
		Combine(settings, static_cast<uint64_t>(static_cast<uint32_t>(component.seed)));
		lawn.settings = settings;

		// 近い区画から用意する。最初の 1 回は全部作り、草の無い絵を見せない。
		struct Wanted { std::pair<int, int> key; float distance; };
		std::vector<Wanted> wanted;
		const Box& area = lawn.ground.bounds;
		const auto index = [](float value){ return static_cast<int>(std::floor(value / kChunkSize)); };
		for(int z = index((std::max)(camera.z - viewDistance, area.low.z)); z <= index((std::min)(camera.z + viewDistance, area.high.z)); ++z){
			for(int x = index((std::max)(camera.x - viewDistance, area.low.x)); x <= index((std::min)(camera.x + viewDistance, area.high.x)); ++x){
				Box box;
				box.Add({ x * kChunkSize, area.low.y, z * kChunkSize });
				box.Add({ (x + 1) * kChunkSize, area.high.y, (z + 1) * kChunkSize });
				if(const float distance = DistanceTo(box, camera); distance < viewDistance) wanted.push_back({ { x, z }, distance });
			}
		}
		std::sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b){ return a.distance != b.distance ? a.distance < b.distance : a.key < b.key; });
		size_t budget = lawn.chunks.empty() ? wanted.size() : kChunksPerFrame;

		const XMMATRIX viewProjection = pass.viewMatrix * pass.projectionMatrix;
		const float fullDistance = 9.0f * (level == 0 ? 0.6f : level == 1 ? 0.8f : level == 3 ? 1.4f : 1.0f);
		constexpr float kThinning = 1.25f;
		LawnDraw draw;
		for(const Wanted& item : wanted){
			const float x = item.key.first * kChunkSize, z = item.key.second * kChunkSize;
			uint64_t signature = lawn.settings;
			for(const Shape& blocker : lawn.blockers) if(blocker.bounds.OverlapsXZ(x, z, kChunkSize)) Combine(signature, blocker.signature);
			auto found = lawn.chunks.find(item.key);
			if((found == lawn.chunks.end() || found->second.signature != signature) && budget > 0){
				--budget;
				Chunk chunk = Build(lawn, component, x, z, density);
				chunk.signature = signature;
				found = lawn.chunks.insert_or_assign(item.key, std::move(chunk)).first;
			}
			if(found == lawn.chunks.end()) continue;
			Chunk& chunk = found->second;
			chunk.lastUsed = view.frameIndex;
			if(chunk.count == 0) continue;
			Box reach = chunk.bounds;
			const float margin = component.height * 2.0f;
			reach.low = { reach.low.x - margin, reach.low.y, reach.low.z - margin };
			reach.high = { reach.high.x + margin, reach.high.y + margin, reach.high.z + margin };
			const float distance = DistanceTo(reach, camera);
			if(distance >= viewDistance || Outside(reach, viewProjection)) continue;
			const float share = std::pow((std::min)(fullDistance / (std::max)(distance, 0.01f), 1.0f), kThinning);
			draw.parts.push_back({ chunk.view, (std::min)(static_cast<UINT>(std::ceil(chunk.count * share)) + 1, chunk.count),
				distance < 6.0f ? 5.0f : distance < 16.0f ? 3.0f : 2.0f, reach });
		}
		for(auto it = lawn.chunks.begin(); it != lawn.chunks.end();) it = it->second.lastUsed + kKeepFrames < view.frameIndex ? lawn.chunks.erase(it) : std::next(it);
		if(draw.parts.empty()) return;

		CbGrass& c = draw.constants;
		XMStoreFloat4x4(&c.viewProjection, XMMatrixTranspose(viewProjection));
		c.camera = { camera.x, camera.y, camera.z, viewDistance };
		const float direction = XMConvertToRadians(component.windDirection);
		c.wind = { std::sin(direction), std::cos(direction), component.wind, PostGraphRenderer::Instance().Time() };
		c.shape = { component.height, std::clamp(component.heightVariation, 0.0f, 1.0f), component.width, std::clamp(component.patchiness, 0.0f, 1.0f) };
		c.rootColor = { component.rootColor[0], component.rootColor[1], component.rootColor[2], 0.0f };
		c.tipColor = { component.tipColor[0], component.tipColor[1], component.tipColor[2], 0.0f };
		XMFLOAT4X4 projection;
		XMStoreFloat4x4(&projection, pass.projectionMatrix);
		c.lod = { fullDistance, 1.0f, 2.0f / ((std::max)(projection._22, 0.01f) * static_cast<float>(view.height)), kThinning };
		const MaterialComponent* material = components.GetComponent<MaterialComponent>(entity);
		const uint32_t shader = material && material->ShaderID > 0 ? static_cast<uint32_t>(material->ShaderID) : 1u;
		c.object = { contextID, entity.GetIndex(), shader, MATERIAL_FLAG_USE_ENVIRONMENT_MAP };
		draw.stencil = GBufferMaterialStencilRef(shader);
		if(material){
			c.groundColor = { material->Material.BaseColor.x, material->Material.BaseColor.y, material->Material.BaseColor.z, 1.0f };
			const TextureComponent* texture = components.GetComponent<TextureComponent>(entity);
			if((material->Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) && texture && texture->m_TextureData && texture->m_TextureData->pTexture){
				draw.groundTexture = texture->m_TextureData;
				c.groundColor.w = 2.0f;
			}
		}
		CollectPushers(components, camera, draw.pushers);
		draws.push_back(std::move(draw));
	}

	Chunk Build(const Lawn& lawn, const GrassComponent& component, float x, float z, float density) const {
		Chunk chunk;
		grass::Field field(x, z, kChunkSize, kChunkCells);
		lawn.ground.ForEach([&](const grass::Point& a, const grass::Point& b, const grass::Point& c){ field.AddGround(a, b, c); });
		if(!field.HasGround()) return chunk;
		const float low = field.LowestGround(), high = field.HighestGround() + component.clearance;
		for(const Shape& blocker : lawn.blockers){
			if(!blocker.bounds.OverlapsXZ(x, z, kChunkSize) || blocker.bounds.high.y < low || blocker.bounds.low.y > high) continue;
			blocker.ForEach([&](const grass::Point& a, const grass::Point& b, const grass::Point& c){ field.AddBlocker(a, b, c); });
			field.EndBlocker(component.clearance);
		}
		const std::vector<grass::Blade> blades = field.Scatter(density, std::cos(XMConvertToRadians(std::clamp(component.maxSlope, 0.0f, 89.0f))),
			static_cast<uint32_t>(component.seed));
		if(blades.empty()) return chunk;

		ID3D11Device* device = m_context->graphics->GetDevice();
		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = static_cast<UINT>(blades.size() * sizeof(grass::Blade));
		buffer.Usage = D3D11_USAGE_IMMUTABLE;
		buffer.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		buffer.StructureByteStride = sizeof(grass::Blade);
		const D3D11_SUBRESOURCE_DATA data{ blades.data(), 0, 0 };
		if(FAILED(device->CreateBuffer(&buffer, &data, chunk.buffer.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(chunk.buffer.Get(), nullptr, chunk.view.GetAddressOf()))) return {};
		chunk.count = static_cast<UINT>(blades.size());
		for(const grass::Blade& blade : blades) chunk.bounds.Add({ blade.position.x, blade.position.y, blade.position.z });
		return chunk;
	}

	// カメラの近くの、動く物。
	static void CollectPushers(ComponentRegistry& components, const XMFLOAT4& camera, std::vector<XMFLOAT4>& pushers){
		const auto add = [&](Entity entity, float radius, bool scaled){
			const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
			if(!transform || components.HasComponent<DisabledComponent>(entity)) return;
			XMFLOAT4X4 world;
			XMStoreFloat4x4(&world, transform->CalculateWorldMatrix(transform, &components));
			const float size = scaled ? (std::max)(std::hypot(world._11, world._12, world._13), std::hypot(world._31, world._32, world._33)) : 1.0f;
			if(std::hypot(world._41 - camera.x, world._43 - camera.z) < 30.0f) pushers.push_back({ world._41, world._42, world._43, radius * size });
		};
		for(const Entity entity : components.FindEntitiesWithComponent<CharacterControllerComponent>()){
			if(const auto* controller = components.GetComponent<CharacterControllerComponent>(entity)) add(entity, controller->settings.radius * 2.2f, false);
		}
		for(const Entity entity : components.FindEntitiesWithComponent<ColliderComponent>()){
			const ColliderComponent* collider = components.GetComponent<ColliderComponent>(entity);
			if(!collider || !collider->isDynamic || collider->colliders.empty()) continue;
			const ColliderShape& shape = collider->colliders.front();
			add(entity, (shape.type == ColliderType::Box ? (std::max)(shape.size.x, shape.size.z) * 0.6f : shape.radius) * 1.3f, true);
		}
	}

	bool EnsureResources(){
		if(m_ready) return true;
		if(m_failed || !m_context || !m_context->graphics || !m_context->resource) return false;
		m_failed = true;   // 失敗したら毎 Frame 作り直さない
		ID3D11Device* device = m_context->graphics->GetDevice();
		m_vertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\GrassVS.cso");
		m_pixelShader = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\GrassPS.cso");
		if(!device || !m_vertexShader || !m_vertexShader->m_VertexShader || !m_pixelShader || !m_pixelShader->m_PixelShader) return false;

		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = sizeof(CbGrass);
		buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if(FAILED(device->CreateBuffer(&buffer, nullptr, m_constants.ReleaseAndGetAddressOf()))) return false;

		// GBuffer Pass と同じく、材質の番号を Stencil に残す。
		D3D11_DEPTH_STENCIL_DESC depth{};
		depth.DepthEnable = TRUE;
		depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		depth.StencilEnable = TRUE;
		depth.StencilReadMask = depth.StencilWriteMask = 0xff;
		depth.FrontFace = { D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS };
		depth.BackFace = depth.FrontFace;
		if(FAILED(device->CreateDepthStencilState(&depth, m_depth.ReleaseAndGetAddressOf()))) return false;

		D3D11_RASTERIZER_DESC rasterizer{};
		rasterizer.FillMode = D3D11_FILL_SOLID;
		rasterizer.CullMode = D3D11_CULL_NONE;
		rasterizer.DepthClipEnable = TRUE;
		if(FAILED(device->CreateRasterizerState(&rasterizer, m_rasterizer.ReleaseAndGetAddressOf()))) return false;
		m_failed = false;
		m_ready = true;
		return true;
	}

	void Draw(ID3D11DeviceContext* dc, std::vector<LawnDraw>& draws, ID3D11RenderTargetView* const (&targets)[6], ID3D11DepthStencilView* depth,
		uint32_t width, uint32_t height) const {
		// 後の Pass は、混ぜ方などが前のままだと思っている。
		Microsoft::WRL::ComPtr<ID3D11BlendState> oldBlend;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> oldDepth;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> oldRasterizer;
		D3D11_PRIMITIVE_TOPOLOGY oldTopology{};
		float oldFactor[4];
		UINT oldMask = 0, oldStencil = 0;
		dc->OMGetBlendState(oldBlend.GetAddressOf(), oldFactor, &oldMask);
		dc->OMGetDepthStencilState(oldDepth.GetAddressOf(), &oldStencil);
		dc->RSGetState(oldRasterizer.GetAddressOf());
		dc->IAGetPrimitiveTopology(&oldTopology);

		dc->OMSetRenderTargets(6, targets, depth);
		const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
		dc->RSSetViewports(1, &viewport);
		dc->RSSetState(m_rasterizer.Get());
		dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
		dc->IASetInputLayout(nullptr);
		dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		dc->VSSetShader(m_vertexShader->m_VertexShader.Get(), nullptr, 0);
		dc->PSSetShader(m_pixelShader->m_PixelShader.Get(), nullptr, 0);
		dc->VSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
		dc->PSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
		for(LawnDraw& lawn : draws){
			dc->OMSetDepthStencilState(m_depth.Get(), lawn.stencil);
			ID3D11ShaderResourceView* const ground = lawn.groundTexture ? lawn.groundTexture->pTexture.Get() : nullptr;
			dc->VSSetShaderResources(1, 1, &ground);
			for(const LawnDraw::Part& part : lawn.parts){
				CbGrass& c = lawn.constants;
				c.lod.y = part.segments;
				c.counts.x = 0;
				for(const XMFLOAT4& p : lawn.pushers){
					if(c.counts.x == kMaxPushers) break;
					if(p.x + p.w < part.bounds.low.x || p.x - p.w > part.bounds.high.x || p.z + p.w < part.bounds.low.z || p.z - p.w > part.bounds.high.z) continue;
					c.pushers[c.counts.x++] = p;
				}
				dc->UpdateSubresource(m_constants.Get(), 0, nullptr, &c, 0, 0);
				dc->VSSetShaderResources(0, 1, part.view.GetAddressOf());
				dc->DrawInstanced(static_cast<UINT>(part.segments) * 2 + 1, part.count, 0, 0);
			}
		}

		ID3D11ShaderResourceView* const none[2] = {};
		dc->VSSetShaderResources(0, 2, none);
		dc->OMSetRenderTargets(0, nullptr, nullptr);
		dc->IASetPrimitiveTopology(oldTopology);
		dc->RSSetState(oldRasterizer.Get());
		dc->OMSetDepthStencilState(oldDepth.Get(), oldStencil);
		dc->OMSetBlendState(oldBlend.Get(), oldFactor, oldMask);
	}

	SceneManagerContext* m_context = nullptr;
	std::map<std::pair<uint32_t, uint64_t>, Lawn> m_lawns;
	std::shared_ptr<VertexShaderData> m_vertexShader;
	std::shared_ptr<PixelShaderData> m_pixelShader;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depth;
	Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizer;
	bool m_ready = false;
	bool m_failed = false;
};

RENDER_FEATURE_REGISTER(GrassFeature);
