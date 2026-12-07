// ISSUE-052: TransformWorldCache (Transform変更検知と親→子孫へのdirty伝播) と、
// それを使う Bounds.Update 差分版 (CullingBoundsIncremental) のスモークテスト。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "Engine/Scene/Registry/componentRegistry.h"
#include "Engine/Scene/Registry/entityRegistry.h"
#include "Engine/Scene/ChangeTracking/TransformWorldCache.h"
#include "Engine/Scene/System/Render/Culling/CullingBoundsIncremental.h"
// 単体ビルドなのでモード設定の実装を取り込む (Engineでは別翻訳単位)。
#include "Engine/Scene/ChangeTracking/ChangeTrackingSettings.cpp"

// Defined in componentRegistry.cpp in the engine; standalone smoke tests provide it.
std::atomic<ComponentTypeID> ComponentType::s_nextID{0};

static bool Near(float a, float b){
	return std::fabs(a - b) < 0.0001f;
}

static bool SameAsFullRecompute(
	const TransformWorldCache& cache,
	ComponentRegistry& components,
	Entity entity
){
	const TransformWorldCache::Entry* entry = cache.Find(entity);
	if(!entry) return false;
	const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
	DirectX::XMFLOAT4X4 expected{};
	DirectX::XMStoreFloat4x4(&expected, TransformMath::CalculateWorldMatrix(*transform, &components));
	return std::memcmp(&expected, &entry->world, sizeof(expected)) == 0;
}

static std::uint64_t Revision(const TransformWorldCache& cache, Entity entity){
	const TransformWorldCache::Entry* entry = cache.Find(entity);
	assert(entry);
	return entry->worldRevision;
}

