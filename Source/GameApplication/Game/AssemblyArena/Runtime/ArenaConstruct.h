#pragma once

// One construct in the arena: the vehicle data (the source of truth) plus the
// engine objects derived from it. The physics body and the part visuals are
// rebuilt from the Construct whenever its revision changes; nothing flows back
// from them into the data except the body pose and velocities.

#include "Game/AssemblyArena/Core/Capabilities.h"
#include "Game/AssemblyArena/Core/Construct.h"
#include "Game/AssemblyArena/Core/MassProperties.h"
#include "Game/AssemblyArena/Runtime/ArenaSceneAccess.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace AssemblyArena::Runtime {

enum class ConstructRole : uint8_t {
	Player,
	Dummy,
	Debris
};

inline const char* RoleName(ConstructRole role) {
	switch(role){
		case ConstructRole::Player: return "player";
		case ConstructRole::Dummy: return "dummy";
		case ConstructRole::Debris: return "debris";
	}
	return "?";
}

struct WheelState {
	float drop = 0.18f;        // wheel centre below the cell centre (suspension travel)
	float spin = 0.0f;         // roll angle about the axle
	float steer = 0.0f;        // radians
	bool grounded = false;
	Vector3 contactPoint;
	EntityRef contactEntity;
};

struct PartVisual {
	uint32_t partId = 0;
	std::array<Entity, 3> pieces{};
	std::array<bool, 3> ball{};
	int pieceCount = 0;
	float flash = 0.0f;        // seconds of hit flash left
};

struct ArenaConstruct {
	uint32_t handle = 0;
	std::string name;
	ConstructRole role = ConstructRole::Player;
	Construct data;
	Entity root;
	bool alive = false;

	// Physics representation.
	std::vector<uint32_t> shapeParts;   // ColliderComponent::colliders index -> part id
	uint32_t physicsRevision = 0;       // data revision the shapes were built for
	bool shapesDirty = true;
	bool massDirty = true;
	bool solidWheels = false;           // wheels collide as spheres (debris / no cockpit)
	bool kinematic = false;             // held on the garage lift in build mode
	bool hasPendingVelocity = false;
	Vector3 pendingLinear;
	Vector3 pendingAngular;

	MassProperties mass;
	Capabilities caps;

	// Vehicle state.
	std::unordered_map<uint32_t, WheelState> wheels;
	float cannonCooldown = 0.0f;
	size_t nextCannon = 0;
	bool thrusting = false;
	bool parked = false;                // handbrake (dummy)

	// Presentation.
	std::vector<PartVisual> visuals;
	uint32_t visualRevision = 0;

	// Debris lifetime.
	float age = 0.0f;
	float lifetime = 0.0f;

	bool IsVehicle() const noexcept { return role != ConstructRole::Debris && data.HasCockpit(); }
};

// ======================================================================
// Physics bridge: Construct -> one PhysX rigid body with compound shapes.
// ======================================================================
class ConstructPhysicsBridge {
public:
	static constexpr float kBoxSize = 0.48f;
	static constexpr float kWheelTriggerRadius = 0.24f;
	static constexpr float kWheelSolidRadius = 0.3f;

	// Rebuild the compound shape list when the construct changed. Shapes are
	// boxes per cell; wheels are trigger spheres while the suspension carries the
	// vehicle (so projectiles can still hit them), solid spheres on debris.
	static void SyncShapes(SceneContext* context, ArenaConstruct& construct) {
		ColliderComponent* collider = Get<ColliderComponent>(context, construct.root);
		if(!collider) return;
		const bool solidWheels = !construct.IsVehicle();
		if(!construct.shapesDirty && construct.physicsRevision == construct.data.Revision() &&
			construct.solidWheels == solidWheels) return;

		PhysicSystem* physics = GetPhysics(context);
		if(physics){
			for(size_t i = 0; i < collider->colliders.size(); ++i) physics->ReleaseColliderShapeRuntime(collider, i);
		}
		collider->colliders.clear();
		construct.shapeParts.clear();
		for(const ConstructPart& part : construct.data.Parts()){
			ColliderShape shape;
			const Float3 center = CellCenter(part.cell);
			shape.offset = Vector3(center.x, center.y, center.z);
			shape.staticFriction = 0.6f;
			shape.dynamicFriction = 0.5f;
			shape.restitution = 0.05f;
			if(part.type == PartType::Wheel){
				shape.type = ColliderType::Sphere;
				shape.radius = solidWheels ? kWheelSolidRadius : kWheelTriggerRadius;
				shape.isTrigger = !solidWheels;
			} else {
				shape.type = ColliderType::Box;
				shape.size = Vector3(kBoxSize, kBoxSize, kBoxSize);
			}
			collider->colliders.push_back(shape);
			construct.shapeParts.push_back(part.id);
		}
		collider->isDynamic = true;
		collider->autoMass = true;
		collider->needsUpdate = true;
		construct.solidWheels = solidWheels;
		construct.physicsRevision = construct.data.Revision();
		construct.shapesDirty = false;
		construct.massDirty = true;
		construct.mass = ComputeMassProperties(construct.data.Parts());
		construct.caps = ComputeCapabilities(construct.data, construct.mass);
	}

