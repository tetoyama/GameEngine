// =======================================================================
//
// PhysicsJoints.cpp
//
// PhysicsJointComponent runtime (ISSUE-062): PxJoint creation / live
// parameter updates / break events / state queries / gizmos.
//
//   Start, Scene.Upload   UpdateJoints()       create missing joints, re-apply edits
//   Scene.Download        DownloadJoints()     constraint force readout
//   Simulation.Fetch      onConstraintBreak -> StageJointBreak (any thread, staging only)
//   Collision.Dispatch    PublishJointBreaks() mark broken, log, OnJointBreak (main thread)
//   Stop / Finalize       ReleaseAllJoints()
//
// =======================================================================
#include "physicSystem.h"
#include "PhysicsBackendConversion.h"

#include <cmath>
#include <cstdio>

#include <Scene/scene.h>
#include <Scene/sceneManager.h>
#include <Scene/Component/ColliderComponent.h>
#include <Scene/Component/CustomScriptComponent.h>
#include <Scene/Component/PhysicsJointComponent.h>
#include <Scene/Component/CharacterControllerComponent.h>
#include <Scene/Component/transformComponent.h>
#include "Service/DebugTools/DebugSystem.h"

namespace {

constexpr float kDegToRad = physx::PxPi / 180.0f;

physx::PxTransform ToPxTransform(const PhysicsJointPose& pose){
	return physx::PxTransform(
		physx::PxVec3(pose.position.x, pose.position.y, pose.position.z),
		physx::PxQuat(pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w).getNormalized());
}

PhysicsJointPose FromPxTransform(const physx::PxTransform& t){
	PhysicsJointPose pose;
	pose.position = Vector3(t.p.x, t.p.y, t.p.z);
	pose.rotation = DirectX::XMFLOAT4(t.q.x, t.q.y, t.q.z, t.q.w);
	return pose;
}

PhysicsJointPose TransformPose(const TransformComponent& transform){
	PhysicsJointPose pose;
	pose.position = transform.position;
	pose.rotation = transform.GetRotation();
	return pose;
}

physx::PxRigidActor* ColliderActor(ColliderComponent* collider){
	if(!collider) return nullptr;
	if(collider->pRigidbodyDynamic) return collider->pRigidbodyDynamic;
	return collider->pRigidbodyStatic;
}

bool IsDynamicActor(const physx::PxRigidActor* actor){
	return actor && actor->getType() == physx::PxActorType::eRIGID_DYNAMIC;
}

template<typename Fn>
void ForEachSceneContext(SceneManagerContext* manager, Fn&& fn){
	if(!manager || !manager->sceneManager) return;
	for(auto& [name, scene] : manager->sceneManager->GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;
		fn(context);
	}
}

physx::PxSpring LimitSpring(const PhysicsJointSettings& s){
	return physx::PxSpring(s.limitStiffness, s.limitDamping);
}

} // namespace

//======================================================================
// Lookup
//======================================================================
physx::PxRigidActor* PhysicSystem::FindEntityActor(SceneContext* context, uint32_t entityIndex, Entity* outEntity) const {
	if(!context || !context->component || entityIndex == 0) return nullptr;
	for(Entity entity : context->component->FindEntitiesWithComponent<ColliderComponent>()){
		if(entity.GetIndex() != entityIndex) continue;
		if(outEntity) *outEntity = entity;
		return ColliderActor(context->component->GetComponent<ColliderComponent>(entity));
	}
	return nullptr;
}

