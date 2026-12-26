// =======================================================================
//
// AutomationMethods.cpp
//
// JSON-RPC メソッド本体。すべて Main Thread の Frame 境界で呼ばれる。
//
// Entity id は Scene ごとの EntityRegistry 上の値なので、応答には常に `scene` を付ける。
// id は (generation << 32 | index) の数値。entity.get / setTransform は `scene` 省略時に
// 全アクティブSceneから探す。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <psapi.h>

#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Registry/componentRegistry.h"
#include "Registry/entityRegistry.h"
#include "Component/entityNameComponent.h"
#include "Component/transformComponent.h"
#include "Runtime/TimeService/timeService.h"
#include "Platform/WindowSystem/windowSystem.h"
#include "Diagnostics/LaunchDiagnostics.h"
#include "Module/ModuleRegistry.h"
#include "Project/ProjectPaths.h"
#include "Backends/ImGui/imgui.h"
#include "Editor/editorService.h"
#include "Editor/Selection/MultiEdit.h"
#include "Editor/Selection/SelectionOperations.h"
#include "Editor/UI/ClipEditorPanel.h"
#include "Editor/UI/CommandPalette.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ScenePlacement.h"
#include "Editor/UI/SceneViewTools.h"
#include "Editor/UI/ViewWindow.h"

#pragma comment(lib, "psapi.lib")

namespace automation {

namespace {

// ---------------------------------------------------------------------
// core メソッドの登録 (ISSUE-098)。Handler は下の AutomationService::Impl::Dispatch / Capture。
// ---------------------------------------------------------------------
const MethodSpec kCoreMethods[] = {
	{ "engine.info",
	  "Engine version, project, active modules, window mode, play state, frame number, automation port and the method names.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"engineVersion": {"type": "string"},
		"hasProject": {"type": "boolean", "description": "false in legacy repo-root mode"},
		"projectName": {"type": "string"},
		"projectRoot": {"type": "string"},
		"engineRoot": {"type": "string"},
		"modules": {"type": "array", "items": {"type": "string"}, "description": "Booted engine modules in boot order"},
		"interactive": {"type": "boolean"},
		"hidden": {"type": "boolean", "description": "true when launched hidden (automated checks)"},
		"frame": {"type": "integer"},
		"playState": {"type": "string", "enum": ["playing", "paused", "stopped", "step", "unknown", "unavailable"]},
		"automationPort": {"type": "integer"},
		"processId": {"type": "integer"},
		"methods": {"type": "array", "items": {"type": "string"}}
	  }, "required": ["engineVersion", "hasProject", "projectName", "projectRoot", "engineRoot", "modules",
		"interactive", "hidden", "frame", "playState", "automationPort", "processId", "methods"]})json" },
	{ "engine.quit",
	  "Close the engine through the normal window-close path (the response is sent before it exits).",
	  nullptr,
	  R"json({"type": "object", "properties": {"quitting": {"type": "boolean", "const": true}}, "required": ["quitting"]})json",
	  R"json([{"code": -32000, "when": "the main window is unavailable"}])json" },
	{ "rpc.discover",
	  "Describe the automation methods: names, descriptions, params / result JSON Schemas and error codes.",
	  R"json({"properties": {
		"method": {"type": "string", "description": "Return only this method's descriptor"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"formatVersion": {"type": "integer"},
		"methods": {"type": "array", "items": {"type": "string"}, "description": "Method names (also in engine.info)"},
		"descriptors": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string"},
			"group": {"type": "string"},
			"description": {"type": "string"},
			"params": {"type": "object", "description": "JSON Schema of params (the engine validates requests against it)"},
			"result": {"type": "object", "description": "JSON Schema of the result"},
			"errors": {"type": "array", "items": {"type": "object", "properties": {
				"code": {"type": "integer"}, "when": {"type": "string"}}, "required": ["code", "when"]}}
		}, "required": ["name", "group", "description", "params", "result", "errors"]}},
		"errorCodes": {"type": "object", "additionalProperties": {"type": "string"}},
		"problems": {"type": "array", "items": {"type": "string"}, "description": "Schema registration problems; empty when healthy"}
	  }, "required": ["formatVersion", "methods", "descriptors", "errorCodes", "problems"]})json" },
	{ "scene.list",
	  "List the active scenes with their file paths and entity counts, and the play state.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"scenes": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string"}, "path": {"type": "string"}, "entityCount": {"type": "integer"}
		}, "required": ["name", "path", "entityCount"]}},
		"playState": {"$ref": "#/$defs/playState"},
		"backgroundLoadProgress": {"type": "number", "description": "0..1 while scene.load background is running; otherwise absent"}
	  }, "required": ["scenes", "playState"]})json" },
	{ "scene.load",
	  "Load a scene file. Replaces the open scenes unless additive. Requires the stopped play state. "
	  "With background, returns at once in any play state and switches when the scene is ready; poll scene.list. "
	  "Relative paths resolve against the project root, then the engine root.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Scene file path (absolute, or relative to the project / engine root)"},
		"additive": {"type": "boolean", "description": "Add to the open scenes instead of replacing them (default false)"},
		"background": {"type": "boolean", "description": "Read the file and its assets without stopping the current scene, then switch (default false)"}
	  }, "required": ["path"]})json",
	  R"json({"type": "object", "properties": {
		"name": {"type": "string"}, "path": {"type": "string"}, "entityCount": {"type": "integer"}, "background": {"type": "boolean"}
	  }, "required": ["name", "path"]})json",
	  R"json([{"code": -32000, "when": "not in the stopped state (call play.stop and wait for play.state 'stopped')"},
		{"code": -32000, "when": "the scene file does not exist or fails to load"}])json" },
	{ "play.start",
	  "Enter play mode (scripts, physics and animation run). The transition happens in the next Update; poll play.state until 'playing'.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"requested": {"type": "string", "enum": ["playing"]}, "changed": {"type": "boolean"}
	  }, "required": ["requested", "changed"]})json",
	  R"json([{"code": -32000, "when": "a play state transition is already pending"}])json" },
	{ "play.stop",
	  "Stop play mode; the scenes are restored to their pre-play state in the next Update. Poll play.state until 'stopped'.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"requested": {"type": "string", "enum": ["stopped"]}, "changed": {"type": "boolean"}
	  }, "required": ["requested", "changed"]})json",
	  R"json([{"code": -32000, "when": "a play state transition is already pending"}])json" },
	{ "play.state",
	  "Current play state, whether a transition is pending, the frame number and the total time (seconds).",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"state": {"$ref": "#/$defs/playState"},
		"transitioning": {"type": "boolean"},
		"frame": {"type": "integer"},
		"time": {"type": "number"}
	  }, "required": ["state", "transitioning", "frame", "time"]})json" },
	{ "entity.query",
	  "Find entities by exact name (or substring with contains=true) and/or by component name as written in scene files "
	  "(e.g. TransformComponent). Returns ids, scene, names and transforms, sorted by id within each scene.",
	  R"json({"properties": {
		"name": {"type": "string", "description": "Entity name to match"},
		"contains": {"type": "boolean", "description": "Match name as a substring (default false = exact)"},
		"component": {"type": "string", "description": "Only entities with this component (scene-file name)"},
		"scene": {"$ref": "#/$defs/sceneFilter"},
		"limit": {"type": "integer", "minimum": 1, "description": "Maximum results (default 200)"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"entities": {"type": "array", "items": {"$ref": "#/$defs/entitySummary"}},
		"truncated": {"type": "boolean", "description": "true when limit cut the list"}
	  }, "required": ["entities", "truncated"]})json",
	  R"json([{"code": -32000, "when": "unknown component name"}])json" },
	{ "entity.get",
	  "All components of one entity, serialized the same way as the scene file, plus its summary.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"scene": {"$ref": "#/$defs/sceneFilter", "description": "Scene of the entity; needed when the id exists in several scenes"}
	  }, "required": ["id"]})json",
	  R"json({"$ref": "#/$defs/entitySummary", "properties": {
		"components": {"type": "object", "description": "Component name -> fields as in the scene file", "additionalProperties": true}
	  }, "required": ["components"]})json",
	  R"json([{"code": -32000, "when": "the entity does not exist (destroyed, or the scene was reloaded) or the id is in several scenes"}])json" },
	{ "entity.setTransform",
	  "Set the local position / rotationEuler (radians) / scale of an entity. Not an undoable editor command. "
	  "A physics body may overwrite it on its next step while playing.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"scene": {"$ref": "#/$defs/sceneFilter"},
		"position": {"$ref": "#/$defs/vec3"},
		"rotationEuler": {"$ref": "#/$defs/vec3", "description": "[x, y, z] in radians"},
		"scale": {"$ref": "#/$defs/vec3"}
	  }, "required": ["id"]})json",
	  R"json({"$ref": "#/$defs/entitySummary"})json",
	  R"json([{"code": -32000, "when": "the entity does not exist or has no Transform"},
		{"code": -32602, "when": "a vector has a non-finite value"}])json" },
	{ "capture.view",
	  "Write a PNG of a view at the end of this frame: player (scene camera, after post effects), editor (editor camera) "
	  "or final (whole window). In edit mode the player view refreshes about once per second; retry if it has no output yet.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Absolute output path ending with .png"},
		"view": {"type": "string", "enum": ["player", "editor", "final"], "description": "Default player"}
	  }, "required": ["path"]})json",
	  R"json({"type": "object", "properties": {
		"path": {"type": "string"}, "view": {"type": "string"},
		"summary": {"type": "string", "description": "Size and format of the image"},
		"frame": {"type": "integer"}
	  }, "required": ["path", "view", "summary", "frame"]})json",
	  R"json([{"code": -32602, "when": "path is not absolute or does not end with .png"},
		{"code": -32000, "when": "the view has no output this frame, or the graphics device is unavailable"}])json" },
	{ "log.tail",
	  "Engine log entries after sequence number since (0 = from the start of the 4000-entry buffer). "
	  "Pass the returned last as the next since.",
	  R"json({"properties": {
		"since": {"type": "integer", "minimum": 0, "description": "Return entries with seq > since (default 0)"},
		"minLevel": {"type": "integer", "minimum": 0, "maximum": 5, "description": "0 trace, 1 debug, 2 info (default), 3 warning, 4 error, 5 critical"},
		"limit": {"type": "integer", "minimum": 1, "description": "Newest entries to return at most (default 200)"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"entries": {"type": "array", "items": {"type": "object", "properties": {
			"seq": {"type": "integer"},
			"level": {"type": "string", "enum": ["trace", "debug", "info", "warning", "error", "critical"]},
			"function": {"type": "string"},
			"message": {"type": "string"},
			"timeMs": {"type": "integer", "description": "Unix time in milliseconds"}
		}, "required": ["seq", "level", "function", "message", "timeMs"]}},
		"last": {"type": "integer", "description": "Newest sequence number in the buffer"}
	  }, "required": ["entries", "last"]})json",
	  R"json([{"code": -32000, "when": "the log sink is unavailable"}])json" },
	{ "perf.snapshot",
	  "FPS, CPU frame-time breakdown (ms) and process memory (MB).",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"frame": {"type": "integer"},
		"fps": {"type": "number"},
		"fixedUpdateFps": {"type": "number"},
		"deltaTime": {"type": "number"},
		"totalTime": {"type": "number"},
		"cpuMs": {"type": "object", "properties": {
			"update": {"type": "number"}, "framePacingWait": {"type": "number"}, "renderSchedule": {"type": "number"},
			"editorUIBuild": {"type": "number"}, "imguiRender": {"type": "number"}, "present": {"type": "number"},
			"total": {"type": "number"}
		}, "required": ["update", "framePacingWait", "renderSchedule", "editorUIBuild", "imguiRender", "present", "total"]},
		"memoryMB": {"type": "object", "properties": {
			"workingSet": {"type": "number"}, "privateBytes": {"type": "number"}, "peakWorkingSet": {"type": "number"}
		}, "required": ["workingSet", "privateBytes", "peakWorkingSet"]}
	  }, "required": ["frame"]})json" },
};