	// Mass, centre of mass and inertia come from the parts, not from PhysX's
	// uniform-density estimate, so heavy armour and light frames balance correctly.
	static void SyncBody(SceneContext* context, ArenaConstruct& construct) {
		physx::PxRigidDynamic* body = Body(context, construct);
		if(!body) return;
		if(construct.massDirty && construct.mass.IsValid()){
			const MassProperties& mass = construct.mass;
			physx::PxMat33 inertia;
			for(int column = 0; column < 3; ++column){
				for(int row = 0; row < 3; ++row) inertia[column][row] = mass.inertia[row][column];
			}
			physx::PxQuat frame;
			physx::PxVec3 diagonal = physx::PxMassProperties::getMassSpaceInertia(inertia, frame);
			diagonal.x = (std::max)(diagonal.x, 0.05f);
			diagonal.y = (std::max)(diagonal.y, 0.05f);
			diagonal.z = (std::max)(diagonal.z, 0.05f);
			body->setMass(mass.mass);
			body->setCMassLocalPose(physx::PxTransform(
				physx::PxVec3(mass.centerOfMass.x, mass.centerOfMass.y, mass.centerOfMass.z), frame));
			body->setMassSpaceInertiaTensor(diagonal);
			body->setAngularDamping(0.25f);
			body->setLinearDamping(0.02f);
			body->setMaxDepenetrationVelocity(6.0f);
			construct.massDirty = false;
		}
		const bool isKinematic = body->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC);
		if(isKinematic != construct.kinematic){
			body->setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, construct.kinematic);
			if(!construct.kinematic) body->wakeUp();
		}
		if(construct.hasPendingVelocity && !construct.kinematic){
			body->setLinearVelocity(ToPx(construct.pendingLinear));
			body->setAngularVelocity(ToPx(construct.pendingAngular));
			body->wakeUp();
			construct.hasPendingVelocity = false;
		}
	}

	static physx::PxRigidDynamic* Body(SceneContext* context, const ArenaConstruct& construct) {
		ColliderComponent* collider = Get<ColliderComponent>(context, construct.root);
		return collider ? collider->pRigidbodyDynamic : nullptr;
	}

	static bool IsSimulated(SceneContext* context, const ArenaConstruct& construct) {
		physx::PxRigidDynamic* body = Body(context, construct);
		return body && !construct.kinematic &&
			!body->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC);
	}

	static void AddForceAtPosition(SceneContext* context, const ArenaConstruct& construct,
		const Vector3& force, const Vector3& position) {
		physx::PxRigidDynamic* body = Body(context, construct);
		if(!body || !IsSimulated(context, construct)) return;
		physx::PxRigidBodyExt::addForceAtPos(*body, ToPx(force), ToPx(position), physx::PxForceMode::eFORCE, true);
	}

	static void AddForce(SceneContext* context, const ArenaConstruct& construct, const Vector3& force) {
		physx::PxRigidDynamic* body = Body(context, construct);
		if(!body || !IsSimulated(context, construct)) return;
		body->addForce(ToPx(force), physx::PxForceMode::eFORCE, true);
	}

	static void AddTorque(SceneContext* context, const ArenaConstruct& construct, const Vector3& torque) {
		physx::PxRigidDynamic* body = Body(context, construct);
		if(!body || !IsSimulated(context, construct)) return;
		body->addTorque(ToPx(torque), physx::PxForceMode::eFORCE, true);
	}

	static Vector3 LinearVelocity(SceneContext* context, const ArenaConstruct& construct) {
		physx::PxRigidDynamic* body = Body(context, construct);
		return body && IsSimulated(context, construct) ? FromPx(body->getLinearVelocity()) : Vector3();
	}

	static Vector3 AngularVelocity(SceneContext* context, const ArenaConstruct& construct) {
		physx::PxRigidDynamic* body = Body(context, construct);
		return body && IsSimulated(context, construct) ? FromPx(body->getAngularVelocity()) : Vector3();
	}

	static Vector3 WorldCenterOfMass(SceneContext* context, const ArenaConstruct& construct) {
		const TransformComponent* transform = Get<TransformComponent>(context, construct.root);
		if(!transform) return Vector3();
		return transform->position + Rotate(transform->GetRotation(), ToVector(construct.mass.centerOfMass));
	}

	// Velocity of a point rigidly attached to the body.
	static Vector3 PointVelocity(SceneContext* context, const ArenaConstruct& construct, const Vector3& point) {
		const Vector3 linear = LinearVelocity(context, construct);
		const Vector3 angular = AngularVelocity(context, construct);
		return linear + Vec3Cross(angular, point - WorldCenterOfMass(context, construct));
	}

	static void Teleport(SceneContext* context, ArenaConstruct& construct, const Vector3& position,
		const DirectX::XMFLOAT4& rotation) {
		TransformComponent* transform = Get<TransformComponent>(context, construct.root);
		if(!transform) return;
		transform->position = position;
		transform->SetRotation(rotation);
		if(physx::PxRigidDynamic* body = Body(context, construct)){
			body->setGlobalPose(physx::PxTransform(ToPx(position),
				physx::PxQuat(rotation.x, rotation.y, rotation.z, rotation.w)));
			if(!body->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)){
				body->setLinearVelocity(physx::PxVec3(0.0f));
				body->setAngularVelocity(physx::PxVec3(0.0f));
			}
		}
	}

	// Back to a shapeless static placeholder; the pooled entity can be reused.
	static void Release(SceneContext* context, ArenaConstruct& construct) {
		ColliderComponent* collider = Get<ColliderComponent>(context, construct.root);
		if(collider){
			if(PhysicSystem* physics = GetPhysics(context)) physics->ReleaseColliderRuntime(collider);
			collider->colliders.clear();
			collider->isDynamic = false;
			collider->needsUpdate = true;
		}
		construct.shapeParts.clear();
		construct.shapesDirty = true;
	}

	static uint32_t PartFromShape(const ArenaConstruct& construct, int32_t shapeIndex) {
		if(shapeIndex < 0 || static_cast<size_t>(shapeIndex) >= construct.shapeParts.size()) return 0;
		return construct.shapeParts[static_cast<size_t>(shapeIndex)];
	}
};

