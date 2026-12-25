#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <DirectXMath.h>

#include "Backends/myVector3.h"
#include "Diagnostics/PerfCounters.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/ChangeTracking/ChangeTrackingSettings.h"
#include "Scene/ChangeTracking/TransformWorldCache.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Component/RenderLayerComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/meshRendererComponent.h"
#include "Scene/Component/BillBoardRendererComponent.h"
#include "Scene/Component/2DspriteRendererComponent.h"
#include "Scene/Component/terrainComponent.h"
#include "Scene/Component/tilemapComponent.h"
#include "Scene/Component/waveComponent.h"
#include "Scene/Component/particleComponent.h"
#include "Scene/Component/EffectComponent.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Component/environmentMapComponent.h"
#include "System/Render/RenderSystem/renderLayer.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketTransformDX11.h"
#include "System/Render/RenderSystem/RenderPacket/StaticBatchResourceKey.h"
#include "System/Render/RenderSystem/RenderWorld/RenderWorld.h"

struct RenderWorldExtractionTelemetry {
	std::uint64_t generation = 0;
	std::size_t sceneCount = 0;
	std::size_t entityCount = 0;
	std::size_t packetCount = 0;
	// ISSUE-052
	bool fullRebuild = true;
	std::size_t movedEntities = 0;
};

namespace RenderWorldExtractionDetail {

// Packetの内容 (Transform以外) を決める入力値。Frameごとに作り、前回値とmemcmpで比べる。
// 値が同じならExtract + Mergeの結果も同じ。padding込みで比較するので必ずZero初期化する。
struct RenderInputSnapshot {
	std::int32_t layer;
	std::int32_t orderInLayer;
	std::int32_t shaderID;
	std::uint32_t customMaterialCount;
	std::uint64_t customMaterialHash;
	const void* textureData;
	const void* textureView;
	float uvSliceX;
	float uvSliceY;
	std::int32_t uvAnimation;
	std::uint32_t modelFlags;
	const void* model;
	const void* aiScene;
	std::uint64_t geometryRevision;
	std::uint64_t modelRuntimeRevision;
	const void* subMeshDefinitions;
	std::uint64_t subMeshDefinitionCount;
	const void* importedMaterials;
	std::uint64_t importedMaterialCount;
	std::uint64_t meshGeometryCount;
	std::uint64_t modelTextureCount;
	std::uint64_t subMeshStateHash;
	std::uint64_t meshGeometryKey;
	std::uint64_t meshLocalBoundsRevision;
	const void* meshTextureData;
	const void* meshTextureView;
	std::uint64_t surfaceKey;
	std::uint64_t graphKey;

	RenderInputSnapshot() noexcept {
		std::memset(this, 0, sizeof(RenderInputSnapshot));
	}
	// paddingも含めて写す (memberwiseのcopyはpaddingを写さない)。
	RenderInputSnapshot(const RenderInputSnapshot& other) noexcept {
		std::memcpy(this, &other, sizeof(RenderInputSnapshot));
	}
	RenderInputSnapshot& operator=(const RenderInputSnapshot& other) noexcept {
		std::memcpy(this, &other, sizeof(RenderInputSnapshot));
		return *this;
	}

	bool SameBits(const RenderInputSnapshot& other) const noexcept {
		return std::memcmp(this, &other, sizeof(RenderInputSnapshot)) == 0;
	}
};

// MaterialComponent::Material の値 (色・Emissive等)。Packetの内容のうちこれに依存するのは
// Static Batch候補のKey (MakeMaterialStateKey) と、Legacy単一MaterialのModel Descriptor
// (ModelMaterialResolver::ApplyLegacySingleMaterialOverride)。候補でないEntityでは値が
// 変わっても全件抽出せず、そのDescriptorだけを解決し直す。
struct MaterialValueSnapshot {
	std::uint32_t materialFlags = 0;
	float material[11] = {};

	bool SameBits(const MaterialValueSnapshot& other) const noexcept {
		return std::memcmp(this, &other, sizeof(MaterialValueSnapshot)) == 0;
	}
};
static_assert(sizeof(MaterialValueSnapshot) == 48);

struct EntityRecord {
	Entity entity{};
	TransformComponent* transform = nullptr;
	const RenderLayerComponent* layer = nullptr;
	const OrderInLayerComponent* order = nullptr;
	const MaterialComponent* material = nullptr;
	const TextureComponent* texture = nullptr;
	const ModelRendererComponent* model = nullptr;
	const MeshRendererComponent* mesh = nullptr;
	RenderInputSnapshot inputs;
	MaterialValueSnapshot materialValues;
	std::string modelFilePath;
	std::uint64_t worldRevision = 0;
	std::uint64_t localRevision = 0;
	std::uint64_t parentWorldRevision = 0;
	std::uint32_t firstPacket = 0;
	std::uint32_t packetCount = 0;
	bool movedLastFrame = false;
};

struct SceneRecordSet {
	std::uint32_t contextID = 0;
	std::string name;
	SceneContext* context = nullptr;
	ComponentRegistry* registry = nullptr;
	std::uint64_t registryInstance = 0;
	std::uint64_t registryStructureVersion = 0;
	std::uint64_t entityStructureVersion = 0;
	std::vector<EntityRecord> records;
	// records[i]のPacketは packetIndices[firstPacket .. firstPacket + packetCount)。
	std::vector<std::uint32_t> packetIndices;
};

struct ExtractionState {
	bool valid = false;
	std::vector<SceneRecordSet> scenes;
};

struct SceneEntry {
	std::uint32_t contextID = 0;
	std::string name;
	SceneContext* context = nullptr;
};

inline std::uint64_t PointerKey(const void* pointer) noexcept {
	return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer));
}