const MethodGroupRegistration kCoreGroup({ "core", 0, kCoreMethods, nullptr });

const char* StateName(SceneManagerState state){
	switch(state){
	case SceneManagerState::Playing: return "playing";
	case SceneManagerState::Paused:  return "paused";
	case SceneManagerState::Stopped: return "stopped";
	case SceneManagerState::Step:    return "step";
	}
	return "unknown";
}

std::string PathToUtf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::filesystem::path Utf8ToPath(const std::string& text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

Json Vec3(const Vector3& value){ return Json::array({ value.x, value.y, value.z }); }

bool ReadVec3(const Json& node, Vector3& out){
	if(!node.is_array() || node.size() != 3) return false;
	for(const Json& item : node) if(!item.is_number()) return false;
	out = Vector3(node[0].get<float>(), node[1].get<float>(), node[2].get<float>());
	return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

// YAML (Componentのencode結果) → JSON。スカラーは bool / 数値 / 文字列へ推定する。
Json YamlToJson(const YAML::Node& node){
	switch(node.Type()){
	case YAML::NodeType::Sequence: {
		Json array = Json::array();
		for(const YAML::Node& item : node) array.push_back(YamlToJson(item));
		return array;
	}
	case YAML::NodeType::Map: {
		Json object = Json::object();
		for(auto iterator = node.begin(); iterator != node.end(); ++iterator){
			object[iterator->first.as<std::string>()] = YamlToJson(iterator->second);
		}
		return object;
	}
	case YAML::NodeType::Scalar: {
		const std::string text = node.Scalar();
		if(node.Tag() != "!" ){ // 引用符付きでなければ型を推定
			if(text == "true") return true;
			if(text == "false") return false;
			if(!text.empty()){
				char* end = nullptr;
				const double value = std::strtod(text.c_str(), &end);
				if(end && *end == '\0' && std::isfinite(value)) return value;
			}
		}
		return text;
	}
	default:
		return nullptr;
	}
}

std::uint64_t PackedId(Entity entity){ return entity.GetPackedValue(); }

Entity UnpackId(std::uint64_t value){
	return Entity(static_cast<uint32_t>(value & 0xffffffffu), static_cast<uint32_t>(value >> 32));
}

struct EntityRef {
	std::shared_ptr<Scene> scene;
	Entity entity;
	EntityRegistry* entities = nullptr;
	ComponentRegistry* components = nullptr;
};

std::string EntityName(ComponentRegistry* components, Entity entity){
	const NameComponent* name = components ? components->GetComponent<NameComponent>(entity) : nullptr;
	return name ? name->name : std::string{};
}

Json TransformJson(ComponentRegistry* components, Entity entity){
	TransformComponent* transform = components ? components->GetComponent<TransformComponent>(entity) : nullptr;
	if(!transform) return nullptr;
	return Json{
		{ "position", Vec3(transform->position) },
		{ "rotationEuler", Vec3(transform->GetRotationEuler()) },
		{ "scale", Vec3(transform->scale) },
		{ "worldPosition", Vec3(transform->GetWorldPosition(components)) },
	};
}

Json EntitySummary(const EntityRef& ref){
	return Json{
		{ "id", PackedId(ref.entity) },
		{ "index", ref.entity.GetIndex() },
		{ "scene", ref.scene ? ref.scene->SceneName : std::string{} },
		{ "name", EntityName(ref.components, ref.entity) },
		{ "transform", TransformJson(ref.components, ref.entity) },
	};
}

// `params.id` (+ 任意の `params.scene`) から Entity を探す。
std::optional<EntityRef> FindEntity(SceneManager* scenes, const Json& params, std::string* error){
	if(!params.contains("id") || !params["id"].is_number_integer()){
		*error = "params.id (integer entity id from entity.query) is required";
		return std::nullopt;
	}
	const Entity entity = UnpackId(params["id"].get<std::uint64_t>());
	const std::string sceneFilter = params.value("scene", "");
	std::optional<EntityRef> found;
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(!scene || (!sceneFilter.empty() && name != sceneFilter)) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->entity || !context->component) continue;
		if(!context->entity->IsAlive(entity)) continue;
		if(found){
			*error = "entity id exists in several scenes; pass params.scene";
			return std::nullopt;
		}
		found = EntityRef{ scene, entity, context->entity, context->component };
	}
	if(!found) *error = "entity not found (it may have been destroyed, or the scene was reloaded)";
	return found;
}