// ======================================================================
// Render bridge: part visuals from pooled cube / ball entities.
// ======================================================================
struct PieceSpec {
	bool ball = false;          // ball.fbx (radius 0.2 at scale 1) instead of cube.obj
	Vector3 offset;             // part frame (+Z = the part's facing)
	Vector3 size;               // metres (cube) / radii (ball)
	bool accent = false;        // emissive accent piece
	bool spins = false;         // rotates with the wheel
	bool suspended = false;     // moves with the suspension
};

struct PieceSet {
	std::array<PieceSpec, 3> pieces{};
	int count = 0;
};

inline PieceSet PartPieces(PartType type) {
	PieceSet set;
	auto add = [&](PieceSpec spec){ set.pieces[static_cast<size_t>(set.count++)] = spec; };
	switch(type){
		case PartType::Cockpit:
			add({false, {0, 0, 0}, {0.5f, 0.5f, 0.5f}});
			add({false, {0, 0.27f, 0.05f}, {0.34f, 0.12f, 0.3f}, true});
			add({false, {0, 0.05f, 0.255f}, {0.36f, 0.14f, 0.02f}, true});
			break;
		case PartType::Frame:
			add({false, {0, 0, 0}, {0.48f, 0.48f, 0.48f}});
			break;
		case PartType::Armor:
			add({false, {0, 0, 0}, {0.5f, 0.5f, 0.5f}});
			add({false, {0, 0.255f, 0}, {0.12f, 0.02f, 0.5f}, true});
			break;
		case PartType::Wheel:
			add({true, {0, 0, 0}, {0.32f, 0.32f, 0.12f}, false, true, true});
			add({false, {0, 0, 0.125f}, {0.2f, 0.07f, 0.02f}, true, true, true});
			add({false, {0, 0, -0.19f}, {0.1f, 0.1f, 0.14f}, false, false, true});
			break;
		case PartType::Hover:
			add({false, {0, 0.05f, 0}, {0.46f, 0.24f, 0.46f}});
			add({false, {0, -0.1f, 0}, {0.38f, 0.04f, 0.38f}, true});
			break;
		case PartType::Thruster:
			add({false, {0, 0, 0.02f}, {0.38f, 0.38f, 0.42f}});
			add({false, {0, 0, -0.21f}, {0.3f, 0.3f, 0.04f}, true});
			break;
		case PartType::Cannon:
			add({false, {0, -0.05f, -0.02f}, {0.42f, 0.3f, 0.42f}});
			add({false, {0, 0.02f, 0.3f}, {0.13f, 0.13f, 0.4f}});
			add({false, {0, 0.02f, 0.51f}, {0.17f, 0.17f, 0.04f}, true});
			break;
		default:
			add({false, {0, 0, 0}, {0.48f, 0.48f, 0.48f}});
			break;
	}
	return set;
}