//======================================================================
// Create / update
//======================================================================
bool PhysicSystem::CreateJoint(SceneContext* context, Entity entity, PhysicsJointComponent& joint){
	if(!g_pPhysics || !g_pScene) return false;
	ComponentRegistry* components = context->component;
	ColliderComponent* bodyCollider = components->GetComponent<ColliderComponent>(entity);
	TransformComponent* bodyTransform = components->GetComponent<TransformComponent>(entity);
	physx::PxRigidActor* actor0 = ColliderActor(bodyCollider);

	PhysicsJointSettings s = joint.settings;
	NormalizePhysicsJointSettings(s);

	auto warn = [&](const char* why){
		if(joint.creationWarned) return;
		joint.creationWarned = true;
		char line[192];
		std::snprintf(line, sizeof(line), "[Physics] joint on entity %u (%s) not created: %s",
			entity.GetIndex(), PhysicsJointTypeName(s.type), why);
		OutputDebugStringA(line);
		OutputDebugStringA("\n");
		if(m_context && m_context->debug) m_context->debug->LOG_WARNING(line);
	};

	if(!actor0 || !bodyTransform){
		// The ColliderComponent actor may appear on a later Upload (Start ordering).
		if(!bodyCollider) warn("the entity has no ColliderComponent");
		return false;
	}

	physx::PxRigidActor* actor1 = nullptr;
	TransformComponent* connectedTransform = nullptr;
	if(s.connectedEntity != 0){
		Entity connected{};
		actor1 = FindEntityActor(context, s.connectedEntity, &connected);
		if(!actor1){
			warn("the connected entity has no rigid body");
			return false;
		}
		if(actor1 == actor0){
			warn("the connected body is the joint's own body");
			return false;
		}
		connectedTransform = components->GetComponent<TransformComponent>(connected);
	}
	if(!IsDynamicActor(actor0) && !IsDynamicActor(actor1)){
		warn("neither body is dynamic");
		return false;
	}

	const PhysicsJointPose pose0 = FromPxTransform(actor0->getGlobalPose());
	PhysicsJointPose pose1;
	if(actor1) pose1 = FromPxTransform(actor1->getGlobalPose());
	const Vector3 scale1 = connectedTransform ? connectedTransform->scale : Vector3(1.0f, 1.0f, 1.0f);
	const PhysicsJointFrames frames = ComputePhysicsJointFrames(
		s, pose0, bodyTransform->scale, actor1 ? &pose1 : nullptr, scale1);
	const physx::PxTransform frame0 = ToPxTransform(frames.local0);
	const physx::PxTransform frame1 = ToPxTransform(frames.local1);

	physx::PxJoint* created = nullptr;
	switch(s.type){
	case PhysicsJointType::Fixed:     created = physx::PxFixedJointCreate(*g_pPhysics, actor0, frame0, actor1, frame1); break;
	case PhysicsJointType::Hinge:     created = physx::PxRevoluteJointCreate(*g_pPhysics, actor0, frame0, actor1, frame1); break;
	case PhysicsJointType::Distance:  created = physx::PxDistanceJointCreate(*g_pPhysics, actor0, frame0, actor1, frame1); break;
	case PhysicsJointType::Spherical: created = physx::PxSphericalJointCreate(*g_pPhysics, actor0, frame0, actor1, frame1); break;
	case PhysicsJointType::D6:        created = physx::PxD6JointCreate(*g_pPhysics, actor0, frame0, actor1, frame1); break;
	}
	if(!created){
		warn("PhysX rejected the joint frames");
		return false;
	}

	joint.pxJoint = created;
	joint.broken = false;
	joint.creationDistance = (frames.world0.position - frames.worldAnchor1).length();
	joint.lastForce = Vector3();
	joint.lastTorque = Vector3();
	m_jointOwners[created] = JointOwner{ context, entity };
	ApplyJointParameters(joint);

	if(IsDynamicActor(actor0)) static_cast<physx::PxRigidDynamic*>(actor0)->wakeUp();
	if(IsDynamicActor(actor1)) static_cast<physx::PxRigidDynamic*>(actor1)->wakeUp();
	return true;
}