std::filesystem::path ResolveScenePath(const std::string& requested, std::string* error){
	const std::filesystem::path given = Utf8ToPath(requested);
	std::error_code ec;
	std::vector<std::filesystem::path> candidates;
	if(given.is_absolute()) candidates.push_back(given);
	else{
		candidates.push_back(project::ResolveProjectPath(requested));
		candidates.push_back(project::ResolveEnginePath(requested));
	}
	for(const auto& candidate : candidates){
		if(std::filesystem::is_regular_file(candidate, ec)) return candidate;
	}
	*error = "scene file not found: " + requested;
	return {};
}

// ---------------------------------------------------------------------
// editor.* (ISSUE-055): 選択集合・シーンビュー設定・一括編集・Undo
// ---------------------------------------------------------------------

std::string SceneNameOf(SceneManager* scenes, const SceneContext* context){
	if(!context) return {};
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(scene && scene->GetSceneContext() == context) return name;
	}
	return {};
}

Json SelectionJson(SceneManager* scenes, EditorService* editor){
	EditorSelection& selection = editor->selection;
	selection.Prune();
	Json ids = Json::array();
	Json entities = Json::array();
	SceneContext* context = selection.Context();
	const std::string sceneName = SceneNameOf(scenes, context);
	std::shared_ptr<Scene> scene;
	for(const auto& [name, candidate] : scenes->GetActiveScenes()){
		if(candidate && candidate->GetSceneContext() == context) scene = candidate;
	}
	for(Entity entity : selection.Entities()){
		ids.push_back(PackedId(entity));
		if(context) entities.push_back(EntitySummary(EntityRef{ scene, entity, context->entity, context->component }));
	}
	return Json{
		{ "scene", sceneName },
		{ "count", selection.Count() },
		{ "active", selection.Active() ? Json(PackedId(selection.Active())) : Json(nullptr) },
		{ "ids", ids },
		{ "entities", entities },
	};
}

// params.ids を 1 つの Scene の Entity 一覧にする。
bool ResolveIds(SceneManager* scenes, const Json& params, SceneContext** context, std::vector<Entity>* entities, std::string* error){
	*context = nullptr;
	entities->clear();
	const Json ids = params.value("ids", Json::array());
	if(!ids.is_array()){
		*error = "params.ids must be an array of entity ids";
		return false;
	}
	const std::string sceneFilter = params.value("scene", "");
	for(const Json& item : ids){
		if(!item.is_number_integer()){
			*error = "params.ids must contain integer entity ids";
			return false;
		}
		const Entity entity = UnpackId(item.get<std::uint64_t>());
		SceneContext* found = nullptr;
		for(const auto& [name, scene] : scenes->GetActiveScenes()){
			if(!scene || (!sceneFilter.empty() && name != sceneFilter)) continue;
			SceneContext* candidate = scene->GetSceneContext();
			if(candidate && candidate->entity && candidate->entity->IsAlive(entity)){
				found = candidate;
				break;
			}
		}
		if(!found){
			*error = "entity " + std::to_string(item.get<std::uint64_t>()) + " not found";
			return false;
		}
		if(*context && *context != found){
			*error = "all ids must belong to one scene (selection is per scene)";
			return false;
		}
		*context = found;
		entities->push_back(entity);
	}
	return true;
}

Json SceneViewJson(const SceneViewTools::Settings& settings){
	return Json{
		{ "operation", SceneViewTools::OperationName(settings.operation) },
		{ "space", SceneViewTools::SpaceName(settings.space) },
		{ "pivot", SceneViewTools::PivotName(settings.pivot) },
		{ "snapEnabled", settings.snapEnabled },
		{ "translateSnap", settings.translateSnap },
		{ "rotateSnap", settings.rotateSnap },
		{ "scaleSnap", settings.scaleSnap },
		{ "showGrid", settings.showGrid },
		{ "gridSpacing", settings.gridSpacing },
	};
}

Json CameraJson(const ViewWindow* view){
	return Json{
		{ "position", Vec3(view->m_EditorCameraPosition) },
		{ "rotationEuler", Vec3(view->m_editorCameraRotation) },
	};
}

// "a.b[0].c" → PathElement 列
bool ParseYamlPath(const std::string& text, MultiEdit::YamlPath* path){
	path->clear();
	std::string key;
	for(std::size_t index = 0; index < text.size(); ++index){
		const char character = text[index];
		if(character == '.'){
			if(!key.empty()) path->push_back({ key, -1 });
			key.clear();
		} else if(character == '['){
			if(!key.empty()) path->push_back({ key, -1 });
			key.clear();
			const std::size_t close = text.find(']', index);
			if(close == std::string::npos) return false;
			const std::string number = text.substr(index + 1, close - index - 1);
			char* end = nullptr;
			const long value = std::strtol(number.c_str(), &end, 10);
			if(number.empty() || !end || *end != '\0' || value < 0) return false;
			path->push_back({ std::string{}, static_cast<int>(value) });
			index = close;
		} else{
			key += character;
		}
	}
	if(!key.empty()) path->push_back({ key, -1 });
	return !path->empty();
}

std::string JsonToScalar(const Json& value){
	if(value.is_boolean()) return value.get<bool>() ? "true" : "false";
	if(value.is_number_integer()) return std::to_string(value.get<long long>());
	if(value.is_number()){
		char buffer[64]{};
		std::snprintf(buffer, sizeof(buffer), "%.9g", value.get<double>());
		return buffer;
	}
	if(value.is_string()) return value.get<std::string>();
	return value.dump();
}

// ---------------------------------------------------------------------
// editor.* の登録 (ISSUE-055 / ISSUE-098)。Handler は下の DispatchEditor。
// ---------------------------------------------------------------------
constexpr const char* kEditorDefs = R"json({
	"selection": {
		"type": "object",
		"description": "The editor selection (it always belongs to one scene)",
		"properties": {
			"scene": {"type": "string", "description": "Scene of the selection; empty when nothing is selected"},
			"count": {"type": "integer"},
			"active": {"type": ["integer", "null"], "description": "Active (last clicked) entity id"},
			"ids": {"type": "array", "items": {"type": "integer"}},
			"entities": {"type": "array", "items": {"$ref": "#/$defs/entitySummary"}}
		},
		"required": ["scene", "count", "active", "ids", "entities"]
	},
	"sceneViewSettings": {
		"type": "object",
		"properties": {
			"operation": {"type": "string", "enum": ["universal", "translate", "rotate", "scale"]},
			"space": {"type": "string", "enum": ["local", "global"]},
			"pivot": {"type": "string", "enum": ["pivot", "center"]},
			"snapEnabled": {"type": "boolean"},
			"translateSnap": {"type": "number", "description": "Move step (m)"},
			"rotateSnap": {"type": "number", "description": "Rotation step (degrees)"},
			"scaleSnap": {"type": "number", "description": "Scale step"},
			"showGrid": {"type": "boolean"},
			"gridSpacing": {"type": "number"}
		},
		"required": ["operation", "space", "pivot", "snapEnabled", "translateSnap", "rotateSnap", "scaleSnap", "showGrid", "gridSpacing"]
	},
	"editorCamera": {
		"type": "object",
		"properties": {
			"position": {"$ref": "#/$defs/vec3"},
			"rotationEuler": {"$ref": "#/$defs/vec3", "description": "[pitch, yaw, roll] in radians"}
		},
		"required": ["position", "rotationEuler"]
	},
	"positiveNumber": {"type": "number", "exclusiveMinimum": 0}
})json";

#define EDITOR_UNAVAILABLE_ERRORS R"json([{"code": -32000, "when": "the editor or its View window is unavailable (player builds)"}])json"

