#pragma once

// Locomotion of a construct body: raycast wheel suspension with a friction
// circle, hover pads, thrusters, aerodynamic drag and the cockpit's stability
// gyro. Every function a part provides is applied as a force at that part, so
// losing a wheel on one side really does pull the vehicle that way.

#include "Game/AssemblyArena/Core/PartCatalog.h"
#include "Game/AssemblyArena/Runtime/ArenaConstruct.h"

#include <algorithm>
#include <cmath>

namespace AssemblyArena::Runtime {

struct DriveInput {
	float throttle = 0.0f;   // -1 .. 1
	float steer = 0.0f;      // -1 (left) .. 1 (right)
	bool boost = false;      // thrusters
	bool brake = false;      // handbrake
};

class VehicleDynamics {
public:
	static void Step(SceneContext* context, ArenaConstruct& construct, const DriveInput& input, float dt) {
		construct.thrusting = false;
		if(dt <= 0.0f || !ConstructPhysicsBridge::IsSimulated(context, construct)) return;
		const TransformComponent* transform = Get<TransformComponent>(context, construct.root);
		PhysicSystem* physics = GetPhysics(context);
		if(!transform || !physics) return;

		const DirectX::XMFLOAT4 rotation = transform->GetRotation();
		const Vector3 up = Rotate(rotation, Vector3(0.0f, 1.0f, 0.0f));
		const Vector3 forward = Rotate(rotation, Vector3(0.0f, 0.0f, 1.0f));
		const Vector3 linear = ConstructPhysicsBridge::LinearVelocity(context, construct);
		const bool canDrive = construct.IsVehicle();
		const float mass = (std::max)(1.0f, construct.mass.mass);

		// Drag always acts; locomotion needs a cockpit to drive it.
		const float speed = linear.length();
		if(speed > 0.01f){
			ConstructPhysicsBridge::AddForce(context, construct, linear * (-VehicleTuning::DragCoefficient * speed));
		}

		const int wheelCount = construct.data.CountType(PartType::Wheel);
		const float comZ = construct.mass.centerOfMass.z;
		int groundedWheels = 0;
		for(const ConstructPart& part : construct.data.Parts()){
			if(part.type != PartType::Wheel) continue;
			WheelState& wheel = construct.wheels[part.id];
			const Vector3 anchor = transform->position + Rotate(rotation, ToVector(CellCenter(part.cell)));
			if(!canDrive){
				wheel.grounded = false;
				continue;
			}
			// Front wheels (ahead of the centre of mass) steer.
			const bool front = CellCenter(part.cell).z > comZ + 0.1f;
			const float targetSteer = front ? input.steer * VehicleTuning::MaxSteerRadians : 0.0f;
			wheel.steer += (targetSteer - wheel.steer) * ExpBlend(10.0f, dt);

			const float rayLength = VehicleTuning::WheelRadius + VehicleTuning::SuspensionTravel;
			PhysicsQueryFilter filter;
			filter.Triggers(PhysicsTriggerQuery::Ignore).Ignore(EntityRef(construct.root, context));
			const PhysicsQueryHit hit = physics->Raycast(anchor, up * -1.0f, rayLength, filter);
			wheel.grounded = hit.hit && hit.normal.y > 0.3f;
			if(!wheel.grounded){
				wheel.drop += (VehicleTuning::SuspensionTravel - wheel.drop) * ExpBlend(12.0f, dt);
				wheel.contactEntity = {};
				continue;
			}
			++groundedWheels;
			wheel.contactPoint = hit.point;
			wheel.contactEntity = hit.entity;
			wheel.drop = std::clamp(hit.distance - VehicleTuning::WheelRadius, 0.0f, VehicleTuning::SuspensionTravel);

			const float compression = rayLength - hit.distance;
			const Vector3 pointVelocity = ConstructPhysicsBridge::PointVelocity(context, construct, anchor);
			const float closing = pointVelocity.dot(up);
			const float load = (std::max)(0.0f,
				VehicleTuning::SuspensionStiffness * compression - VehicleTuning::SuspensionDamping * closing);
			ConstructPhysicsBridge::AddForceAtPosition(context, construct, up * load, anchor);

			// Tyre frame on the ground plane.
			const Vector3 normal = hit.normal;
			const Vector3 heading = Rotate(rotation, Vector3(std::sin(wheel.steer), 0.0f, std::cos(wheel.steer)));
			Vector3 rollDirection = heading - normal * heading.dot(normal);
			if(rollDirection.length() < 0.001f) continue;
			rollDirection = rollDirection.normalize();
			const Vector3 sideDirection = Vec3Cross(normal, rollDirection).normalize();

			const float rollSpeed = pointVelocity.dot(rollDirection);
			const float sideSpeed = pointVelocity.dot(sideDirection);
			wheel.spin += rollSpeed * dt / VehicleTuning::WheelRadius;

			const float share = mass / static_cast<float>((std::max)(1, wheelCount));
			const float grip = VehicleTuning::WheelGrip * load;
			float side = -sideSpeed * share / dt * 0.6f;
			float roll = 0.0f;
			if(input.brake || construct.parked){
				roll = -rollSpeed * share / dt * 0.6f;
				roll = std::clamp(roll, -VehicleTuning::BrakeGrip * load, VehicleTuning::BrakeGrip * load);
			} else {
				roll = input.throttle * VehicleTuning::WheelDriveForce;
				// Engine braking when coasting keeps the autopilot's stops short.
				if(std::fabs(input.throttle) < 0.05f) roll = -rollSpeed * 0.04f * share;
			}
			// Friction circle.
			const float total = std::sqrt(side * side + roll * roll);
			if(total > grip && total > 0.0f){
				side *= grip / total;
				roll *= grip / total;
			}
			ConstructPhysicsBridge::AddForceAtPosition(context, construct,
				sideDirection * side + rollDirection * roll, anchor);
		}

		const int hoverCount = construct.data.CountType(PartType::Hover);
		int supportedPads = 0;
		for(const ConstructPart& part : construct.data.Parts()){
			if(part.type != PartType::Hover || !canDrive) continue;
			const Vector3 anchor = transform->position + Rotate(rotation, ToVector(CellCenter(part.cell)));
			PhysicsQueryFilter filter;
			filter.Triggers(PhysicsTriggerQuery::Ignore).Ignore(EntityRef(construct.root, context));
			const float reach = VehicleTuning::HoverHeight * 1.6f;
			const PhysicsQueryHit hit = physics->Raycast(anchor, Vector3(0.0f, -1.0f, 0.0f), reach, filter);
			if(!hit.hit) continue;
			++supportedPads;
			const Vector3 pointVelocity = ConstructPhysicsBridge::PointVelocity(context, construct, anchor);
			const float lift = (std::max)(0.0f, VehicleTuning::HoverStiffness * (VehicleTuning::HoverHeight - hit.distance) -
				VehicleTuning::HoverDamping * pointVelocity.y);
			ConstructPhysicsBridge::AddForceAtPosition(context, construct, Vector3(0.0f, lift, 0.0f), anchor);
		}
		if(supportedPads > 0 && hoverCount > 0){
			Vector3 flatForward(forward.x, 0.0f, forward.z);
			if(flatForward.length() > 0.001f) flatForward = flatForward.normalize();
			const float drive = input.throttle * VehicleTuning::HoverDriveForce * static_cast<float>(supportedPads);
			ConstructPhysicsBridge::AddForce(context, construct, flatForward * drive);
			// Pads have little side grip: bleed a share of the sideways slide.
			const Vector3 right = Vec3Cross(Vector3(0.0f, 1.0f, 0.0f), flatForward);
			const float slide = linear.dot(right);
			ConstructPhysicsBridge::AddForce(context, construct, right * (-slide * mass * 0.8f));
			const Vector3 angular = ConstructPhysicsBridge::AngularVelocity(context, construct);
			const float yawTorque = (input.steer * 2.2f - angular.y) * mass * 0.9f;
			ConstructPhysicsBridge::AddTorque(context, construct, Vector3(0.0f, yawTorque, 0.0f));
		}

		if(canDrive && input.boost){
			for(const ConstructPart& part : construct.data.Parts()){
				if(part.type != PartType::Thruster) continue;
				const Vector3 position = transform->position + Rotate(rotation, ToVector(CellCenter(part.cell)));
				const Vector3 direction = Rotate(rotation, ToVector(FacingVector(part.rotation)));
				ConstructPhysicsBridge::AddForceAtPosition(context, construct,
					direction * VehicleTuning::ThrusterForce, position);
				construct.thrusting = true;
			}
		}

		// Cockpit gyro: keeps the vehicle upright and damps roll / pitch wobble.
		if(canDrive){
			const Vector3 angular = ConstructPhysicsBridge::AngularVelocity(context, construct);
			const Vector3 rightingAxis = Vec3Cross(up, Vector3(0.0f, 1.0f, 0.0f));
			const Vector3 levelAngular = angular - up * angular.dot(up);
			const float strength = groundedWheels > 0 || supportedPads > 0 ? 1.0f : 0.35f;
			const Vector3 torque = (rightingAxis * 9.0f - levelAngular * 2.2f) * (mass * strength);
			ConstructPhysicsBridge::AddTorque(context, construct, torque);
		}
	}
};

} // namespace AssemblyArena::Runtime
