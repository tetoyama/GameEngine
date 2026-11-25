// =======================================================================
//
// PhysicsSceneQuery.cpp
//
// PhysicSystem scene query implementation (raycast / shape cast / overlap).
// All PhysX query calls stay inside this file; callers only see the types
// from PhysicsQuery.h.
//
// =======================================================================
#include "physicSystem.h"
#include "PhysicsBackendConversion.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {

using namespace PhysicsBackend;

// Upper bound for touching hits collected by *All / Overlap queries. Hits
// beyond this are dropped by PhysX (buffer overflow is reported as success).
constexpr physx::PxU32 kMaxTouchHits = 128;

constexpr float kMinDirectionLength = 1.0e-6f;

class EngineQueryFilterCallback final : public physx::PxQueryFilterCallback {
public:
	EngineQueryFilterCallback(const PhysicsQueryFilter& filter, physx::PxQueryHitType::Enum acceptAs)
		: m_filter(filter), m_acceptAs(acceptAs){}

	physx::PxQueryHitType::Enum preFilter(
		const physx::PxFilterData&,
		const physx::PxShape* shape,
		const physx::PxRigidActor* actor,
		physx::PxHitFlags&
	) override {
		if(!shape) return physx::PxQueryHitType::eNONE;

		PhysicsQueryCandidate candidate;
		candidate.layerWord = ShapeLayerWord(shape);
		candidate.isTrigger = IsTriggerShape(shape);
		candidate.bodyType = ResolveBodyType(actor);
		if(const ActorEntityInfo* info = GetActorEntityInfo(actor)){
			candidate.entity = info->entity;
			candidate.contextID = info->context ? info->context->contextID : 0u;
		}
		return PhysicsQueryFilterAccepts(m_filter, candidate)
			? m_acceptAs
			: physx::PxQueryHitType::eNONE;
	}

	physx::PxQueryHitType::Enum postFilter(
		const physx::PxFilterData&,
		const physx::PxQueryHit&,
		const physx::PxShape*,
		const physx::PxRigidActor*
	) override {
		return m_acceptAs;
	}

private:
	const PhysicsQueryFilter& m_filter;
	physx::PxQueryHitType::Enum m_acceptAs;
};

physx::PxQueryFilterData MakeFilterData(const PhysicsQueryFilter& filter, bool touchesOnly){
	physx::PxQueryFilterData data;
	data.data = physx::PxFilterData(0, 0, 0, 0);
	// Layer words are compared in preFilter, not by the hardcoded word filter,
	// so shapes with word0 == 0 (Default) are not silently discarded.
	physx::PxQueryFlags flags = physx::PxQueryFlag::ePREFILTER |
		physx::PxQueryFlag::eDISABLE_HARDCODED_FILTER;
	if(filter.bodyMask & PhysicsBodyMask_Static) flags |= physx::PxQueryFlag::eSTATIC;
	if(filter.bodyMask & PhysicsBodyMask_Movable) flags |= physx::PxQueryFlag::eDYNAMIC;
	if(touchesOnly) flags |= physx::PxQueryFlag::eNO_BLOCK;
	data.flags = flags;
	return data;
}

bool NormalizeDirection(const Vector3& direction, physx::PxVec3& outUnit){
	outUnit = ToPx(direction);
	return outUnit.normalize() >= kMinDirectionLength;
}

physx::PxQuat ToPxQuat(const DirectX::XMFLOAT4& q){
	physx::PxQuat result(q.x, q.y, q.z, q.w);
	if(!result.isSane()){
		const float length = result.magnitude();
		result = length > kMinDirectionLength ? result * (1.0f / length) : physx::PxQuat(physx::PxIdentity);
	}
	return result;
}

// Holds whichever PhysX geometry the engine shape maps to.
struct QueryGeometry {
	physx::PxGeometryHolder holder;
	physx::PxTransform      pose;
	bool                    valid = false;
};