const MethodSpec kEditorMethods[] = {
	{ "editor.selection.get", "The current editor selection.",
	  nullptr, R"json({"$ref": "#/$defs/selection"})json", EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.selection.set",
	  "Change the editor selection. mode: replace (default), add, toggle, remove, or clear (ids ignored). "
	  "All ids must belong to one scene.",
	  R"json({"properties": {
		"mode": {"type": "string", "enum": ["replace", "add", "toggle", "remove", "clear"]},
		"ids": {"type": "array", "items": {"$ref": "#/$defs/entityId"}, "description": "Entity ids (default [])"},
		"scene": {"$ref": "#/$defs/sceneFilter"},
		"active": {"$ref": "#/$defs/entityId", "description": "Entity to make active (replace / add)"}
	  }})json",
	  R"json({"$ref": "#/$defs/selection"})json",
	  R"json([{"code": -32602, "when": "an id is not found or the ids span several scenes"},
		{"code": -32000, "when": "the editor is unavailable"}])json" },
	{ "editor.selection.delete", "Delete the selected entities (and their children) as one undoable command.",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {"deleted": {"type": "integer"}}, "required": ["deleted"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.selection.duplicate", "Duplicate the selected entities as one undoable command; the copies become the selection.",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {"duplicated": {"type": "integer"}}, "required": ["duplicated"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.selection.parent",
	  "Parent the selected top-level entities to parent (omit to move them to the scene root), as one undoable command. "
	  "An entity is never parented under itself or its descendants.",
	  R"json({"properties": {
		"parent": {"$ref": "#/$defs/entityId", "description": "New parent in the selection's scene; omit for the root"}
	  }})json",
	  R"json({"$ref": "#/$defs/selection", "properties": {"changed": {"type": "integer"}}, "required": ["changed"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.sceneView.get", "Scene view gizmo and snap settings.",
	  nullptr, R"json({"$ref": "#/$defs/sceneViewSettings"})json", EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.sceneView.set",
	  "Change scene view gizmo and snap settings; omitted fields keep their values. Returns the new settings.",
	  R"json({"properties": {
		"operation": {"type": "string", "enum": ["universal", "translate", "move", "rotate", "scale"], "description": "move = translate"},
		"space": {"type": "string", "enum": ["local", "global", "world"], "description": "world = global"},
		"pivot": {"type": "string", "enum": ["pivot", "center"]},
		"snapEnabled": {"type": "boolean"},
		"translateSnap": {"$ref": "#/$defs/positiveNumber", "description": "Move step (m)"},
		"rotateSnap": {"$ref": "#/$defs/positiveNumber", "description": "Rotation step (degrees)"},
		"scaleSnap": {"$ref": "#/$defs/positiveNumber"},
		"showGrid": {"type": "boolean"},
		"gridSpacing": {"$ref": "#/$defs/positiveNumber"}
	  }})json",
	  R"json({"$ref": "#/$defs/sceneViewSettings"})json", EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.transformSelection",
	  "Move / rotate / scale the selection like the gizmo (space and pivot from the scene view settings), as one undoable command.",
	  R"json({"properties": {
		"translation": {"$ref": "#/$defs/vec3", "description": "Move delta (default [0, 0, 0])"},
		"rotationDegrees": {"$ref": "#/$defs/vec3", "description": "Rotation delta in degrees (default [0, 0, 0])"},
		"scale": {"$ref": "#/$defs/vec3", "description": "Scale factor (default [1, 1, 1])"},
		"snap": {"type": "boolean", "description": "Apply the snap steps (default: the snapEnabled setting, like holding Ctrl)"}
	  }})json",
	  R"json({"$ref": "#/$defs/selection", "properties": {
		"snap": {"type": "boolean"},
		"undo": {"type": "string", "description": "Undo description of the command"}
	  }, "required": ["snap", "undo"]})json",
	  R"json([{"code": -32000, "when": "nothing is selected, the selection has no Transform, or the editor is unavailable"}])json" },
	{ "editor.placeAsset",
	  "Place an asset like dropping it on the Editor View, as one undoable command. A model or prefab becomes a new entity whose bottom "
	  "rests on position; a texture or .matgraph is assigned to the entity target. The entity becomes the selection.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Asset path, e.g. Asset/Model/Basic/block.obj"},
		"position": {"$ref": "#/$defs/vec3", "description": "Point on the surface (default [0, 0, 0])"},
		"normal": {"$ref": "#/$defs/vec3", "description": "Surface direction; the asset is tilted to it when given (default up)"},
		"grid": {"$ref": "#/$defs/positiveNumber", "description": "Round x and z to this step"},
		"target": {"$ref": "#/$defs/entityId", "description": "Entity to change (texture / .matgraph)"},
		"scene": {"$ref": "#/$defs/sceneFilter", "description": "Scene to place in (default: the selection's scene, else any active one)"}
	  }, "required": ["path"]})json",
	  R"json({"$ref": "#/$defs/selection", "properties": {"undo": {"type": "string"}}, "required": ["undo"]})json",
	  R"json([{"code": -32000, "when": "the asset cannot be placed or read, or the play state is not stopped"},
		{"code": -32602, "when": "a vector is malformed or the target / scene is not found"}])json" },
	{ "editor.openAsset",
	  "Open an asset in its own editor (scene, prefab, input actions, animator, clip, material graph), like clicking it in the Assets Browser. "
	  "A motion (.glb, .fbx) with asClip starts a new .clip made from it in the Clip Editor.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1},
		"asClip": {"type": "boolean"}
	  }, "required": ["path"]})json",
	  R"json({"type": "object", "properties": {"opened": {"type": "boolean", "description": "false: the asset has no editor and was only shown in the Assets Browser"}}, "required": ["opened"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.snapToGround",
	  "Move each selected entity up or down so its bounds rest on the collider below it (the End key), as one undoable command.",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {"moved": {"type": "integer"}}, "required": ["moved"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.component.copy", "Copy the values of a component of the active entity (Inspector > Copy Component).",
	  R"json({"properties": {"component": {"type": "string", "minLength": 1}}, "required": ["component"]})json",
	  R"json({"type": "object", "properties": {"copied": {"type": "boolean"}}, "required": ["copied"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.component.paste",
	  "Paste the copied component into every selected entity as one undoable command; entities without the component get it added.",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {"changed": {"type": "integer"}}, "required": ["changed"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.component.reset",
	  "Return a component of every selected entity to its default values as one undoable command.",
	  R"json({"properties": {"component": {"type": "string", "minLength": 1}}, "required": ["component"]})json",
	  R"json({"$ref": "#/$defs/selection", "properties": {"changed": {"type": "integer"}}, "required": ["changed"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.frameSelected",
	  "Move the editor camera so the selection fills the view (rotation kept), like the F key.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"framed": {"type": "boolean"},
		"camera": {"$ref": "#/$defs/editorCamera"},
		"center": {"$ref": "#/$defs/vec3", "description": "Selection bounds center (when it has bounds)"},
		"radius": {"type": "number"},
		"distance": {"type": "number", "description": "Camera distance from center"}
	  }, "required": ["framed", "camera"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.camera.get", "Editor camera position and rotation.",
	  nullptr, R"json({"$ref": "#/$defs/editorCamera"})json", EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.camera.set", "Set the editor camera position and / or rotation (radians).",
	  R"json({"properties": {
		"position": {"$ref": "#/$defs/vec3"},
		"rotationEuler": {"$ref": "#/$defs/vec3", "description": "[pitch, yaw, roll] in radians"}
	  }})json",
	  R"json({"$ref": "#/$defs/editorCamera"})json", EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.inspector.common", "Component names that every selected entity has (what the multi-object Inspector shows).",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"components": {"type": "array", "items": {"type": "string"}},
		"count": {"type": "integer", "description": "Selected entity count"}
	  }, "required": ["components", "count"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.inspector.values",
	  "Read one field of a component on every selected entity, as scene-file scalars.",
	  R"json({"properties": {
		"component": {"type": "string", "minLength": 1, "description": "Component name, e.g. TransformComponent"},
		"path": {"type": "string", "minLength": 1, "description": "Field path in the scene-file form, e.g. Position.x or colliders[0].radius"}
	  }, "required": ["component", "path"]})json",
	  R"json({"type": "object", "properties": {
		"values": {"type": "array", "items": {"type": "string"}, "description": "One value per selected entity"},
		"mixed": {"type": "boolean", "description": "true when the values differ"}
	  }, "required": ["values", "mixed"]})json",
	  R"json([{"code": -32602, "when": "path cannot be parsed"}, {"code": -32000, "when": "the editor is unavailable"}])json" },
	{ "editor.inspector.set",
	  "Set one field on every selected entity as one undoable command (the multi-object Inspector path). "
	  "TransformComponent with field (Position / Rotation in degrees / Scale) and optional axis uses the Transform row; "
	  "otherwise path addresses a scene-file field and value is written as its scalar.",
	  R"json({"properties": {
		"component": {"type": "string", "minLength": 1},
		"value": {"type": ["number", "string", "boolean"], "description": "New value (a number for field)"},
		"field": {"type": "string", "enum": ["Position", "Rotation", "Scale"], "description": "TransformComponent only"},
		"axis": {"type": "integer", "minimum": -1, "maximum": 2, "description": "0 x, 1 y, 2 z, -1 all axes (default)"},
		"path": {"type": "string", "description": "Field path when field is not used, e.g. Mass or colliders[0].radius"}
	  }, "required": ["component", "value"]})json",
	  R"json({"$ref": "#/$defs/selection", "properties": {
		"changed": {"type": "integer", "description": "Entities changed"},
		"undo": {"type": "string"}
	  }, "required": ["changed", "undo"]})json",
	  R"json([{"code": -32602, "when": "neither a valid field nor path is given, or field is used with a non-number value"},
		{"code": -32000, "when": "the editor is unavailable"}])json" },
	{ "editor.mouse",
	  "Move the mouse over the editor UI and optionally press / release a button or turn the wheel, as a person would. "
	  "Works in a hidden window; coordinates match capture.view 'final'. The UI reacts from the next frame, so press and release in separate calls.",
	  R"json({"properties": {
		"x": {"type": "number", "description": "Pixels from the left of the window"},
		"y": {"type": "number", "description": "Pixels from the top of the window"},
		"button": {"type": "string", "enum": ["left", "right", "middle"], "description": "Default left; used with down"},
		"down": {"type": "boolean", "description": "true = press, false = release; omit to leave the buttons as they are"},
		"wheel": {"type": "number", "description": "Notches; positive = up"},
		"text": {"type": "string", "description": "Typed into the active text field"}
	  }, "required": ["x", "y"]})json",
	  R"json({"type": "object", "properties": {
		"wantCapture": {"type": "boolean", "description": "The mouse was over an editor window in the last frame"}
	  }, "required": ["wantCapture"]})json",
	  R"json([{"code": -32000, "when": "the editor is unavailable"}])json" },
	{ "editor.key",
	  "Tap a key in the editor UI, optionally with modifiers (menu shortcuts such as Ctrl+S). Works in a hidden window; the UI reacts from the next frame.",
	  R"json({"properties": {
		"key": {"type": "string", "minLength": 1, "description": "Dear ImGui key name, e.g. S, Delete, Escape, F3, Enter"},
		"ctrl": {"type": "boolean"}, "shift": {"type": "boolean"}, "alt": {"type": "boolean"}
	  }, "required": ["key"]})json",
	  R"json({"type": "object", "properties": {"key": {"type": "string"}}, "required": ["key"]})json",
	  R"json([{"code": -32602, "when": "the key name is unknown"}, {"code": -32000, "when": "the editor is unavailable"}])json" },
	{ "editor.undo", "Undo the last editor command (if any).",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {
		"undone": {"type": "boolean"}, "description": {"type": "string", "description": "The command that was (or would be) undone"}
	  }, "required": ["undone", "description"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
	{ "editor.redo", "Redo the last undone editor command (if any).",
	  nullptr,
	  R"json({"$ref": "#/$defs/selection", "properties": {
		"redone": {"type": "boolean"}, "description": {"type": "string"}
	  }, "required": ["redone", "description"]})json",
	  EDITOR_UNAVAILABLE_ERRORS },
};

