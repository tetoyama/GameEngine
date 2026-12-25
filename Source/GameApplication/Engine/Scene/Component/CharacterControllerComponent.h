// =======================================================================
//
// CharacterControllerComponent.h
//
// PhysX character controller (PxCapsuleController) as a component (ISSUE-062).
//
// A kinematic capsule that moves only through Move / SimpleMove: it climbs
// steps up to stepOffset, refuses slopes steeper than slopeLimit, keeps a
// skinWidth gap, and pushes dynamic rigid bodies it walks into. It is an
// alternative to the scripted controllers that drive a dynamic capsule
// ColliderComponent (CharacterController / PlatformerCharacterController):
// an entity uses one or the other. PlatformerCharacterController drives this
// component instead of its rigid body when the entity has one.
//
//   Move(displacement, dt)  -> collision flags (Sides / Above / Below)
//   SimpleMove(velocity, dt)   horizontal velocity + gravity (useGravity)
//   IsGrounded()               Below flag of the last move
//   Teleport(position)         place the Transform / capsule without sweeping
//
// Move runs immediately (scripts call it from OnFixedUpdate, before the
// physics step) and writes the result to the Transform through the same path
// as Scene.Download. The capsule is in world units; see
// CharacterControllerSettings in PhysicsJointTypes.h.
//
// =======================================================================
#pragma once

#include <cstdint>

#include "Interface/IComponent.h"
#include "Scene/Entity/Entity.h"
#include "System/Physic/PhysicsJointTypes.h"

namespace physx {
class PxController;
class PxMaterial;
}

class PhysicSystem;
struct SceneContext;

class CharacterControllerComponent : public IComponent {
public:
	CharacterControllerSettings settings;

	// ---- API (valid while playing; no-ops before the controller exists) ----
	uint8_t Move(const Vector3& displacement, float dt);
	uint8_t SimpleMove(const Vector3& horizontalVelocity, float dt);
	void    Teleport(const Vector3& position);
	// Capsule height while playing (crouch, slide). The feet stay where they are.
	bool    Resize(float height);

	bool    IsReady() const { return pxController != nullptr; }
	bool    IsGrounded() const { return (collisionFlags & PhysicsCharacterCollision_Below) != 0; }
	uint8_t GetCollisionFlags() const { return collisionFlags; }
	// Actual displacement of the last move divided by its dt.
	const Vector3& GetVelocity() const { return velocity; }
	float   GetVerticalSpeed() const { return verticalSpeed; }
	void    SetVerticalSpeed(float value) { verticalSpeed = value; }

	// ---- runtime (owned by PhysicSystem; non-owning aliases here) ----
	physx::PxController* pxController = nullptr;
	physx::PxMaterial*   pxMaterial = nullptr;
	PhysicSystem*        system = nullptr;
	SceneContext*        context = nullptr;
	Entity               entity{};
	CharacterControllerSettings builtSettings;
	uint8_t collisionFlags = 0;
	Vector3 velocity;
	float   verticalSpeed = 0.0f;   // SimpleMove's gravity integration
	Vector3 lastSyncedPosition;     // Transform position after the last move / sync (teleport detection)
	uint32_t pushCount = 0;         // dynamic-body pushes applied so far (one per hit per move)

	YAML::Node encode() override;
	bool decode(SceneContext* context, const YAML::Node& node) override;
	void inspector(SceneContext* context) override;
	void OnBeforeRemove(SceneContext* context) override;
};

#include "Operations/CharacterControllerComponentOperations.h"