void PhysicSystem::ApplyJointParameters(PhysicsJointComponent& joint){
	physx::PxJoint* px = joint.pxJoint;
	if(!px) return;
	PhysicsJointSettings s = joint.settings;
	NormalizePhysicsJointSettings(s);

	px->setBreakForce(ResolveJointBreakThreshold(s.breakForce), ResolveJointBreakThreshold(s.breakTorque));
	px->setConstraintFlag(physx::PxConstraintFlag::eCOLLISION_ENABLED, s.enableCollision);

	switch(s.type){
	case PhysicsJointType::Fixed:
		break;

	case PhysicsJointType::Hinge:
		if(auto* hinge = px->is<physx::PxRevoluteJoint>()){
			hinge->setLimit(physx::PxJointAngularLimitPair(
				s.lowerAngle * kDegToRad, s.upperAngle * kDegToRad, LimitSpring(s)));
			hinge->setRevoluteJointFlag(physx::PxRevoluteJointFlag::eLIMIT_ENABLED, s.useLimits);
			hinge->setDriveVelocity(s.motorVelocity * kDegToRad);
			hinge->setDriveForceLimit(ResolveDriveForceLimit(s.motorForceLimit));
			hinge->setRevoluteJointFlag(physx::PxRevoluteJointFlag::eDRIVE_ENABLED, s.useMotor);
			hinge->setRevoluteJointFlag(physx::PxRevoluteJointFlag::eDRIVE_FREESPIN, s.motorFreeSpin);
		}
		break;

	case PhysicsJointType::Distance:
		if(auto* distance = px->is<physx::PxDistanceJoint>()){
			const PhysicsDistanceLimits limits = ResolveDistanceLimits(s, joint.creationDistance);
			distance->setMaxDistance(limits.maxDistance);
			distance->setMinDistance(limits.minDistance);
			// Active exactly at the limit (PhysX defaults to a slack band).
			distance->setTolerance(0.0f);
			distance->setDistanceJointFlag(physx::PxDistanceJointFlag::eMAX_DISTANCE_ENABLED, true);
			distance->setDistanceJointFlag(physx::PxDistanceJointFlag::eMIN_DISTANCE_ENABLED, limits.minDistance > 0.0f);
			distance->setDistanceJointFlag(physx::PxDistanceJointFlag::eSPRING_ENABLED, s.useSpring);
			distance->setStiffness(s.springStiffness);
			distance->setDamping(s.springDamping);
		}
		break;

	case PhysicsJointType::Spherical:
		if(auto* spherical = px->is<physx::PxSphericalJoint>()){
			spherical->setLimitCone(physx::PxJointLimitCone(
				s.swingLimitY * kDegToRad, s.swingLimitZ * kDegToRad, LimitSpring(s)));
			spherical->setSphericalJointFlag(physx::PxSphericalJointFlag::eLIMIT_ENABLED, s.useLimits);
		}
		break;

	case PhysicsJointType::D6:
		if(auto* d6 = px->is<physx::PxD6Joint>()){
			for(int axis = 0; axis < D6AxisCount; ++axis){
				physx::PxD6Motion::Enum motion = physx::PxD6Motion::eLOCKED;
				if(s.d6Motion[axis] == PhysicsD6Motion::Limited) motion = physx::PxD6Motion::eLIMITED;
				if(s.d6Motion[axis] == PhysicsD6Motion::Free) motion = physx::PxD6Motion::eFREE;
				d6->setMotion(static_cast<physx::PxD6Axis::Enum>(axis), motion);
			}
			for(int axis = D6X; axis <= D6Z; ++axis){
				d6->setLinearLimit(static_cast<physx::PxD6Axis::Enum>(axis),
					physx::PxJointLinearLimitPair(-s.linearLimit, s.linearLimit, LimitSpring(s)));
			}
			d6->setTwistLimit(physx::PxJointAngularLimitPair(
				s.lowerAngle * kDegToRad, s.upperAngle * kDegToRad, LimitSpring(s)));
			d6->setSwingLimit(physx::PxJointLimitCone(
				s.swingLimitY * kDegToRad, s.swingLimitZ * kDegToRad, LimitSpring(s)));

			const float forceLimit = ResolveDriveForceLimit(s.driveForceLimit);
			const physx::PxD6JointDrive linear(s.driveLinearStiffness, s.driveLinearDamping, forceLimit);
			const physx::PxD6JointDrive angular(s.driveAngularStiffness, s.driveAngularDamping, forceLimit);
			d6->setDrive(physx::PxD6Drive::eX, linear);
			d6->setDrive(physx::PxD6Drive::eY, linear);
			d6->setDrive(physx::PxD6Drive::eZ, linear);
			d6->setDrive(physx::PxD6Drive::eSLERP, angular);
			// The target is this body's joint frame relative to the connected frame. PhysX measures the goal
			// as actor1's frame relative to actor0's (this body), hence the inverse and the negated velocity.
			d6->setDrivePosition(physx::PxTransform(PhysicsBackend::ToPx(s.driveTargetPosition)).getInverse());
			d6->setDriveVelocity(-PhysicsBackend::ToPx(s.driveTargetVelocity), physx::PxVec3(0.0f));
		}
		break;
	}
	joint.builtSettings = joint.settings;
}

