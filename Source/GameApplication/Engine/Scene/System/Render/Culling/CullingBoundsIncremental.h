// =======================================================================
//
// CullingBoundsIncremental.h
//
// ISSUE-052: CullingSystem.Bounds.Update の差分版。
//
// 従来は毎Frame、Culling対象の全Entityについて 4つのLocal Bounds Provider
// (Model / Mesh / Terrain / Wave) と World Bounds 更新 (World行列の計算と hash) を行っていた。
// ここでは:
//   - Registryの構造 (Component追加・削除、Entity生成・破棄) が変わらない間は、
//     Entityごとの Component pointer を保持して hash 検索を省く
//     (Storageは構造変更なしにComponentを移動しない)。
//   - Providerが読む値の要約 (probe) が変わったEntityだけProviderを呼ぶ。
//     Terrain / Waveは毎Frame Providerを呼ぶ (従来どおり。対象は少数)。
//   - World Boundsは TransformWorldCache の worldRevision が変わった、
//     または Provider が Local Bounds を変えた Entity だけ作り直す。
// 結果 (localBounds / worldBounds / boundsValid / sourceRevision) は従来と同じになる。
// --render-change-tracking verify で毎Frame従来の計算と突き合わせる。
//
// =======================================================================
#pragma once

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "CullingBoundsRuntime.h"
#include "CullingBoundsUpdater.h"
#include "CullingContentRevision.h"
#include "MeshCullingBoundsProvider.h"
#include "ModelCullingBoundsProvider.h"
#include "TerrainCullingBoundsProvider.h"
#include "WaveCullingBoundsProvider.h"
#include "Scene/ChangeTracking/ChangeTrackingSettings.h"
#include "Scene/ChangeTracking/TransformWorldCache.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/Component/meshRendererComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/terrainComponent.h"
#include "Scene/Component/waveComponent.h"
#include "Scene/Registry/componentRegistry.h"

namespace CullingBoundsIncremental {

struct Stats {
	std::size_t entities = 0;
	std::size_t providerCalls = 0;
	std::size_t worldBoundsUpdated = 0;
	bool structureRebuilt = false;
};

struct Record {
	Entity entity{};
	CullingComponent* culling = nullptr;
	ModelRendererComponent* model = nullptr;
	MeshRendererComponent* mesh = nullptr;
	TerrainComponent* terrain = nullptr;
	WaveComponent* wave = nullptr;
	std::uint64_t sourceProbe = 0;
	bool probed = false;
	std::uint64_t worldRevision = 0;
	std::uint64_t boundsSourceRevision = 0;
};

// Registry attachment。
struct SceneState {
	bool valid = false;
	std::uint64_t registryStructureVersion = 0;
	std::uint64_t entityStructureVersion = 0;
	std::vector<Record> records;
	Stats lastStats;
};

inline bool SameCullingState(const CullingComponent& lhs, const CullingComponent& rhs) noexcept {
	return std::memcmp(&lhs.localBounds, &rhs.localBounds, sizeof(EntityAABB)) == 0 &&
		std::memcmp(&lhs.worldBounds, &rhs.worldBounds, sizeof(EntityAABB)) == 0 &&
		lhs.sourceRevision == rhs.sourceRevision &&
		lhs.boundsValid == rhs.boundsValid;
}

inline void HashCombine(std::uint64_t& hash, std::uint64_t value) noexcept {
	hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
}

inline std::uint64_t PointerValue(const void* pointer) noexcept {
	return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer));
}

// Model / Mesh Providerが読む値の要約。値が同じならProviderの結果も同じ。
inline std::uint64_t ComputeSourceProbe(const Record& record) noexcept {
	std::uint64_t hash = 0x43554c4c50524f42ull;
	if(record.model){
		const ModelRendererComponent& renderer = *record.model;
		HashCombine(hash, PointerValue(renderer.model.get()));
		HashCombine(hash, PointerValue(renderer.model ? renderer.model->AiScene : nullptr));
		HashCombine(hash, renderer.isBlender ? 1ull : 2ull);
	}
	if(record.mesh){
		const MeshData& mesh = record.mesh->mesh;
		HashCombine(hash, mesh.localBoundsValid ? 3ull : 4ull);
		HashCombine(hash, mesh.localBoundsRevision);
		HashCombine(hash, mesh.geometryResourceKey);
		HashCombine(hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(mesh.meshCount)));
		HashCombine(hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(mesh.indexCount)));
		const float values[6] = {
			mesh.localBoundsMin.x, mesh.localBoundsMin.y, mesh.localBoundsMin.z,
			mesh.localBoundsMax.x, mesh.localBoundsMax.y, mesh.localBoundsMax.z
		};
		for(float value : values){
			HashCombine(hash, std::bit_cast<std::uint32_t>(value));
		}
	}
	return hash;
}

