// =======================================================================
//
// PhysicsJointComponentOperations.h
//
// YAML / Inspector for PhysicsJointComponent (include after the class).
//
// YAML (every key optional; defaults from PhysicsJointSettings):
//   - Component: PhysicsJointComponent
//     Type: Hinge                 # Fixed | Hinge | Distance | Spherical | D6
//     ConnectedEntity: 12         # scene entity index, 0 = world
//     Anchor: {x: 0, y: 0.5, z: 0}
//     Axis: {x: 0, y: 0, z: 1}
//     AutoConfigureConnectedAnchor: true
//     ConnectedAnchor: {x: 0, y: 0, z: 0}
//     EnableCollision: false
//     BreakForce: 0               # <= 0 unbreakable
//     BreakTorque: 0
//     Limits: {Enabled: true, Lower: -45, Upper: 45, SwingY: 45, SwingZ: 45,
//              MinDistance: 0, MaxDistance: 0, Linear: 0.5, Stiffness: 0, Damping: 0}
//     Motor: {Enabled: false, Velocity: 90, ForceLimit: 0, FreeSpin: false}
//     Spring: {Enabled: false, Stiffness: 50, Damping: 1}
//     D6: {Motion: [Locked, Locked, Locked, Free, Free, Free],
//          LinearStiffness: 0, LinearDamping: 0, AngularStiffness: 0, AngularDamping: 0,
//          ForceLimit: 0, TargetPosition: {...}, TargetVelocity: {...}}
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include <memory>
#include <string>

#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/System/Physic/physicSystem.h"