void PhysicSystem::UpdateJoints(){
	if(!g_pPhysics || !g_pScene) return;
	ForEachSceneContext(m_context, [this](SceneContext* context){
		for(Entity entity : context->component->FindEntitiesWithComponent<PhysicsJointComponent>()){
			PhysicsJointComponent* joint = context->component->GetComponent<PhysicsJointComponent>(entity);
			if(!joint || joint->broken) continue;
			if(joint->pxJoint){
				if(SamePhysicsJointSettings(joint->settings, joint->builtSettings)) continue;
				if(SamePhysicsJointStructure(joint->settings, joint->builtSettings)){
					ApplyJointParameters(*joint);
					continue;
				}
				// Bodies / frames changed: re-anchor at the current poses.
				ReleaseJointRuntime(joint);
			}
			CreateJoint(context, entity, *joint);
		}
	});
}

void PhysicSystem::DownloadJoints(){
	if(m_jointOwners.empty()) return;
	for(const auto& [px, owner] : m_jointOwners){
		PhysicsJointComponent* joint = owner.context && owner.context->component
			? owner.context->component->GetComponent<PhysicsJointComponent>(owner.entity) : nullptr;
		if(!joint || joint->pxJoint != px || joint->broken) continue;
		physx::PxVec3 linear(0.0f), angular(0.0f);
		if(const physx::PxConstraint* constraint = px->getConstraint()) constraint->getForce(linear, angular);
		joint->lastForce = PhysicsBackend::FromPx(linear);
		joint->lastTorque = PhysicsBackend::FromPx(angular);
	}
}

//======================================================================
// Release
//======================================================================
void PhysicSystem::ReleaseJointRuntime(PhysicsJointComponent* joint){
	if(!joint || !joint->pxJoint) return;
	physx::PxJoint* px = joint->pxJoint;
	joint->pxJoint = nullptr;
	m_jointOwners.erase(px);
	{
		std::scoped_lock lock(m_collisionEventMutex);
		std::erase(m_stagedJointBreaks, px);
	}
	px->release();
}

void PhysicSystem::ReleaseAllJoints(){
	ForEachSceneContext(m_context, [this](SceneContext* context){
		for(Entity entity : context->component->FindEntitiesWithComponent<PhysicsJointComponent>()){
			if(PhysicsJointComponent* joint = context->component->GetComponent<PhysicsJointComponent>(entity)){
				ReleaseJointRuntime(joint);
				joint->broken = false;
				joint->breakStep = 0;
				joint->creationWarned = false;
				joint->lastForce = Vector3();
				joint->lastTorque = Vector3();
			}
		}
	});
	// Joints whose scene is no longer active.
	for(auto& [px, owner] : m_jointOwners){
		(void)owner;
		const_cast<physx::PxJoint*>(px)->release();
	}
	m_jointOwners.clear();
	std::scoped_lock lock(m_collisionEventMutex);
	m_stagedJointBreaks.clear();
}

void PhysicSystem::ReleaseJointsOnActor(const physx::PxRigidActor* actor){
	if(!actor || m_jointOwners.empty()) return;
	std::vector<std::pair<physx::PxJoint*, JointOwner>> attached;
	for(const auto& [px, owner] : m_jointOwners){
		physx::PxRigidActor* a0 = nullptr;
		physx::PxRigidActor* a1 = nullptr;
		px->getActors(a0, a1);
		if(a0 == actor || a1 == actor) attached.emplace_back(const_cast<physx::PxJoint*>(px), owner);
	}
	for(auto& [px, owner] : attached){
		PhysicsJointComponent* joint = owner.context && owner.context->component
			? owner.context->component->GetComponent<PhysicsJointComponent>(owner.entity) : nullptr;
		if(joint && joint->pxJoint == px){
			ReleaseJointRuntime(joint);
		} else {
			m_jointOwners.erase(px);
			px->release();
		}
	}
}

//======================================================================
// Break events
//======================================================================
void PhysicSystem::StageJointBreak(physx::PxJoint* joint){
	std::scoped_lock lock(m_collisionEventMutex);
	m_stagedJointBreaks.push_back(joint);
}