#undef EDITOR_UNAVAILABLE_ERRORS

MethodResult DispatchEditor(SceneManager* scenes, const std::string& method, const Json& params){
	SceneManagerContext* managerContext = scenes->GetContext();
	EditorService* editor = managerContext ? managerContext->editor : nullptr;
	if(!editor) return MethodResult::AppError("the editor is not available in this build");
	ViewWindow* view = editor->GetUI<ViewWindow>();
	EditorSelection& selection = editor->selection;

	if(method == "editor.selection.get"){
		return MethodResult::Ok(SelectionJson(scenes, editor));
	}

	if(method == "editor.selection.set"){
		const std::string mode = params.value("mode", "replace");
		if(mode == "clear"){
			selection.Clear();
			return MethodResult::Ok(SelectionJson(scenes, editor));
		}
		SceneContext* context = nullptr;
		std::vector<Entity> entities;
		std::string error;
		if(!ResolveIds(scenes, params, &context, &entities, &error)) return MethodResult::InvalidParams(error);
		Entity active{};
		if(params.contains("active") && params["active"].is_number_integer()){
			active = UnpackId(params["active"].get<std::uint64_t>());
		}
		if(mode == "replace" || mode == "add"){
			if(context) selection.SetMany(context, entities, mode == "add", active);
			else if(mode == "replace") selection.Clear();
		} else if(mode == "toggle"){
			for(Entity entity : entities) selection.Toggle(context, entity);
		} else if(mode == "remove"){
			for(Entity entity : entities) selection.Remove(context, entity);
		} else{
			return MethodResult::InvalidParams("mode must be replace | add | toggle | remove | clear");
		}
		return MethodResult::Ok(SelectionJson(scenes, editor));
	}

	if(method == "editor.selection.delete"){
		const std::size_t count = SelectionOperations::DeleteSelection(editor);
		Json result = SelectionJson(scenes, editor);
		result["deleted"] = count;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.selection.duplicate"){
		const std::size_t count = SelectionOperations::DuplicateSelection(editor);
		Json result = SelectionJson(scenes, editor);
		result["duplicated"] = count;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.selection.parent"){
		Entity parent{};
		if(params.contains("parent") && params["parent"].is_number_integer()){
			parent = UnpackId(params["parent"].get<std::uint64_t>());
		}
		const std::size_t count = SelectionOperations::ParentSelection(editor, parent);
		Json result = SelectionJson(scenes, editor);
		result["changed"] = count;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.sceneView.get"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		return MethodResult::Ok(SceneViewJson(view->sceneView));
	}

	if(method == "editor.sceneView.set"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		SceneViewTools::Settings& settings = view->sceneView;
		if(params.contains("operation") && !SceneViewTools::ParseOperation(params.value("operation", "").c_str(), &settings.operation)){
			return MethodResult::InvalidParams("operation must be universal | translate | rotate | scale");
		}
		if(params.contains("space") && !SceneViewTools::ParseSpace(params.value("space", "").c_str(), &settings.space)){
			return MethodResult::InvalidParams("space must be local | global");
		}
		if(params.contains("pivot") && !SceneViewTools::ParsePivot(params.value("pivot", "").c_str(), &settings.pivot)){
			return MethodResult::InvalidParams("pivot must be pivot | center");
		}
		auto readPositive = [&params](const char* key, float* target){
			if(!params.contains(key)) return true;
			if(!params[key].is_number()) return false;
			const float value = params[key].get<float>();
			if(!(value > 0.0f) || !std::isfinite(value)) return false;
			*target = value;
			return true;
		};
		if(!readPositive("translateSnap", &settings.translateSnap) ||
		   !readPositive("rotateSnap", &settings.rotateSnap) ||
		   !readPositive("scaleSnap", &settings.scaleSnap) ||
		   !readPositive("gridSpacing", &settings.gridSpacing)){
			return MethodResult::InvalidParams("snap values and gridSpacing must be positive numbers");
		}
		if(params.contains("snapEnabled")) settings.snapEnabled = params.value("snapEnabled", settings.snapEnabled);
		if(params.contains("showGrid")) settings.showGrid = params.value("showGrid", settings.showGrid);
		return MethodResult::Ok(SceneViewJson(settings));
	}

	if(method == "editor.transformSelection"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		Vector3 translation(0.0f, 0.0f, 0.0f), rotation(0.0f, 0.0f, 0.0f), scale(1.0f, 1.0f, 1.0f);
		if(params.contains("translation") && !ReadVec3(params["translation"], translation)) return MethodResult::InvalidParams("translation must be [x, y, z]");
		if(params.contains("rotationDegrees") && !ReadVec3(params["rotationDegrees"], rotation)) return MethodResult::InvalidParams("rotationDegrees must be [x, y, z]");
		if(params.contains("scale") && !ReadVec3(params["scale"], scale)) return MethodResult::InvalidParams("scale must be [x, y, z]");
		// snap 省略時はギズモと同じ規則 (設定の snapEnabled)。Ctrl を押した操作の代わりに snap: true を渡す。
		const bool snap = params.value("snap", view->sceneView.snapEnabled);
		if(!SceneViewTools::ApplyDelta(editor, view->sceneView, translation, rotation, scale, snap)){
			return MethodResult::AppError("nothing selected (or the selection has no Transform)");
		}
		Json result = SelectionJson(scenes, editor);
		result["snap"] = snap;
		result["undo"] = editor->commandManager.PeekUndoDescription();
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.placeAsset"){
		ScenePlacement::Surface surface;
		if(params.contains("position") && !ReadVec3(params["position"], surface.position)) return MethodResult::InvalidParams("position must be [x, y, z]");
		const bool align = params.contains("normal");
		if(align && (!ReadVec3(params["normal"], surface.normal) || surface.normal.length() < 1.0e-4f)) return MethodResult::InvalidParams("normal must be a non-zero [x, y, z]");
		if(params.contains("target")){
			Json ids{ { "ids", Json::array({ params["target"] }) } };
			if(params.contains("scene")) ids["scene"] = params["scene"];
			std::vector<Entity> entities;
			std::string error;
			if(!ResolveIds(scenes, ids, &surface.context, &entities, &error)) return MethodResult::InvalidParams(error);
			surface.entity = entities.front();
		} else if(params.contains("scene")){
			const auto& active = scenes->GetActiveScenes();
			const auto found = active.find(params["scene"].get<std::string>());
			if(found == active.end() || !found->second) return MethodResult::InvalidParams("scene is not active");
			surface.context = found->second->GetSceneContext();
		} else if(MenuBar* menu = editor->GetUI<MenuBar>()) surface.context = menu->PasteTarget();
		std::string error;
		if(!ScenePlacement::Place(editor, params["path"].get<std::string>(), surface, align, params.value("grid", 0.0f), &error)) return MethodResult::AppError(error);
		Json result = SelectionJson(scenes, editor);
		result["undo"] = editor->commandManager.PeekUndoDescription();
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.openAsset"){
		const std::string path = params["path"].get<std::string>();
		if(params.value("asClip", false)){
			ClipEditorPanel::Open(path);
			return MethodResult::Ok(Json{ { "opened", true } });
		}
		CommandPalette* palette = editor->GetUI<CommandPalette>();
		if(!palette) return MethodResult::AppError("the editor is unavailable");
		return MethodResult::Ok(Json{ { "opened", palette->OpenAsset(path) } });
	}

	if(method == "editor.snapToGround"){
		const std::size_t moved = SceneViewTools::SnapSelectionToGround(editor);
		Json result = SelectionJson(scenes, editor);
		result["moved"] = moved;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.component.copy"){
		return MethodResult::Ok(Json{ { "copied", SelectionOperations::CopyComponent(selection.Context(), selection.Active(), params["component"].get<std::string>()) } });
	}

	if(method == "editor.component.paste" || method == "editor.component.reset"){
		const std::size_t changed = method == "editor.component.paste"
			? SelectionOperations::PasteComponent(editor)
			: SelectionOperations::ResetComponent(editor, params["component"].get<std::string>());
		Json result = SelectionJson(scenes, editor);
		result["changed"] = changed;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.frameSelected"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		Vector3 center;
		float radius = 0.0f;
		const bool hasBounds = SceneViewTools::ComputeSelectionBounds(editor, &center, &radius);
		const bool framed = view->FrameSelected();
		Json result{ { "framed", framed }, { "camera", CameraJson(view) } };
		if(hasBounds){
			result["center"] = Vec3(center);
			result["radius"] = radius;
			result["distance"] = (view->m_EditorCameraPosition - center).length();
		}
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.camera.get"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		return MethodResult::Ok(CameraJson(view));
	}

	if(method == "editor.camera.set"){
		if(!view) return MethodResult::AppError("Editor View is unavailable");
		Vector3 position = view->m_EditorCameraPosition, rotation = view->m_editorCameraRotation;
		if(params.contains("position") && !ReadVec3(params["position"], position)) return MethodResult::InvalidParams("position must be [x, y, z]");
		if(params.contains("rotationEuler") && !ReadVec3(params["rotationEuler"], rotation)) return MethodResult::InvalidParams("rotationEuler must be [x, y, z] (radians)");
		view->m_EditorCameraPosition = position;
		view->m_editorCameraRotation = rotation;
		return MethodResult::Ok(CameraJson(view));
	}

	if(method == "editor.inspector.common"){
		Json names = Json::array();
		for(const std::string& name : MultiEdit::CommonComponentNames(editor)) names.push_back(name);
		return MethodResult::Ok(Json{ { "components", names }, { "count", selection.Count() } });
	}

	if(method == "editor.inspector.values"){
		const std::string component = params.value("component", "");
		MultiEdit::YamlPath path;
		if(component.empty() || !ParseYamlPath(params.value("path", ""), &path)){
			return MethodResult::InvalidParams("params.component and params.path (for example \"Position.x\") are required");
		}
		const std::vector<std::string> values = MultiEdit::ReadComponentValues(editor, component, path);
		bool mixed = false;
		for(const std::string& value : values) if(value != values.front()) mixed = true;
		return MethodResult::Ok(Json{ { "values", values }, { "mixed", mixed } });
	}

	if(method == "editor.inspector.set"){
		const std::string component = params.value("component", "");
		if(component.empty() || !params.contains("value")) return MethodResult::InvalidParams("params.component and params.value are required");
		std::size_t changed = 0;
		if(component == "TransformComponent" && params.contains("field")){
			// Inspector の Transform 欄と同じ経路 (TransformChangeCommand)。Rotation は度。
			const std::string field = params.value("field", "");
			MultiEdit::TransformField transformField;
			if(field == "Position") transformField = MultiEdit::TransformField::Position;
			else if(field == "Rotation") transformField = MultiEdit::TransformField::RotationEuler;
			else if(field == "Scale") transformField = MultiEdit::TransformField::Scale;
			else return MethodResult::InvalidParams("field must be Position | Rotation | Scale");
			const int axis = params.value("axis", -1);
			if(!params["value"].is_number()) return MethodResult::InvalidParams("value must be a number");
			changed = MultiEdit::SetTransformField(editor, transformField, axis, params["value"].get<float>());
		} else{
			MultiEdit::YamlPath path;
			if(!ParseYamlPath(params.value("path", ""), &path)){
				return MethodResult::InvalidParams("params.path (for example \"Mass\" or \"colliders[0].radius\") is required");
			}
			changed = MultiEdit::SetComponentValue(editor, component, path, JsonToScalar(params["value"]));
		}
		Json result = SelectionJson(scenes, editor);
		result["changed"] = changed;
		result["undo"] = editor->commandManager.PeekUndoDescription();
		return MethodResult::Ok(std::move(result));
	}

	if(method == "editor.mouse"){
		if(!ImGui::GetCurrentContext()) return MethodResult::AppError("the editor UI is not available");
		ImGuiIO& io = ImGui::GetIO();
		const ImVec2 origin = (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) ? ImGui::GetMainViewport()->Pos : ImVec2();
		io.AddMousePosEvent(origin.x + params["x"].get<float>(), origin.y + params["y"].get<float>());
		if(params.contains("down")){
			const std::string button = params.value("button", "left");
			io.AddMouseButtonEvent(button == "right" ? 1 : button == "middle" ? 2 : 0, params["down"].get<bool>());
		}
		if(params.contains("wheel")) io.AddMouseWheelEvent(0.0f, params["wheel"].get<float>());
		if(params.contains("text")) io.AddInputCharactersUTF8(params["text"].get_ref<const std::string&>().c_str());
		return MethodResult::Ok(Json{ { "wantCapture", io.WantCaptureMouse } });
	}

	if(method == "editor.key"){
		if(!ImGui::GetCurrentContext()) return MethodResult::AppError("the editor UI is not available");
		const std::string name = params["key"].get<std::string>();
		ImGuiKey key = ImGuiKey_None;
		for(int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && key == ImGuiKey_None; ++k){
			if(name == ImGui::GetKeyName(static_cast<ImGuiKey>(k))) key = static_cast<ImGuiKey>(k);
		}
		if(key == ImGuiKey_None) return MethodResult::InvalidParams("unknown key: " + name);
		ImGuiIO& io = ImGui::GetIO();
		for(const bool down : { true, false }){
			if(!down) io.AddKeyEvent(key, false);
			if(params.value("ctrl", false)) io.AddKeyEvent(ImGuiMod_Ctrl, down);
			if(params.value("shift", false)) io.AddKeyEvent(ImGuiMod_Shift, down);
			if(params.value("alt", false)) io.AddKeyEvent(ImGuiMod_Alt, down);
			if(down) io.AddKeyEvent(key, true);
		}
		return MethodResult::Ok(Json{ { "key", name } });
	}

	if(method == "editor.undo" || method == "editor.redo"){
		const bool undo = method == "editor.undo";
		CommandManager& commands = editor->commandManager;
		const bool possible = undo ? commands.CanUndo() : commands.CanRedo();
		const std::string description = undo ? commands.PeekUndoDescription() : commands.PeekRedoDescription();
		if(possible){
			if(undo) commands.Undo(); else commands.Redo();
		}
		selection.Prune();
		Json result = SelectionJson(scenes, editor);
		result[undo ? "undone" : "redone"] = possible;
		result["description"] = description;
		return MethodResult::Ok(std::move(result));
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchEditorGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(method.rfind("editor.", 0) != 0) return std::nullopt;
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchEditor(context.scenes, method, params);
}

const MethodGroupRegistration kEditorGroup({ "editor", 10, kEditorMethods, &DispatchEditorGroup, kEditorDefs });

} // namespace

