#pragma once

#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Component/PhysicsJointComponent.h"
#include "Scene/Component/CharacterControllerComponent.h"
#include "Scene/Component/CustomScriptComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"

#include <functional>
#include <unordered_map>

namespace PhysicSystemTaskDetail {

template<typename T>
inline void ReleaseRef(T*& resource){
	if(!resource) return;
	resource->release();
	resource = nullptr;
}

inline void ReleaseShapeRuntime(
	ColliderComponent* collider,
	size_t shapeIndex
){
	if(!collider || shapeIndex >= collider->colliders.size()) return;

	ColliderShape& shapeRuntime = collider->colliders[shapeIndex];
	physx::PxRigidActor* actor = collider->pRigidbodyDynamic
		? static_cast<physx::PxRigidActor*>(collider->pRigidbodyDynamic)
		: static_cast<physx::PxRigidActor*>(collider->pRigidbodyStatic);

	if(actor && shapeRuntime.pxShape){
		actor->detachShape(*shapeRuntime.pxShape);
	}
	shapeRuntime.pxShape = nullptr;

	ReleaseRef(shapeRuntime.pxMaterial);
	ReleaseRef(shapeRuntime.pxHeightField);
	ReleaseRef(shapeRuntime.pxTriangleMesh);
	ReleaseRef(shapeRuntime.pxConvexMesh);
}

} // namespace PhysicSystemTaskDetail

inline void PhysicSystem::ReleaseColliderRuntime(ColliderComponent* collider){
	if(!collider) return;

	// ActorEntityInfo ownership belongs exclusively to m_actorEntityInfos.
	// Never delete PxActor::userData directly: DetachActorEntityInfo clears
	// the non-owning alias and erases the corresponding unique_ptr exactly once.
	auto releaseActor = [this](auto*& actor){
		if(!actor) return;
		// Joints keep raw actor pointers: release them before their actor.
		ReleaseJointsOnActor(actor);
		DetachActorEntityInfo(actor);
		actor->release();
		actor = nullptr;
	};

	releaseActor(collider->pRigidbodyDynamic);
	releaseActor(collider->pRigidbodyStatic);

	for(ColliderShape& shapeRuntime : collider->colliders){
		shapeRuntime.pxShape = nullptr;
		PhysicSystemTaskDetail::ReleaseRef(shapeRuntime.pxMaterial);
		PhysicSystemTaskDetail::ReleaseRef(shapeRuntime.pxHeightField);
		PhysicSystemTaskDetail::ReleaseRef(shapeRuntime.pxTriangleMesh);
		PhysicSystemTaskDetail::ReleaseRef(shapeRuntime.pxConvexMesh);
	}
}

inline void PhysicSystem::ReleaseColliderShapeRuntime(
	ColliderComponent* collider,
	size_t shapeIndex
){
	PhysicSystemTaskDetail::ReleaseShapeRuntime(collider, shapeIndex);
}

inline void PhysicSystem::RegisterTasks(SystemScheduleBuilder& builder){
	SystemAccess uploadAccess;
	uploadAccess
		.ReadComponent<TransformComponent>()
		.ReadComponent<ModelRendererComponent>()
		.WriteComponent<ColliderComponent>()
		.WriteComponent<PhysicsJointComponent>()
		.WriteComponent<CharacterControllerComponent>()
		.WriteResource<PhysicsSceneResource>()
		.WriteResource<PhysicsSceneQueryResource>();

	builder.AddTask(
		"PhysicSystem.Scene.Upload",
		SystemTaskDomain::Fixed,
		SystemPhase::Late,
		0,
		std::move(uploadAccess),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			PhysicsUpload();
		}
	);

	SystemAccess beginAccess;
	beginAccess.WriteResource<PhysicsSceneResource>();
	builder.AddTask(
		"PhysicSystem.Simulation.Simulate",
		SystemTaskDomain::Fixed,
		SystemPhase::Late,
		10,
		std::move(beginAccess),
		ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext& context){
			PhysicsBegin(context.deltaTime);
		}
	);

	SystemAccess fetchAccess;
	// fetchResults swaps the scene-query structures and fires the contact
	// callbacks that stage PhysicsContactEvents.
	fetchAccess
		.WriteResource<PhysicsSceneResource>()
		.WriteResource<PhysicsSceneQueryResource>()
		.WriteResource<PhysicsEventResource>();
	builder.AddTask(
		"PhysicSystem.Simulation.Fetch",
		SystemTaskDomain::Fixed,
		SystemPhase::Late,
		20,
		std::move(fetchAccess),
		ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext&){
			PhysicsFetch();
		}
	);

	SystemAccess downloadAccess;
	downloadAccess
		.ReadComponent<ColliderComponent>()
		.WriteComponent<PhysicsJointComponent>()
		.WriteComponent<CharacterControllerComponent>()
		.WriteComponent<TransformComponent>()
		.WriteResource<PhysicsSceneResource>();
	builder.AddTask(
		"PhysicSystem.Scene.Download",
		SystemTaskDomain::Fixed,
		SystemPhase::Late,
		30,
		std::move(downloadAccess),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			PhysicsDownload();
		}
	);

	SystemAccess dispatchAccess = SystemAccess::LegacyExclusive();
	dispatchAccess
		.ReadResource<PhysicsSceneResource>()
		.ReadResource<PhysicsEventResource>()
		.WriteResource<PhysicsContactEventResource>();
	builder.AddTask(
		"PhysicSystem.Collision.Dispatch",
		SystemTaskDomain::Fixed,
		SystemPhase::Late,
		40,
		std::move(dispatchAccess),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			CollisionEventDispatch();
		}
	);

	// Frame boundary for the published contact buffer. The next Dispatch after
	// this mark starts a fresh frame worth of events, so GetContactEvents()
	// covers every fixed step of a frame and stays stable through the Frame
	// domain (Dispatch only runs in the Fixed domain).
	SystemAccess frameMarkAccess;
	frameMarkAccess.WriteResource<PhysicsContactEventResource>();
	builder.AddTask(
		"PhysicSystem.Contact.FrameMark",
		SystemTaskDomain::Frame,
		SystemPhase::Earliest,
		0,
		std::move(frameMarkAccess),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			MarkContactFrame();
		}
	);
}