inline void CombineTextureBindings(
	std::uint64_t& hash,
	const MaterialDescriptor& descriptor
) noexcept {
	using StaticBatchResourceKey::Combine;
	using StaticBatchResourceKey::CombineFloat;
	using StaticBatchResourceKey::HashString;
	Combine(hash, static_cast<std::uint64_t>(descriptor.textures.size()));
	for(const MaterialTextureBinding& binding : descriptor.textures){
		Combine(hash, static_cast<std::uint64_t>(binding.semantic));
		Combine(hash, static_cast<std::uint64_t>(binding.colorSpace));
		Combine(hash, HashString(binding.assetPath));
		Combine(hash, HashString(binding.sourcePath));
		Combine(hash, binding.sourceTextureIndex);
		Combine(hash, binding.uvChannel);
		CombineFloat(hash, binding.uvScale[0]);
		CombineFloat(hash, binding.uvScale[1]);
		CombineFloat(hash, binding.uvOffset[0]);
		CombineFloat(hash, binding.uvOffset[1]);
		CombineFloat(hash, binding.uvRotation);
		CombineFloat(hash, binding.strength);
		Combine(hash, binding.embedded ? 1ull : 0ull);
	}
}

inline RenderInputSnapshot CaptureInputs(const EntityRecord& record) noexcept {
	RenderInputSnapshot inputs;
	inputs.layer = record.layer ? static_cast<std::int32_t>(record.layer->layer) : -1;
	inputs.orderInLayer = record.order ? record.order->order : 0;
	if(const MaterialComponent* material = record.material){
		inputs.shaderID = material->ShaderID;
		inputs.graphKey = material->graph.Key();
		inputs.customMaterialCount =
			static_cast<std::uint32_t>(material->materials.size());
		if(!material->materials.empty()){
			std::uint64_t hash = 0x435553544f4d4d41ull;
			for(const CustomMaterialEntry& entry : material->materials){
				StaticBatchResourceKey::Combine(hash, static_cast<std::uint64_t>(entry.id));
				StaticBatchResourceKey::CombineMaterialDescriptor(hash, entry.inlineMaterial);
				CombineTextureBindings(hash, entry.inlineMaterial);
			}
			inputs.customMaterialHash = hash;
		}
	} else {
		inputs.shaderID = -1;
	}
	if(const TextureComponent* texture = record.texture){
		inputs.textureData = texture->m_TextureData.get();
		inputs.textureView = texture->m_TextureData
			? static_cast<const void*>(texture->m_TextureData->pTexture.Get())
			: nullptr;
		inputs.uvSliceX = texture->UV_Slice_X;
		inputs.uvSliceY = texture->UV_Slice_Y;
		// Batch の Key に入る Model だけ。Sprite 類は描く時に読むので、コマが進んでも抽出をやり直さない。
		inputs.surfaceKey = record.model ? texture->SurfaceKey() : 0;
		inputs.uvAnimation = record.model ? texture->AnimationNum * 2 + (texture->FlipX ? 1 : 0) : 0;
	}
	if(const ModelRendererComponent* renderer = record.model){
		const ModelData* model = renderer->model.get();
		inputs.model = model;
		inputs.modelRuntimeRevision = renderer->modelRuntimeRevision;
		inputs.modelFlags = renderer->isBlender ? 1u : 0u;
		if(model){
			inputs.aiScene = model->AiScene;
			inputs.geometryRevision = model->GetGeometryRevision();
			inputs.subMeshDefinitions = model->SubMeshes.data();
			inputs.subMeshDefinitionCount = model->SubMeshes.size();
			inputs.importedMaterials = model->ImportedMaterials.data();
			inputs.importedMaterialCount = model->ImportedMaterials.size();
			inputs.meshGeometryCount = model->MeshGeometry.size();
			inputs.modelTextureCount = model->m_Texture.size();
			inputs.modelFlags |= model->AreMaterialDefinitionsNormalized() ? 2u : 0u;
			inputs.modelFlags |= model->SetTexture ? 4u : 0u;
		}
		std::uint64_t hash = 0x5355424d45534853ull;
		StaticBatchResourceKey::Combine(hash, renderer->subMeshes.size());
		for(const ModelSubMeshRenderState& state : renderer->subMeshes){
			StaticBatchResourceKey::Combine(hash, state.subMeshID);
			StaticBatchResourceKey::Combine(hash,
				(state.visible ? 1ull : 0ull) | (state.castShadow ? 2ull : 0ull));
			StaticBatchResourceKey::Combine(hash, static_cast<std::uint64_t>(state.material.source));
			StaticBatchResourceKey::Combine(hash, state.material.customMaterialID);
		}
		inputs.subMeshStateHash = hash;
	}
	if(const MeshRendererComponent* mesh = record.mesh){
		inputs.meshGeometryKey = mesh->mesh.geometryResourceKey;
		inputs.meshLocalBoundsRevision = mesh->mesh.localBoundsRevision;
		inputs.meshTextureData = mesh->mesh.m_TextureData;
		inputs.meshTextureView = mesh->mesh.m_TextureData
			? static_cast<const void*>(mesh->mesh.m_TextureData->pTexture.Get())
			: nullptr;
	}
	return inputs;
}

inline MaterialValueSnapshot CaptureMaterialValues(const EntityRecord& record) noexcept {
	MaterialValueSnapshot values;
	if(const MaterialComponent* material = record.material){
		values.materialFlags = material->Material.MaterialFlags;
		values.material[0] = material->Material.BaseColor.x;
		values.material[1] = material->Material.BaseColor.y;
		values.material[2] = material->Material.BaseColor.z;
		values.material[3] = material->Material.BaseColor.w;
		values.material[4] = material->Material.Metallic;
		values.material[5] = material->Material.Roughness;
		values.material[6] = material->Material.AO;
		values.material[7] = material->Material.EmissiveColor.x;
		values.material[8] = material->Material.EmissiveColor.y;
		values.material[9] = material->Material.EmissiveColor.z;
		values.material[10] = material->Material.EmissiveIntensity;
	}
	return values;
}

