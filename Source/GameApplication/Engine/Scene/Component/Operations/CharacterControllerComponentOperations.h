// =======================================================================
//
// CharacterControllerComponentOperations.h
//
// YAML / Inspector / Move API for CharacterControllerComponent.
//
// YAML (every key optional):
//   - Component: CharacterControllerComponent
//     Radius: 0.4
//     Height: 1.8              # includes both hemispheres
//     Center: {x: 0, y: 0.9, z: 0}
//     StepOffset: 0.3
//     SlopeLimit: 45           # degrees
//     SkinWidth: 0.02
//     MinMoveDistance: 0
//     SlideOnSteepSlopes: false
//     CollisionLayer: 0        # layer bit, like ColliderShape.collisionLayer
//     PushRigidbodies: true
//     PushForce: 40
//     UseGravity: true
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include <algorithm>
#include <memory>

#include "Backends/ImGuiFunc.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Backends/YAMLConverters.h"
#include "Scene/scene.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Physic/physicSystem.h"

namespace CharacterControllerComponentOperations {

template<typename T>
inline void Read(const YAML::Node& node, const char* key, T& value){
	if(node && node[key]) value = node[key].as<T>();
}

inline YAML::Node Encode(const CharacterControllerComponent& component){
	const CharacterControllerSettings& s = component.settings;
	YAML::Node node;
	node["Radius"] = s.radius;
	node["Height"] = s.height;
	node["Center"] = s.center;
	node["StepOffset"] = s.stepOffset;
	node["SlopeLimit"] = s.slopeLimit;
	node["SkinWidth"] = s.skinWidth;
	node["MinMoveDistance"] = s.minMoveDistance;
	node["SlideOnSteepSlopes"] = s.slideOnSteepSlopes;
	node["CollisionLayer"] = s.collisionLayer;
	node["PushRigidbodies"] = s.pushRigidbodies;
	node["PushForce"] = s.pushForce;
	node["UseGravity"] = s.useGravity;
	return node;
}

inline bool Decode(CharacterControllerComponent& component, const YAML::Node& node){
	if(!node.IsMap()) return false;
	CharacterControllerSettings s;
	Read(node, "Radius", s.radius);
	Read(node, "Height", s.height);
	Read(node, "Center", s.center);
	Read(node, "StepOffset", s.stepOffset);
	Read(node, "SlopeLimit", s.slopeLimit);
	Read(node, "SkinWidth", s.skinWidth);
	Read(node, "MinMoveDistance", s.minMoveDistance);
	Read(node, "SlideOnSteepSlopes", s.slideOnSteepSlopes);
	Read(node, "CollisionLayer", s.collisionLayer);
	Read(node, "PushRigidbodies", s.pushRigidbodies);
	Read(node, "PushForce", s.pushForce);
	Read(node, "UseGravity", s.useGravity);
	NormalizeCharacterControllerSettings(s);
	component.settings = s;
	return true;
}

inline void DrawLayer(CharacterControllerSettings& s, SceneContext* context){
	PhysicSystem* physics = context && context->system ? context->system->GetSystem<PhysicSystem>() : nullptr;
	if(!physics) return;
	const auto& layers = physics->GetLayers();
	const char* preview = s.collisionLayer == 0 ? "Default" : "Unassigned";
	for(const auto& layer : layers) if(layer.bit == s.collisionLayer) preview = layer.name.c_str();
	const uint32_t before = s.collisionLayer;
	if(ImGui::BeginCombo("Layer", preview)){
		for(const auto& layer : layers){
			if(ImGui::Selectable(layer.name.c_str(), layer.bit == s.collisionLayer)) s.collisionLayer = layer.bit;
		}
		ImGui::EndCombo();
	}
	if(before != s.collisionLayer){
		if(CommandManager* manager = ImGui::GetCommandManager()){
			manager->Push(std::make_unique<PropertyChangeCommand<uint32_t>>(
				&s.collisionLayer, before, s.collisionLayer, "Character Layer"));
		}
	}
}

inline void Inspect(CharacterControllerComponent& component, SceneContext* context){
	CharacterControllerSettings& s = component.settings;
	ImGui::PushID(&component);
	ImGui::UndoDragFloat("Radius", &s.radius, 0.01f, 0.01f, 100.0f);
	ImGui::UndoDragFloat("Height", &s.height, 0.01f, 0.02f, 100.0f);
	ImGui::UndoDragVec3("Center", s.center);
	ImGui::UndoDragFloat("Step Offset", &s.stepOffset, 0.01f, 0.0f, 100.0f);
	ImGui::UndoDragFloat("Slope Limit (deg)", &s.slopeLimit, 0.5f, 0.0f, 89.0f);
	ImGui::UndoDragFloat("Skin Width", &s.skinWidth, 0.001f, 0.0001f, 1.0f, "%.4f");
	ImGui::UndoDragFloat("Min Move Distance", &s.minMoveDistance, 0.001f, 0.0f, 1.0f, "%.4f");
	ImGui::UndoCheckbox("Slide On Steep Slopes", &s.slideOnSteepSlopes);
	DrawLayer(s, context);
	ImGui::UndoCheckbox("Push Rigidbodies", &s.pushRigidbodies);
	ImGui::UndoDragFloat("Push Force", &s.pushForce, 1.0f, 0.0f, 1.0e6f);
	ImGui::UndoCheckbox("Use Gravity (SimpleMove)", &s.useGravity);

	ImGui::SeparatorText("Runtime");
	if(component.pxController){
		ImGui::Text("Grounded: %s  Flags: %s%s%s", component.IsGrounded() ? "yes" : "no",
			(component.collisionFlags & PhysicsCharacterCollision_Sides) ? "Sides " : "",
			(component.collisionFlags & PhysicsCharacterCollision_Above) ? "Above " : "",
			(component.collisionFlags & PhysicsCharacterCollision_Below) ? "Below" : "");
		ImGui::Text("Velocity: %.2f, %.2f, %.2f", component.velocity.x, component.velocity.y, component.velocity.z);
		ImGui::Text("Pushes: %u", component.pushCount);
	} else {
		ImGui::TextDisabled("Not created (Edit mode)");
	}
	ImGui::PopID();
}

} // namespace CharacterControllerComponentOperations

