// =======================================================================
//
// PhysicsQuery.h
//
// Public, PhysX-free types for PhysicSystem scene queries and collision
// contact events. Gameplay code should include this (or physicSystem.h)
// and never call PxScene::raycast/sweep/overlap directly.
//
// =======================================================================
#pragma once

#include <cstdint>
#include <DirectXMath.h>

#include "Backends/myVector3.h"
#include "Scene/Reference/EntityRef.h"
#include "System/Physic/PhysicsQueryFilter.h"

//======================================================================
// Scheduler resource tags
//
// PhysicsSceneQueryResource
//   PhysicSystem writes it in Scene.Upload (actors / shapes / poses change)
//   and Simulation.Fetch (fetchResults swaps the query structures).
//   A SystemTask that issues queries should declare ReadResource on it so it
//   is ordered against those two tasks. Queries additionally take the PhysX
//   scene read lock, so they are memory-safe from any thread.
//   Queries issued between Simulate and Fetch are valid and observe the
//   scene as it was before the in-flight step (PhysX double-buffers SQ).
//
// PhysicsContactEventResource
//   Written by Collision.Dispatch (Fixed domain) and by the Frame-domain
//   contact frame mark. Read it to consume GetContactEvents().
//======================================================================
struct PhysicsSceneQueryResource {};
struct PhysicsContactEventResource {};

// Which collider produced a hit / contact.
struct PhysicsColliderInfo {
	uint32_t        layerBits  = 0;          // resolved layer bits (0 => Default bit)
	int32_t         shapeIndex = -1;         // index into ColliderComponent::colliders, -1 if unknown
	bool            isTrigger  = false;
	PhysicsBodyType bodyType   = PhysicsBodyType::Static;
};

//======================================================================
// Query hit
//======================================================================
struct PhysicsQueryHit {
	bool                hit = false;
	EntityRef           entity;              // owning entity (may be invalid for non-ECS actors)
	Vector3             point;               // world-space contact point (zero for overlaps / initial overlap sweeps)
	Vector3             normal;              // world-space surface normal at point
	float               distance = 0.0f;     // along the ray / sweep direction
	bool                startedPenetrating = false; // sweep began already overlapping the shape
	PhysicsColliderInfo collider;

	explicit operator bool() const noexcept { return hit; }
};

//======================================================================
// Query shape (sweep / overlap geometry)
//
// Capsule axis is world/local +Y (upright character capsule). halfHeight is
// the half length of the cylindrical part, excluding the hemispherical caps.
//======================================================================
enum class PhysicsQueryShapeType : uint8_t { Sphere, Box, Capsule };

struct PhysicsQueryShape {
	PhysicsQueryShapeType type = PhysicsQueryShapeType::Sphere;
	float                 radius = 0.5f;           // Sphere / Capsule
	float                 halfHeight = 0.5f;       // Capsule
	Vector3               halfExtents{ 0.5f, 0.5f, 0.5f }; // Box
	DirectX::XMFLOAT4     rotation{ 0.0f, 0.0f, 0.0f, 1.0f }; // quaternion (x,y,z,w)

	static PhysicsQueryShape Sphere(float radius) {
		PhysicsQueryShape s; s.type = PhysicsQueryShapeType::Sphere; s.radius = radius; return s;
	}
	static PhysicsQueryShape Box(const Vector3& halfExtents,
		const DirectX::XMFLOAT4& rotation = { 0.0f, 0.0f, 0.0f, 1.0f }) {
		PhysicsQueryShape s; s.type = PhysicsQueryShapeType::Box;
		s.halfExtents = halfExtents; s.rotation = rotation; return s;
	}
	static PhysicsQueryShape Capsule(float radius, float halfHeight,
		const DirectX::XMFLOAT4& rotation = { 0.0f, 0.0f, 0.0f, 1.0f }) {
		PhysicsQueryShape s; s.type = PhysicsQueryShapeType::Capsule;
		s.radius = radius; s.halfHeight = halfHeight; s.rotation = rotation; return s;
	}
};

//======================================================================
// Collision contact events
//======================================================================
enum class PhysicsContactPhase : uint8_t { Begin, Stay, End };

constexpr uint32_t kPhysicsMaxContactPoints = 4;

struct PhysicsContactPoint {
	Vector3 point;        // world space
	Vector3 normal;       // see the owning struct for direction convention
	Vector3 impulse;      // world-space impulse applied in this step (divide by dt for force)
	float   separation = 0.0f; // negative = penetration depth
};

// One event per shape pair per fixed step.
// normal / impulse point from B toward A (the push A receives from B).
// Trigger pairs report Begin / End only, with no contact points.
struct PhysicsContactEvent {
	PhysicsContactPhase phase = PhysicsContactPhase::Begin;
	bool                isTrigger = false;
	EntityRef           entityA;
	EntityRef           entityB;
	PhysicsColliderInfo colliderA;
	PhysicsColliderInfo colliderB;
	Vector3             normal;         // average contact normal (B -> A)
	Vector3             totalImpulse;   // sum of point impulses on A
	uint32_t            contactCount = 0;  // contacts reported by PhysX (may exceed stored points)
	uint32_t            pointCount = 0;    // valid entries in points[]
	PhysicsContactPoint points[kPhysicsMaxContactPoints]{};
	uint64_t            step = 0;          // PhysicSystem fixed-step serial that produced it
};