// 全件抽出になった理由 (perf counter render.extract.rebuildReason)。
enum class RebuildReason : std::uint32_t {
	None = 0,
	NoState = 1,          // 初回・off→on・前Frameが未公開
	SceneOrStructure = 2, // Scene構成、Component追加削除、Entity生成破棄
	RenderInputs = 3,     // Layer / Shader / Texture / Model / Mesh 等
	StaticMaterial = 4,   // Static Batch候補のMaterial値
	Other = 5,
};

// Transformから描画PacketのTransform Snapshotを作る (前Frame行列以外)。
// worldsがあればWorld行列をCacheから読む。CacheもCalculateWorldMatrixで作るので結果は同じ。
inline RenderPacketTransformSnapshot MakeTransformSnapshot(
	Entity entity,
	const TransformComponent& transform,
	ComponentRegistry* components,
	const TransformWorldCache* worlds
){
	RenderPacketTransformSnapshot snapshot;
	snapshot.position[0] = transform.position.x;
	snapshot.position[1] = transform.position.y;
	snapshot.position[2] = transform.position.z;

	const TransformWorldCache::Entry* worldEntry = worlds ? worlds->Find(entity) : nullptr;
	const DirectX::XMMATRIX worldMatrix = worldEntry
		? TransformWorldCache::LoadWorld(*worldEntry)
		: transform.CalculateWorldMatrix(&transform, components);
	{
		DirectX::XMFLOAT4X4 world{};
		DirectX::XMStoreFloat4x4(&world, worldMatrix);
		snapshot.worldPosition[0] = world._41;
		snapshot.worldPosition[1] = world._42;
		snapshot.worldPosition[2] = world._43;
	}
	const DirectX::XMFLOAT4& rotation = transform.GetRotation();
	snapshot.rotation[0] = rotation.x;
	snapshot.rotation[1] = rotation.y;
	snapshot.rotation[2] = rotation.z;
	snapshot.rotation[3] = rotation.w;
	snapshot.scale[0] = transform.scale.x;
	snapshot.scale[1] = transform.scale.y;
	snapshot.scale[2] = transform.scale.z;
	StoreRenderPacketMatrix(snapshot.worldMatrix, worldMatrix);
	snapshot.previousWorldMatrix = snapshot.worldMatrix;
	snapshot.hasPreviousWorld = false;
	if(transform.parent){
		if(TransformComponent* parentTransform =
			components->GetComponent<TransformComponent>(transform.parent)){
			const TransformWorldCache::Entry* parentEntry =
				worlds ? worlds->Find(transform.parent) : nullptr;
			StoreRenderPacketMatrix(
				snapshot.parentWorldMatrix,
				parentEntry
					? TransformWorldCache::LoadWorld(*parentEntry)
					: parentTransform->CalculateWorldMatrix(parentTransform, components)
			);
			snapshot.hasParentWorld = true;
		}
	}
	return snapshot;
}

} // namespace RenderWorldExtractionDetail

// ECS World / ComponentRegistryからFrame-local Render Packetを抽出する責務。
// RenderSystemはTaskの起動とGeneration更新だけを行い、Component走査を持たない。
//
// ISSUE-052: 差分更新。
//   Registryの構造 (Component追加・削除、Entity生成・破棄)、Scene構成、各Entityの
//   描画入力 (RenderInputSnapshot) が前Frameと同じなら、前Frameに公開したPacket列を
//   そのまま使い、World行列 (TransformWorldCache の revision) が変わったEntityの
//   Packet Transformだけを書き換える。どれかが変わったFrameは従来どおり全件を作り直す。
//   --render-change-tracking off で常に全件 (従来の処理そのもの)、verify で毎Frame比較。
class RenderWorldExtraction final {
public:
	RenderWorldExtraction() = delete;

	static RenderWorldExtractionTelemetry Extract(
		SceneManager* sceneManager,
		RenderWorld& renderWorld,
		std::uint64_t generation
	){
		using namespace RenderWorldExtractionDetail;
		const std::vector<SceneEntry> scenes = CollectScenes(sceneManager);

		if(!ChangeTracking::Enabled()){
			renderWorld.ExtractionStateSlot().reset();
			return ExtractFull(scenes, renderWorld, generation, nullptr, {});
		}

		std::shared_ptr<void>& slot = renderWorld.ExtractionStateSlot();
		if(!slot) slot = std::make_shared<ExtractionState>();
		ExtractionState& state = *static_cast<ExtractionState*>(slot.get());

		// Scene毎のTransformWorldCacheを同期し、Extractionの間lockを保持する
		// (Bounds.Updateが別Workerで同じCacheをSyncするため)。
		std::vector<TransformWorldCache*> worlds;
		std::vector<std::unique_lock<std::mutex>> worldLocks;
		worlds.reserve(scenes.size());
		worldLocks.reserve(scenes.size());
		for(const SceneEntry& scene : scenes){
			TransformWorldCache& cache = GetTransformWorldCache(*scene.context->component);
			worldLocks.push_back(cache.Sync(*scene.context->component));
			worlds.push_back(&cache);
		}

		std::vector<std::pair<std::uint32_t, std::uint32_t>> moved;
		RenderWorldExtractionTelemetry telemetry;
		RebuildReason reason = RebuildReason::None;
		if(TryReuse(scenes, worlds, state, renderWorld, generation, moved, telemetry, reason)){
			if(ChangeTracking::VerifyEnabled()){
				VerifyAgainstFull(scenes, worlds, renderWorld, generation);
			}
		} else {
			telemetry = ExtractFull(scenes, renderWorld, generation, &state, worlds);
		}

		diagnostics::SetPerfCounter("render.extract.fullRebuild", telemetry.fullRebuild ? 1.0 : 0.0);
		diagnostics::SetPerfCounter("render.extract.movedEntities", static_cast<double>(telemetry.movedEntities));
		diagnostics::SetPerfCounter("render.extract.rebuildReason", static_cast<double>(reason));
		diagnostics::SetPerfCounter("render.changeTracking.mismatches",
			static_cast<double>(ChangeTracking::MismatchCount()));
		return telemetry;
	}