inline void PhysicSystem::PhysicsUpload(){
	if(!g_pScene || !g_pPhysics) return;
	UpdateCollider();
	// After the actors: joints need both bodies, controllers need the scene.
	UpdateJoints();
	UpdateCharacterControllers();
}

inline void PhysicSystem::PhysicsBegin(float fixedDeltaTime){
	std::scoped_lock simulationLock(m_simulationMutex);
	if(!g_pScene || fixedDeltaTime <= 0.0f) return;

	bool expected = false;
	if(!m_simulationInFlight.compare_exchange_strong(
		expected,
		true,
		std::memory_order_acq_rel)){
		return;
	}

	// PxScene::simulate is a write call. Keep it under the scene write lock
	// so checked builds with eREQUIRE_RW_LOCK validate the same contract.
	g_pScene->lockWrite();
	const int lineSteps = m_debugLineSteps.load(std::memory_order_relaxed);
	if(lineSteps > 0) m_debugLineSteps.store(lineSteps - 1, std::memory_order_relaxed);
	if(m_debugLines != (lineSteps > 0)){
		m_debugLines = lineSteps > 0;
		for(const auto parameter : {physx::PxVisualizationParameter::eSCALE, physx::PxVisualizationParameter::eCOLLISION_SHAPES, physx::PxVisualizationParameter::eACTOR_AXES})
			g_pScene->setVisualizationParameter(parameter, m_debugLines ? 1.0f : 0.0f);
	}
	const bool submitted = g_pScene->simulate(fixedDeltaTime);
	g_pScene->unlockWrite();

	if(!submitted){
		m_simulationInFlight.store(false, std::memory_order_release);
		OutputDebugStringA("PhysicSystem::PhysicsBegin simulate failed\n");
	}
}

inline void PhysicSystem::PhysicsFetch(){
	std::scoped_lock simulationLock(m_simulationMutex);
	if(!g_pScene || !m_simulationInFlight.load(std::memory_order_acquire)){
		return;
	}

	// PxScene::fetchResults fires callbacks and swaps simulation buffers; it is
	// a write call, not a read-only query. A read lock here violates the PhysX
	// scene-lock contract when eREQUIRE_RW_LOCK is enabled.
	physx::PxU32 errorState = 0;
	g_pScene->lockWrite();
	const bool fetched = g_pScene->fetchResults(true, &errorState);
	g_pScene->unlockWrite();

	// A blocking fetch has consumed the submitted step even when PhysX reports
	// an error. Never leave the state wedged and suppress all later simulations.
	m_simulationInFlight.store(false, std::memory_order_release);
	if(!fetched){
		OutputDebugStringA("PhysicSystem::PhysicsFetch fetchResults failed\n");
		return;
	}
	if(errorState != 0){
		OutputDebugStringA("PhysicSystem::PhysicsFetch reported a PhysX error\n");
	}
}