QueryGeometry BuildGeometry(const PhysicsQueryShape& shape, const Vector3& center){
	QueryGeometry out;
	const physx::PxQuat rotation = ToPxQuat(shape.rotation);
	out.pose = physx::PxTransform(ToPx(center), rotation);

	switch(shape.type){
		case PhysicsQueryShapeType::Sphere:
			if(shape.radius <= 0.0f) return out;
			out.holder.storeAny(physx::PxSphereGeometry(shape.radius));
			break;
		case PhysicsQueryShapeType::Box:
			if(shape.halfExtents.x <= 0.0f || shape.halfExtents.y <= 0.0f || shape.halfExtents.z <= 0.0f){
				return out;
			}
			out.holder.storeAny(physx::PxBoxGeometry(ToPx(shape.halfExtents)));
			break;
		case PhysicsQueryShapeType::Capsule:
		{
			if(shape.radius <= 0.0f || shape.halfHeight < 0.0f) return out;
			out.holder.storeAny(physx::PxCapsuleGeometry(shape.radius, shape.halfHeight));
			// PhysX capsules extend along local X; the engine API is upright (+Y).
			const physx::PxQuat xToY(physx::PxHalfPi, physx::PxVec3(0.0f, 0.0f, 1.0f));
			out.pose.q = rotation * xToY;
			break;
		}
	}
	out.valid = out.pose.isValid();
	return out;
}

template<typename PxHit>
PhysicsQueryHit ConvertLocationHit(const PxHit& hit){
	PhysicsQueryHit result;
	result.hit = true;
	result.entity = MakeEntityRef(hit.actor);
	result.collider = MakeColliderInfo(hit.shape, hit.actor);
	result.distance = hit.distance;
	result.point = FromPx(hit.position);
	result.normal = FromPx(hit.normal);
	return result;
}

PhysicsQueryHit ConvertSweepHit(const physx::PxSweepHit& hit){
	PhysicsQueryHit result = ConvertLocationHit(hit);
	result.startedPenetrating = hit.hadInitialOverlap();
	if(result.startedPenetrating){
		// Position is undefined for initially overlapping sweeps (no eMTD).
		result.point = Vector3();
		result.distance = 0.0f;
	}
	return result;
}

PhysicsQueryHit ConvertOverlapHit(const physx::PxOverlapHit& hit){
	PhysicsQueryHit result;
	result.hit = true;
	result.entity = MakeEntityRef(hit.actor);
	result.collider = MakeColliderInfo(hit.shape, hit.actor);
	return result;
}

void SortByDistance(std::vector<PhysicsQueryHit>& hits, size_t firstNew){
	std::sort(
		hits.begin() + static_cast<std::ptrdiff_t>(firstNew),
		hits.end(),
		[](const PhysicsQueryHit& lhs, const PhysicsQueryHit& rhs){
			return lhs.distance < rhs.distance;
		});
}

const physx::PxHitFlags kLocationHitFlags =
	physx::PxHitFlag::eDEFAULT | physx::PxHitFlag::eMESH_BOTH_SIDES;

} // namespace

//======================================================================
// Raycast
//======================================================================
PhysicsQueryHit PhysicSystem::Raycast(
	const Vector3& origin,
	const Vector3& direction,
	float maxDistance,
	const PhysicsQueryFilter& filter
) const {
	physx::PxVec3 unitDir;
	if(!g_pScene || maxDistance <= 0.0f || !NormalizeDirection(direction, unitDir)) return {};

	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eBLOCK);
	physx::PxRaycastBuffer buffer;
	bool status = false;
	{
		physx::PxSceneReadLock lock(*g_pScene);
		status = g_pScene->raycast(ToPx(origin), unitDir, maxDistance, buffer,
			kLocationHitFlags, MakeFilterData(filter, false), &callback);
	}
	if(!status || !buffer.hasBlock) return {};
	return ConvertLocationHit(buffer.block);
}

size_t PhysicSystem::RaycastAll(
	const Vector3& origin,
	const Vector3& direction,
	float maxDistance,
	std::vector<PhysicsQueryHit>& outHits,
	const PhysicsQueryFilter& filter
) const {
	physx::PxVec3 unitDir;
	if(!g_pScene || maxDistance <= 0.0f || !NormalizeDirection(direction, unitDir)) return 0;

	std::array<physx::PxRaycastHit, kMaxTouchHits> touches;
	physx::PxRaycastBuffer buffer(touches.data(), kMaxTouchHits);
	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eTOUCH);
	{
		physx::PxSceneReadLock lock(*g_pScene);
		g_pScene->raycast(ToPx(origin), unitDir, maxDistance, buffer,
			kLocationHitFlags, MakeFilterData(filter, true), &callback);
	}

	const size_t firstNew = outHits.size();
	for(physx::PxU32 i = 0; i < buffer.getNbTouches(); ++i){
		outHits.push_back(ConvertLocationHit(buffer.getTouch(i)));
	}
	SortByDistance(outHits, firstNew);
	return outHits.size() - firstNew;
}