	static void Publish(
		RenderWorld& renderWorld,
		std::uint64_t generation,
		std::span<const RenderPacketWorkerBuffer> workerBuffers
	){
		renderWorld.BeginFrame(generation);
		renderWorld.Publish(workerBuffers);
	}

private:
	using SceneEntry = RenderWorldExtractionDetail::SceneEntry;
	using ExtractionState = RenderWorldExtractionDetail::ExtractionState;
	using SceneRecordSet = RenderWorldExtractionDetail::SceneRecordSet;
	using EntityRecord = RenderWorldExtractionDetail::EntityRecord;

	static std::vector<SceneEntry> CollectScenes(SceneManager* sceneManager){
		std::vector<SceneEntry> scenes;
		if(sceneManager){
			for(const auto& [sceneName, scene] : sceneManager->GetActiveScenes()){
				if(!scene) continue;
				SceneContext* context = scene->GetSceneContext();
				if(!context || !context->component || context->contextID == 0) continue;
				scenes.push_back({context->contextID, sceneName, context});
			}
		}

		std::sort(
			scenes.begin(),
			scenes.end(),
			[](const SceneEntry& lhs, const SceneEntry& rhs){
				if(lhs.contextID != rhs.contextID) return lhs.contextID < rhs.contextID;
				return lhs.name < rhs.name;
			}
		);
		return scenes;
	}

	// 全件抽出。stateがあれば差分更新用のRecordも作る。
	// previousSourceがnullならMotion Vector用の前Frame行列を交換しない (Verify用)。
	static RenderWorldExtractionTelemetry ExtractFull(
		const std::vector<SceneEntry>& scenes,
		RenderWorld& renderWorld,
		std::uint64_t generation,
		ExtractionState* state,
		const std::vector<TransformWorldCache*>& worlds
	){
		std::array<RenderPacketWorkerBuffer, 1> workerBuffers{
			RenderPacketWorkerBuffer(0)
		};
		const RenderWorldExtractionTelemetry telemetry = BuildPackets(
			scenes, workerBuffers[0], &renderWorld, state, worlds
		);
		Publish(renderWorld, generation, workerBuffers);
		if(state){
			MapPublishedPackets(*state, renderWorld.Packets());
		}
		RenderWorldExtractionTelemetry result = telemetry;
		result.generation = generation;
		result.packetCount = workerBuffers[0].Size();
		result.fullRebuild = true;
		return result;
	}

