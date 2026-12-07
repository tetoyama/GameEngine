// =======================================================================
//
// JointBreakInfo.h
//
// Joint break event delivered to scripts (CustomScriptComponent::OnJointBreak)
// and published by PhysicSystem::GetJointBreakEvents(). ISSUE-062.
//
// PhysX reports a break inside fetchResults (Simulation.Fetch). The callback
// only stages the PxJoint; Collision.Dispatch (Fixed domain, main thread)
// marks the PhysicsJointComponent broken and delivers this to the scripts of
// both the joint's entity and the connected entity.
//
// =======================================================================
#pragma once

#include <cstdint>

#include "../../Reference/EntityRef.h"
#include "System/Physic/PhysicsJointTypes.h"

struct JointBreakInfo {
	EntityRef        self;       // the entity whose script receives this
	EntityRef        jointOwner; // entity that has the PhysicsJointComponent
	EntityRef        connected;  // connected body (invalid for a world joint)
	PhysicsJointType type = PhysicsJointType::Fixed;
	Vector3          force;      // last constraint force before the break (N, world)
	Vector3          torque;     // last constraint torque before the break (N*m, world)
	uint64_t         step = 0;   // PhysicSystem::GetSimulationStep() of the break
};
