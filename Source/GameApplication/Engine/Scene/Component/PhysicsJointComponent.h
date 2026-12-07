// =======================================================================
//
// PhysicsJointComponent.h
//
// A PhysX joint between this entity's rigid body (ColliderComponent) and a
// connected entity's rigid body, or the world (ISSUE-062).
// One component covers Fixed / Hinge / Distance / Spherical / D6; the type is
// a setting (like Unity's ConfigurableJoint) so an entity can change joint
// type without losing its anchors. Settings and rules: PhysicsJointTypes.h.
//
// Runtime: PhysicSystem creates the PxJoint in Start / Scene.Upload once both
// actors exist, applies setting edits live, and releases it on Stop. A broken
// joint stays broken (and is drawn red) until play stops or Reset is pressed.
//
// =======================================================================
#pragma once

#include <cstdint>

#include "Interface/IComponent.h"
#include "System/Physic/PhysicsJointTypes.h"

namespace physx {
class PxJoint;
}

class PhysicsJointComponent : public IComponent {
public:
	PhysicsJointSettings settings;

	// ---- runtime (owned by PhysicSystem; non-owning alias here) ----
	physx::PxJoint* pxJoint = nullptr;
	PhysicsJointSettings builtSettings;   // settings the live joint was created / last updated from
	bool     broken = false;
	uint64_t breakStep = 0;
	Vector3  lastForce;    // constraint force / torque after the last fetch (world)
	Vector3  lastTorque;
	float    creationDistance = 0.0f; // anchor distance when the joint was created (Distance: max <= 0)
	bool     creationWarned = false;  // "cannot create" logged once per play session

	YAML::Node encode() override;
	bool decode(SceneContext* context, const YAML::Node& node) override;
	void inspector(SceneContext* context) override;
	void OnBeforeRemove(SceneContext* context) override;
};

#include "Operations/PhysicsJointComponentOperations.h"
