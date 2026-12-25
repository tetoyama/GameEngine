// =======================================================================
//
// PhysicsCharacterController.cpp
//
// CharacterControllerComponent runtime (ISSUE-062): one PxCapsuleController
// per component, owned by PhysicSystem's PxControllerManager.
//
//   Start, Scene.Upload  UpdateCharacterControllers()  create / rebuild / teleport sync
//   script FixedUpdate   MoveCharacter()               sweep + Transform write
//   Scene.Download       DownloadCharacterControllers() Transform sync
//   Stop / Finalize      ReleaseAllCharacters()
//
// The controller's kinematic actor carries the entity's ActorEntityInfo, so
// scene queries, contact and trigger events report the character entity.
// Its simulation filter data has kCharacterFilterWord1 set: the filter shader
// lets that kinematic actor touch static trigger volumes (PhysX kills
// kinematic-static pairs unless the scene keeps them).
//
// =======================================================================
#include "physicSystem.h"
#include "PhysicsBackendConversion.h"
#include "PhysicsCharacterCallbacks.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <Scene/scene.h>
#include <Scene/sceneManager.h>
#include <Scene/Component/CharacterControllerComponent.h>
#include <Scene/Component/transformComponent.h>
#include "Service/DebugTools/DebugSystem.h"

namespace {

template<typename Fn>
void ForEachCharacterScene(SceneManagerContext* manager, Fn&& fn){
	if(!manager || !manager->sceneManager) return;
	for(auto& [name, scene] : manager->sceneManager->GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;
		fn(context);
	}
}

// Settings that need a new PxController when they change.
bool SameCharacterShape(const CharacterControllerSettings& a, const CharacterControllerSettings& b){
	return a.radius == b.radius && a.height == b.height && a.center == b.center &&
		a.stepOffset == b.stepOffset && a.slopeLimit == b.slopeLimit && a.skinWidth == b.skinWidth &&
		a.slideOnSteepSlopes == b.slideOnSteepSlopes && a.collisionLayer == b.collisionLayer;
}

Vector3 ControllerCenter(const physx::PxController& controller){
	const physx::PxExtendedVec3& p = controller.getPosition();
	return Vector3(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
}

physx::PxExtendedVec3 ToExtended(const Vector3& v){
	return physx::PxExtendedVec3(v.x, v.y, v.z);
}

constexpr float kTeleportEpsilon = 1.0e-4f;

} // namespace

//======================================================================
// Callbacks
//======================================================================
void PhysicsCharacterHitReport::onShapeHit(const physx::PxControllerShapeHit& hit){
	CharacterControllerComponent* character = current;
	if(!character || !character->settings.pushRigidbodies || character->settings.pushForce <= 0.0f) return;
	physx::PxRigidActor* actor = hit.actor;
	if(!actor || actor->getType() != physx::PxActorType::eRIGID_DYNAMIC) return;
	auto* body = static_cast<physx::PxRigidDynamic*>(actor);
	if(body->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)) return;
	Vector3 direction;
	if(!CharacterPushDirection(PhysicsBackend::FromPx(hit.dir), direction)) return;
	body->addForce(PhysicsBackend::ToPx(direction * character->settings.pushForce), physx::PxForceMode::eFORCE, true);
	++character->pushCount;
}

physx::PxQueryHitType::Enum PhysicsCharacterQueryFilter::preFilter(const physx::PxFilterData&, const physx::PxShape* shape,
	const physx::PxRigidActor* actor, physx::PxHitFlags&){
	if(!shape || actor == selfActor) return physx::PxQueryHitType::eNONE;
	if(shape->getFlags().isSet(physx::PxShapeFlag::eTRIGGER_SHAPE)) return physx::PxQueryHitType::eNONE;
	const int selfLayer = m_owner.FindLayerIndex(selfLayerWord);
	const int otherLayer = m_owner.FindLayerIndex(shape->getSimulationFilterData().word0);
	if(selfLayer >= 0 && otherLayer >= 0 && !m_owner.GetCollisionEnabled(selfLayer, otherLayer)){
		return physx::PxQueryHitType::eNONE;
	}
	return physx::PxQueryHitType::eBLOCK;
}

