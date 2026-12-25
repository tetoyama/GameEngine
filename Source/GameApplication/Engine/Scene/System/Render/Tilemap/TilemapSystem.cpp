#include "TilemapSystem.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "Graphics/graphicsContext.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/spriteAnimatorComponent.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Component/tilemapComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/System/Render/Terrain/TerrainMeshUpload.h"

namespace {

// 画像の大きさや拡大のしかたが変わったら、端の寄せ方が変わるので作り直す。
std::uint64_t TextureKey(const TextureComponent* texture){
	if(!texture || !texture->m_TextureData) return 1;
	return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(texture->m_TextureData->Width)) << 33) ^
		(static_cast<std::uint64_t>(static_cast<std::uint32_t>(texture->m_TextureData->Height)) << 2) ^ (texture->PointFilter ? 3u : 2u);
}

void BuildMesh(const TilemapComponent& map, const TextureComponent* texture, std::vector<VERTEX_3D>& vertices, std::vector<std::uint32_t>& indices){
	// ドット絵は端のほんの少し内側、なめらかに拡大する画像は半ドット内側から切り出す。
	const float inset = texture && texture->PointFilter ? 0.02f : 0.5f;
	const float width = texture && texture->m_TextureData && texture->m_TextureData->Width > 0 ? static_cast<float>(texture->m_TextureData->Width) : 256.0f;
	const float height = texture && texture->m_TextureData && texture->m_TextureData->Height > 0 ? static_cast<float>(texture->m_TextureData->Height) : 256.0f;
	const float size = map.tileSize;
	for(int r = 0; r < map.rows; ++r) for(int c = 0; c < map.columns; ++c){
		const int tile = map.GetTile(c, r);
		if(tile < 0) continue;
		const tilemap::UV uv = tilemap::TileUV(tile, map.atlasColumns, map.atlasRows, inset / width, inset / height);
		const float x = static_cast<float>(c) * size, y = static_cast<float>(map.rows - 1 - r) * size;
		const auto base = static_cast<std::uint32_t>(vertices.size());
		const auto add = [&](float px, float py, float u, float v){
			VERTEX_3D vertex{};
			vertex.Position = {px, py, 0.0f};
			vertex.Normal = {0.0f, 0.0f, -1.0f};
			vertex.Tangent = {1.0f, 0.0f, 0.0f};
			vertex.Diffuse = {1.0f, 1.0f, 1.0f, 1.0f};
			vertex.TexCoord = {u, v};
			vertices.push_back(vertex);
		};
		add(x, y + size, uv.u0, uv.v0);
		add(x + size, y + size, uv.u1, uv.v0);
		add(x, y, uv.u0, uv.v1);
		add(x + size, y, uv.u1, uv.v1);
		for(const std::uint32_t i : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(base + i);
	}
}

template<typename F>
void ForEachScene(SceneManagerContext* context, F&& body){
	if(!context || !context->sceneManager) return;
	for(auto& [name, scene] : context->sceneManager->GetActiveScenes()){
		(void)name;
		SceneContext* sceneContext = scene ? scene->GetSceneContext() : nullptr;
		if(sceneContext && sceneContext->component) body(*sceneContext->component);
	}
}

} // namespace

void TilemapSystem::RegisterTasks(SystemScheduleBuilder& builder){
	SystemAccess animate;
	animate.WriteComponent<SpriteAnimatorComponent>().WriteComponent<TextureComponent>().ReadResource<SceneManager>();
	builder.AddTask("TilemapSystem.Sprite.Animate", SystemTaskDomain::Editor, SystemPhase::Earliest, 0, std::move(animate), ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext& context){ Animate(context.deltaTime); });

	SystemAccess build;
	build
		.WriteComponent<TilemapComponent>()
		.WriteComponent<ColliderComponent>()
		.ReadComponent<TextureComponent>()
		.ReadResource<SceneManager>()
		.WriteResource<GraphicsContext>();
	builder.AddTask("TilemapSystem.Mesh.Build", SystemTaskDomain::Render, SystemPhase::Early, 0, std::move(build), ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){ BuildMeshes(); });
}

void TilemapSystem::BuildMeshes(){
	if(!m_context || !m_context->graphics) return;
	ForEachScene(m_context, [&](ComponentRegistry& components){
		for(const Entity entity : components.FindEntitiesWithComponent<TilemapComponent>()){
			TilemapComponent* map = components.GetComponent<TilemapComponent>(entity);
			if(!map) continue;
			const TextureComponent* texture = components.GetComponent<TextureComponent>(entity);
			const std::uint64_t key = TextureKey(texture);
			if(map->builtRevision == map->revision && map->builtTexture == key) continue;

			std::vector<VERTEX_3D> vertices;
			std::vector<std::uint32_t> indices;
			BuildMesh(*map, texture, vertices, indices);
			if(!map->meshRenderer) map->meshRenderer = std::make_shared<MeshRendererComponent>();
			MeshData& mesh = map->meshRenderer->mesh;
			if(indices.empty()) mesh.meshCount = mesh.indexCount = 0;
			else if(!TerrainMeshUpload::Upload(*m_context->graphics, *map->meshRenderer, vertices, indices)) continue;   // 次のフレームでやり直す
			mesh.SetLocalBounds({0.0f, 0.0f, -0.01f},
				{static_cast<float>(map->columns) * map->tileSize, static_cast<float>(map->rows) * map->tileSize, 0.01f});

			// 形が変わった時だけ当たり判定も作り直す。最初の 1 回は物理側が作っている。
			ColliderComponent* collider = components.GetComponent<ColliderComponent>(entity);
			if(collider && map->builtRevision != 0 && map->builtRevision != map->revision) collider->needsUpdate = true;
			map->builtRevision = map->revision;
			map->builtTexture = key;
		}
	});
}

void TilemapSystem::Animate(float deltaTime){
	if(!m_context || !m_context->sceneManager || m_context->sceneManager->State != SceneManagerState::Playing) return;
	ForEachScene(m_context, [&](ComponentRegistry& components){
		for(const Entity entity : components.FindEntitiesWithComponent<SpriteAnimatorComponent>()){
			SpriteAnimatorComponent* animator = components.GetComponent<SpriteAnimatorComponent>(entity);
			TextureComponent* texture = components.GetComponent<TextureComponent>(entity);
			if(!animator || !texture || components.HasComponent<DisabledComponent>(entity)) continue;
			// Script が clip を直接書き換えた時も、最初のコマから。
			if(animator->playing != animator->clip){
				animator->playing = animator->clip;
				animator->time = 0.0f;
			}
			const int frame = animator->Frame();
			if(frame >= 0) texture->AnimationNum = frame;
			animator->time += deltaTime * animator->speed;
		}
	});
}