void PhysicSystem::PublishJointBreaks(){
	std::vector<physx::PxJoint*> staged;
	{
		std::scoped_lock lock(m_collisionEventMutex);
		staged.swap(m_stagedJointBreaks);
	}
	if(m_jointBreakFrameReset){
		m_jointBreakEvents.clear();
		m_jointBreakFrameReset = false;
	}

	for(physx::PxJoint* px : staged){
		const auto found = m_jointOwners.find(px);
		if(found == m_jointOwners.end()) continue;
		const JointOwner owner = found->second;
		PhysicsJointComponent* joint = owner.context && owner.context->component
			? owner.context->component->GetComponent<PhysicsJointComponent>(owner.entity) : nullptr;
		if(!joint || joint->pxJoint != px || joint->broken) continue;

		physx::PxVec3 linear(0.0f), angular(0.0f);
		if(const physx::PxConstraint* constraint = px->getConstraint()) constraint->getForce(linear, angular);
		joint->broken = true;
		joint->breakStep = m_simulationStep;
		joint->lastForce = PhysicsBackend::FromPx(linear);
		joint->lastTorque = PhysicsBackend::FromPx(angular);

		JointBreakInfo info;
		info.jointOwner = EntityRef(owner.entity, owner.context);
		info.type = joint->settings.type;
		info.force = joint->lastForce;
		info.torque = joint->lastTorque;
		info.step = m_simulationStep;
		Entity connected{};
		if(joint->settings.connectedEntity != 0 &&
			FindEntityActor(owner.context, joint->settings.connectedEntity, &connected)){
			info.connected = EntityRef(connected, owner.context);
		}
		m_jointBreakEvents.push_back(info);

		char line[224];
		std::snprintf(line, sizeof(line),
			"[Physics] step %llu Joint Break %s A=%u B=%u |F|=%.1f |T|=%.1f",
			static_cast<unsigned long long>(m_simulationStep),
			PhysicsJointTypeName(info.type),
			owner.entity.GetIndex(),
			joint->settings.connectedEntity,
			info.force.length(), info.torque.length());
		OutputDebugStringA(line);
		OutputDebugStringA("\n");
		if(m_context && m_context->debug) m_context->debug->LOG_INFO(line);

		// Scripts on the joint's entity, then on the connected entity. The script
		// lists are collected before any callback runs (a callback may add / remove
		// components).
		auto deliver = [&](SceneContext* context, Entity target){
			if(!context || !context->component) return;
			std::vector<CustomScriptComponent*> scripts;
			for(auto& [entity, script] : context->component->GetAllBaseComponents<CustomScriptComponent>()){
				if(entity == target && script && script->IsInitialized()) scripts.push_back(script);
			}
			JointBreakInfo forTarget = info;
			forTarget.self = EntityRef(target, context);
			for(CustomScriptComponent* script : scripts) script->JointBreak(forTarget);
		};
		deliver(owner.context, owner.entity);
		if(info.connected.IsValid()) deliver(owner.context, info.connected.GetEntityID());
	}
}