MethodResult AutomationService::Impl::Dispatch(const std::string& method, const Json& rawParams){
	const Json params = rawParams.is_object() ? rawParams : Json::object();
	SceneManager* scenes = context.scenes;

	// 登録されたメソッドだけを受け付ける。core 以外は Group の Handler へ。
	const MethodCatalog& catalog = MethodCatalog::Get();
	const MethodDescriptor* descriptor = catalog.Find(method);
	if(!descriptor) return MethodResult::Fail(-32601, "method not found: " + method + " (rpc.discover lists the methods)");
	if(descriptor->dispatch){
		if(std::optional<MethodResult> result = descriptor->dispatch(context, method, params)) return std::move(*result);
		return MethodResult::Fail(-32601, "method not handled by its group: " + method);
	}

	if(method == "rpc.discover"){
		return MethodResult::Ok(catalog.Discover(params.value("method", std::string{})));
	}

	if(method == "engine.info"){
		Json modules = Json::array();
		for(const std::string& id : module::BootResolution().order) modules.push_back(id);
		const project::ProjectLaunchOptions& launch = project::LaunchOptions();
		return MethodResult::Ok(Json{
			{ "engineVersion", module::kEngineVersion },
			{ "hasProject", project::HasProject() },
			{ "projectName", project::HasProject() ? project::ActiveManifest().name : std::string{} },
			{ "projectRoot", PathToUtf8(project::ProjectRoot()) },
			{ "engineRoot", PathToUtf8(project::EngineRoot()) },
			{ "modules", modules },
			{ "interactive", project::IsInteractiveLaunch() },
			{ "hidden", launch.windowMode == project::WindowLaunchMode::Hidden },
			{ "frame", frameIndex },
			{ "playState", scenes ? StateName(scenes->State) : "unavailable" },
			{ "automationPort", port },
			{ "processId", static_cast<std::uint64_t>(GetCurrentProcessId()) },
			{ "methods", catalog.Names() },
		});
	}

	if(method == "engine.quit"){
		if(!quitRequested){
			quitRequested = true;
			auto mainWindow = context.window ? context.window->GetMainWindow() : nullptr;
			if(!mainWindow) return MethodResult::AppError("main window unavailable");
			// 通常のウィンドウクローズと同じ経路 (WM_CLOSE) で終了させる。
			PostMessage(mainWindow->GetHWND(), WM_CLOSE, 0, 0);
			Log(LogLevel::Info, "engine.quit requested");
		}
		return MethodResult::Ok(Json{ { "quitting", true } });
	}

	if(!scenes) return MethodResult::AppError("SceneManager is unavailable");

	if(method == "scene.list"){
		Json list = Json::array();
		for(const auto& [name, scene] : scenes->GetActiveScenes()){
			if(!scene) continue;
			SceneContext* sceneContext = scene->GetSceneContext();
			list.push_back(Json{
				{ "name", name },
				{ "path", scene->ScenePath },
				{ "entityCount", sceneContext && sceneContext->entity ? sceneContext->entity->GetAllAlive().size() : 0 },
			});
		}
		Json result{ { "scenes", list }, { "playState", StateName(scenes->State) } };
		if(const float progress = scenes->BackgroundSceneLoadProgress(); progress >= 0.0f) result["backgroundLoadProgress"] = progress;
		return MethodResult::Ok(std::move(result));
	}

	if(method == "scene.load"){
		if(!params.contains("path") || !params["path"].is_string()){
			return MethodResult::InvalidParams("params.path (scene file path) is required");
		}
		if(params.value("background", false)){
			if(params.value("additive", false)) return MethodResult::InvalidParams("background and additive cannot be combined");
			std::string error;
			const std::filesystem::path path = ResolveScenePath(params["path"].get<std::string>(), &error);
			if(path.empty()) return MethodResult::AppError(error);
			scenes->LoadSceneInBackground(PathToUtf8(path));
			return MethodResult::Ok(Json{ { "name", PathToUtf8(path.stem()) }, { "path", PathToUtf8(path) }, { "background", true } });
		}
		if(scenes->State != SceneManagerState::Stopped || scenes->OldState != SceneManagerState::Stopped){
			return MethodResult::AppError("scene.load requires the stopped state; call play.stop and wait for play.state 'stopped'");
		}
		std::string error;
		const std::filesystem::path path = ResolveScenePath(params["path"].get<std::string>(), &error);
		if(path.empty()) return MethodResult::AppError(error);

		const std::string pathText = PathToUtf8(path);
		std::shared_ptr<Scene> scene;
		if(params.value("additive", false)){
			scene = scenes->LoadFromFilePath(pathText);
		} else{
			scene = std::make_shared<Scene>();
			scene->ScenePath = pathText;
			// LoadScene は Initialize 前の SceneName をキーに登録するため、保存時と同じ規則 (拡張子なしのファイル名) で先に付ける。
			scene->SceneName = PathToUtf8(path.stem());
			scenes->LoadScene(scene); // 既存Sceneを全て破棄して置き換える
		}
		// 読み込めなかった Scene は ScenePath が空になる (Scene::LoadSceneFromYAML)。
		if(!scene || scene->ScenePath.empty()) return MethodResult::AppError("scene load failed (see log.tail): " + pathText);
		SceneContext* sceneContext = scene->GetSceneContext();
		return MethodResult::Ok(Json{
			{ "name", scene->SceneName },
			{ "path", pathText },
			{ "entityCount", sceneContext && sceneContext->entity ? sceneContext->entity->GetAllAlive().size() : 0 },
		});
	}

	if(method == "play.start" || method == "play.stop"){
		const bool start = method == "play.start";
		const SceneManagerState target = start ? SceneManagerState::Playing : SceneManagerState::Stopped;
		if(scenes->OldState != scenes->State){
			return MethodResult::AppError("a play state transition is already pending; poll play.state");
		}
		const bool changed = scenes->State != target;
		// 実際の開始 (TempSave → StartAll) / 停止 (StopAll → TempLoad) は次の Update で行われる。
		scenes->State = target;
		return MethodResult::Ok(Json{ { "requested", StateName(target) }, { "changed", changed } });
	}

	if(method == "play.state"){
		return MethodResult::Ok(Json{
			{ "state", StateName(scenes->State) },
			{ "transitioning", scenes->OldState != scenes->State },
			{ "frame", frameIndex },
			{ "time", context.time ? context.time->GetTotalTime() : 0.0f },
		});
	}

	if(method == "entity.query"){
		const std::string nameFilter = params.value("name", "");
		const bool contains = params.value("contains", false);
		const std::string componentFilter = params.value("component", "");
		const std::string sceneFilter = params.value("scene", "");
		const size_t limit = static_cast<size_t>((std::max)(1, params.value("limit", 200)));

		Json results = Json::array();
		bool truncated = false;
		for(const auto& [sceneName, scene] : scenes->GetActiveScenes()){
			if(!scene || (!sceneFilter.empty() && sceneName != sceneFilter)) continue;
			SceneContext* sceneContext = scene->GetSceneContext();
			if(!sceneContext || !sceneContext->entity || !sceneContext->component) continue;
			ComponentRegistry* components = sceneContext->component;

			ComponentTypeID componentType = INVALID_COMPONENT_TYPE_ID;
			if(!componentFilter.empty()){
				componentType = components->GetComponentIDByName(componentFilter);
				if(componentType == INVALID_COMPONENT_TYPE_ID){
					return MethodResult::AppError("unknown component name '" + componentFilter + "'");
				}
			}

			std::vector<Entity> sorted(sceneContext->entity->GetAllAlive().begin(), sceneContext->entity->GetAllAlive().end());
			std::sort(sorted.begin(), sorted.end());
			for(Entity entity : sorted){
				if(!nameFilter.empty()){
					const std::string name = EntityName(components, entity);
					if(contains ? name.find(nameFilter) == std::string::npos : name != nameFilter) continue;
				}
				if(componentType != INVALID_COMPONENT_TYPE_ID && !components->GetComponentByID(entity, componentType)) continue;
				if(results.size() >= limit){ truncated = true; break; }
				results.push_back(EntitySummary(EntityRef{ scene, entity, sceneContext->entity, components }));
			}
		}
		return MethodResult::Ok(Json{ { "entities", results }, { "truncated", truncated } });
	}

	if(method == "entity.get"){
		std::string error;
		const auto ref = FindEntity(scenes, params, &error);
		if(!ref) return MethodResult::AppError(error);
		Json components = Json::object();
		for(ComponentView component : ref->components->GetAllComponentsOfEntitySorted(ref->entity)){
			const std::string componentName = ref->components->GetComponentName(component);
			if(componentName.empty()) continue;
			const YAML::Node encoded = ref->components->EncodeComponent(component);
			components[componentName] = encoded ? YamlToJson(encoded) : Json(nullptr);
		}
		Json result = EntitySummary(*ref);
		result["components"] = std::move(components);
		return MethodResult::Ok(std::move(result));
	}

	if(method == "entity.setTransform"){
		std::string error;
		const auto ref = FindEntity(scenes, params, &error);
		if(!ref) return MethodResult::AppError(error);
		TransformComponent* transform = ref->components->GetComponent<TransformComponent>(ref->entity);
		if(!transform) return MethodResult::AppError("entity has no Transform component");

		Vector3 position = transform->position, euler = transform->GetRotationEuler(), scale = transform->scale;
		if(params.contains("position") && !ReadVec3(params["position"], position)) return MethodResult::InvalidParams("position must be [x, y, z]");
		if(params.contains("rotationEuler") && !ReadVec3(params["rotationEuler"], euler)) return MethodResult::InvalidParams("rotationEuler must be [x, y, z] (radians)");
		if(params.contains("scale") && !ReadVec3(params["scale"], scale)) return MethodResult::InvalidParams("scale must be [x, y, z]");

		transform->position = position;
		transform->scale = scale;
		if(params.contains("rotationEuler")) transform->SetRotationEuler(euler);
		// 注意: Playing中の RigidBody は物理側の姿勢が次の Step で上書きする場合がある。
		return MethodResult::Ok(EntitySummary(*ref));
	}

	if(method == "log.tail"){
		if(!logSink) return MethodResult::AppError("log sink unavailable (DebugLogService missing)");
		const std::uint64_t since = params.value("since", static_cast<std::uint64_t>(0));
		const int minLevel = params.value("minLevel", static_cast<int>(LogLevel::Info));
		const size_t limit = static_cast<size_t>((std::max)(1, params.value("limit", 200)));
		std::uint64_t last = 0;
		static const char* const levelNames[] = { "trace", "debug", "info", "warning", "error", "critical" };
		Json entries = Json::array();
		for(const auto& record : logSink->Since(since, minLevel, limit, &last)){
			entries.push_back(Json{
				{ "seq", record.seq },
				{ "level", levelNames[(std::clamp)(record.level, 0, 5)] },
				{ "function", record.function },
				{ "message", record.message },
				{ "timeMs", record.timeMs },
			});
		}
		return MethodResult::Ok(Json{ { "entries", entries }, { "last", last } });
	}

	if(method == "perf.snapshot"){
		Json result{ { "frame", frameIndex } };
		if(TimeService* time = context.time){
			const DrawTimingBreakdown timing = time->GetDrawTimingBreakdown();
			result["fps"] = time->GetFrameFPS();
			result["fixedUpdateFps"] = time->GetFixedUpdateFPS();
			result["deltaTime"] = time->GetDeltaTime();
			result["totalTime"] = time->GetTotalTime();
			result["cpuMs"] = Json{
				{ "update", timing.update * 1000.0 },
				{ "framePacingWait", timing.framePacingWait * 1000.0 },
				{ "renderSchedule", timing.renderSchedule * 1000.0 },
				{ "editorUIBuild", timing.editorUIBuild * 1000.0 },
				{ "imguiRender", timing.imguiRender * 1000.0 },
				{ "present", timing.present * 1000.0 },
				{ "total", timing.total * 1000.0 },
			};
		}
		PROCESS_MEMORY_COUNTERS_EX memory{};
		if(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))){
			result["memoryMB"] = Json{
				{ "workingSet", memory.WorkingSetSize / (1024.0 * 1024.0) },
				{ "privateBytes", memory.PrivateUsage / (1024.0 * 1024.0) },
				{ "peakWorkingSet", memory.PeakWorkingSetSize / (1024.0 * 1024.0) },
			};
		}
		return MethodResult::Ok(std::move(result));
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

MethodResult AutomationService::Impl::Capture(const Json& rawParams, GraphicsContext& graphics, SceneManager* scenes){
	const Json params = rawParams.is_object() ? rawParams : Json::object();
	if(!params.contains("path") || !params["path"].is_string()){
		return MethodResult::InvalidParams("params.path (output .png) is required");
	}
	const std::string view = params.value("view", "player");
	std::filesystem::path path = Utf8ToPath(params["path"].get<std::string>());
	if(!path.is_absolute()) return MethodResult::InvalidParams("params.path must be absolute");
	if(path.extension() != ".png") return MethodResult::InvalidParams("params.path must end with .png");

	std::string summary, error;
	if(!diagnostics::LaunchDiagnostics::CaptureView(graphics, scenes, view, path, &summary, &error)){
		return MethodResult::AppError("capture failed: " + error);
	}
	Log(LogLevel::Info, "capture.view " + view + " -> " + PathToUtf8(path) + " (" + summary + ")");
	return MethodResult::Ok(Json{ { "path", PathToUtf8(path) }, { "view", view }, { "summary", summary }, { "frame", frameIndex } });
}

} // namespace automation