struct VisualPools {
	EntityPool cubes;
	EntityPool balls;
};

class ConstructRenderBridge {
public:
	static constexpr float kBallModelRadius = 0.2f;

	// Make sure every part has its pieces and parts that left the construct have
	// returned theirs. Cheap when nothing changed.
	static void SyncVisuals(SceneContext* context, ArenaConstruct& construct, VisualPools& pools) {
		if(construct.visualRevision == construct.data.Revision() && !construct.visuals.empty()) return;
		std::vector<PartVisual> next;
		next.reserve(construct.data.PartCount());
		for(const ConstructPart& part : construct.data.Parts()){
			auto it = std::find_if(construct.visuals.begin(), construct.visuals.end(),
				[&](const PartVisual& visual){ return visual.partId == part.id; });
			if(it != construct.visuals.end()){
				next.push_back(*it);
				it->pieceCount = 0;   // moved
				continue;
			}
			next.push_back(Allocate(part, pools));
		}
		for(PartVisual& stale : construct.visuals) Free(stale, pools);
		construct.visuals = std::move(next);
		construct.visualRevision = construct.data.Revision();
		(void)context;
	}

	// Hands the visuals of the given parts to another construct (a split piece).
	static void TransferVisuals(ArenaConstruct& from, ArenaConstruct& to, const std::vector<uint32_t>& partIds) {
		for(auto it = from.visuals.begin(); it != from.visuals.end();){
			if(std::find(partIds.begin(), partIds.end(), it->partId) != partIds.end()){
				to.visuals.push_back(*it);
				it = from.visuals.erase(it);
			} else {
				++it;
			}
		}
	}

	static void ReleaseAll(ArenaConstruct& construct, VisualPools& pools) {
		for(PartVisual& visual : construct.visuals) Free(visual, pools);
		construct.visuals.clear();
		construct.visualRevision = 0;
	}

	static void Flash(ArenaConstruct& construct, uint32_t partId) {
		for(PartVisual& visual : construct.visuals){
			if(visual.partId == partId) visual.flash = 0.16f;
		}
	}

	// Writes the world transform and material of every piece from the body pose.
	static void Update(SceneContext* context, ArenaConstruct& construct, float dt, float time) {
		const TransformComponent* rootTransform = Get<TransformComponent>(context, construct.root);
		if(!rootTransform) return;
		const Vector3 rootPosition = rootTransform->position;
		const DirectX::XMFLOAT4 rootRotation = rootTransform->GetRotation();
		for(PartVisual& visual : construct.visuals){
			const ConstructPart* part = construct.data.FindById(visual.partId);
			if(!part) continue;
			visual.flash = (std::max)(0.0f, visual.flash - dt);
			const PieceSet spec = PartPieces(part->type);
			const DirectX::XMFLOAT4 partYaw = YawRotation(RotationYaw(part->rotation));
			const Vector3 cellCenter = ToVector(CellCenter(part->cell));

			const WheelState* wheel = nullptr;
			if(part->type == PartType::Wheel){
				const auto found = construct.wheels.find(part->id);
				if(found != construct.wheels.end()) wheel = &found->second;
			}
			const float drop = wheel ? wheel->drop : 0.18f;
			const float steer = wheel ? wheel->steer : 0.0f;
			const float axleSign = static_cast<float>(FacingDirection(part->rotation).x);
			const float spin = wheel ? wheel->spin * (axleSign == 0.0f ? 1.0f : axleSign) : 0.0f;

			for(int i = 0; i < visual.pieceCount && i < spec.count; ++i){
				const PieceSpec& piece = spec.pieces[static_cast<size_t>(i)];
				DirectX::XMFLOAT4 localRotation = IdentityRotation();
				Vector3 offset = piece.offset;
				if(piece.spins){
					DirectX::XMFLOAT4 spinRotation;
					DirectX::XMStoreFloat4(&spinRotation, DirectX::XMQuaternionRotationAxis(
						DirectX::XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), spin));
					offset = Rotate(spinRotation, offset);
					localRotation = spinRotation;
				}
				// part frame -> construct frame
				DirectX::XMFLOAT4 pieceRotation = Compose(localRotation, partYaw);
				Vector3 local = cellCenter + Rotate(partYaw, offset);
				if(piece.suspended){
					local.y -= drop;
					if(steer != 0.0f){
						const DirectX::XMFLOAT4 steerRotation = YawRotation(steer);
						local = cellCenter + Vector3(0.0f, -drop, 0.0f) + Rotate(steerRotation, Rotate(partYaw, offset));
						pieceRotation = Compose(pieceRotation, steerRotation);
					}
				}
				const Vector3 world = rootPosition + Rotate(rootRotation, local);
				const DirectX::XMFLOAT4 worldRotation = Compose(pieceRotation, rootRotation);
				const Vector3 scale = piece.ball ? piece.size / kBallModelRadius : piece.size;
				SetPose(Get<TransformComponent>(context, visual.pieces[static_cast<size_t>(i)]), world, worldRotation, scale);
				ApplyMaterial(context, visual.pieces[static_cast<size_t>(i)], *part, piece, visual.flash, construct, time);
			}
		}
	}