//======================================================================
// Queries
//======================================================================
void PhysicSystem::QueryJointStates(std::vector<PhysicsJointState>& out) const {
	ForEachSceneContext(m_context, [&](SceneContext* context){
		ComponentRegistry* components = context->component;
		for(Entity entity : components->FindEntitiesWithComponent<PhysicsJointComponent>()){
			const PhysicsJointComponent* joint = components->GetComponent<PhysicsJointComponent>(entity);
			if(!joint) continue;
			PhysicsJointState state;
			state.context = context;
			state.entity = entity;
			state.connectedEntity = joint->settings.connectedEntity;
			state.type = joint->settings.type;
			state.created = joint->pxJoint != nullptr;
			state.broken = joint->broken;
			state.breakStep = joint->breakStep;
			state.force = joint->lastForce;
			state.torque = joint->lastTorque;

			if(joint->pxJoint){
				physx::PxRigidActor* a0 = nullptr;
				physx::PxRigidActor* a1 = nullptr;
				joint->pxJoint->getActors(a0, a1);
				const physx::PxTransform world0 = (a0 ? a0->getGlobalPose() : physx::PxTransform(physx::PxIdentity))
					.transform(joint->pxJoint->getLocalPose(physx::PxJointActorIndex::eACTOR0));
				const physx::PxTransform world1 = (a1 ? a1->getGlobalPose() : physx::PxTransform(physx::PxIdentity))
					.transform(joint->pxJoint->getLocalPose(physx::PxJointActorIndex::eACTOR1));
				state.worldAnchor = PhysicsBackend::FromPx(world0.p);
				state.connectedWorldAnchor = PhysicsBackend::FromPx(world1.p);
				if(!joint->broken){
					if(const auto* hinge = joint->pxJoint->is<physx::PxRevoluteJoint>()){
						state.hingeAngle = hinge->getAngle();
						state.hingeVelocity = hinge->getVelocity();
					}
				}
			} else if(const TransformComponent* transform = components->GetComponent<TransformComponent>(entity)){
				const PhysicsJointFrames frames = ComputePhysicsJointFrames(
					joint->settings, TransformPose(*transform), transform->scale, nullptr, Vector3(1, 1, 1));
				state.worldAnchor = frames.world0.position;
				state.connectedWorldAnchor = frames.worldAnchor1;
			}
			state.distance = (state.worldAnchor - state.connectedWorldAnchor).length();
			out.push_back(state);
		}
	});
}

//======================================================================
// Gizmos (Edit + Play): joints and character capsules
//======================================================================
void PhysicSystem::CollectGizmoLines(std::vector<PhysicsGizmoLine>& out) const {
	ForEachSceneContext(m_context, [&](SceneContext* context){
		ComponentRegistry* components = context->component;
		for(Entity entity : components->FindEntitiesWithComponent<PhysicsJointComponent>()){
			const PhysicsJointComponent* joint = components->GetComponent<PhysicsJointComponent>(entity);
			const TransformComponent* transform = components->GetComponent<TransformComponent>(entity);
			if(!joint || !transform) continue;

			const PhysicsJointPose body = TransformPose(*transform);
			PhysicsJointPose frame0 = PhysicsJointMath::Compose(body, PhysicsJointPose{
				joint->settings.anchor * transform->scale, PhysicsJointMath::RotationFromXAxis(joint->settings.axis) });
			Vector3 anchor1;
			if(joint->pxJoint){
				physx::PxRigidActor* a0 = nullptr;
				physx::PxRigidActor* a1 = nullptr;
				joint->pxJoint->getActors(a0, a1);
				const physx::PxTransform world1 = (a1 ? a1->getGlobalPose() : physx::PxTransform(physx::PxIdentity))
					.transform(joint->pxJoint->getLocalPose(physx::PxJointActorIndex::eACTOR1));
				anchor1 = PhysicsBackend::FromPx(world1.p);
			} else {
				// Edit mode: resolve the connected Transform the way CreateJoint will.
				const PhysicsJointPose* connectedPose = nullptr;
				PhysicsJointPose connected;
				Vector3 connectedScale(1, 1, 1);
				if(joint->settings.connectedEntity != 0){
					for(Entity other : components->FindEntitiesWithComponent<ColliderComponent>()){
						if(other.GetIndex() != joint->settings.connectedEntity) continue;
						if(const TransformComponent* t = components->GetComponent<TransformComponent>(other)){
							connected = TransformPose(*t);
							connectedScale = t->scale;
							connectedPose = &connected;
						}
						break;
					}
				}
				anchor1 = ComputePhysicsJointFrames(joint->settings, body, transform->scale, connectedPose, connectedScale)
					.worldAnchor1;
			}
			PhysicsGizmo::AppendJoint(out, joint->settings, frame0, anchor1, transform->position, joint->broken);
		}

		for(Entity entity : components->FindEntitiesWithComponent<CharacterControllerComponent>()){
			const CharacterControllerComponent* character = components->GetComponent<CharacterControllerComponent>(entity);
			const TransformComponent* transform = components->GetComponent<TransformComponent>(entity);
			if(!character || !transform) continue;
			const uint32_t color = character->pxController && !character->IsGrounded()
				? PhysicsGizmo::kCharacterAirColor : PhysicsGizmo::kCharacterColor;
			PhysicsGizmo::AppendCapsule(out, transform->position + character->settings.center,
				character->settings.radius, character->settings.height, color);
		}
	});
}
