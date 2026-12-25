#include "PhysicsScriptAPI.h"

#include <algorithm>
#include <vector>

#include "Scene/sceneManager.h"
#include "Scene/Component/CharacterControllerComponent.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/System/Physic/physicSystem.h"

namespace {

static_assert(PhysicsCharacterCollision_Sides == 1 && PhysicsCharacterCollision_Above == 2 && PhysicsCharacterCollision_Below == 4);

PhysicSystem* Physics(SceneContext* scene){
	return scene && scene->manager && scene->manager->systemRegistry ? scene->manager->systemRegistry->GetSystem<PhysicSystem>() : nullptr;
}

template<typename T>
T* Find(SceneContext* scene, Entity entity){
	return scene && scene->component && scene->entity && scene->entity->IsAlive(entity) ? scene->component->GetComponent<T>(entity) : nullptr;
}

PhysicsQueryFilter Filter(SceneContext* scene, Entity ignore, uint32_t layerMask, bool triggers){
	PhysicsQueryFilter filter;
	filter.Layers(layerMask).Triggers(triggers ? PhysicsTriggerQuery::Include : PhysicsTriggerQuery::Ignore);
	filter.TryIgnore(ignore, scene->contextID);
	return filter;
}

uint8_t Raycast(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, Entity ignore, uint32_t layerMask, ScriptPhysicsHit* out){
	const PhysicSystem* physics = Physics(scene);
	if(!physics || !physics->GetScene() || !origin || !direction || !out) return 0;
	const PhysicsQueryHit hit = physics->Raycast(*origin, *direction, maxDistance, Filter(scene, ignore, layerMask, false));
	if(!hit) return 0;
	*out = {hit.entity.GetEntityID(), hit.point, hit.normal, hit.distance, 1};
	return 1;
}

uint32_t OverlapSphere(SceneContext* scene, const Vector3* center, float radius, Entity ignore, uint32_t layerMask, uint8_t includeTriggers, Entity* out, uint32_t capacity){
	const PhysicSystem* physics = Physics(scene);
	if(!physics || !physics->GetScene() || !center) return 0;
	std::vector<PhysicsQueryHit> hits;
	physics->Overlap(PhysicsQueryShape::Sphere(radius), *center, hits, Filter(scene, ignore, layerMask, includeTriggers != 0));
	std::vector<Entity> found;
	for(const PhysicsQueryHit& hit : hits){   // 形が複数ある Entity は 1 回だけ
		const Entity entity = hit.entity.GetEntityID();
		if(entity && std::find(found.begin(), found.end(), entity) == found.end()) found.push_back(entity);
	}
	for(uint32_t i = 0; out && i < capacity && i < found.size(); ++i) out[i] = found[i];
	return static_cast<uint32_t>(found.size());
}

PhysicsQueryShape Upright(float radius, float height){
	const float half = height * 0.5f - radius;
	return half > 0.001f ? PhysicsQueryShape::Capsule(radius, half) : PhysicsQueryShape::Sphere(radius);
}
uint8_t CapsuleCast(SceneContext* scene, const Vector3* center, float radius, float height, const Vector3* direction, float maxDistance, Entity ignore, uint32_t layerMask, ScriptPhysicsHit* out){
	const PhysicSystem* physics = Physics(scene);
	if(!physics || !physics->GetScene() || !center || !direction || !out) return 0;
	const PhysicsQueryHit hit = physics->ShapeCast(Upright(radius, height), *center, *direction, maxDistance, Filter(scene, ignore, layerMask, false));
	if(!hit) return 0;
	*out = {hit.entity.GetEntityID(), hit.point, hit.normal, hit.startedPenetrating ? 0.0f : hit.distance, 1};
	return 1;
}
uint8_t OverlapCapsule(SceneContext* scene, const Vector3* center, float radius, float height, Entity ignore, uint32_t layerMask){
	const PhysicSystem* physics = Physics(scene);
	return physics && physics->GetScene() && center && physics->OverlapAny(Upright(radius, height), *center, Filter(scene, ignore, layerMask, false)) ? 1 : 0;
}

uint8_t MoveCharacter(SceneContext* scene, Entity entity, const Vector3* displacement, float dt){
	auto* controller = Find<CharacterControllerComponent>(scene, entity);
	return controller && displacement ? controller->Move(*displacement, dt) : uint8_t{0};
}

uint8_t TeleportCharacter(SceneContext* scene, Entity entity, const Vector3* position){
	auto* controller = Find<CharacterControllerComponent>(scene, entity);
	if(!controller || !controller->IsReady() || !position) return 0;
	controller->Teleport(*position);
	return 1;
}

uint8_t ResizeCharacter(SceneContext* scene, Entity entity, float height){
	auto* controller = Find<CharacterControllerComponent>(scene, entity);
	return controller && controller->Resize(height) ? 1 : 0;
}

// 自分で動ける (Kinematic でない) 物だけ。
template<typename F>
uint8_t WithBody(SceneContext* scene, Entity entity, F&& body){
	PhysicSystem* physics = Physics(scene);
	const ColliderComponent* collider = Find<ColliderComponent>(scene, entity);
	physx::PxRigidDynamic* rigid = collider ? collider->pRigidbodyDynamic : nullptr;
	if(!physics || !rigid || !rigid->getScene() || rigid->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)) return 0;
	physx::PxSceneWriteLock lock(*rigid->getScene());
	body(*rigid);
	return 1;
}

