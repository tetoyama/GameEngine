// =======================================================================
//
// PhysicsBackendConversion.h
//
// INTERNAL to the physics system (physicSystem.cpp / PhysicsSceneQuery.cpp).
// Converts PhysX actors / shapes into the engine-facing types declared in
// PhysicsQuery.h. Gameplay code must not include this header.
//
// =======================================================================
#pragma once

#include <cstdint>

#include "Backends/PhysX/PxPhysicsAPI.h"
#include "System/Physic/physicSystem.h"

namespace PhysicsBackend {

inline physx::PxVec3 ToPx(const Vector3& v) noexcept {
	return physx::PxVec3(v.x, v.y, v.z);
}

inline Vector3 FromPx(const physx::PxVec3& v) noexcept {
	return Vector3(v.x, v.y, v.z);
}

inline PhysicsBodyType ResolveBodyType(const physx::PxActor* actor) noexcept {
	if(!actor || actor->getType() != physx::PxActorType::eRIGID_DYNAMIC){
		return PhysicsBodyType::Static;
	}
	const auto* dynamic = static_cast<const physx::PxRigidDynamic*>(actor);
	return dynamic->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)
		? PhysicsBodyType::Kinematic
		: PhysicsBodyType::Dynamic;
}

// PxShape::userData stores (ColliderComponent::colliders index + 1); 0 = unknown.
inline void* EncodeShapeIndex(size_t index) noexcept {
	return reinterpret_cast<void*>(static_cast<uintptr_t>(index) + 1u);
}

inline int32_t DecodeShapeIndex(const physx::PxShape* shape) noexcept {
	if(!shape) return -1;
	const uintptr_t raw = reinterpret_cast<uintptr_t>(shape->userData);
	return raw == 0u ? -1 : static_cast<int32_t>(raw - 1u);
}

inline uint32_t ShapeLayerWord(const physx::PxShape* shape) noexcept {
	return shape ? shape->getQueryFilterData().word0 : 0u;
}

inline bool IsTriggerShape(const physx::PxShape* shape) noexcept {
	return shape && shape->getFlags().isSet(physx::PxShapeFlag::eTRIGGER_SHAPE);
}

inline PhysicsColliderInfo MakeColliderInfo(
	const physx::PxShape* shape,
	const physx::PxActor* actor
) noexcept {
	PhysicsColliderInfo info;
	info.layerBits = ResolvePhysicsQueryLayerBits(ShapeLayerWord(shape));
	info.shapeIndex = DecodeShapeIndex(shape);
	info.isTrigger = IsTriggerShape(shape);
	info.bodyType = ResolveBodyType(actor);
	return info;
}

inline const ActorEntityInfo* GetActorEntityInfo(const physx::PxActor* actor) noexcept {
	return actor ? static_cast<const ActorEntityInfo*>(actor->userData) : nullptr;
}

inline EntityRef MakeEntityRef(const physx::PxActor* actor) {
	const ActorEntityInfo* info = GetActorEntityInfo(actor);
	return info ? EntityRef(info->entity, info->context) : EntityRef{};
}

} // namespace PhysicsBackend