inline uint8_t CharacterControllerComponent::Move(const Vector3& displacement, float dt){
	return system ? system->MoveCharacter(*this, displacement, dt) : uint8_t{ 0 };
}

inline uint8_t CharacterControllerComponent::SimpleMove(const Vector3& horizontalVelocity, float dt){
	if(!system || dt <= 0.0f) return 0;
	if(settings.useGravity){
		verticalSpeed = IsGrounded() ? (std::min)(verticalSpeed, 0.0f) : verticalSpeed;
		verticalSpeed += system->Gravity * dt;
		// Grounded: keep a small downward speed so the capsule follows slopes and step-downs.
		if(IsGrounded() && verticalSpeed < -2.0f) verticalSpeed = -2.0f;
	} else {
		verticalSpeed = 0.0f;
	}
	const Vector3 displacement(horizontalVelocity.x * dt, verticalSpeed * dt, horizontalVelocity.z * dt);
	const uint8_t flags = Move(displacement, dt);
	if((flags & PhysicsCharacterCollision_Below) && verticalSpeed < 0.0f) verticalSpeed = -2.0f;
	if((flags & PhysicsCharacterCollision_Above) && verticalSpeed > 0.0f) verticalSpeed = 0.0f;
	return flags;
}

inline bool CharacterControllerComponent::Resize(float height){
	return system && pxController && system->ResizeCharacter(*this, height);
}

inline void CharacterControllerComponent::Teleport(const Vector3& position){
	if(system) system->TeleportCharacter(*this, position);
}

inline void CharacterControllerComponent::OnBeforeRemove(SceneContext* context){
	if(!context || !context->system) return;
	if(auto* physics = context->system->GetSystem<PhysicSystem>()){
		physics->ReleaseCharacterRuntime(this);
	}
}

inline YAML::Node CharacterControllerComponent::encode(){
	return CharacterControllerComponentOperations::Encode(*this);
}

inline bool CharacterControllerComponent::decode(SceneContext*, const YAML::Node& node){
	return CharacterControllerComponentOperations::Decode(*this, node);
}

inline void CharacterControllerComponent::inspector(SceneContext* context){
	CharacterControllerComponentOperations::Inspect(*this, context);
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<CharacterControllerComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Physics";
	desc.description = "PhysX capsule character controller. Sizes are in world units (the Transform scale is not applied).";
	desc.Add({
		sc::Float("Radius").Min(0.01).Units("m"),
		sc::Float("Height", "Total height including both hemispheres.").Units("m"),
		sc::Vec3("Center", "Capsule center offset from the Transform position.").Units("m"),
		sc::Float("StepOffset", "Highest step climbed without jumping.").Min(0).Units("m"),
		sc::Float("SlopeLimit", "Steeper surfaces are not walkable.").Range(0, 89).Units("deg"),
		sc::Float("SkinWidth", "PxController contact offset.").Min(0.0001).Units("m"),
		sc::Float("MinMoveDistance", "Moves shorter than this are skipped.").Min(0).Units("m"),
		sc::Bool("SlideOnSteepSlopes"),
		sc::UInt("CollisionLayer", "Layer bit of the capsule (0 = Default)."),
		sc::Bool("PushRigidbodies"),
		sc::Float("PushForce", "Force applied to dynamic bodies the capsule walks into.").Min(0).Units("N"),
		sc::Bool("UseGravity", "SimpleMove applies the physics gravity."),
	});
}