uint8_t GetVelocity(SceneContext* scene, Entity entity, Vector3* out){
	return out ? WithBody(scene, entity, [&](physx::PxRigidDynamic& rigid){
		const physx::PxVec3 v = rigid.getLinearVelocity();
		*out = Vector3(v.x, v.y, v.z);
	}) : uint8_t{0};
}
uint8_t SetVelocity(SceneContext* scene, Entity entity, const Vector3* velocity){
	return velocity ? WithBody(scene, entity, [&](physx::PxRigidDynamic& rigid){ rigid.setLinearVelocity(physx::PxVec3(velocity->x, velocity->y, velocity->z)); }) : uint8_t{0};
}
uint8_t AddImpulse(SceneContext* scene, Entity entity, const Vector3* impulse){
	return impulse ? WithBody(scene, entity, [&](physx::PxRigidDynamic& rigid){
		rigid.addForce(physx::PxVec3(impulse->x, impulse->y, impulse->z), physx::PxForceMode::eIMPULSE);
	}) : uint8_t{0};
}

uint8_t ContactAt(SceneContext* scene, Entity entity, uint32_t index, ScriptPhysicsContact* out){
	const PhysicSystem* physics = Physics(scene);
	if(!physics || !entity || !out) return 0;
	const auto isSelf = [&](const EntityRef& ref){ return ref.GetEntityID() == entity && ref.GetContextID() == scene->contextID; };
	for(const PhysicsContactEvent& event : physics->GetLastStepContactEvents()){
		const bool first = isSelf(event.entityA);
		if(!first && !isSelf(event.entityB)) continue;
		if(index-- > 0) continue;
		const float sign = first ? 1.0f : -1.0f;
		out->other = (first ? event.entityB : event.entityA).GetEntityID();
		out->normal = event.normal * sign;
		out->impulse = event.totalImpulse * sign;
		out->phase = event.phase == PhysicsContactPhase::Begin ? ScriptContactPhase::Enter :
			event.phase == PhysicsContactPhase::Stay ? ScriptContactPhase::Stay : ScriptContactPhase::Exit;
		out->isTrigger = event.isTrigger ? 1 : 0;
		return 1;
	}
	return 0;
}

} // namespace

const ScriptPhysicsAPI* ScriptPhysicsAPI::Table(){
	static const ScriptPhysicsAPI table = {sizeof(ScriptPhysicsAPI), &Raycast, &OverlapSphere, &MoveCharacter, &TeleportCharacter,
		&GetVelocity, &SetVelocity, &AddImpulse, &ContactAt, &CapsuleCast, &OverlapCapsule, &ResizeCharacter};
	return &table;
}
