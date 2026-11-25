// =======================================================================
//
// PhysicsQueryFilter.h
//
// Backend-independent filter rules for PhysicSystem scene queries.
// This header intentionally depends only on Entity so the filter contract
// can be evaluated (and smoke tested) without PhysX or a SceneContext.
//
// =======================================================================
#pragma once

#include <cstdint>

#include "Scene/Entity/Entity.h"

// Body category of the actor that owns a collider shape.
enum class PhysicsBodyType : uint8_t {
	Static,     // PxRigidStatic (ColliderComponent::isDynamic == false)
	Dynamic,    // simulated PxRigidDynamic
	Kinematic   // PxRigidDynamic with the kinematic flag (e.g. HeightMap on a dynamic actor)
};

// Bit set of PhysicsBodyType values accepted by a query.
enum PhysicsBodyMask : uint8_t {
	PhysicsBodyMask_Static    = 1u << 0,
	PhysicsBodyMask_Dynamic   = 1u << 1,
	PhysicsBodyMask_Kinematic = 1u << 2,
	PhysicsBodyMask_Movable   = PhysicsBodyMask_Dynamic | PhysicsBodyMask_Kinematic,
	PhysicsBodyMask_All       = PhysicsBodyMask_Static | PhysicsBodyMask_Movable
};

constexpr uint8_t ToPhysicsBodyMask(PhysicsBodyType type) noexcept {
	return static_cast<uint8_t>(1u << static_cast<uint8_t>(type));
}

// How trigger shapes take part in a query.
enum class PhysicsTriggerQuery : uint8_t {
	Ignore,   // trigger shapes are never reported (default: gameplay probes want solid geometry)
	Include,  // triggers and solid shapes are both reported
	Only      // only trigger shapes are reported (e.g. "which zones contain this point?")
};

// Shapes whose collision layer word is 0 were authored before layers existed.
// The collision matrix already treats them as layer index 0 ("Default"), so
// queries resolve them to the Default bit as well.
constexpr uint32_t kPhysicsDefaultLayerBit = 1u << 0;

constexpr uint32_t ResolvePhysicsQueryLayerBits(uint32_t shapeLayerWord) noexcept {
	return shapeLayerWord != 0u ? shapeLayerWord : kPhysicsDefaultLayerBit;
}

// Identity used by the ignore list: an Entity plus the SceneContext id it
// belongs to (Entity indices are only unique within one scene).
struct PhysicsEntityKey {
	Entity   entity{};
	uint32_t contextID = 0;

	constexpr bool operator==(const PhysicsEntityKey&) const noexcept = default;
};

constexpr uint32_t kPhysicsQueryMaxIgnoredEntities = 8;

//======================================================================
// PhysicsQueryFilter
//
// All conditions must pass for a shape to be reported:
//   1. (layer bits & layerMask) != 0            (layer 0 resolves to Default)
//   2. body type is contained in bodyMask
//   3. trigger rule (Ignore / Include / Only)
//   4. owning entity is not in the ignore list
//
// Default-constructed filter: every layer, every body type, triggers ignored,
// nothing ignored.
//======================================================================
struct PhysicsQueryFilter {
	uint32_t            layerMask = 0xFFFFFFFFu;
	uint8_t             bodyMask  = PhysicsBodyMask_All;
	PhysicsTriggerQuery triggers  = PhysicsTriggerQuery::Ignore;

	PhysicsEntityKey ignored[kPhysicsQueryMaxIgnoredEntities]{};
	uint32_t         ignoredCount = 0;

	// ---- fluent helpers -------------------------------------------------
	constexpr PhysicsQueryFilter& Layers(uint32_t mask) noexcept { layerMask = mask; return *this; }
	constexpr PhysicsQueryFilter& ExcludeLayers(uint32_t mask) noexcept { layerMask &= ~mask; return *this; }
	constexpr PhysicsQueryFilter& Bodies(uint8_t mask) noexcept { bodyMask = mask; return *this; }
	constexpr PhysicsQueryFilter& StaticOnly() noexcept { bodyMask = PhysicsBodyMask_Static; return *this; }
	constexpr PhysicsQueryFilter& MovableOnly() noexcept { bodyMask = PhysicsBodyMask_Movable; return *this; }
	constexpr PhysicsQueryFilter& Triggers(PhysicsTriggerQuery mode) noexcept { triggers = mode; return *this; }

	// Returns false when the fixed-capacity ignore list is full.
	constexpr bool TryIgnore(Entity entity, uint32_t contextID) noexcept {
		if(!entity) return true;
		const PhysicsEntityKey key{ entity, contextID };
		for(uint32_t i = 0; i < ignoredCount; ++i){
			if(ignored[i] == key) return true;
		}
		if(ignoredCount >= kPhysicsQueryMaxIgnoredEntities) return false;
		ignored[ignoredCount++] = key;
		return true;
	}

	// Accepts EntityRef / ComponentRef-like handles without including them here.
	template<typename EntityHandle>
	PhysicsQueryFilter& Ignore(const EntityHandle& handle) noexcept {
		TryIgnore(handle.GetEntityID(), handle.GetContextID());
		return *this;
	}

	constexpr bool IsIgnored(Entity entity, uint32_t contextID) const noexcept {
		if(!entity) return false;
		const PhysicsEntityKey key{ entity, contextID };
		for(uint32_t i = 0; i < ignoredCount; ++i){
			if(ignored[i] == key) return true;
		}
		return false;
	}
};

// Facts about one candidate shape, gathered by the backend before narrow-phase.
struct PhysicsQueryCandidate {
	Entity          entity{};
	uint32_t        contextID = 0;
	uint32_t        layerWord = 0;
	bool            isTrigger = false;
	PhysicsBodyType bodyType  = PhysicsBodyType::Static;
};

constexpr bool PhysicsQueryFilterAccepts(
	const PhysicsQueryFilter& filter,
	const PhysicsQueryCandidate& candidate
) noexcept {
	if((ResolvePhysicsQueryLayerBits(candidate.layerWord) & filter.layerMask) == 0u){
		return false;
	}
	if((filter.bodyMask & ToPhysicsBodyMask(candidate.bodyType)) == 0u){
		return false;
	}
	switch(filter.triggers){
		case PhysicsTriggerQuery::Ignore:
			if(candidate.isTrigger) return false;
			break;
		case PhysicsTriggerQuery::Only:
			if(!candidate.isTrigger) return false;
			break;
		case PhysicsTriggerQuery::Include:
			break;
	}
	return !filter.IsIgnored(candidate.entity, candidate.contextID);
}
