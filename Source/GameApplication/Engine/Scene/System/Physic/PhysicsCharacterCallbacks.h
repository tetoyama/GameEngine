// =======================================================================
//
// PhysicsCharacterCallbacks.h
//
// INTERNAL to the physics system (physicSystem.cpp /
// PhysicsCharacterController.cpp). PxController callbacks shared by every
// CharacterControllerComponent (ISSUE-062).
//
// =======================================================================
#pragma once

#include "Backends/PhysX/PxPhysicsAPI.h"
#include "System/Physic/physicSystem.h"

// Simulation filter word1 of a character controller's capsule. PhysicsFilterShader
// keeps kinematic-vs-static pairs only for this capsule against triggers.
constexpr uint32_t kCharacterFilterWord1 = 0x43435431u; // "CCT1"

// Pushes dynamic rigid bodies the capsule walks into.
// Called synchronously inside PxController::move on the caller's thread.
class PhysicsCharacterHitReport final : public physx::PxUserControllerHitReport {
public:
	explicit PhysicsCharacterHitReport(PhysicSystem& owner) : m_owner(owner) {}

	// Set by MoveCharacter around each move().
	CharacterControllerComponent* current = nullptr;

	void onShapeHit(const physx::PxControllerShapeHit& hit) override;
	void onControllerHit(const physx::PxControllersHit&) override {}
	void onObstacleHit(const physx::PxControllerObstacleHit&) override {}

private:
	PhysicSystem& m_owner;
};

// Scene-query filter for controller sweeps: ignores trigger shapes, the
// controller's own capsule, and layers the collision matrix disables
// against the controller's layer.
class PhysicsCharacterQueryFilter final : public physx::PxQueryFilterCallback {
public:
	explicit PhysicsCharacterQueryFilter(PhysicSystem& owner) : m_owner(owner) {}

	uint32_t selfLayerWord = 0;
	const physx::PxRigidActor* selfActor = nullptr;

	physx::PxQueryHitType::Enum preFilter(const physx::PxFilterData& filterData, const physx::PxShape* shape,
		const physx::PxRigidActor* actor, physx::PxHitFlags& queryFlags) override;
	physx::PxQueryHitType::Enum postFilter(const physx::PxFilterData&, const physx::PxQueryHit&,
		const physx::PxShape*, const physx::PxRigidActor*) override {
		return physx::PxQueryHitType::eBLOCK;
	}

private:
	PhysicSystem& m_owner;
};