int main(){
	EntityRegistry entities;
	SceneContext context{};
	ComponentRegistry components(&entities, &context);
	context.entity = &entities;
	context.component = &components;
	context.contextID = 1;
	context.resolverOwner = &context;
	context.resolver = [](void* owner, uint32_t) -> SceneContext* {
		return static_cast<SceneContext*>(owner);
	};

	// root -> child -> grandchild, それと無関係な other。
	const Entity root = entities.Create();
	const Entity child = entities.Create();
	const Entity grandchild = entities.Create();
	const Entity other = entities.Create();
	auto rootTransform = components.AddComponent<TransformComponent>(root);
	auto childTransform = components.AddComponent<TransformComponent>(child);
	auto grandchildTransform = components.AddComponent<TransformComponent>(grandchild);
	auto otherTransform = components.AddComponent<TransformComponent>(other);
	rootTransform->position = Vector3(1.0f, 0.0f, 0.0f);
	childTransform->position = Vector3(0.0f, 2.0f, 0.0f);
	childTransform->parent = root;
	grandchildTransform->position = Vector3(0.0f, 0.0f, 3.0f);
	grandchildTransform->parent = child;
	otherTransform->position = Vector3(-5.0f, 0.0f, 0.0f);

	TransformWorldCache& cache = GetTransformWorldCache(components);
	{
		auto lock = cache.Sync(components);
		assert(cache.LastStats().transforms == 4);
		assert(cache.LastStats().worldChanged == 4);
		for(Entity entity : {root, child, grandchild, other}){
			assert(Revision(cache, entity) != 0);
			assert(SameAsFullRecompute(cache, components, entity));
		}
		const TransformWorldCache::Entry* entry = cache.Find(grandchild);
		assert(Near(entry->world._41, 1.0f) && Near(entry->world._42, 2.0f) && Near(entry->world._43, 3.0f));
	}

	// 何も変えなければ何も再計算しない。
	const std::uint64_t rootRevision = Revision(cache, root);
	const std::uint64_t childRevision = Revision(cache, child);
	const std::uint64_t grandchildRevision = Revision(cache, grandchild);
	const std::uint64_t otherRevision = Revision(cache, other);
	{
		auto lock = cache.Sync(components);
		assert(cache.LastStats().localChanged == 0);
		assert(cache.LastStats().worldRecomputed == 0);
		assert(Revision(cache, grandchild) == grandchildRevision);
	}

	// 親が動いたら子孫も dirty。無関係なEntityは触らない。public fieldへの直接代入でも検知する。
	rootTransform->position.x = 10.0f;
	{
		auto lock = cache.Sync(components);
		assert(cache.LastStats().localChanged == 1);
		assert(cache.LastStats().worldChanged == 3);
		assert(Revision(cache, root) != rootRevision);
		assert(Revision(cache, child) != childRevision);
		assert(Revision(cache, grandchild) != grandchildRevision);
		assert(Revision(cache, other) == otherRevision);
		assert(SameAsFullRecompute(cache, components, grandchild));
		assert(Near(cache.Find(grandchild)->world._41, 10.0f));
	}

	// 回転 (SetRotationEuler) と scale も検知する。
	childTransform->SetRotationEuler(Vector3(0.0f, 1.0f, 0.0f));
	{
		auto lock = cache.Sync(components);
		assert(cache.LastStats().worldChanged == 2);
		assert(SameAsFullRecompute(cache, components, grandchild));
	}
	grandchildTransform->scale = Vector3(2.0f, 2.0f, 2.0f);
	{
		auto lock = cache.Sync(components);
		assert(cache.LastStats().worldChanged == 1);
	}

	// 付け替え: grandchild を other の子にする。
	grandchildTransform->parent = other;
	{
		auto lock = cache.Sync(components);
		assert(SameAsFullRecompute(cache, components, grandchild));
		assert(Near(cache.Find(grandchild)->world._41, -5.0f));
	}

	// 親 (other) を破棄: 子は親なしとして再計算される。
	components.OnEntityDestroyed(other);
	entities.Destroy(other);
	{
		auto lock = cache.Sync(components);
		assert(cache.Find(other) == nullptr);
		assert(cache.LastStats().removed == 1);
		assert(SameAsFullRecompute(cache, components, grandchild));
		assert(Near(cache.Find(grandchild)->world._41, 0.0f));
	}

	// Bounds.Update 差分版: 親が動いた子のWorld Boundsだけ作り直す。
	childTransform->SetRotationEuler(Vector3(0.0f, 0.0f, 0.0f));
	auto culling = components.AddComponent<CullingComponent>(child);
	culling->localBounds = {Vector3(-1.0f, -1.0f, -1.0f), Vector3(1.0f, 1.0f, 1.0f)};
	culling->sourceRevision = 7;   // Providerを持たない (Model / Mesh無し) ので手で与える
	ChangeTracking::SetMode(ChangeTracking::Mode::Verify);
	const auto first = CullingBoundsIncremental::UpdateScene(components);
	assert(first.structureRebuilt);
	assert(first.worldBoundsUpdated == 1);
	assert(culling->boundsValid);
	const std::uint64_t contentRevision = CullingContentRevision::Get(components);
	assert(contentRevision != 0);

	const auto unchanged = CullingBoundsIncremental::UpdateScene(components);
	assert(!unchanged.structureRebuilt);
	assert(unchanged.worldBoundsUpdated == 0);
	assert(CullingContentRevision::Get(components) == contentRevision);

	rootTransform->position.x = 20.0f;
	const auto moved = CullingBoundsIncremental::UpdateScene(components);
	assert(moved.worldBoundsUpdated == 1);
	assert(CullingContentRevision::Get(components) != contentRevision);
	assert(Near(culling->worldBounds.min.x, 19.0f));
	assert(Near(culling->worldBounds.max.x, 21.0f));

	// Verifyモードで不一致が出ていないこと。
	assert(ChangeTracking::MismatchCount() == 0);

	// off では内容Revisionを使わない (利用側は毎Frame作り直す)。
	ChangeTracking::SetMode(ChangeTracking::Mode::FullRebuild);
	assert(CullingContentRevision::Get(components) == 0);

	std::printf("TransformDirtyPropagationSmokeTest passed\n");
	return 0;
}