	static RenderWorldExtractionTelemetry BuildPackets(
		const std::vector<SceneEntry>& scenes,
		RenderPacketWorkerBuffer& worker,
		RenderWorld* previousSource,
		ExtractionState* state,
		const std::vector<TransformWorldCache*>& worlds
	){
		using namespace RenderWorldExtractionDetail;
		RenderWorldExtractionTelemetry telemetry;
		std::uint64_t stableSequence = 0;
		telemetry.sceneCount = scenes.size();

		if(state){
			state->valid = false;
			state->scenes.clear();
			state->scenes.resize(scenes.size());
		}

		if(previousSource) previousSource->BeginPreviousTransformFrame();
		for(std::size_t sceneIndex = 0; sceneIndex < scenes.size(); ++sceneIndex){
			const SceneEntry& sceneEntry = scenes[sceneIndex];
			ComponentRegistry* components = sceneEntry.context->component;
			const TransformWorldCache* sceneWorlds =
				sceneIndex < worlds.size() ? worlds[sceneIndex] : nullptr;
			auto entities = components->FindEntitiesWithComponent<TransformComponent>();
			std::sort(
				entities.begin(),
				entities.end(),
				[](Entity lhs, Entity rhs){
					return lhs.GetPackedValue() < rhs.GetPackedValue();
				}
			);

			SceneRecordSet* sceneRecords = nullptr;
			if(state){
				sceneRecords = &state->scenes[sceneIndex];
				sceneRecords->contextID = sceneEntry.contextID;
				sceneRecords->name = sceneEntry.name;
				sceneRecords->context = sceneEntry.context;
				sceneRecords->registry = components;
				sceneRecords->registryInstance = GetRegistryInstanceId(*components);
				sceneRecords->registryStructureVersion = components->GetRegistryStructureVersion();
				sceneRecords->entityStructureVersion = components->GetEntityStructureVersion();
				sceneRecords->records.reserve(entities.size());
			}

			telemetry.entityCount += entities.size();
			worker.Reserve(worker.Packets().size() + entities.size());
			for(Entity entity : entities){
				TransformComponent* transform =
					components->GetComponent<TransformComponent>(entity);
				if(!transform) continue;

				// Entityのmaskを1回だけ引き、持っているComponentだけをStorageから取る
				// (ISSUE-030: 既定のSparseStable Storageは1回ごとにhash検索になるため)。
				const auto& entityMasks = components->GetEntityMasks();
				const auto maskIterator = entityMasks.find(entity);
				const ComponentMask* entityMask =
					maskIterator != entityMasks.end() ? &maskIterator->second : nullptr;
				auto findComponent = [&]<typename T>() -> T* {
					if(entityMask &&
					   !TestComponentMaskBit(*entityMask, ComponentType::Get<T>())){
						return nullptr;
					}
					return components->GetComponent<T>(entity);
				};
				const RenderLayerComponent* layerComponent =
					findComponent.template operator()<RenderLayerComponent>();
				const OrderInLayerComponent* orderComponent =
					findComponent.template operator()<OrderInLayerComponent>();
				MaterialComponent* materialComponent =
					findComponent.template operator()<MaterialComponent>();
				TextureComponent* textureComponent =
					findComponent.template operator()<TextureComponent>();
				ModelRendererComponent* modelRenderer =
					findComponent.template operator()<ModelRendererComponent>();
				MeshRendererComponent* meshRenderer =
					findComponent.template operator()<MeshRendererComponent>();
				SpriteRendererComponent* spriteRenderer =
					findComponent.template operator()<SpriteRendererComponent>();
				BillBoardRendererComponent* billboardRenderer =
					findComponent.template operator()<BillBoardRendererComponent>();
				ParticleComponent* particle =
					findComponent.template operator()<ParticleComponent>();
				TerrainComponent* terrain =
					findComponent.template operator()<TerrainComponent>();
				TilemapComponent* tilemap =
					findComponent.template operator()<TilemapComponent>();
				WaveComponent* wave =
					findComponent.template operator()<WaveComponent>();
				EffectComponent* effect =
					findComponent.template operator()<EffectComponent>();
				const bool isEnvironmentMap =
					findComponent.template operator()<EnvironmentMapComponent>() != nullptr;

				const RenderLayer layer = layerComponent
					? layerComponent->layer
					: RenderLayer::Opaque3D;
				const std::int32_t orderInLayer = orderComponent
					? orderComponent->order
					: 0;
				const std::uint32_t materialKey = materialComponent
					? static_cast<std::uint32_t>((std::max)(0, materialComponent->ShaderID))
					: 0u;

				// World行列は1回だけ求め、World位置もそこから取る (GetWorldPositionと同値。ISSUE-030)。
				// ISSUE-052: TransformWorldCacheがあればそこから読む (同じ関数で計算済み)。
				RenderPacketTransformSnapshot snapshot = MakeTransformSnapshot(
					entity, *transform, components, sceneWorlds
				);
				if(previousSource){
					snapshot.hasPreviousWorld = previousSource->ExchangePreviousWorld(
						sceneEntry.contextID,
						entity.GetPackedValue(),
						snapshot.worldMatrix,
						snapshot.previousWorldMatrix
					);
				}

				if(sceneRecords){
					EntityRecord record;
					record.entity = entity;
					record.transform = transform;
					record.layer = layerComponent;
					record.order = orderComponent;
					record.material = materialComponent;
					record.texture = textureComponent;
					record.model = modelRenderer;
					record.mesh = meshRenderer;
					record.inputs = CaptureInputs(record);
					record.materialValues = CaptureMaterialValues(record);
					if(modelRenderer) record.modelFilePath = modelRenderer->modelFilePath;
					if(const TransformWorldCache::Entry* worldEntry =
						sceneWorlds ? sceneWorlds->Find(entity) : nullptr){
						record.worldRevision = worldEntry->worldRevision;
						record.localRevision = worldEntry->localRevision;
					}
					record.parentWorldRevision = ParentWorldRevision(*transform, sceneWorlds);
					// 前Frame行列が今の行列と違うPacketは、次の差分Frameで揃える。
					record.movedLastFrame = !snapshot.hasPreviousWorld ||
						!SameMatrix(snapshot.previousWorldMatrix, snapshot.worldMatrix);
					sceneRecords->records.push_back(std::move(record));
				}

				auto appendPacket = [&](RenderPacketKind kind){
					RenderPacket packet;
					packet.sceneContextID = sceneEntry.contextID;
					packet.entity = entity;
					packet.kind = kind;
					const RenderLayer effectiveLayer = ResolveRenderPacketLayer(layer, kind);
					packet.layer = effectiveLayer;
					packet.passMask = ResolveRenderPacketPasses(effectiveLayer, kind);
					if(isEnvironmentMap){
						packet.passMask = RemoveRenderPacketPass(
							packet.passMask,
							RenderPacketPassMask::Shadow
						);
					}
					packet.materialKey = materialKey;
					packet.orderInLayer = orderInLayer;
					packet.sortKey = MakeRenderPacketSortKey(
						effectiveLayer,
						kind,
						materialKey,
						orderInLayer
					);
					packet.stableSequence = stableSequence++;
					packet.transform = snapshot;
					if(kind == RenderPacketKind::Model && modelRenderer){
						packet.modelResource = modelRenderer->model;
					}
					packet.bindings.sceneContext = sceneEntry.context;
					packet.bindings.transform = transform;
					packet.bindings.material = materialComponent;
					packet.bindings.texture = textureComponent;
					packet.bindings.modelRenderer = modelRenderer;
					packet.bindings.meshRenderer = meshRenderer;
					packet.bindings.spriteRenderer = spriteRenderer;
					packet.bindings.billboardRenderer = billboardRenderer;
					packet.bindings.particle = particle;
					packet.bindings.terrain = terrain;
					packet.bindings.tilemap = tilemap;
					packet.bindings.wave = wave;
					packet.bindings.effect = effect;
					worker.Add(std::move(packet));
				};

				if(modelRenderer) appendPacket(RenderPacketKind::Model);
				if(meshRenderer) appendPacket(RenderPacketKind::Mesh);
				if(spriteRenderer) appendPacket(RenderPacketKind::Sprite);
				if(billboardRenderer) appendPacket(RenderPacketKind::Billboard);
				if(particle) appendPacket(RenderPacketKind::Particle);
				if(terrain || tilemap) appendPacket(RenderPacketKind::Terrain);
				if(wave) appendPacket(RenderPacketKind::Wave);
				// Effekseer は Render Packet にしない（Features/Effekseer が View ごとにまとめて描く）。
			}
		}

		if(previousSource) previousSource->EndPreviousTransformFrame();
		telemetry.packetCount = worker.Size();
		if(state) state->valid = true;
		return telemetry;
	}