inline void RebuildRecords(SceneState& state, ComponentRegistry& components){
	state.records.clear();
	const auto entities = components.FindEntitiesWithComponent<CullingComponent>();
	state.records.reserve(entities.size());
	for(Entity entity : entities){
		Record record;
		record.entity = entity;
		record.culling = components.GetComponent<CullingComponent>(entity);
		record.model = components.GetComponent<ModelRendererComponent>(entity);
		record.mesh = components.GetComponent<MeshRendererComponent>(entity);
		record.terrain = components.GetComponent<TerrainComponent>(entity);
		record.wave = components.GetComponent<WaveComponent>(entity);
		state.records.push_back(record);
	}
	state.registryStructureVersion = components.GetRegistryStructureVersion();
	state.entityStructureVersion = components.GetEntityStructureVersion();
	state.valid = true;
}

inline void RunProviders(ComponentRegistry& components, Entity entity){
	ModelCullingBoundsProvider::UpdateResult model;
	ModelCullingBoundsProvider::UpdateEntity(components, entity, model);
	MeshCullingBoundsProvider::UpdateResult mesh;
	MeshCullingBoundsProvider::UpdateEntity(components, entity, mesh);
	TerrainCullingBoundsProvider::UpdateResult terrain;
	TerrainCullingBoundsProvider::UpdateEntity(components, entity, terrain);
	WaveCullingBoundsProvider::UpdateResult wave;
	WaveCullingBoundsProvider::UpdateEntity(components, entity, wave);
}

// Verify: 従来の UpdateWorldBounds と同じ値になっているか。
inline void VerifyRecord(
	const Record& record,
	ComponentRegistry& components
){
	const CullingComponent* culling = record.culling;
	TransformComponent* transform = components.GetComponent<TransformComponent>(record.entity);
	if(!culling || !transform || culling->sourceRevision == 0 ||
		!culling->localBounds.IsValid()){
		if(culling && culling->boundsValid){
			char detail[160];
			std::snprintf(detail, sizeof(detail),
				"entity %u: bounds marked valid without a bounds source",
				record.entity.GetIndex());
			ChangeTracking::ReportMismatch("Bounds.Update", detail);
		}
		return;
	}
	const EntityAABB expected = CullingBoundsRuntime::TransformBounds(
		culling->localBounds,
		transform->CalculateWorldMatrix(transform, &components)
	);
	const bool expectedValid = expected.IsValid();
	if(expectedValid != culling->boundsValid ||
		(expectedValid &&
			std::memcmp(&expected, &culling->worldBounds, sizeof(EntityAABB)) != 0)){
		char detail[160];
		std::snprintf(detail, sizeof(detail),
			"entity %u: world bounds differ from a full recompute",
			record.entity.GetIndex());
		ChangeTracking::ReportMismatch("Bounds.Update", detail);
	}
}

inline Stats UpdateScene(ComponentRegistry& components){
	Stats stats;
	SceneState& state = components.GetOrCreateAttachment<SceneState>();
	TransformWorldCache& worlds = GetTransformWorldCache(components);
	auto worldLock = worlds.Sync(components);

	if(!state.valid ||
		state.registryStructureVersion != components.GetRegistryStructureVersion() ||
		state.entityStructureVersion != components.GetEntityStructureVersion()){
		RebuildRecords(state, components);
		stats.structureRebuilt = true;
	}
	bool contentChanged = false;

	stats.entities = state.records.size();
	for(Record& record : state.records){
		const bool alwaysProbe = record.terrain || record.wave;
		const std::uint64_t probe = ComputeSourceProbe(record);
		if(alwaysProbe || !record.probed || probe != record.sourceProbe){
			const CullingComponent before = record.culling ? *record.culling : CullingComponent{};
			RunProviders(components, record.entity);
			if(record.culling && !SameCullingState(before, *record.culling)){
				contentChanged = true;
			}
			record.sourceProbe = probe;
			record.probed = true;
			++stats.providerCalls;
		}

		CullingComponent* culling = record.culling;
		if(!culling) continue;
		const TransformWorldCache::Entry* world = worlds.Find(record.entity);
		if(!world || culling->sourceRevision == 0 || !culling->localBounds.IsValid()){
			if(culling->boundsValid) contentChanged = true;
			culling->boundsValid = false;
			record.worldRevision = 0;
			continue;
		}
		if(culling->boundsValid &&
			record.worldRevision == world->worldRevision &&
			record.boundsSourceRevision == culling->sourceRevision){
			continue;
		}
		culling->worldBounds = CullingBoundsRuntime::TransformBounds(
			culling->localBounds,
			TransformWorldCache::LoadWorld(*world)
		);
		culling->transformRevision = world->worldRevision;
		culling->boundsValid = culling->worldBounds.IsValid();
		record.worldRevision = world->worldRevision;
		record.boundsSourceRevision = culling->sourceRevision;
		++stats.worldBoundsUpdated;
		contentChanged = true;
	}
	CullingContentRevision::Publish(components, contentChanged || stats.structureRebuilt);

	if(ChangeTracking::VerifyEnabled()){
		for(const Record& record : state.records){
			VerifyRecord(record, components);
		}
	}
	state.lastStats = stats;
	return stats;
}

} // namespace CullingBoundsIncremental
