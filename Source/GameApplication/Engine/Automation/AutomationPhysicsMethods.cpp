// =======================================================================
//
// AutomationPhysicsMethods.cpp
//
// physics.* JSON-RPC メソッド (ISSUE-062)。Joint / Character Controller の状態を読む (読み取り専用)。
//
//   physics.joints      {scene?, id?}   PhysicsJointComponent ごとの状態
//       joints: [{id, index, scene, name, type, connected, created, broken, breakStep,
//                 force, forceMagnitude, torque, torqueMagnitude, anchor, connectedAnchor,
//                 distance, hingeAngleDeg, hingeVelocityDeg}]
//       created は PxJoint があるか (Playing かつ両方の Body がある)。Edit 中の anchor は Transform から計算する。
//   physics.characters  {scene?, id?}   CharacterControllerComponent ごとの状態
//       characters: [{id, index, scene, name, ready, grounded, flags: {sides, above, below},
//                     position, velocity, pushCount}]
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include <cmath>

#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Registry/componentRegistry.h"
#include "Registry/systemRegistry.h"
#include "Component/entityNameComponent.h"
#include "Component/transformComponent.h"
#include "Component/PhysicsJointComponent.h"
#include "Component/CharacterControllerComponent.h"
#include "System/Physic/physicSystem.h"

namespace automation {
namespace {

Json Vec3Json(const Vector3& value){ return Json::array({ value.x, value.y, value.z }); }

std::string NameOf(ComponentRegistry* components, Entity entity){
	const NameComponent* name = components ? components->GetComponent<NameComponent>(entity) : nullptr;
	return name ? name->name : std::string{};
}

struct Filter {
	std::string scene;
	bool hasId = false;
	std::uint64_t id = 0;
};

bool ReadFilter(const Json& params, Filter& filter, std::string& error){
	filter.scene = params.value("scene", "");
	if(params.contains("id")){
		if(!params["id"].is_number_integer()){
			error = "params.id must be an integer entity id (entity.query)";
			return false;
		}
		filter.hasId = true;
		filter.id = params["id"].get<std::uint64_t>();
	}
	return true;
}

constexpr float kRadToDeg = 57.29577951308232f;

} // namespace

const std::vector<std::string>& PhysicsMethodNames(){
	static const std::vector<std::string> names = { "physics.joints", "physics.characters" };
	return names;
}

std::optional<MethodResult> DispatchPhysicsMethod(SceneManager* scenes, const std::string& method, const Json& params){
	if(method.rfind("physics.", 0) != 0) return std::nullopt;
	if(!scenes) return MethodResult::AppError("scene manager unavailable");
	Filter filter;
	std::string error;
	if(!ReadFilter(params, filter, error)) return MethodResult::InvalidParams(error);

	if(method == "physics.joints"){
		Json joints = Json::array();
		PhysicSystem* physics = nullptr;
		for(const auto& [name, scene] : scenes->GetActiveScenes()){
			if(!scene) continue;
			SceneContext* context = scene->GetSceneContext();
			if(context && context->system) physics = context->system->GetSystem<PhysicSystem>();
			if(physics) break;
		}
		if(!physics) return MethodResult::AppError("PhysicSystem unavailable");

		std::vector<PhysicsJointState> states;
		physics->QueryJointStates(states);
		for(const PhysicsJointState& state : states){
			const std::string sceneName = [&](){
				for(const auto& [name, scene] : scenes->GetActiveScenes()){
					if(scene && scene->GetSceneContext() == state.context) return name;
				}
				return std::string{};
			}();
			if(!filter.scene.empty() && sceneName != filter.scene) continue;
			if(filter.hasId && state.entity.GetPackedValue() != filter.id) continue;
			joints.push_back(Json{
				{ "id", state.entity.GetPackedValue() },
				{ "index", state.entity.GetIndex() },
				{ "scene", sceneName },
				{ "name", NameOf(state.context ? state.context->component : nullptr, state.entity) },
				{ "type", PhysicsJointTypeName(state.type) },
				{ "connected", state.connectedEntity },
				{ "created", state.created },
				{ "broken", state.broken },
				{ "breakStep", state.breakStep },
				{ "force", Vec3Json(state.force) },
				{ "forceMagnitude", state.force.length() },
				{ "torque", Vec3Json(state.torque) },
				{ "torqueMagnitude", state.torque.length() },
				{ "anchor", Vec3Json(state.worldAnchor) },
				{ "connectedAnchor", Vec3Json(state.connectedWorldAnchor) },
				{ "distance", state.distance },
				{ "hingeAngleDeg", state.hingeAngle * kRadToDeg },
				{ "hingeVelocityDeg", state.hingeVelocity * kRadToDeg },
			});
		}
		return MethodResult::Ok(Json{ { "joints", joints } });
	}

	if(method == "physics.characters"){
		Json characters = Json::array();
		for(const auto& [sceneName, scene] : scenes->GetActiveScenes()){
			if(!scene || (!filter.scene.empty() && sceneName != filter.scene)) continue;
			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component) continue;
			ComponentRegistry* components = context->component;
			for(Entity entity : components->FindEntitiesWithComponent<CharacterControllerComponent>()){
				if(filter.hasId && entity.GetPackedValue() != filter.id) continue;
				const CharacterControllerComponent* character = components->GetComponent<CharacterControllerComponent>(entity);
				if(!character) continue;
				const TransformComponent* transform = components->GetComponent<TransformComponent>(entity);
				const uint8_t flags = character->GetCollisionFlags();
				characters.push_back(Json{
					{ "id", entity.GetPackedValue() },
					{ "index", entity.GetIndex() },
					{ "scene", sceneName },
					{ "name", NameOf(components, entity) },
					{ "ready", character->IsReady() },
					{ "grounded", character->IsGrounded() },
					{ "flags", Json{
						{ "sides", (flags & PhysicsCharacterCollision_Sides) != 0 },
						{ "above", (flags & PhysicsCharacterCollision_Above) != 0 },
						{ "below", (flags & PhysicsCharacterCollision_Below) != 0 } } },
					{ "position", transform ? Vec3Json(transform->position) : Json(nullptr) },
					{ "velocity", Vec3Json(character->GetVelocity()) },
					{ "pushCount", character->pushCount },
				});
			}
		}
		return MethodResult::Ok(Json{ { "characters", characters } });
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

} // namespace automation
