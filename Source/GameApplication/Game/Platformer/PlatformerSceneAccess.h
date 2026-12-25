#pragma once

#include "Engine/Scene/scene.h"
#include "Engine/Scene/Reference/ComponentRef.h"
#include "Engine/Scene/Reference/EntityRef.h"
#include "Engine/Scene/Registry/componentRegistry.h"
#include "Engine/Scene/System/Physic/physicSystem.h"
#include "Engine/Scene/sceneManager.h"

#include <cmath>

// Platformer-only physics query adapter built on PhysicSystem's query API.
// Gameplay probes must see static course geometry even when the player and old
// authored stage shapes share a stale Default layer, so short probes select
// static, non-trigger colliders through PhysicsQueryFilter instead of excluding
// an entire layer bit. No PhysX types are used here.
class PlatformerPhysicsProbe {
public:
	void Bind(PhysicSystem* value) { physics = value; }

	// excludeLayers: layer bits that long probes (camera occlusion) never hit.
	// ignore: optional entity (usually the caller itself) excluded from every probe.
	PhysicsQueryHit Raycast(
		const Vector3& origin,
		const Vector3& direction,
		float maxDistance,
		uint32_t excludeLayers,
		const EntityRef& ignore = {}
	) const {
		if(!physics) return {};

		const bool shortGameplayProbe = maxDistance <= 0.75f;
		if(!shortGameplayProbe) {
			PhysicsQueryFilter filter;
			filter.ExcludeLayers(excludeLayers).Ignore(ignore);
			return physics->Raycast(origin, direction, maxDistance, filter);
		}

		const bool downwardGroundProbe =
			direction.y < -0.9f &&
			std::abs(direction.x) < 0.1f &&
			std::abs(direction.z) < 0.1f;
		if(!downwardGroundProbe) {
			return RaycastStandableSurface(origin, direction, maxDistance, ignore);
		}

		// Keep the probe footprint well inside the 0.25 m capsule radius. A centre
		// plus four-point cross preserves support across mesh seams without allowing
		// one trailing corner to keep the player grounded after leaving a ledge.
		constexpr float probeRadius = 0.15f;
		const Vector3 offsets[] = {
			Vector3(0.0f, 0.0f, 0.0f),
			Vector3(probeRadius, 0.0f, 0.0f),
			Vector3(-probeRadius, 0.0f, 0.0f),
			Vector3(0.0f, 0.0f, probeRadius),
			Vector3(0.0f, 0.0f, -probeRadius)
		};

		PhysicsQueryHit best{};
		bool centreSupported = false;
		int peripheralSupportCount = 0;
		float peripheralReferenceDistance = 0.0f;

		for(int index = 0; index < 5; ++index) {
			const PhysicsQueryHit candidate = RaycastStandableSurface(
				origin + offsets[index],
				direction,
				maxDistance,
				ignore);
			if(!candidate.hit || candidate.normal.y <= 0.35f) continue;

			if(index == 0) {
				centreSupported = true;
			} else if(peripheralSupportCount == 0) {
				peripheralReferenceDistance = candidate.distance;
				peripheralSupportCount = 1;
			} else if(std::abs(candidate.distance - peripheralReferenceDistance) <= 0.08f) {
				++peripheralSupportCount;
			} else if(candidate.distance < peripheralReferenceDistance) {
				peripheralReferenceDistance = candidate.distance;
				peripheralSupportCount = 1;
			}

			const bool clearlyCloser = !best.hit ||
				candidate.distance + 0.025f < best.distance;
			const bool sameHeightMoreWalkable = best.hit &&
				std::abs(candidate.distance - best.distance) <= 0.025f &&
				candidate.normal.y > best.normal.y + 0.001f;
			if(clearlyCloser || sameHeightMoreWalkable) best = candidate;
		}

		// A centre hit is authoritative. If the centre lies on a triangle seam, two
		// surrounding hits at the same height are enough. One isolated edge hit is
		// deliberately rejected so the player detaches and gravity starts normally.
		if(!centreSupported && peripheralSupportCount < 2) return {};
		return best;
	}

	// 立てる物: 動かない物と、値で動く足場 (Kinematic)。力で転がる物は足場にしない。
	static bool IsStandableSolid(const PhysicsQueryHit& hit) {
		return hit.hit &&
			!hit.collider.isTrigger &&
			hit.collider.bodyType != PhysicsBodyType::Dynamic;
	}

private:
	PhysicsQueryHit RaycastStandableSurface(
		const Vector3& origin,
		const Vector3& direction,
		float maxDistance,
		const EntityRef& ignore
	) const {
		if(!physics || maxDistance <= 0.0f) return {};
		PhysicsQueryFilter filter;
		filter.Bodies(PhysicsBodyMask_Static | PhysicsBodyMask_Kinematic).Triggers(PhysicsTriggerQuery::Ignore).Ignore(ignore);
		return physics->Raycast(origin, direction, maxDistance, filter);
	}

	PhysicSystem* physics = nullptr;
};

// Game-facing access boundary. Platformer scripts use this helper instead of
// scattering SceneContext registry/service traversal throughout gameplay code.
class PlatformerSceneAccess {
public:
	template<typename T>
	static ComponentRef<T> Get(EntityRef entity) {
		if(!entity.IsValid()) return {};
		return ComponentRef<T>(entity);
	}

	template<typename T>
	static ComponentRef<T> Get(Entity entity, SceneContext* context) {
		if(!context || !entity) return {};
		return ComponentRef<T>(entity, context);
	}

	template<typename T>
	static ComponentRef<T> FindFirst(SceneContext* context) {
		if(!context || !context->component) return {};
		const auto entities = context->component->FindEntitiesWithComponent<T>();
		if(entities.empty()) return {};
		return ComponentRef<T>(entities.front(), context);
	}

	template<typename T>
	static EntityRef FindFirstEntity(SceneContext* context) {
		if(!context || !context->component) return {};
		const auto entities = context->component->FindEntitiesWithComponent<T>();
		if(entities.empty()) return {};
		return EntityRef(entities.front(), context);
	}

	static PlatformerPhysicsProbe* Physics(SceneContext* context) {
		static thread_local PlatformerPhysicsProbe probe;
		PhysicSystem* physics = context && context->system
			? context->system->GetSystem<PhysicSystem>()
			: nullptr;
		probe.Bind(physics);
		return physics ? &probe : nullptr;
	}

	static AudioContext* Audio(SceneContext* context) {
		return context && context->manager ? context->manager->audio : nullptr;
	}

	static ResourceService* Resources(SceneContext* context) {
		return context && context->manager ? context->manager->resource : nullptr;
	}

	static bool IsAlive(const EntityRef& entity) {
		return entity.IsValid();
	}
};