private:
	static PartVisual Allocate(const ConstructPart& part, VisualPools& pools) {
		PartVisual visual;
		visual.partId = part.id;
		const PieceSet spec = PartPieces(part.type);
		for(int i = 0; i < spec.count; ++i){
			const bool ball = spec.pieces[static_cast<size_t>(i)].ball;
			const Entity entity = ball ? pools.balls.Acquire() : pools.cubes.Acquire();
			if(!entity) break;
			visual.pieces[static_cast<size_t>(i)] = entity;
			visual.ball[static_cast<size_t>(i)] = ball;
			visual.pieceCount = i + 1;
		}
		return visual;
	}

	static void Free(PartVisual& visual, VisualPools& pools) {
		for(int i = 0; i < visual.pieceCount; ++i){
			const Entity entity = visual.pieces[static_cast<size_t>(i)];
			if(visual.ball[static_cast<size_t>(i)]) pools.balls.Release(entity);
			else pools.cubes.Release(entity);
		}
		visual.pieceCount = 0;
	}

	static void ApplyMaterial(SceneContext* context, Entity entity, const ConstructPart& part,
		const PieceSpec& piece, float flash, const ArenaConstruct& construct, float time) {
		MaterialComponent* material = Get<MaterialComponent>(context, entity);
		if(!material) return;
		const PartDefinition& definition = part.Definition();
		const float health = part.HealthFraction();
		const float wear = 0.3f + 0.7f * health;
		const Rgb glow{definition.glow[0], definition.glow[1], definition.glow[2]};
		if(flash > 0.0f){
			SetMaterial(material, Rgb{0.9f, 0.25f, 0.15f}, 0.2f, 0.4f, Rgb{1.0f, 0.3f, 0.12f}, 4.0f);
			return;
		}
		const bool debris = construct.role == ConstructRole::Debris;
		if(piece.accent){
			float intensity = definition.glowIntensity * (debris ? 0.15f : (0.35f + 0.65f * health));
			if(part.type == PartType::Thruster && construct.thrusting && !debris) intensity *= 3.2f;
			if(part.type == PartType::Cockpit && !debris) intensity *= 0.85f + 0.15f * std::sin(time * 3.0f);
			SetMaterial(material, Rgb{glow.r * 0.25f, glow.g * 0.25f, glow.b * 0.25f}, 0.0f, 0.3f, glow, intensity);
			return;
		}
		const Rgb base{definition.color[0] * wear, definition.color[1] * wear, definition.color[2] * wear};
		const float metallic = part.type == PartType::Wheel ? 0.0f : 0.65f;
		const float roughness = part.type == PartType::Wheel ? 0.8f : (part.type == PartType::Cockpit ? 0.25f : 0.38f);
		// Low health parts smoulder.
		const float ember = health < 0.5f && !debris ? (0.5f - health) * 1.6f : 0.0f;
		SetMaterial(material, base, metallic, roughness, Rgb{1.0f, 0.35f, 0.1f}, ember);
	}
};

} // namespace AssemblyArena::Runtime