namespace PhysicsJointComponentOperations {

template<typename T>
inline void Read(const YAML::Node& node, const char* key, T& value){
	if(node && node[key]) value = node[key].as<T>();
}

inline YAML::Node Encode(const PhysicsJointComponent& component){
	const PhysicsJointSettings& s = component.settings;
	YAML::Node node;
	node["Type"] = PhysicsJointTypeName(s.type);
	node["ConnectedEntity"] = s.connectedEntity;
	node["Anchor"] = s.anchor;
	node["Axis"] = s.axis;
	node["AutoConfigureConnectedAnchor"] = s.autoConfigureConnectedAnchor;
	node["ConnectedAnchor"] = s.connectedAnchor;
	node["EnableCollision"] = s.enableCollision;
	node["BreakForce"] = s.breakForce;
	node["BreakTorque"] = s.breakTorque;

	YAML::Node limits;
	limits["Enabled"] = s.useLimits;
	limits["Lower"] = s.lowerAngle;
	limits["Upper"] = s.upperAngle;
	limits["SwingY"] = s.swingLimitY;
	limits["SwingZ"] = s.swingLimitZ;
	limits["MinDistance"] = s.minDistance;
	limits["MaxDistance"] = s.maxDistance;
	limits["Linear"] = s.linearLimit;
	limits["Stiffness"] = s.limitStiffness;
	limits["Damping"] = s.limitDamping;
	node["Limits"] = limits;

	YAML::Node motor;
	motor["Enabled"] = s.useMotor;
	motor["Velocity"] = s.motorVelocity;
	motor["ForceLimit"] = s.motorForceLimit;
	motor["FreeSpin"] = s.motorFreeSpin;
	node["Motor"] = motor;

	YAML::Node spring;
	spring["Enabled"] = s.useSpring;
	spring["Stiffness"] = s.springStiffness;
	spring["Damping"] = s.springDamping;
	node["Spring"] = spring;

	if(s.type == PhysicsJointType::D6){
		YAML::Node d6;
		for(int axis = 0; axis < D6AxisCount; ++axis){
			d6["Motion"].push_back(std::string(PhysicsD6MotionName(s.d6Motion[axis])));
		}
		d6["LinearStiffness"] = s.driveLinearStiffness;
		d6["LinearDamping"] = s.driveLinearDamping;
		d6["AngularStiffness"] = s.driveAngularStiffness;
		d6["AngularDamping"] = s.driveAngularDamping;
		d6["ForceLimit"] = s.driveForceLimit;
		d6["TargetPosition"] = s.driveTargetPosition;
		d6["TargetVelocity"] = s.driveTargetVelocity;
		node["D6"] = d6;
	}
	return node;
}

inline PhysicsD6Motion ParseD6Motion(const std::string& text){
	if(text == "Limited" || text == "1") return PhysicsD6Motion::Limited;
	if(text == "Free" || text == "2") return PhysicsD6Motion::Free;
	return PhysicsD6Motion::Locked;
}

inline bool Decode(PhysicsJointComponent& component, const YAML::Node& node){
	if(!node.IsMap()) return false;
	PhysicsJointSettings s;
	if(node["Type"]){
		const std::string text = node["Type"].as<std::string>();
		if(!TryParsePhysicsJointType(text.c_str(), s.type)) s.type = PhysicsJointType::Hinge;
	}
	Read(node, "ConnectedEntity", s.connectedEntity);
	Read(node, "Anchor", s.anchor);
	Read(node, "Axis", s.axis);
	Read(node, "AutoConfigureConnectedAnchor", s.autoConfigureConnectedAnchor);
	Read(node, "ConnectedAnchor", s.connectedAnchor);
	Read(node, "EnableCollision", s.enableCollision);
	Read(node, "BreakForce", s.breakForce);
	Read(node, "BreakTorque", s.breakTorque);

	if(const YAML::Node limits = node["Limits"]){
		Read(limits, "Enabled", s.useLimits);
		Read(limits, "Lower", s.lowerAngle);
		Read(limits, "Upper", s.upperAngle);
		Read(limits, "SwingY", s.swingLimitY);
		Read(limits, "SwingZ", s.swingLimitZ);
		Read(limits, "MinDistance", s.minDistance);
		Read(limits, "MaxDistance", s.maxDistance);
		Read(limits, "Linear", s.linearLimit);
		Read(limits, "Stiffness", s.limitStiffness);
		Read(limits, "Damping", s.limitDamping);
	}
	if(const YAML::Node motor = node["Motor"]){
		Read(motor, "Enabled", s.useMotor);
		Read(motor, "Velocity", s.motorVelocity);
		Read(motor, "ForceLimit", s.motorForceLimit);
		Read(motor, "FreeSpin", s.motorFreeSpin);
	}
	if(const YAML::Node spring = node["Spring"]){
		Read(spring, "Enabled", s.useSpring);
		Read(spring, "Stiffness", s.springStiffness);
		Read(spring, "Damping", s.springDamping);
	}
	if(const YAML::Node d6 = node["D6"]){
		if(d6["Motion"] && d6["Motion"].IsSequence()){
			for(size_t axis = 0; axis < d6["Motion"].size() && axis < D6AxisCount; ++axis){
				s.d6Motion[axis] = ParseD6Motion(d6["Motion"][axis].as<std::string>());
			}
		}
		Read(d6, "LinearStiffness", s.driveLinearStiffness);
		Read(d6, "LinearDamping", s.driveLinearDamping);
		Read(d6, "AngularStiffness", s.driveAngularStiffness);
		Read(d6, "AngularDamping", s.driveAngularDamping);
		Read(d6, "ForceLimit", s.driveForceLimit);
		Read(d6, "TargetPosition", s.driveTargetPosition);
		Read(d6, "TargetVelocity", s.driveTargetVelocity);
	}
	NormalizePhysicsJointSettings(s);
	component.settings = s;
	component.broken = false;
	return true;
}

//----------------------------------------------------------------------
// Inspector
//----------------------------------------------------------------------
template<typename T>
inline void PushChange(T* target, const T& before, const T& after, const char* description){
	if(CommandManager* manager = ImGui::GetCommandManager()){
		manager->Push(std::make_unique<PropertyChangeCommand<T>>(target, before, after, description));
	}
}

inline Entity FindOwner(const PhysicsJointComponent& component, SceneContext* context){
	if(!context || !context->component) return Entity{};
	for(Entity entity : context->component->FindEntitiesWithComponent<PhysicsJointComponent>()){
		if(context->component->GetComponent<PhysicsJointComponent>(entity) == &component) return entity;
	}
	return Entity{};
}

inline std::string EntityLabel(SceneContext* context, Entity entity){
	const NameComponent* name = context && context->component
		? context->component->GetComponent<NameComponent>(entity) : nullptr;
	std::string label = name && !name->name.empty() ? name->name : std::string("Entity");
	return label + " (" + std::to_string(entity.GetIndex()) + ")";
}

inline void DrawConnectedEntity(PhysicsJointComponent& component, SceneContext* context){
	PhysicsJointSettings& s = component.settings;
	const Entity self = FindOwner(component, context);
	std::string preview = "World";
	std::vector<Entity> candidates;
	if(context && context->component){
		for(Entity entity : context->component->FindEntitiesWithComponent<ColliderComponent>()){
			if(entity.GetIndex() == self.GetIndex()) continue;
			candidates.push_back(entity);
			if(entity.GetIndex() == s.connectedEntity) preview = EntityLabel(context, entity);
		}
	}
	if(s.connectedEntity != 0 && preview == "World") preview = "Missing (" + std::to_string(s.connectedEntity) + ")";

	const uint32_t before = s.connectedEntity;
	if(ImGui::BeginCombo("Connected Body", preview.c_str())){
		if(ImGui::Selectable("World", s.connectedEntity == 0)) s.connectedEntity = 0;
		for(Entity entity : candidates){
			const bool selected = entity.GetIndex() == s.connectedEntity;
			if(ImGui::Selectable(EntityLabel(context, entity).c_str(), selected)) s.connectedEntity = entity.GetIndex();
		}
		ImGui::EndCombo();
	}
	if(before != s.connectedEntity) PushChange(&s.connectedEntity, before, s.connectedEntity, "Joint Connected Body");
}

inline void DrawD6Axes(PhysicsJointSettings& s){
	static const char* motions[] = { "Locked", "Limited", "Free" };
	for(int axis = 0; axis < D6AxisCount; ++axis){
		ImGui::PushID(axis);
		int current = static_cast<int>(s.d6Motion[axis]);
		const PhysicsD6Motion before = s.d6Motion[axis];
		if(ImGui::Combo(PhysicsD6AxisName(axis), &current, motions, 3)){
			s.d6Motion[axis] = static_cast<PhysicsD6Motion>(current);
			PushChange(&s.d6Motion[axis], before, s.d6Motion[axis], "Joint D6 Motion");
		}
		ImGui::PopID();
	}
}

inline void Inspect(PhysicsJointComponent& component, SceneContext* context){
	PhysicsJointSettings& s = component.settings;
	ImGui::PushID(&component);

	static const char* types[] = { "Fixed", "Hinge", "Distance", "Spherical", "D6" };
	int typeIndex = static_cast<int>(s.type);
	const PhysicsJointType typeBefore = s.type;
	if(ImGui::Combo("Type", &typeIndex, types, kPhysicsJointTypeCount)){
		s.type = static_cast<PhysicsJointType>(typeIndex);
		PushChange(&s.type, typeBefore, s.type, "Joint Type");
	}

	DrawConnectedEntity(component, context);
	ImGui::UndoDragVec3("Anchor", s.anchor);
	if(s.type != PhysicsJointType::Fixed && s.type != PhysicsJointType::Distance){
		ImGui::UndoDragVec3("Axis", s.axis);
	}
	ImGui::UndoCheckbox("Auto Connected Anchor", &s.autoConfigureConnectedAnchor);
	if(!s.autoConfigureConnectedAnchor || s.type == PhysicsJointType::Distance){
		ImGui::UndoDragVec3(s.connectedEntity == 0 ? "Connected Anchor (world)" : "Connected Anchor", s.connectedAnchor);
	}
	ImGui::UndoCheckbox("Enable Collision", &s.enableCollision);
	ImGui::UndoDragFloat("Break Force", &s.breakForce, 1.0f, 0.0f, 1.0e9f, "%.1f");
	ImGui::UndoDragFloat("Break Torque", &s.breakTorque, 1.0f, 0.0f, 1.0e9f, "%.1f");
	ImGui::TextDisabled("Break Force / Torque 0 = unbreakable");

	switch(s.type){
	case PhysicsJointType::Fixed:
		break;
	case PhysicsJointType::Hinge:
		ImGui::SeparatorText("Limits");
		ImGui::UndoCheckbox("Use Limits", &s.useLimits);
		ImGui::UndoDragFloat("Lower (deg)", &s.lowerAngle, 0.5f, -359.0f, 359.0f);
		ImGui::UndoDragFloat("Upper (deg)", &s.upperAngle, 0.5f, -359.0f, 359.0f);
		ImGui::UndoDragFloat("Limit Stiffness", &s.limitStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Limit Damping", &s.limitDamping, 0.1f, 0.0f, 1.0e9f);
		ImGui::SeparatorText("Motor");
		ImGui::UndoCheckbox("Use Motor", &s.useMotor);
		ImGui::UndoDragFloat("Velocity (deg/s)", &s.motorVelocity, 1.0f);
		ImGui::UndoDragFloat("Force Limit", &s.motorForceLimit, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoCheckbox("Free Spin", &s.motorFreeSpin);
		break;
	case PhysicsJointType::Distance:
		ImGui::SeparatorText("Distance");
		ImGui::UndoDragFloat("Min Distance", &s.minDistance, 0.01f, 0.0f, 1.0e6f);
		ImGui::UndoDragFloat("Max Distance", &s.maxDistance, 0.01f, 0.0f, 1.0e6f);
		ImGui::TextDisabled("Max Distance 0 = distance at creation");
		ImGui::UndoCheckbox("Spring", &s.useSpring);
		ImGui::UndoDragFloat("Spring Stiffness", &s.springStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Spring Damping", &s.springDamping, 0.1f, 0.0f, 1.0e9f);
		break;
	case PhysicsJointType::Spherical:
		ImGui::SeparatorText("Cone Limit");
		ImGui::UndoCheckbox("Use Limits", &s.useLimits);
		ImGui::UndoDragFloat("Swing Y (deg)", &s.swingLimitY, 0.5f, 0.1f, 179.0f);
		ImGui::UndoDragFloat("Swing Z (deg)", &s.swingLimitZ, 0.5f, 0.1f, 179.0f);
		ImGui::UndoDragFloat("Limit Stiffness", &s.limitStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Limit Damping", &s.limitDamping, 0.1f, 0.0f, 1.0e9f);
		break;
	case PhysicsJointType::D6:
		ImGui::SeparatorText("Motion");
		DrawD6Axes(s);
		ImGui::SeparatorText("Limits (Limited axes)");
		ImGui::UndoDragFloat("Linear (+-m)", &s.linearLimit, 0.01f, 0.0f, 1.0e6f);
		ImGui::UndoDragFloat("Twist Lower", &s.lowerAngle, 0.5f, -359.0f, 359.0f);
		ImGui::UndoDragFloat("Twist Upper", &s.upperAngle, 0.5f, -359.0f, 359.0f);
		ImGui::UndoDragFloat("Swing Y (deg)", &s.swingLimitY, 0.5f, 0.1f, 179.0f);
		ImGui::UndoDragFloat("Swing Z (deg)", &s.swingLimitZ, 0.5f, 0.1f, 179.0f);
		ImGui::UndoDragFloat("Limit Stiffness", &s.limitStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Limit Damping", &s.limitDamping, 0.1f, 0.0f, 1.0e9f);
		ImGui::SeparatorText("Drive");
		ImGui::UndoDragFloat("Linear Stiffness", &s.driveLinearStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Linear Damping", &s.driveLinearDamping, 0.1f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Angular Stiffness", &s.driveAngularStiffness, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Angular Damping", &s.driveAngularDamping, 0.1f, 0.0f, 1.0e9f);
		ImGui::UndoDragFloat("Drive Force Limit", &s.driveForceLimit, 1.0f, 0.0f, 1.0e9f);
		ImGui::UndoDragVec3("Target Position", s.driveTargetPosition);
		ImGui::UndoDragVec3("Target Velocity", s.driveTargetVelocity);
		break;
	}
	ImGui::SeparatorText("Runtime");
	if(component.broken){
		ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Broken (step %llu)",
			static_cast<unsigned long long>(component.breakStep));
		ImGui::SameLine();
		if(ImGui::SmallButton("Reset")){
			if(context && context->system){
				if(auto* physics = context->system->GetSystem<PhysicSystem>()) physics->ReleaseJointRuntime(&component);
			}
			component.broken = false;
		}
	} else {
		ImGui::Text("%s", component.pxJoint ? "Active" : "Not created (Edit mode or missing body)");
	}
	if(component.pxJoint || component.broken){
		ImGui::Text("Force %.1f N  Torque %.1f N*m", component.lastForce.length(), component.lastTorque.length());
	}
	ImGui::PopID();
}

} // namespace PhysicsJointComponentOperations

inline void PhysicsJointComponent::OnBeforeRemove(SceneContext* context){
	if(!context || !context->system) return;
	if(auto* physics = context->system->GetSystem<PhysicSystem>()){
		physics->ReleaseJointRuntime(this);
	}
}

inline YAML::Node PhysicsJointComponent::encode(){
	return PhysicsJointComponentOperations::Encode(*this);
}

inline bool PhysicsJointComponent::decode(SceneContext*, const YAML::Node& node){
	return PhysicsJointComponentOperations::Decode(*this, node);
}

inline void PhysicsJointComponent::inspector(SceneContext* context){
	PhysicsJointComponentOperations::Inspect(*this, context);
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PhysicsJointComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Physics";
	desc.description = "PhysX joint between this entity's rigid body and another entity (or the world).";
	desc.Add({
		sc::NameEnum("Type", { "Fixed", "Hinge", "Distance", "Spherical", "D6", "0", "1", "2", "3", "4" }, "Joint type (name, or its number 0-4)."),
		sc::EntityRef("ConnectedEntity", "Connected entity (0 = world)."),
		sc::Vec3("Anchor", "Joint anchor, local to this entity."),
		sc::Vec3("Axis", "Local joint X axis."),
		sc::Bool("AutoConfigureConnectedAnchor", "Connected frame = this frame at creation."),
		sc::Vec3("ConnectedAnchor", "Anchor local to the connected entity (or world)."),
		sc::Bool("EnableCollision", "Let the two joined bodies collide."),
		sc::Float("BreakForce", "<= 0 = unbreakable.").Units("N"),
		sc::Float("BreakTorque", "<= 0 = unbreakable.").Units("N*m"),
		sc::Object("Limits", {
			sc::Bool("Enabled"),
			sc::Float("Lower", "Hinge / D6 twist lower angle.").Units("deg"),
			sc::Float("Upper", "Hinge / D6 twist upper angle.").Units("deg"),
			sc::Float("SwingY", "Spherical cone / D6 swing limit.").Range(0, 180).Units("deg"),
			sc::Float("SwingZ").Range(0, 180).Units("deg"),
			sc::Float("MinDistance", "Distance joint.").Units("m"),
			sc::Float("MaxDistance", "Distance joint (<= 0 = distance at creation).").Units("m"),
			sc::Float("Linear", "D6 limited linear axes move within +-Linear.").Units("m"),
			sc::Float("Stiffness", "Soft limit spring (0 = hard)."),
			sc::Float("Damping"),
		}),
		sc::Object("Motor", {
			sc::Bool("Enabled"),
			sc::Float("Velocity").Units("deg/s"),
			sc::Float("ForceLimit", "<= 0 = unlimited."),
			sc::Bool("FreeSpin"),
		}, "Hinge motor."),
		sc::Object("Spring", {
			sc::Bool("Enabled"),
			sc::Float("Stiffness"),
			sc::Float("Damping"),
		}, "Distance joint spring (soft max distance)."),
		sc::Object("D6", {
			sc::Array("Motion", sc::NameEnum({}, { "Locked", "Limited", "Free" }), "Motion of X, Y, Z, Twist, Swing1, Swing2.").Length(6),
			sc::Float("LinearStiffness"),
			sc::Float("LinearDamping"),
			sc::Float("AngularStiffness"),
			sc::Float("AngularDamping"),
			sc::Float("ForceLimit", "<= 0 = unlimited."),
			sc::Vec3("TargetPosition"),
			sc::Vec3("TargetVelocity"),
		}, "D6 joint settings (written only for Type D6).").Conditional(),
	});
}