	// 親のworldRevision。親が無ければ0、追跡できない親 (Transformなし等) は毎Frame変化扱い。
	static std::uint64_t ParentWorldRevision(
		const TransformComponent& transform,
		const TransformWorldCache* worlds
	) noexcept {
		if(!transform.parent) return 0;
		const TransformWorldCache::Entry* parent =
			worlds ? worlds->Find(transform.parent) : nullptr;
		return parent ? parent->worldRevision : (std::numeric_limits<std::uint64_t>::max)();
	}

	// 公開後 (Merge・Sortの後) のPacket indexをRecordへ対応付ける。
	static void MapPublishedPackets(
		ExtractionState& state,
		const RenderPacketFrameBuffer& frame
	){
		const std::vector<RenderPacket>& packets = frame.Packets();
		for(SceneRecordSet& scene : state.scenes){
			std::uint32_t maxIndex = 0;
			for(const EntityRecord& record : scene.records){
				maxIndex = (std::max)(maxIndex, record.entity.GetIndex());
			}
			constexpr std::uint32_t none = (std::numeric_limits<std::uint32_t>::max)();
			std::vector<std::uint32_t> recordByEntity(
				scene.records.empty() ? 0 : static_cast<std::size_t>(maxIndex) + 1,
				none
			);
			for(std::uint32_t index = 0; index < scene.records.size(); ++index){
				EntityRecord& record = scene.records[index];
				recordByEntity[record.entity.GetIndex()] = index;
				record.packetCount = 0;
			}

			auto recordOf = [&](const RenderPacket& packet) -> EntityRecord* {
				if(packet.sceneContextID != scene.contextID) return nullptr;
				const std::uint32_t entityIndex = packet.entity.GetIndex();
				if(entityIndex >= recordByEntity.size()) return nullptr;
				const std::uint32_t recordIndex = recordByEntity[entityIndex];
				if(recordIndex == none) return nullptr;
				EntityRecord& record = scene.records[recordIndex];
				return record.entity == packet.entity ? &record : nullptr;
			};

			for(const RenderPacket& packet : packets){
				if(EntityRecord* record = recordOf(packet)) ++record->packetCount;
			}
			std::uint32_t offset = 0;
			for(EntityRecord& record : scene.records){
				record.firstPacket = offset;
				offset += record.packetCount;
				record.packetCount = 0;
			}
			scene.packetIndices.assign(offset, 0);
			for(std::uint32_t packetIndex = 0; packetIndex < packets.size(); ++packetIndex){
				if(EntityRecord* record = recordOf(packets[packetIndex])){
					scene.packetIndices[record->firstPacket + record->packetCount] = packetIndex;
					++record->packetCount;
				}
			}
		}
	}