inline bool PhysicSystem::DrainSimulation(const char* reason){
	std::scoped_lock simulationLock(m_simulationMutex);
	if(!g_pScene){
		m_simulationInFlight.store(false, std::memory_order_release);
		return true;
	}
	if(!m_simulationInFlight.load(std::memory_order_acquire)){
		return true;
	}

	physx::PxU32 errorState = 0;
	g_pScene->lockWrite();
	const bool fetched = g_pScene->fetchResults(true, &errorState);
	g_pScene->unlockWrite();
	m_simulationInFlight.store(false, std::memory_order_release);

	if(!fetched || errorState != 0){
		std::string message = "PhysicSystem::DrainSimulation failed";
		if(reason && reason[0] != '\0'){
			message += " during ";
			message += reason;
		}
		message += "\n";
		OutputDebugStringA(message.c_str());
	}
	return fetched && errorState == 0;
}

inline void PhysicSystem::PhysicsDownload(){
	if(!m_context || !m_context->sceneManager) return;

	for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		if(!scene) continue;

		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;

		const auto colliderEntities =
			context->component->FindEntitiesWithComponent<ColliderComponent>();

		for(Entity entity : colliderEntities){
			ColliderComponent* collider =
				context->component->GetComponent<ColliderComponent>(entity);
			TransformComponent* transform =
				context->component->GetComponent<TransformComponent>(entity);
			if(!collider || !transform) continue;

			physx::PxRigidActor* actor = nullptr;
			if(collider->pRigidbodyDynamic){
				actor = collider->pRigidbodyDynamic;
			} else if(collider->pRigidbodyStatic){
				actor = collider->pRigidbodyStatic;
			}
			if(!actor) continue;

			const physx::PxTransform physicsTransform = actor->getGlobalPose();
			transform->position = Vector3(
				physicsTransform.p.x,
				physicsTransform.p.y,
				physicsTransform.p.z
			);
			transform->SetRotation(DirectX::XMFLOAT4(
				physicsTransform.q.x,
				physicsTransform.q.y,
				physicsTransform.q.z,
				physicsTransform.q.w
			));
		}
	}

	DownloadJoints();
	DownloadCharacterControllers();
}

//======================================================================
// Contact events
//
//   PhysX callback (inside fetchResults, any thread)
//     -> StageContactEvent()          : m_stagedContactEvents (mutex)
//   Collision.Dispatch (Fixed, main thread)
//     -> PublishStagedContactEvents() : m_contactEvents (frame-stable)
//     -> DispatchScriptCollisionEvents(last step slice)
//======================================================================
inline void PhysicSystem::StageContactEvent(const PhysicsContactEvent& event){
	std::scoped_lock lock(m_collisionEventMutex);
	m_stagedContactEvents.push_back(event);
}

inline void PhysicSystem::ClearContactEvents(){
	{
		std::scoped_lock lock(m_collisionEventMutex);
		m_stagedContactEvents.clear();
		m_stagedJointBreaks.clear();
	}
	m_contactEvents.clear();
	m_jointBreakEvents.clear();
	m_jointBreakFrameReset = true;
	m_lastStepContactBegin = 0;
	m_contactFrameMarked.store(true, std::memory_order_release);
}

inline void PhysicSystem::MarkContactFrame(){
	m_contactFrameMarked.store(true, std::memory_order_release);
	m_jointBreakFrameReset = true;
}

inline void PhysicSystem::PublishStagedContactEvents(){
	std::vector<PhysicsContactEvent> staged;
	{
		std::scoped_lock lock(m_collisionEventMutex);
		staged.swap(m_stagedContactEvents);
	}

	if(m_contactFrameMarked.exchange(false, std::memory_order_acq_rel)){
		m_contactEvents.clear();
	}

	++m_simulationStep;
	m_lastStepContactBegin = m_contactEvents.size();
	for(PhysicsContactEvent& event : staged){
		event.step = m_simulationStep;
		m_contactEvents.push_back(event);
	}

	if(LogContactEvents) LogLastStepContactEvents();
}

