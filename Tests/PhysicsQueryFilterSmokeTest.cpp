// PhysicsQueryFilter contract.
//
// Regression this catches: gameplay probes (ground / wall / camera) silently
// hitting the caller's own collider, trigger volumes, or losing layer-0
// ("Default") course geometry. Those failures look like "feel" bugs in the
// editor and are slow to trace back to the query filter.
#include <cassert>
#include <cstdint>

#include "Engine/Scene/System/Physic/PhysicsQueryFilter.h"

namespace {

struct FakeHandle {
	Entity entity;
	uint32_t contextID;
	Entity GetEntityID() const { return entity; }
	uint32_t GetContextID() const { return contextID; }
};

PhysicsQueryCandidate Solid(uint32_t layerWord, PhysicsBodyType body = PhysicsBodyType::Static){
	PhysicsQueryCandidate c;
	c.entity = Entity(10, 1);
	c.contextID = 1;
	c.layerWord = layerWord;
	c.bodyType = body;
	return c;
}

void DefaultFilterAcceptsSolidsAndRejectsTriggers(){
	const PhysicsQueryFilter filter;
	assert(PhysicsQueryFilterAccepts(filter, Solid(1u << 3)));
	assert(PhysicsQueryFilterAccepts(filter, Solid(0u)));
	assert(PhysicsQueryFilterAccepts(filter, Solid(1u << 2, PhysicsBodyType::Dynamic)));

	PhysicsQueryCandidate trigger = Solid(1u << 4);
	trigger.isTrigger = true;
	assert(!PhysicsQueryFilterAccepts(filter, trigger));
}

void LayerZeroResolvesToDefault(){
	// Unassigned shapes behave like the Default layer, matching the collision matrix.
	PhysicsQueryFilter onlyDefault;
	onlyDefault.Layers(kPhysicsDefaultLayerBit);
	assert(PhysicsQueryFilterAccepts(onlyDefault, Solid(0u)));
	assert(!PhysicsQueryFilterAccepts(onlyDefault, Solid(1u << 1)));

	// Excluding the player layer must not hide unassigned course geometry.
	PhysicsQueryFilter excludePlayer;
	excludePlayer.ExcludeLayers(1u << 1);
	assert(PhysicsQueryFilterAccepts(excludePlayer, Solid(0u)));
	assert(!PhysicsQueryFilterAccepts(excludePlayer, Solid(1u << 1)));

	// Excluding nothing (legacy "selfLayerBit == 0") keeps everything.
	PhysicsQueryFilter excludeNothing;
	excludeNothing.ExcludeLayers(0u);
	assert(PhysicsQueryFilterAccepts(excludeNothing, Solid(1u << 31)));
}

void TriggerModes(){
	PhysicsQueryCandidate trigger = Solid(1u << 4);
	trigger.isTrigger = true;
	const PhysicsQueryCandidate solid = Solid(1u << 4);

	PhysicsQueryFilter include;
	include.Triggers(PhysicsTriggerQuery::Include);
	assert(PhysicsQueryFilterAccepts(include, trigger));
	assert(PhysicsQueryFilterAccepts(include, solid));

	PhysicsQueryFilter only;
	only.Triggers(PhysicsTriggerQuery::Only);
	assert(PhysicsQueryFilterAccepts(only, trigger));
	assert(!PhysicsQueryFilterAccepts(only, solid));
}

void BodySelection(){
	PhysicsQueryFilter staticOnly;
	staticOnly.StaticOnly();
	assert(PhysicsQueryFilterAccepts(staticOnly, Solid(1u, PhysicsBodyType::Static)));
	assert(!PhysicsQueryFilterAccepts(staticOnly, Solid(1u, PhysicsBodyType::Dynamic)));
	assert(!PhysicsQueryFilterAccepts(staticOnly, Solid(1u, PhysicsBodyType::Kinematic)));

	PhysicsQueryFilter movable;
	movable.MovableOnly();
	assert(!PhysicsQueryFilterAccepts(movable, Solid(1u, PhysicsBodyType::Static)));
	assert(PhysicsQueryFilterAccepts(movable, Solid(1u, PhysicsBodyType::Dynamic)));
	assert(PhysicsQueryFilterAccepts(movable, Solid(1u, PhysicsBodyType::Kinematic)));
}

void IgnoreListMatchesEntityAndScene(){
	PhysicsQueryFilter filter;
	filter.Ignore(FakeHandle{ Entity(10, 1), 1 });

	assert(!PhysicsQueryFilterAccepts(filter, Solid(1u)));

	// Same index, different generation (recycled entity) is a different entity.
	PhysicsQueryCandidate recycled = Solid(1u);
	recycled.entity = Entity(10, 2);
	assert(PhysicsQueryFilterAccepts(filter, recycled));

	// Same entity id in another scene context is a different entity.
	PhysicsQueryCandidate otherScene = Solid(1u);
	otherScene.contextID = 2;
	assert(PhysicsQueryFilterAccepts(filter, otherScene));

	// Null handles are ignored, duplicates do not consume capacity.
	PhysicsQueryFilter capacity;
	capacity.Ignore(FakeHandle{ Entity(), 1 });
	assert(capacity.ignoredCount == 0);
	for(uint32_t i = 1; i <= kPhysicsQueryMaxIgnoredEntities; ++i){
		assert(capacity.TryIgnore(Entity(i, 0), 1));
		assert(capacity.TryIgnore(Entity(i, 0), 1));
	}
	assert(capacity.ignoredCount == kPhysicsQueryMaxIgnoredEntities);
	assert(!capacity.TryIgnore(Entity(99, 0), 1));
}

} // namespace

int main(){
	DefaultFilterAcceptsSolidsAndRejectsTriggers();
	LayerZeroResolvesToDefault();
	TriggerModes();
	BodySelection();
	IgnoreListMatchesEntityAndScene();
	return 0;
}