//======================================================================
// Shape cast (sweep)
//======================================================================
PhysicsQueryHit PhysicSystem::ShapeCast(
	const PhysicsQueryShape& shape,
	const Vector3& origin,
	const Vector3& direction,
	float maxDistance,
	const PhysicsQueryFilter& filter
) const {
	physx::PxVec3 unitDir;
	if(!g_pScene || maxDistance < 0.0f || !NormalizeDirection(direction, unitDir)) return {};
	const QueryGeometry geometry = BuildGeometry(shape, origin);
	if(!geometry.valid) return {};

	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eBLOCK);
	physx::PxSweepBuffer buffer;
	bool status = false;
	{
		physx::PxSceneReadLock lock(*g_pScene);
		status = g_pScene->sweep(geometry.holder.any(), geometry.pose, unitDir, maxDistance,
			buffer, kLocationHitFlags, MakeFilterData(filter, false), &callback);
	}
	if(!status || !buffer.hasBlock) return {};
	return ConvertSweepHit(buffer.block);
}

size_t PhysicSystem::ShapeCastAll(
	const PhysicsQueryShape& shape,
	const Vector3& origin,
	const Vector3& direction,
	float maxDistance,
	std::vector<PhysicsQueryHit>& outHits,
	const PhysicsQueryFilter& filter
) const {
	physx::PxVec3 unitDir;
	if(!g_pScene || maxDistance < 0.0f || !NormalizeDirection(direction, unitDir)) return 0;
	const QueryGeometry geometry = BuildGeometry(shape, origin);
	if(!geometry.valid) return 0;

	std::array<physx::PxSweepHit, kMaxTouchHits> touches;
	physx::PxSweepBuffer buffer(touches.data(), kMaxTouchHits);
	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eTOUCH);
	{
		physx::PxSceneReadLock lock(*g_pScene);
		g_pScene->sweep(geometry.holder.any(), geometry.pose, unitDir, maxDistance,
			buffer, kLocationHitFlags, MakeFilterData(filter, true), &callback);
	}

	const size_t firstNew = outHits.size();
	for(physx::PxU32 i = 0; i < buffer.getNbTouches(); ++i){
		outHits.push_back(ConvertSweepHit(buffer.getTouch(i)));
	}
	SortByDistance(outHits, firstNew);
	return outHits.size() - firstNew;
}

//======================================================================
// Overlap
//======================================================================
size_t PhysicSystem::Overlap(
	const PhysicsQueryShape& shape,
	const Vector3& center,
	std::vector<PhysicsQueryHit>& outHits,
	const PhysicsQueryFilter& filter
) const {
	if(!g_pScene) return 0;
	const QueryGeometry geometry = BuildGeometry(shape, center);
	if(!geometry.valid) return 0;

	std::array<physx::PxOverlapHit, kMaxTouchHits> touches;
	physx::PxOverlapBuffer buffer(touches.data(), kMaxTouchHits);
	// Overlap queries must never return eBLOCK from a filter (PhysX contract).
	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eTOUCH);
	{
		physx::PxSceneReadLock lock(*g_pScene);
		g_pScene->overlap(geometry.holder.any(), geometry.pose, buffer,
			MakeFilterData(filter, true), &callback);
	}

	const size_t firstNew = outHits.size();
	for(physx::PxU32 i = 0; i < buffer.getNbTouches(); ++i){
		outHits.push_back(ConvertOverlapHit(buffer.getTouch(i)));
	}
	return outHits.size() - firstNew;
}

bool PhysicSystem::OverlapAny(
	const PhysicsQueryShape& shape,
	const Vector3& center,
	const PhysicsQueryFilter& filter
) const {
	if(!g_pScene) return false;
	const QueryGeometry geometry = BuildGeometry(shape, center);
	if(!geometry.valid) return false;

	// A one-entry touch buffer: PhysX stops reporting once it is full.
	physx::PxOverlapHit touch;
	physx::PxOverlapBuffer buffer(&touch, 1);
	EngineQueryFilterCallback callback(filter, physx::PxQueryHitType::eTOUCH);
	{
		physx::PxSceneReadLock lock(*g_pScene);
		g_pScene->overlap(geometry.holder.any(), geometry.pose, buffer,
			MakeFilterData(filter, true), &callback);
	}
	return buffer.getNbTouches() > 0;
}