//======================================================================
// Create / release
//======================================================================
bool PhysicSystem::CreateCharacter(SceneContext* context, Entity entity, CharacterControllerComponent& character){
	if(!m_controllerManager || !g_pPhysics) return false;
	TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
	if(!transform) return false;

	CharacterControllerSettings s = character.settings;
	NormalizeCharacterControllerSettings(s);

	physx::PxMaterial* material = g_pPhysics->createMaterial(0.0f, 0.0f, 0.0f);
	physx::PxCapsuleControllerDesc desc;
	desc.radius = s.radius;
	desc.height = CharacterCapsuleCylinderHeight(s);
	desc.position = ToExtended(transform->position + s.center);
	desc.upDirection = physx::PxVec3(0.0f, 1.0f, 0.0f);
	desc.stepOffset = s.stepOffset;
	desc.slopeLimit = CharacterSlopeLimitCosine(s.slopeLimit);
	desc.contactOffset = s.skinWidth;
	desc.nonWalkableMode = s.slideOnSteepSlopes
		? physx::PxControllerNonWalkableMode::ePREVENT_CLIMBING_AND_FORCE_SLIDING
		: physx::PxControllerNonWalkableMode::ePREVENT_CLIMBING;
	desc.climbingMode = physx::PxCapsuleClimbingMode::eCONSTRAINED;
	desc.material = material;
	desc.reportCallback = m_characterHitReport.get();
	static PhysicsCharacterBehavior behavior;   // 状態を持たない。Controller より長く生きればよい
	desc.behaviorCallback = &behavior;
	if(!desc.isValid()){
		material->release();
		if(m_context && m_context->debug){
			m_context->debug->LOG_WARNING("[Physics] CharacterControllerComponent: invalid capsule settings");
		}
		return false;
	}

	physx::PxController* controller = m_controllerManager->createController(desc);
	if(!controller){
		material->release();
		return false;
	}

	if(physx::PxRigidDynamic* actor = controller->getActor()){
		AttachActorEntityInfo(*actor, entity, context);
		physx::PxShape* shapes[4] = {};
		const physx::PxU32 count = actor->getShapes(shapes, 4);
		for(physx::PxU32 i = 0; i < count; ++i){
			physx::PxFilterData simulation;
			simulation.word0 = s.collisionLayer;
			simulation.word1 = kCharacterFilterWord1;
			shapes[i]->setSimulationFilterData(simulation);
			physx::PxFilterData query;
			query.word0 = s.collisionLayer;
			shapes[i]->setQueryFilterData(query);
		}
	}

	character.pxController = controller;
	character.pxMaterial = material;
	character.system = this;
	character.context = context;
	character.entity = entity;
	character.builtSettings = character.settings;
	character.collisionFlags = 0;
	character.velocity = Vector3();
	character.lastSyncedPosition = transform->position;
	return true;
}

void PhysicSystem::ReleaseCharacterRuntime(CharacterControllerComponent* character){
	if(!character) return;
	if(character->pxController){
		if(physx::PxRigidDynamic* actor = character->pxController->getActor()) DetachActorEntityInfo(actor);
		character->pxController->release();
		character->pxController = nullptr;
	}
	if(character->pxMaterial){
		character->pxMaterial->release();
		character->pxMaterial = nullptr;
	}
	character->system = nullptr;
	character->collisionFlags = 0;
	character->velocity = Vector3();
	character->verticalSpeed = 0.0f;
}

void PhysicSystem::ReleaseAllCharacters(){
	ForEachCharacterScene(m_context, [this](SceneContext* context){
		for(Entity entity : context->component->FindEntitiesWithComponent<CharacterControllerComponent>()){
			if(auto* character = context->component->GetComponent<CharacterControllerComponent>(entity)){
				ReleaseCharacterRuntime(character);
				character->pushCount = 0;
			}
		}
	});
	// Controllers of scenes that are no longer active.
	if(m_controllerManager) m_controllerManager->purgeControllers();
}

//======================================================================
// Upload / Download
//======================================================================
void PhysicSystem::UpdateCharacterControllers(){
	if(!m_controllerManager) return;
	ForEachCharacterScene(m_context, [this](SceneContext* context){
		for(Entity entity : context->component->FindEntitiesWithComponent<CharacterControllerComponent>()){
			auto* character = context->component->GetComponent<CharacterControllerComponent>(entity);
			if(!character) continue;
			if(character->pxController && !SameCharacterShape(character->settings, character->builtSettings)){
				ReleaseCharacterRuntime(character);
			}
			if(!character->pxController){
				CreateCharacter(context, entity, *character);
				continue;
			}
			character->builtSettings = character->settings;
			// Something other than Move (respawn, editor gizmo, automation) moved the Transform.
			TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
			if(transform && (transform->position - character->lastSyncedPosition).length() > kTeleportEpsilon){
				TeleportCharacter(*character, transform->position);
			}
		}
	});
}