	// 前Frameの公開結果を使えるなら使い、動いたEntityのTransformだけ書き換える。
	static bool TryReuse(
		const std::vector<SceneEntry>& scenes,
		const std::vector<TransformWorldCache*>& worlds,
		ExtractionState& state,
		RenderWorld& renderWorld,
		std::uint64_t generation,
		std::vector<std::pair<std::uint32_t, std::uint32_t>>& moved,
		RenderWorldExtractionTelemetry& telemetry,
		RenderWorldExtractionDetail::RebuildReason& reason
	){
		using namespace RenderWorldExtractionDetail;
		reason = RebuildReason::NoState;
		if(!state.valid || !renderWorld.Packets().IsReady()) return false;
		reason = RebuildReason::SceneOrStructure;
		if(state.scenes.size() != scenes.size()) return false;
		for(std::size_t index = 0; index < scenes.size(); ++index){
			const SceneRecordSet& cached = state.scenes[index];
			const SceneEntry& current = scenes[index];
			if(cached.contextID != current.contextID ||
				cached.context != current.context ||
				cached.registry != current.context->component ||
				cached.registryInstance != GetRegistryInstanceId(*current.context->component) ||
				cached.name != current.name ||
				cached.registryStructureVersion !=
					current.context->component->GetRegistryStructureVersion() ||
				cached.entityStructureVersion !=
					current.context->component->GetEntityStructureVersion()){
				return false;
			}
		}

		// 描画入力が1つでも変わっていたら全件 (Merge・Sort・Static Batchの再計算が要る)。
		// Material値だけの変化は、Static Batch候補のPacketを持つEntityでだけ全件にする。
		moved.clear();
		std::vector<std::pair<std::uint32_t, std::uint32_t>> materialChanged;
		const RenderPacketFrameBuffer& previousFrame = renderWorld.Packets();
		std::size_t entityCount = 0;
		for(std::uint32_t sceneIndex = 0; sceneIndex < state.scenes.size(); ++sceneIndex){
			SceneRecordSet& scene = state.scenes[sceneIndex];
			const TransformWorldCache* sceneWorlds = worlds[sceneIndex];
			entityCount += scene.records.size();
			for(std::uint32_t recordIndex = 0; recordIndex < scene.records.size(); ++recordIndex){
				const EntityRecord& record = scene.records[recordIndex];
				const TransformWorldCache::Entry* world = sceneWorlds->Find(record.entity);
				if(!world){
					reason = RebuildReason::Other;
					return false;
				}
				if(!record.inputs.SameBits(CaptureInputs(record)) ||
					(record.model && record.model->modelFilePath != record.modelFilePath)){
					reason = RebuildReason::RenderInputs;
					return false;
				}
				if(!record.materialValues.SameBits(CaptureMaterialValues(record))){
					for(std::uint32_t offset = 0; offset < record.packetCount; ++offset){
						if(previousFrame.IsStaticBatchCandidatePacket(
							scene.packetIndices[record.firstPacket + offset])){
							reason = RebuildReason::StaticMaterial;
							return false;
						}
					}
					materialChanged.emplace_back(sceneIndex, recordIndex);
				}
				if(world->worldRevision != record.worldRevision ||
					world->localRevision != record.localRevision ||
					ParentWorldRevision(*record.transform, sceneWorlds) !=
						record.parentWorldRevision ||
					record.parentWorldRevision == (std::numeric_limits<std::uint64_t>::max)()){
					moved.emplace_back(sceneIndex, recordIndex);
				}
			}
		}

		reason = RebuildReason::Other;
		if(!renderWorld.BeginReusedFrame(generation)) return false;
		reason = RebuildReason::None;
		RenderPacketFrameBuffer& frame = renderWorld.Packets();
		for(const auto& [sceneIndex, recordIndex] : materialChanged){
			SceneRecordSet& scene = state.scenes[sceneIndex];
			EntityRecord& record = scene.records[recordIndex];
			record.materialValues = CaptureMaterialValues(record);
			for(std::uint32_t offset = 0; offset < record.packetCount; ++offset){
				frame.ReresolveLegacyMaterialOverride(
					scene.packetIndices[record.firstPacket + offset]);
			}
		}

		bool staticBatchChanged = false;
		// 前Frameに動いたEntity: まず前Frame行列 = 今の行列にする (止まっていれば全件抽出と同じ結果)。
		// 今Frameも動いたEntityは直後の書き換えで上書きされる。
		for(SceneRecordSet& scene : state.scenes){
			for(EntityRecord& record : scene.records){
				if(!record.movedLastFrame) continue;
				record.movedLastFrame = false;
				for(std::uint32_t offset = 0; offset < record.packetCount; ++offset){
					RenderPacket& packet =
						frame.MutablePacket(scene.packetIndices[record.firstPacket + offset]);
					packet.transform.previousWorldMatrix = packet.transform.worldMatrix;
					packet.transform.hasPreviousWorld = true;
				}
			}
		}
		for(const auto& [sceneIndex, recordIndex] : moved){
			SceneRecordSet& scene = state.scenes[sceneIndex];
			EntityRecord& record = scene.records[recordIndex];
			const TransformWorldCache* sceneWorlds = worlds[sceneIndex];
			RenderPacketTransformSnapshot snapshot = MakeTransformSnapshot(
				record.entity, *record.transform, scene.registry, sceneWorlds
			);
			snapshot.hasPreviousWorld = renderWorld.AdvancePreviousWorld(
				scene.contextID,
				record.entity.GetPackedValue(),
				snapshot.worldMatrix,
				snapshot.previousWorldMatrix
			);
			for(std::uint32_t offset = 0; offset < record.packetCount; ++offset){
				const std::uint32_t packetIndex = scene.packetIndices[record.firstPacket + offset];
				frame.MutablePacket(packetIndex).transform = snapshot;
				staticBatchChanged = staticBatchChanged ||
					frame.IsStaticBatchCandidatePacket(packetIndex);
			}
			const TransformWorldCache::Entry* world = sceneWorlds->Find(record.entity);
			record.worldRevision = world->worldRevision;
			record.localRevision = world->localRevision;
			record.parentWorldRevision = ParentWorldRevision(*record.transform, sceneWorlds);
		}

		for(const auto& [sceneIndex, recordIndex] : moved){
			state.scenes[sceneIndex].records[recordIndex].movedLastFrame = true;
		}

		frame.FinishReusedFrame(staticBatchChanged);

		telemetry.generation = generation;
		telemetry.sceneCount = scenes.size();
		telemetry.entityCount = entityCount;
		telemetry.packetCount = frame.Size();
		telemetry.fullRebuild = false;
		telemetry.movedEntities = moved.size();
		return true;
	}