namespace PhysicSystemTaskDetail {

inline HitInfo MakeHitInfo(const PhysicsContactEvent& event, bool forA){
	HitInfo hit;
	hit.self = forA ? event.entityA : event.entityB;
	hit.other = forA ? event.entityB : event.entityA;
	hit.selfCollider = forA ? event.colliderA : event.colliderB;
	hit.otherCollider = forA ? event.colliderB : event.colliderA;
	// Legacy field: the other collider's layer bits (Default bit for word 0).
	hit.layer = hit.otherCollider.layerBits;
	hit.isTrigger = event.isTrigger;
	hit.phase = event.phase;
	hit.contactCount = event.contactCount;
	hit.pointCount = event.pointCount;

	// Event normals / impulses are B -> A. HitInfo is other -> self.
	const float sign = forA ? 1.0f : -1.0f;
	hit.normal = event.normal * sign;
	hit.impulse = event.totalImpulse * sign;
	for(uint32_t i = 0; i < event.pointCount; ++i){
		hit.contacts[i] = event.points[i];
		hit.contacts[i].normal = event.points[i].normal * sign;
		hit.contacts[i].impulse = event.points[i].impulse * sign;
	}
	if(event.pointCount > 0) hit.point = event.points[0].point;
	return hit;
}

inline bool ResolveScriptEventType(
	const PhysicsContactEvent& event,
	ScriptCollisionEventType& outType
){
	if(event.isTrigger){
		switch(event.phase){
			case PhysicsContactPhase::Begin: outType = ScriptCollisionEventType::TriggerEnter; return true;
			case PhysicsContactPhase::End:   outType = ScriptCollisionEventType::TriggerExit;  return true;
			case PhysicsContactPhase::Stay:  return false;
		}
		return false;
	}
	switch(event.phase){
		case PhysicsContactPhase::Begin: outType = ScriptCollisionEventType::CollisionEnter; return true;
		case PhysicsContactPhase::Stay:  outType = ScriptCollisionEventType::CollisionStay;  return true;
		case PhysicsContactPhase::End:   outType = ScriptCollisionEventType::CollisionExit;  return true;
	}
	return false;
}

} // namespace PhysicSystemTaskDetail

inline void PhysicSystem::DispatchScriptCollisionEvents(
	std::span<const PhysicsContactEvent> events
){
	if(events.empty()) return;

	// Collect the scripts once per scene for this step: the scan walks every component,
	// so it must not run per contact. This is the main thread inside a LegacyExclusive
	// task, never a PhysX callback.
	using Scripts = std::vector<CustomScriptComponent*>;
	std::unordered_map<SceneContext*, std::unordered_map<uint64_t, Scripts>> scenes;

	auto scriptsOf = [&](const EntityRef& ref) -> const Scripts* {
		SceneContext* context = ref.GetScene();
		if(!context || !context->component || !ref.IsValid()) return nullptr;
		const auto [scene, added] = scenes.try_emplace(context);
		if(added){
			for(auto& [owner, script] : context->component->GetAllBaseComponents<CustomScriptComponent>()){
				if(script && script->IsInitialized()) scene->second[owner.GetPackedValue()].push_back(script);
			}
		}
		const auto found = scene->second.find(ref.GetEntityID().GetPackedValue());
		return found != scene->second.end() ? &found->second : nullptr;
	};

	auto deliver = [](CustomScriptComponent* script, ScriptCollisionEventType type, const HitInfo& hit){
		if(!script || !script->IsInitialized()) return;
		switch(type){
			case ScriptCollisionEventType::CollisionEnter: script->CollisionEnter(hit); break;
			case ScriptCollisionEventType::CollisionStay:  script->CollisionStay(hit);  break;
			case ScriptCollisionEventType::CollisionExit:  script->CollisionExit(hit);  break;
			case ScriptCollisionEventType::TriggerEnter:   script->TriggerEnter(hit);   break;
			case ScriptCollisionEventType::TriggerExit:    script->TriggerExit(hit);    break;
		}
	};

	for(const PhysicsContactEvent& event : events){
		ScriptCollisionEventType type{};
		if(!PhysicSystemTaskDetail::ResolveScriptEventType(event, type)) continue;

		if(const auto* scriptsA = scriptsOf(event.entityA)){
			const HitInfo hitForA = PhysicSystemTaskDetail::MakeHitInfo(event, true);
			for(CustomScriptComponent* script : *scriptsA) deliver(script, type, hitForA);
		}
		if(const auto* scriptsB = scriptsOf(event.entityB)){
			const HitInfo hitForB = PhysicSystemTaskDetail::MakeHitInfo(event, false);
			for(CustomScriptComponent* script : *scriptsB) deliver(script, type, hitForB);
		}
	}
}

inline void PhysicSystem::CollisionEventDispatch(){
	PublishStagedContactEvents();
	// Joint breaks of this step: mark components, log, OnJointBreak (PhysicsJoints.cpp).
	PublishJointBreaks();
	// Copy the step slice: a script callback may legally query physics, but
	// must not be able to invalidate the span we are iterating.
	const std::vector<PhysicsContactEvent> stepEvents(
		GetLastStepContactEvents().begin(),
		GetLastStepContactEvents().end());
	DispatchScriptCollisionEvents(stepEvents);
}