void PhysicSystem::DownloadCharacterControllers(){
	ForEachCharacterScene(m_context, [](SceneContext* context){
		for(Entity entity : context->component->FindEntitiesWithComponent<CharacterControllerComponent>()){
			auto* character = context->component->GetComponent<CharacterControllerComponent>(entity);
			if(!character || !character->pxController) continue;
			TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
			if(!transform) continue;
			const Vector3 position = ControllerCenter(*character->pxController) - character->builtSettings.center;
			if((position - transform->position).length() > kTeleportEpsilon){
				transform->position = position;
			}
			character->lastSyncedPosition = transform->position;
		}
	});
}

//======================================================================
// Move API
//======================================================================
uint8_t PhysicSystem::MoveCharacter(CharacterControllerComponent& character, const Vector3& displacement, float dt){
	physx::PxController* controller = character.pxController;
	if(!controller || !g_pScene) return 0;
	SceneContext* context = character.context;
	TransformComponent* transform = context && context->component
		? context->component->GetComponent<TransformComponent>(character.entity) : nullptr;
	if(transform && (transform->position - character.lastSyncedPosition).length() > kTeleportEpsilon){
		TeleportCharacter(character, transform->position);
	}

	m_characterQueryFilter->selfLayerWord = character.builtSettings.collisionLayer;
	m_characterQueryFilter->selfActor = controller->getActor();
	m_characterHitReport->current = &character;
	const physx::PxControllerFilters filters(nullptr, m_characterQueryFilter.get(), nullptr);

	const Vector3 before = ControllerCenter(*controller);
	g_pScene->lockWrite();
	const physx::PxControllerCollisionFlags flags = controller->move(
		PhysicsBackend::ToPx(displacement), character.builtSettings.minMoveDistance,
		(std::max)(dt, 0.0f), filters);
	g_pScene->unlockWrite();
	m_characterHitReport->current = nullptr;
	const Vector3 after = ControllerCenter(*controller);

	uint8_t result = 0;
	if(flags.isSet(physx::PxControllerCollisionFlag::eCOLLISION_SIDES)) result |= PhysicsCharacterCollision_Sides;
	if(flags.isSet(physx::PxControllerCollisionFlag::eCOLLISION_UP))    result |= PhysicsCharacterCollision_Above;
	if(flags.isSet(physx::PxControllerCollisionFlag::eCOLLISION_DOWN))  result |= PhysicsCharacterCollision_Below;
	character.collisionFlags = result;
	character.velocity = dt > 0.0f ? (after - before) / dt : Vector3();

	// Same Transform write path as Scene.Download.
	if(transform){
		transform->position = after - character.builtSettings.center;
		character.lastSyncedPosition = transform->position;
	}
	return result;
}

bool PhysicSystem::ResizeCharacter(CharacterControllerComponent& character, float height){
	if(!character.pxController || !g_pScene) return false;
	CharacterControllerSettings wanted = character.builtSettings;
	wanted.height = (std::max)(height, wanted.radius * 2.0f);
	wanted.center.y += (wanted.height - character.builtSettings.height) * 0.5f;
	g_pScene->lockWrite();
	character.pxController->resize(CharacterCapsuleCylinderHeight(wanted));   // keeps the bottom where it is
	character.pxController->setPosition(ToExtended(character.lastSyncedPosition + wanted.center));
	g_pScene->unlockWrite();
	character.settings.height = character.builtSettings.height = wanted.height;
	character.settings.center = character.builtSettings.center = wanted.center;
	return true;
}

void PhysicSystem::TeleportCharacter(CharacterControllerComponent& character, const Vector3& position){
	SceneContext* context = character.context;
	TransformComponent* transform = context && context->component
		? context->component->GetComponent<TransformComponent>(character.entity) : nullptr;
	if(transform) transform->position = position;
	character.lastSyncedPosition = position;
	character.verticalSpeed = 0.0f;
	character.velocity = Vector3();
	if(character.pxController){
		g_pScene->lockWrite();
		character.pxController->setPosition(ToExtended(position + character.builtSettings.center));
		g_pScene->unlockWrite();
	}
}