	// Verify: 差分更新の結果を、同じFrameの全件抽出 (公開しない) と比べる。
	// 前Frame行列 (Motion Vector) は全件側で交換しないので比べない。
	static void VerifyAgainstFull(
		const std::vector<SceneEntry>& scenes,
		const std::vector<TransformWorldCache*>& worlds,
		RenderWorld& renderWorld,
		std::uint64_t generation
	){
		std::array<RenderPacketWorkerBuffer, 1> workerBuffers{
			RenderPacketWorkerBuffer(0)
		};
		// Cacheを使わず従来のCalculateWorldMatrixで作る。
		(void)worlds;
		BuildPackets(scenes, workerBuffers[0], nullptr, nullptr, {});
		RenderPacketFrameBuffer expected;
		expected.BeginFrame(generation);
		expected.Merge(workerBuffers);

		const std::vector<RenderPacket>& actual = renderWorld.Packets().Packets();
		const std::vector<RenderPacket>& reference = expected.Packets();
		char detail[256];
		if(actual.size() != reference.size()){
			std::snprintf(detail, sizeof(detail), "packet count %zu, full rebuild %zu",
				actual.size(), reference.size());
			ChangeTracking::ReportMismatch("Packet.Build", detail);
			return;
		}
		for(std::size_t index = 0; index < actual.size(); ++index){
			const char* field = ComparePacket(actual[index], reference[index]);
			if(!field) continue;
			std::snprintf(detail, sizeof(detail), "packet %zu (entity %u, kind %u): %s differs",
				index, actual[index].entity.GetIndex(),
				static_cast<unsigned>(actual[index].kind), field);
			ChangeTracking::ReportMismatch("Packet.Build", detail);
		}

		const auto actualCandidates = renderWorld.Packets().StaticBatchCandidates().Candidates();
		const auto referenceCandidates = expected.StaticBatchCandidates().Candidates();
		bool candidatesMatch = actualCandidates.size() == referenceCandidates.size();
		for(std::size_t index = 0; candidatesMatch && index < actualCandidates.size(); ++index){
			const StaticBatchCandidate& lhs = actualCandidates[index];
			const StaticBatchCandidate& rhs = referenceCandidates[index];
			candidatesMatch = lhs.packetIndex == rhs.packetIndex &&
				lhs.entity == rhs.entity &&
				lhs.key.pipelineKey == rhs.key.pipelineKey &&
				lhs.key.geometryKey == rhs.key.geometryKey &&
				lhs.key.textureSetKey == rhs.key.textureSetKey &&
				lhs.key.materialStateKey == rhs.key.materialStateKey;
		}
		if(!candidatesMatch){
			ChangeTracking::ReportMismatch("Packet.Build", "static batch candidates differ");
		}
		const StaticBatchPacketCache& actualCache = renderWorld.Packets().StaticBatchCache();
		const StaticBatchPacketCache& referenceCache = expected.StaticBatchCache();
		if(actualCache.IsValid() != referenceCache.IsValid() ||
			actualCache.SourceRevision() != referenceCache.SourceRevision()){
			ChangeTracking::ReportMismatch("Packet.Build", "static batch cache differs");
		}
	}

	static bool SameMatrix(
		const RenderPacketMatrix4x4& lhs,
		const RenderPacketMatrix4x4& rhs
	) noexcept {
		return std::memcmp(lhs.values, rhs.values, sizeof(lhs.values)) == 0;
	}

	static std::uint64_t DescriptorKey(const RenderPacket& packet) noexcept {
		const MaterialDescriptor* descriptor = packet.modelMaterial.GetDescriptor();
		if(!descriptor) return 0;
		std::uint64_t hash = 1;
		StaticBatchResourceKey::CombineMaterialDescriptor(hash, *descriptor);
		RenderWorldExtractionDetail::CombineTextureBindings(hash, *descriptor);
		return hash;
	}

	// 違うフィールド名。一致ならnullptr。
	static const char* ComparePacket(
		const RenderPacket& actual,
		const RenderPacket& expected
	) noexcept {
		if(actual.sceneContextID != expected.sceneContextID) return "sceneContextID";
		if(actual.entity != expected.entity) return "entity";
		if(actual.kind != expected.kind) return "kind";
		if(actual.layer != expected.layer) return "layer";
		if(actual.passMask != expected.passMask) return "passMask";
		if(actual.materialKey != expected.materialKey) return "materialKey";
		if(actual.subMeshIndex != expected.subMeshIndex) return "subMeshIndex";
		if(actual.subMeshID != expected.subMeshID) return "subMeshID";
		if(actual.orderInLayer != expected.orderInLayer) return "orderInLayer";
		if(actual.sortKey != expected.sortKey) return "sortKey";
		if(actual.stableSequence != expected.stableSequence) return "stableSequence";
		if(actual.modelResource != expected.modelResource) return "modelResource";
		if(std::memcmp(&actual.bindings, &expected.bindings, sizeof(actual.bindings)) != 0){
			return "bindings";
		}
		const RenderPacketTransformSnapshot& a = actual.transform;
		const RenderPacketTransformSnapshot& e = expected.transform;
		if(std::memcmp(a.position, e.position, sizeof(a.position)) != 0) return "transform.position";
		if(std::memcmp(a.worldPosition, e.worldPosition, sizeof(a.worldPosition)) != 0){
			return "transform.worldPosition";
		}
		if(std::memcmp(a.rotation, e.rotation, sizeof(a.rotation)) != 0) return "transform.rotation";
		if(std::memcmp(a.scale, e.scale, sizeof(a.scale)) != 0) return "transform.scale";
		if(!SameMatrix(a.worldMatrix, e.worldMatrix)) return "transform.worldMatrix";
		if(a.hasParentWorld != e.hasParentWorld) return "transform.hasParentWorld";
		if(a.hasParentWorld && !SameMatrix(a.parentWorldMatrix, e.parentWorldMatrix)){
			return "transform.parentWorldMatrix";
		}
		const RenderPacketModelMaterialSnapshot& am = actual.modelMaterial;
		const RenderPacketModelMaterialSnapshot& em = expected.modelMaterial;
		if(am.source != em.source) return "modelMaterial.source";
		if(am.issue != em.issue || am.fallbackIssue != em.fallbackIssue) return "modelMaterial.issue";
		if(am.importedMaterialID != em.importedMaterialID ||
			am.customMaterialID != em.customMaterialID) return "modelMaterial.id";
		if(am.usedFallback != em.usedFallback) return "modelMaterial.usedFallback";
		if((am.GetDescriptor() == nullptr) != (em.GetDescriptor() == nullptr)){
			return "modelMaterial.descriptor";
		}
		if(!am.ownedDescriptor && am.descriptor != em.descriptor) return "modelMaterial.descriptor";
		if(DescriptorKey(actual) != DescriptorKey(expected)) return "modelMaterial.descriptor values";
		return nullptr;
	}
};
