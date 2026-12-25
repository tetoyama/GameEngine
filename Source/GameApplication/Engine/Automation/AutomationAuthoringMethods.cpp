// =======================================================================
//
// AutomationAuthoringMethods.cpp
//
// 制作操作の JSON-RPC メソッド (ISSUE-099)。エディタの Hierarchy / Inspector と同じコマンドを使い、
// 変更はどれも 1 回の editor.undo で戻せる 1 つの Undo 単位になる。エディタの表示には即時に反映される。
//
//   authoring (entity.* / component.*) : Entity の作成・削除・名前・親子・複製、Component の追加・削除・読み書き
//   prefab (prefab.*)                   : Prefab の作成・配置・Apply / Revert・状態
//   scene  (scene.new / save / saveAs)  : Scene の新規作成と保存 (開くのは core の scene.load)
//
// Component の値は Scene ファイルと同じ YAML (各 Component の encode / decode) を JSON にしたもの。
// component.set は encode 結果に fields を深くマージして decode し直す (部分更新)。
// Component が受け付けなかったフィールド (decode 後の encode に無いもの) は ignored で返す。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationAuthoring.h"

#include <algorithm>
#include <fstream>

#include "Assets/AssetDatabase.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/ComponentCommand.h"
#include "Editor/Command/ComponentYamlChangeCommand.h"
#include "Editor/Command/EntityCommand.h"
#include "Editor/Command/EntitySnapshotHelper.h"
#include "Editor/Command/PrefabCommand.h"
#include "Editor/Selection/SelectionOperations.h"
#include "Editor/UI/PrefabInspectorPanel.h"
#include "Scene/Component/PrefabComponent.h"
#include "Scene/Prefab/PrefabSystem.h"

namespace automation {
namespace {

using namespace authoring;

// ---------------------------------------------------------------------
// Undo コマンド
// ---------------------------------------------------------------------

// 作成済みの Entity 階層 (スナップショット) を Undo で消し、Redo で作り直す。
// entity.create は失敗しうる (Component の decode) ので、先に作ってから CommandManager::Push で積む。
class EntityRecreateCommand final : public ICommand {
public:
	EntityRecreateCommand(SceneContext* context, Entity entity, std::string description)
		: m_context(context), m_entity(entity), m_description(std::move(description)) {
		EntityCommandHelper::SnapshotRecursive(entity, context, m_snapshots);
	}

	void Execute() override {
		if(!m_context || !m_context->entity || m_context->entity->IsAlive(m_entity)) return;
		const auto restored = EntityCommandHelper::RestoreAll(m_snapshots, m_context);
		if(auto root = restored.find(m_entity.GetIndex()); root != restored.end()) m_entity = root->second;
	}

	void Undo() override {
		if(!m_context || !m_context->entity || !m_context->entity->IsAlive(m_entity)) return;
		EntityCommandHelper::DestroyRecursive(m_entity, m_context);
	}

	bool ClearsRedoOnUndo() const override { return true; }
	std::string GetDescription() const override { return m_description; }

private:
	SceneContext* m_context = nullptr;
	Entity m_entity{};
	std::string m_description;
	std::vector<EntityCommandHelper::EntitySnapshot> m_snapshots;
};

// ---------------------------------------------------------------------
// Component の読み書き
// ---------------------------------------------------------------------

struct FieldResult {
	Json fields;
	std::vector<std::string> ignored;
};

YAML::Node EncodeForEdit(ComponentRegistry* registry, ComponentView view, const std::string& name){
	YAML::Node node = YAML::Clone(registry->EncodeComponent(view));
	if(!node.IsDefined() || node.IsNull()) node = YAML::Node(YAML::NodeType::Map);
	// Transform.Parent は Index だけで世代を持たないので、decode で親を壊さないよう編集対象から外す (entity.reparent を使う)。
	if(name == "TransformComponent" && node.IsMap()) node.remove("Parent");
	return node;
}

Json ReadFields(ComponentRegistry* registry, Entity entity, ComponentTypeID typeID){
	const ComponentView view = registry->GetComponentByID(entity, typeID);
	return view ? YamlToJson(registry->EncodeComponent(view)) : Json(nullptr);
}

std::optional<MethodResult> CheckPatch(const std::string& component, const Json& patch){
	if(!patch.is_object()) return MethodResult::InvalidParams("fields must be an object");
	if(component == "TransformComponent" && patch.contains("Parent")){
		return MethodResult::InvalidParams("TransformComponent.Parent cannot be set here; use entity.reparent");
	}
	return std::nullopt;
}

// Component を追加し、patch があれば既定値へマージして decode する。Undo には積まない。
std::optional<MethodResult> AddComponentDirect(
	SceneContext* context, Entity entity, const std::string& name, const Json& patch, bool strict, FieldResult* out
){
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(name);
	if(typeID == INVALID_COMPONENT_TYPE_ID){
		return MethodResult::InvalidParams("unknown component '" + name + "' (component.types lists them)");
	}
	if(registry->GetComponentByID(entity, typeID)){
		return MethodResult::AppError("the entity already has " + name + " (use component.set)");
	}
	if(std::optional<MethodResult> invalid = CheckPatch(name, patch)) return invalid;
	try{
		const auto& addable = registry->GetAddableComponentList();
		if(auto found = addable.find(name); found != addable.end()) found->second(entity);
		else registry->CreateFromYAML(name, entity, YAML::Node(YAML::NodeType::Map));
		ComponentView view = registry->GetComponentByID(entity, typeID);
		if(!view) return MethodResult::AppError("could not add " + name);
		if(!patch.empty()){
			YAML::Node node = EncodeForEdit(registry, view, name);
			MergeInto(node, patch);
			registry->DecodeComponent(typeID, view.data, node);
		}
		out->fields = ReadFields(registry, entity, typeID);
		out->ignored.clear();
		CollectIgnored(patch, out->fields, "", &out->ignored);
	} catch(const std::exception& exception){
		if(registry->GetComponentByID(entity, typeID)) registry->RemoveComponentByID(entity, typeID);
		return MethodResult::InvalidParams(name + " rejected the fields: " + exception.what());
	}
	if(strict && !out->ignored.empty()){
		registry->RemoveComponentByID(entity, typeID);
		std::string list;
		for(const std::string& path : out->ignored) list += (list.empty() ? "" : ", ") + path;
		return MethodResult::InvalidParams(name + " does not have the field(s): " + list + " (strict)");
	}
	return std::nullopt;
}

// 既存の Component に patch を部分適用する。成功したら Undo 用の before / after を返す (適用済み)。
std::optional<MethodResult> SetComponentDirect(
	SceneContext* context, Entity entity, const std::string& name, const Json& patch, bool strict,
	FieldResult* out, YAML::Node* before, YAML::Node* after
){
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(name);
	if(typeID == INVALID_COMPONENT_TYPE_ID){
		return MethodResult::InvalidParams("unknown component '" + name + "' (component.types lists them)");
	}
	const ComponentView view = registry->GetComponentByID(entity, typeID);
	if(!view) return MethodResult::AppError("the entity has no " + name + " (component.add adds it)");
	if(std::optional<MethodResult> invalid = CheckPatch(name, patch)) return invalid;

	*before = EncodeForEdit(registry, view, name);
	*after = YAML::Clone(*before);
	MergeInto(*after, patch);
	auto restore = [&](){
		try{
			if(const ComponentView current = registry->GetComponentByID(entity, typeID)){
				registry->DecodeComponent(typeID, current.data, *before);
			}
		} catch(const std::exception&){}
	};
	try{
		registry->DecodeComponent(typeID, view.data, *after);
	} catch(const std::exception& exception){
		restore();
		return MethodResult::InvalidParams(name + " rejected the fields: " + exception.what());
	}
	out->fields = ReadFields(registry, entity, typeID);
	out->ignored.clear();
	CollectIgnored(patch, out->fields, "", &out->ignored);
	if(strict && !out->ignored.empty()){
		restore();
		std::string list;
		for(const std::string& path : out->ignored) list += (list.empty() ? "" : ", ") + path;
		return MethodResult::InvalidParams(name + " does not have the field(s): " + list + " (strict)");
	}
	return std::nullopt;
}

Json IgnoredJson(const std::vector<std::string>& ignored){
	Json list = Json::array();
	for(const std::string& path : ignored) list.push_back(path);
	return list;
}

std::size_t CountHierarchy(SceneContext* context, Entity entity){
	std::size_t count = 1;
	if(const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity)){
		for(Entity child : transform->children) count += CountHierarchy(context, child);
	}
	return count;
}

Json Summary(const SceneTarget& scene, Entity entity){ return EntitySummaryJson(scene.name, scene.context, entity); }

Json WithUndo(Json result, EditorService* editor){
	result["undo"] = editor->commandManager.PeekUndoDescription();
	return result;
}

// ---------------------------------------------------------------------
// 登録 (ISSUE-098 の形式)
// ---------------------------------------------------------------------
constexpr const char* kAuthoringDefs = R"json({
	"fieldPatch": {
		"type": "object", "additionalProperties": true,
		"description": "Component fields in the scene-file form (component.get shows them). Objects are merged deeply; arrays and scalars replace the old value. Vectors such as Position are maps {x, y, z}."
	},
	"componentFields": {
		"type": "object", "additionalProperties": true,
		"description": "All fields of the component as written in the scene file"
	},
	"authoredEntity": {
		"$ref": "#/$defs/entitySummary",
		"properties": {
			"components": {"type": "array", "items": {"type": "string"}, "description": "Component names of the entity"},
			"undo": {"type": "string", "description": "Undo description of the command (editor.undo reverts it)"}
		},
		"required": ["components", "undo"]
	},
	"sceneFile": {
		"type": "object",
		"properties": {
			"name": {"type": "string", "description": "Active scene name (scene.list)"},
			"path": {"type": "string", "description": "Scene file; empty for an unsaved scene"},
			"entityCount": {"type": "integer"}
		},
		"required": ["name", "path", "entityCount"]
	}
})json";

#define AUTHORING_COMMON_ERRORS \
	R"json({"code": -32000, "when": "the editor is unavailable, the play state is not stopped, or the entity does not exist (ids change after undo / redo; re-query by name)"})json"

const MethodSpec kAuthoringMethods[] = {
	{ "entity.create",
	  "Create an entity (NameComponent + TransformComponent) with optional parent, local transform and extra components, "
	  "as one undoable command. Each extra component starts from its defaults and fields are merged in.",
	  R"json({"properties": {
		"name": {"type": "string", "description": "Entity name (default Entity)"},
		"scene": {"$ref": "#/$defs/sceneFilter", "description": "Target scene; required when several scenes are active"},
		"parent": {"$ref": "#/$defs/entityId", "description": "Parent entity (same scene)"},
		"position": {"$ref": "#/$defs/vec3", "description": "Local position"},
		"rotationEuler": {"$ref": "#/$defs/vec3", "description": "Local rotation in radians"},
		"scale": {"$ref": "#/$defs/vec3", "description": "Local scale (default [1, 1, 1])"},
		"components": {"type": "array", "items": {"type": "object", "properties": {
			"component": {"type": "string", "minLength": 1, "description": "Component name as in scene files (component.types)"},
			"fields": {"$ref": "#/$defs/fieldPatch"}
		}, "required": ["component"], "additionalProperties": false}},
		"strict": {"type": "boolean", "description": "Fail when a component ignores a field (default false: ignored fields are reported)"}
	  }})json",
	  R"json({"$ref": "#/$defs/authoredEntity", "properties": {
		"ignored": {"type": "array", "items": {"type": "string"}, "description": "component.field paths the components did not accept"}
	  }, "required": ["ignored"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32602, "when": "unknown component, a component listed twice, or a component rejects its fields"}])json" },
	{ "entity.delete",
	  "Delete an entity and its children as one undoable command (the Hierarchy Delete). "
	  "Like the editor, deleting clears the older undo history; the delete itself can be undone.",
	  R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}, "scene": {"$ref": "#/$defs/sceneFilter"}}, "required": ["id"]})json",
	  R"json({"type": "object", "properties": {
		"deleted": {"type": "integer", "description": "Entities removed (the entity and its descendants)"},
		"undo": {"type": "string"}
	  }, "required": ["deleted", "undo"]})json",
	  "[" AUTHORING_COMMON_ERRORS "]" },
	{ "entity.rename", "Rename an entity (NameComponent.Name) as one undoable command.",
	  R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}, "name": {"type": "string"}, "scene": {"$ref": "#/$defs/sceneFilter"}},
		"required": ["id", "name"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity"})json",
	  "[" AUTHORING_COMMON_ERRORS "]" },
	{ "entity.reparent",
	  "Make the entity a child of parent (null or omitted = root) as one undoable command. The local transform is kept "
	  "(the world position changes with the parent).",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"parent": {"type": ["integer", "null"], "minimum": 0, "description": "New parent entity id, or null for none"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity", "properties": {
		"changed": {"type": "boolean", "description": "false when the parent was already that entity (nothing to undo)"},
		"parent": {"type": ["integer", "null"], "description": "Parent id after the call"}
	  }, "required": ["changed", "parent"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the parent is the entity itself or one of its descendants, or either has no TransformComponent"}])json" },
	{ "entity.duplicate",
	  "Duplicate an entity with its children (same parent) as one undoable command, optionally renaming the copy.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"name": {"type": "string", "description": "Name of the copy (default: same name)"},
		"position": {"$ref": "#/$defs/vec3", "description": "Local position of the copy (default: same)"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity"})json",
	  "[" AUTHORING_COMMON_ERRORS "]" },
	{ "component.types",
	  "Component types that scene files and component.add accept (the names used in scene files).",
	  R"json({"properties": {"scene": {"$ref": "#/$defs/sceneFilter"}}})json",
	  R"json({"type": "object", "properties": {
		"types": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string"},
			"addable": {"type": "boolean", "description": "Listed in the Inspector Add Component menu (header tags such as DisabledComponent are not)"}
		}, "required": ["name", "addable"]}}
	  }, "required": ["types"]})json",
	  R"json([{"code": -32000, "when": "no active scene"}])json" },
	{ "component.get",
	  "All fields of one component of an entity (or of every component when component is omitted), as in the scene file.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"component": {"type": "string", "minLength": 1, "description": "Component name; omit for all components"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id"]})json",
	  R"json({"$ref": "#/$defs/entitySummary", "properties": {
		"components": {"type": "object", "additionalProperties": true, "description": "Component name -> fields"}
	  }, "required": ["components"]})json",
	  R"json([{"code": -32000, "when": "the entity does not exist or has no such component"}, {"code": -32602, "when": "unknown component name"}])json" },
	{ "component.add",
	  "Add a component with default values, then merge fields into it, as one undoable command. "
	  "ScriptComponent fields are {ScriptName: {field: value}} (script.attach is a shortcut).",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"component": {"type": "string", "minLength": 1},
		"fields": {"$ref": "#/$defs/fieldPatch"},
		"strict": {"type": "boolean", "description": "Fail when the component ignores a field (default false)"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id", "component"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity", "properties": {
		"fields": {"$ref": "#/$defs/componentFields"},
		"ignored": {"type": "array", "items": {"type": "string"}}
	  }, "required": ["fields", "ignored"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the entity already has the component"},
		{"code": -32602, "when": "unknown component, TransformComponent.Parent given, the component rejects a value, or (strict) ignores a field"}])json" },
	{ "component.remove",
	  "Remove a component as one undoable command (like the editor, this clears the older undo history). "
	  "TransformComponent cannot be removed.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"}, "component": {"type": "string", "minLength": 1}, "scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id", "component"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity"})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the entity has no such component, or it is TransformComponent"},
		{"code": -32602, "when": "unknown component"}])json" },
	{ "component.set",
	  "Partially update a component: fields are merged into its current scene-file fields and decoded again, as one undoable "
	  "command. Returns all fields after the change and the paths the component ignored.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"component": {"type": "string", "minLength": 1},
		"fields": {"$ref": "#/$defs/fieldPatch"},
		"strict": {"type": "boolean", "description": "Fail (and change nothing) when the component ignores a field (default false)"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id", "component", "fields"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity", "properties": {
		"fields": {"$ref": "#/$defs/componentFields"},
		"ignored": {"type": "array", "items": {"type": "string"}}
	  }, "required": ["fields", "ignored"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the entity has no such component"},
		{"code": -32602, "when": "unknown component, TransformComponent.Parent given, the component rejects a value, or (strict) ignores a field"}])json" },
	{ "script.attach",
	  "Attach a script from the loaded Script.dll to an entity (adds ScriptComponent when missing) and set its fields, as one "
	  "undoable command. A script created with script.create must be built (script.build) and loaded (script.reload) first.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"script": {"type": "string", "minLength": 1, "description": "Script name (script.list)"},
		"fields": {"$ref": "#/$defs/fieldPatch", "description": "Script fields, e.g. {\"speed\": 7}"},
		"strict": {"type": "boolean", "description": "Fail when the script ignores a field (default false)"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id", "script"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity", "properties": {
		"fields": {"$ref": "#/$defs/componentFields", "description": "ScriptComponent fields after the change (script name -> fields)"},
		"ignored": {"type": "array", "items": {"type": "string"}}
	  }, "required": ["fields", "ignored"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "Script.dll is not loaded or does not contain the script"},
		{"code": -32602, "when": "the script rejects a value, or (strict) ignores a field"}])json" },
};

// ---------------------------------------------------------------------
// authoring の Handler
// ---------------------------------------------------------------------

MethodResult DispatchAuthoring(SceneManager* scenes, const std::string& method, const Json& params){
	EditorService* editor = EditorOf(scenes);
	if(!editor) return MethodResult::AppError(kNoEditorError);
	std::string error;

	if(method == "component.types"){
		const std::optional<SceneTarget> scene = ResolveScene(scenes, params, &error);
		if(!scene) return MethodResult::AppError(error);
		ComponentRegistry* registry = scene->context->component;
		const auto& addable = registry->GetAddableComponentList();
		std::vector<std::string> names;
		for(const auto& [id, name] : registry->GetComponentIDToNameMap()){
			(void)id;
			if(!name.empty()) names.push_back(name);
		}
		std::sort(names.begin(), names.end());
		names.erase(std::unique(names.begin(), names.end()), names.end());
		Json types = Json::array();
		for(const std::string& name : names) types.push_back(Json{ { "name", name }, { "addable", addable.contains(name) } });
		return MethodResult::Ok(Json{ { "types", types } });
	}

	if(method == "component.get"){
		const std::optional<EntityTarget> target = ResolveEntity(scenes, params, "id", &error);
		if(!target) return MethodResult::AppError(error);
		ComponentRegistry* registry = target->scene.context->component;
		Json components = Json::object();
		if(params.contains("component")){
			const std::string name = params["component"].get<std::string>();
			const ComponentTypeID typeID = registry->GetComponentIDByName(name);
			if(typeID == INVALID_COMPONENT_TYPE_ID) return MethodResult::InvalidParams("unknown component '" + name + "'");
			const Json fields = ReadFields(registry, target->entity, typeID);
			if(fields.is_null()) return MethodResult::AppError("the entity has no " + name);
			components[name] = fields;
		} else{
			for(ComponentView view : registry->GetAllComponentsOfEntitySorted(target->entity)){
				const std::string name = registry->GetComponentName(view);
				if(!name.empty()) components[name] = YamlToJson(registry->EncodeComponent(view));
			}
		}
		Json result = Summary(target->scene, target->entity);
		result["components"] = components;
		return MethodResult::Ok(std::move(result));
	}

	// ---- ここから下は変更 (Stopped のときだけ) ----
	if(!IsStopped(scenes)) return MethodResult::AppError(kStoppedError);

	if(method == "entity.create"){
		const std::optional<SceneTarget> scene = ResolveScene(scenes, params, &error);
		if(!scene) return MethodResult::AppError(error);
		SceneContext* context = scene->context;
		Entity parent{};
		if(params.contains("parent")){
			parent = UnpackId(params["parent"].get<std::uint64_t>());
			if(!context->entity->IsAlive(parent)) return MethodResult::AppError("parent entity not found in scene " + scene->name);
		}
		Vector3 position(0.0f, 0.0f, 0.0f), rotation(0.0f, 0.0f, 0.0f), scale(1.0f, 1.0f, 1.0f);
		if(params.contains("position") && !ReadVec3(params["position"], position)) return MethodResult::InvalidParams("position must be finite [x, y, z]");
		if(params.contains("rotationEuler") && !ReadVec3(params["rotationEuler"], rotation)) return MethodResult::InvalidParams("rotationEuler must be finite [x, y, z]");
		if(params.contains("scale") && !ReadVec3(params["scale"], scale)) return MethodResult::InvalidParams("scale must be finite [x, y, z]");
		const Json extras = params.value("components", Json::array());
		std::vector<std::string> seen{ "NameComponent", "TransformComponent" };
		for(const Json& item : extras){
			const std::string name = item["component"].get<std::string>();
			if(std::find(seen.begin(), seen.end(), name) != seen.end()){
				return MethodResult::InvalidParams(name + " is listed twice (NameComponent and TransformComponent are always added; set them with name / position / rotationEuler / scale)");
			}
			seen.push_back(name);
		}
		const std::string name = params.value("name", std::string("Entity"));
		const bool strict = params.value("strict", false);

		const Entity entity = context->entity->Create();
		YAML::Node nameNode;
		nameNode["Name"] = name;
		context->component->CreateFromYAML("NameComponent", entity, nameNode);
		context->component->CreateFromYAML("TransformComponent", entity, YAML::Node(YAML::NodeType::Map));
		if(TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity)){
			transform->position = position;
			transform->SetRotationEuler(rotation);
			transform->scale = scale;
		}
		if(parent) EntityCommandHelper::SetParent(entity, parent, context);

		std::vector<std::string> ignored;
		for(const Json& item : extras){
			const std::string component = item["component"].get<std::string>();
			FieldResult added;
			if(std::optional<MethodResult> failed = AddComponentDirect(context, entity, component, item.value("fields", Json::object()), strict, &added)){
				EntityCommandHelper::DestroyRecursive(entity, context);
				return std::move(*failed);
			}
			for(const std::string& path : added.ignored) ignored.push_back(component + "." + path);
		}
		editor->commandManager.Push(std::make_unique<EntityRecreateCommand>(context, entity, "エンティティを作成: " + name));
		Json result = Summary(*scene, entity);
		result["components"] = ComponentNames(context, entity);
		result["ignored"] = IgnoredJson(ignored);
		return MethodResult::Ok(WithUndo(std::move(result), editor));
	}

	const std::optional<EntityTarget> target = ResolveEntity(scenes, params, "id", &error);
	if(!target) return MethodResult::AppError(error);
	SceneContext* context = target->scene.context;
	ComponentRegistry* registry = context->component;
	const Entity entity = target->entity;

	auto authored = [&](Entity which){
		Json result = Summary(target->scene, which);
		result["components"] = ComponentNames(context, which);
		return WithUndo(std::move(result), editor);
	};

	if(method == "entity.delete"){
		const std::size_t count = CountHierarchy(context, entity);
		editor->commandManager.Execute(std::make_unique<EntityDeleteCommand>(context, entity));
		editor->selection.Prune();
		return MethodResult::Ok(WithUndo(Json{ { "deleted", count } }, editor));
	}

	if(method == "entity.rename"){
		const std::string name = params["name"].get<std::string>();
		if(registry->GetComponent<NameComponent>(entity)){
			editor->commandManager.Execute(std::make_unique<RenameCommand>(context, entity, EntityName(context, entity), name));
		} else{
			FieldResult added;
			if(std::optional<MethodResult> failed = AddComponentDirect(context, entity, "NameComponent", Json{ { "Name", name } }, false, &added)){
				return std::move(*failed);
			}
			editor->commandManager.Push(std::make_unique<ComponentAddCommand>(context, entity, "NameComponent", [](Entity){}));
		}
		return MethodResult::Ok(authored(entity));
	}

	if(method == "entity.reparent"){
		Entity parent{};
		if(params.contains("parent") && params["parent"].is_number_integer()){
			parent = UnpackId(params["parent"].get<std::uint64_t>());
			if(!context->entity->IsAlive(parent)) return MethodResult::AppError("parent entity not found in scene " + target->scene.name);
			if(parent == entity || SelectionOperations::IsDescendantOf(context, parent, entity)){
				return MethodResult::AppError("the parent is the entity itself or one of its descendants");
			}
			if(!registry->GetComponent<TransformComponent>(parent)) return MethodResult::AppError("the parent has no TransformComponent");
		}
		TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) return MethodResult::AppError("the entity has no TransformComponent");
		const Entity oldParent = transform->parent;
		const bool changed = oldParent != parent;
		if(changed) editor->commandManager.Execute(std::make_unique<SetParentCommand>(context, entity, oldParent, parent));
		Json result = authored(entity);
		result["changed"] = changed;
		result["parent"] = parent ? Json(PackedId(parent)) : Json(nullptr);
		return MethodResult::Ok(std::move(result));
	}

	if(method == "entity.duplicate"){
		Vector3 position;
		const bool hasPosition = params.contains("position");
		if(hasPosition && !ReadVec3(params["position"], position)) return MethodResult::InvalidParams("position must be finite [x, y, z]");
		const bool hasName = params.contains("name");
		const std::string name = params.value("name", std::string{});
		auto copy = std::make_shared<Entity>();
		// 複製直後と Redo のたびに呼ばれる (スナップショットは呼ぶ前に取るので、Redo でも同じ結果になる)。
		auto adjust = [copy, hasName, name, hasPosition, position](Entity created, SceneContext* sceneContext){
			*copy = created;
			if(hasName){
				if(NameComponent* component = sceneContext->component->GetComponent<NameComponent>(created)) component->name = name;
			}
			if(hasPosition){
				if(TransformComponent* component = sceneContext->component->GetComponent<TransformComponent>(created)) component->position = position;
			}
		};
		editor->commandManager.Execute(std::make_unique<EntityDuplicateCommand>(context, entity, adjust));
		if(!*copy || !context->entity->IsAlive(*copy)) return MethodResult::AppError("duplicate failed");
		return MethodResult::Ok(authored(*copy));
	}

	if(method == "component.add"){
		const std::string name = params["component"].get<std::string>();
		FieldResult added;
		if(std::optional<MethodResult> failed = AddComponentDirect(context, entity, name, params.value("fields", Json::object()), params.value("strict", false), &added)){
			return std::move(*failed);
		}
		// 追加済み。Undo は ComponentAddCommand (Undo で外し、Redo はそのときの値で作り直す)。
		editor->commandManager.Push(std::make_unique<ComponentAddCommand>(context, entity, name, [](Entity){}));
		Json result = authored(entity);
		result["fields"] = added.fields;
		result["ignored"] = IgnoredJson(added.ignored);
		return MethodResult::Ok(std::move(result));
	}

	if(method == "component.remove"){
		const std::string name = params["component"].get<std::string>();
		const ComponentTypeID typeID = registry->GetComponentIDByName(name);
		if(typeID == INVALID_COMPONENT_TYPE_ID) return MethodResult::InvalidParams("unknown component '" + name + "'");
		if(name == "TransformComponent") return MethodResult::AppError("TransformComponent cannot be removed (delete the entity instead)");
		const ComponentView view = registry->GetComponentByID(entity, typeID);
		if(!view) return MethodResult::AppError("the entity has no " + name);
		editor->commandManager.Execute(std::make_unique<ComponentRemoveCommand>(context, entity, view));
		return MethodResult::Ok(authored(entity));
	}

	if(method == "script.attach"){
		const std::string script = params["script"].get<std::string>();
		bool loaded = false;
		const std::vector<std::string> names = LoadedScriptNames(scenes, &loaded);
		if(!loaded) return MethodResult::AppError("Script.dll is not loaded (script.reload loads it)");
		if(std::find(names.begin(), names.end(), script) == names.end()){
			return MethodResult::AppError("script '" + script + "' is not in the loaded Script.dll (script.list; after script.create run script.build and script.reload)");
		}
		const Json patch{ { script, params.value("fields", Json::object()) } };
		const bool strict = params.value("strict", false);
		FieldResult changed;
		const ComponentTypeID typeID = registry->GetComponentIDByName("ScriptComponent");
		if(typeID == INVALID_COMPONENT_TYPE_ID) return MethodResult::AppError("ScriptComponent is not registered");
		if(!registry->GetComponentByID(entity, typeID)){
			if(std::optional<MethodResult> failed = AddComponentDirect(context, entity, "ScriptComponent", patch, strict, &changed)){
				return std::move(*failed);
			}
			if(!changed.fields.is_object() || !changed.fields.contains(script)){
				registry->RemoveComponentByID(entity, typeID);
				return MethodResult::AppError("the script could not be created: " + script);
			}
			editor->commandManager.Push(std::make_unique<ComponentAddCommand>(context, entity, "ScriptComponent", [](Entity){}));
		} else{
			YAML::Node before, after;
			if(std::optional<MethodResult> failed = SetComponentDirect(context, entity, "ScriptComponent", patch, strict, &changed, &before, &after)){
				return std::move(*failed);
			}
			if(!changed.fields.is_object() || !changed.fields.contains(script)){
				if(const ComponentView view = registry->GetComponentByID(entity, typeID)) registry->DecodeComponent(typeID, view.data, before);
				return MethodResult::AppError("the script could not be created: " + script);
			}
			editor->commandManager.Push(std::make_unique<ComponentYamlChangeCommand>(context, entity, typeID, before, after));
		}
		Json result = authored(entity);
		result["fields"] = changed.fields;
		result["ignored"] = IgnoredJson(changed.ignored);
		return MethodResult::Ok(std::move(result));
	}

	if(method == "component.set"){
		const std::string name = params["component"].get<std::string>();
		const ComponentTypeID typeID = registry->GetComponentIDByName(name);
		FieldResult changed;
		YAML::Node before, after;
		if(std::optional<MethodResult> failed = SetComponentDirect(context, entity, name, params["fields"], params.value("strict", false), &changed, &before, &after)){
			return std::move(*failed);
		}
		editor->commandManager.Push(std::make_unique<ComponentYamlChangeCommand>(context, entity, typeID, before, after));
		Json result = authored(entity);
		result["fields"] = changed.fields;
		result["ignored"] = IgnoredJson(changed.ignored);
		return MethodResult::Ok(std::move(result));
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchAuthoringGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchAuthoring(context.scenes, method, params);
}

const MethodGroupRegistration kAuthoringGroup({ "authoring", 70, kAuthoringMethods, &DispatchAuthoringGroup, kAuthoringDefs });

// ---------------------------------------------------------------------
// prefab.*
// ---------------------------------------------------------------------

const MethodSpec kPrefabMethods[] = {
	{ "prefab.create",
	  "Save an entity and its children as a Prefab asset and make the hierarchy an instance of it (Hierarchy 'Save as Prefab'). "
	  "One undo step: undo unlinks the instance (the .prefab file is kept); redo saves it again.",
	  R"json({"properties": {
		"id": {"$ref": "#/$defs/entityId"},
		"path": {"type": "string", "minLength": 1, "description": "Prefab file, e.g. Asset/Prefab/Coin.prefab (relative to the project root)"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["id", "path"]})json",
	  R"json({"type": "object", "properties": {
		"path": {"type": "string", "description": "Logical asset path of the prefab"},
		"file": {"type": "string", "description": "Absolute file path"},
		"guid": {"type": "string", "description": "Asset GUID (empty if the asset database is unavailable)"},
		"root": {"$ref": "#/$defs/entitySummary"},
		"undo": {"type": "string"}
	  }, "required": ["path", "file", "guid", "root", "undo"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the path is outside the project / engine roots, is not a .prefab, or the prefab cannot be written (for example a cycle)"}])json" },
	{ "prefab.instantiate",
	  "Place an instance of a Prefab (Hierarchy drop) with optional parent, local position and name, as one undoable command.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Prefab file (relative to the project root, or absolute)"},
		"parent": {"$ref": "#/$defs/entityId"},
		"position": {"$ref": "#/$defs/vec3", "description": "Local position of the instance root"},
		"name": {"type": "string", "description": "Name of the instance root"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["path"]})json",
	  R"json({"$ref": "#/$defs/authoredEntity"})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the prefab cannot be read or expanded"}])json" },
	{ "prefab.apply",
	  "Write all overrides of the instance (that contains id) to its source Prefab and update every instance. The root's name "
	  "and placement (Position / Rotation) stay instance overrides and are not written. Not undoable (it rewrites the Prefab asset, like the editor's Apply All).",
	  R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}, "scene": {"$ref": "#/$defs/sceneFilter"}}, "required": ["id"]})json",
	  R"json({"type": "object", "properties": {
		"path": {"type": "string"}, "root": {"$ref": "#/$defs/entitySummary"}, "overrides": {"type": "integer", "description": "Overrides left (the root's name / placement when they differ from the Prefab)"}
	  }, "required": ["path", "root", "overrides"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the entity is not part of a prefab instance, or the apply fails"}])json" },
	{ "prefab.revert",
	  "Revert the instance (that contains id) to its source Prefab, keeping the root's placement (TransformComponent), as one "
	  "undoable command. Like the editor's Revert All, the root's name returns to the Prefab's.",
	  R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}, "scene": {"$ref": "#/$defs/sceneFilter"}}, "required": ["id"]})json",
	  R"json({"type": "object", "properties": {
		"path": {"type": "string"}, "root": {"$ref": "#/$defs/entitySummary"}, "overrides": {"type": "integer"}, "undo": {"type": "string"}
	  }, "required": ["path", "root", "overrides", "undo"]})json",
	  "[" AUTHORING_COMMON_ERRORS R"json(, {"code": -32000, "when": "the entity is not part of a prefab instance, or the source cannot be read"}])json" },
	{ "prefab.status", "Whether the entity belongs to a Prefab instance, its source and the number of overrides.",
	  R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}, "scene": {"$ref": "#/$defs/sceneFilter"}}, "required": ["id"]})json",
	  R"json({"type": "object", "properties": {
		"instance": {"type": "boolean"},
		"root": {"type": ["object", "null"], "description": "Instance root summary (null when not an instance)"},
		"path": {"type": "string"},
		"overrides": {"type": "integer"}
	  }, "required": ["instance", "root", "path", "overrides"]})json",
	  R"json([{"code": -32000, "when": "the entity does not exist"}])json" },
};

std::size_t OverrideCount(SceneContext* context, Entity root){
	const std::optional<prefab::Overrides> overrides = PrefabSystem::ComputeOverrides(context, root);
	return overrides ? overrides->Count() : 0;
}

MethodResult DispatchPrefab(SceneManager* scenes, const std::string& method, const Json& params){
	EditorService* editor = EditorOf(scenes);
	if(!editor) return MethodResult::AppError(kNoEditorError);
	std::string error;

	if(method == "prefab.status"){
		const std::optional<EntityTarget> target = ResolveEntity(scenes, params, "id", &error);
		if(!target) return MethodResult::AppError(error);
		SceneContext* context = target->scene.context;
		const Entity root = PrefabSystem::FindInstanceRoot(context, target->entity);
		const PrefabComponent* instance = root ? context->component->GetComponent<PrefabComponent>(root) : nullptr;
		return MethodResult::Ok(Json{
			{ "instance", root ? true : false },
			{ "root", root ? Summary(target->scene, root) : Json(nullptr) },
			{ "path", instance ? instance->filePath : std::string{} },
			{ "overrides", root ? OverrideCount(context, root) : 0 },
		});
	}

	if(!IsStopped(scenes)) return MethodResult::AppError(kStoppedError);

	if(method == "prefab.instantiate"){
		const std::optional<SceneTarget> scene = ResolveScene(scenes, params, &error);
		if(!scene) return MethodResult::AppError(error);
		SceneContext* context = scene->context;
		if(!context->prefab) return MethodResult::AppError("the scene has no prefab system");
		const std::string requested = params["path"].get<std::string>();
		const std::filesystem::path given = Utf8ToPath(requested);
		const std::filesystem::path file = given.is_absolute() ? given : project::ResolveAssetFsPath(requested);
		std::error_code ec;
		const std::filesystem::path absolute = std::filesystem::absolute(file, ec);
		if(!std::filesystem::is_regular_file(absolute, ec)) return MethodResult::AppError("prefab file not found: " + requested);
		const std::string pathText = PathToUtf8(absolute);
		if(!PrefabSystem::GetExpanded(context, pathText, &error)) return MethodResult::AppError("cannot read prefab " + requested + ": " + error);

		Entity parent{};
		if(params.contains("parent")){
			parent = UnpackId(params["parent"].get<std::uint64_t>());
			if(!context->entity->IsAlive(parent)) return MethodResult::AppError("parent entity not found in scene " + scene->name);
		}
		Vector3 position;
		const bool hasPosition = params.contains("position");
		if(hasPosition && !ReadVec3(params["position"], position)) return MethodResult::InvalidParams("position must be finite [x, y, z]");
		const bool hasName = params.contains("name");
		const std::string name = params.value("name", std::string{});

		auto spawned = std::make_shared<Entity>();
		// 配置直後と Redo のたびに呼ばれる (Redo はスナップショットから戻した後)。
		auto place = [spawned, parent, hasPosition, position, hasName, name](EntityRef reference){
			SceneContext* sceneContext = reference.GetScene();
			const Entity root = reference.GetEntityID();
			*spawned = root;
			if(!sceneContext || !root) return;
			if(parent && sceneContext->entity->IsAlive(parent)) EntityCommandHelper::SetParent(root, parent, sceneContext);
			if(hasPosition){
				if(TransformComponent* transform = sceneContext->component->GetComponent<TransformComponent>(root)) transform->position = position;
			}
			if(hasName){
				if(NameComponent* component = sceneContext->component->GetComponent<NameComponent>(root)) component->name = name;
			}
		};
		editor->commandManager.Execute(std::make_unique<PrefabInstantiateCommand>(context, pathText, false, place));
		PrefabInspectorPanel::Invalidate();
		if(!*spawned || !context->entity->IsAlive(*spawned)) return MethodResult::AppError("prefab instantiation failed: " + requested);
		Json result = Summary(*scene, *spawned);
		result["components"] = ComponentNames(context, *spawned);
		return MethodResult::Ok(WithUndo(std::move(result), editor));
	}

	const std::optional<EntityTarget> target = ResolveEntity(scenes, params, "id", &error);
	if(!target) return MethodResult::AppError(error);
	SceneContext* context = target->scene.context;

	if(method == "prefab.create"){
		if(!context->prefab) return MethodResult::AppError("the scene has no prefab system");
		const std::optional<std::filesystem::path> file = ResolveWritablePath(params["path"].get<std::string>(), &error);
		if(!file) return MethodResult::AppError(error);
		std::wstring extension = file->extension().wstring();
		for(auto& c : extension) c = static_cast<wchar_t>(towlower(c));
		if(extension != L".prefab") return MethodResult::AppError("the path must end with .prefab");
		std::error_code ec;
		std::filesystem::create_directories(file->parent_path(), ec);
		const std::string fileText = PathToUtf8(*file);
		const Entity root = target->entity;
		if(!context->prefab->SavePrefab(EntityRef(root, context), fileText, &error)){
			return MethodResult::AppError("cannot save prefab: " + (error.empty() ? fileText : error));
		}
		PrefabInspectorPanel::Invalidate();
		editor->commandManager.Push(std::make_unique<FunctionCommand>("Prefab を作成: " + PathToUtf8(file->filename()),
			[context, root, fileText](){
				if(context->prefab && context->entity && context->entity->IsAlive(root)){
					context->prefab->SavePrefab(EntityRef(root, context), fileText);
					PrefabInspectorPanel::Invalidate();
				}
			},
			[context, root](){
				if(context->entity && context->entity->IsAlive(root)){
					PrefabSystem::Unpack(context, root);
					PrefabInspectorPanel::Invalidate();
				}
			}));
		std::string guid;
		if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
			if(auto record = database->FindByPath(fileText)) guid = record->guid.ToString();
		}
		return MethodResult::Ok(WithUndo(Json{
			{ "path", PrefabSystem::CanonicalPath(fileText) },
			{ "file", fileText },
			{ "guid", guid },
			{ "root", Summary(target->scene, root) },
		}, editor));
	}

	const Entity root = PrefabSystem::FindInstanceRoot(context, target->entity);
	const PrefabComponent* instance = root ? context->component->GetComponent<PrefabComponent>(root) : nullptr;
	if(!root || !instance || instance->filePath.empty()) return MethodResult::AppError("the entity is not part of a prefab instance");
	const std::string sourcePath = instance->filePath;

	if(method == "prefab.apply"){
		// PrefabSystem::ApplyAll は Root の名前と配置 (Position / Rotation) まで Prefab に書き、他の Instance の配置も動かす。
		// ここではそれらを Instance 側の Override として残す (RevertAll が Root の Transform を残すのと揃える)。
		const std::shared_ptr<const prefab::Expanded> baseline = PrefabSystem::GetExpanded(context, sourcePath, &error);
		if(!baseline) return MethodResult::AppError("cannot read prefab " + sourcePath + ": " + error);
		const prefab::ExpandedEntity* baseRoot = baseline->Find(baseline->rootId);
		ComponentRegistry* registry = context->component;
		struct Kept { ComponentTypeID type; YAML::Node fields; };
		std::vector<Kept> kept;
		auto holdBack = [&](const char* component, std::initializer_list<const char*> keys){
			const YAML::Node* source = baseRoot ? baseRoot->FindComponent(component) : nullptr;
			const ComponentTypeID typeID = registry->GetComponentIDByName(component);
			if(!source || typeID == INVALID_COMPONENT_TYPE_ID) return;
			const ComponentView view = registry->GetComponentByID(root, typeID);
			if(!view) return;
			YAML::Node current = EncodeForEdit(registry, view, component);
			YAML::Node reset = YAML::Clone(current);
			for(const char* key : keys){
				const YAML::Node value = (*source)[key];
				if(value.IsDefined()) reset[key] = YAML::Clone(value);
			}
			try{
				registry->DecodeComponent(typeID, view.data, reset);
				kept.push_back({ typeID, current });
			} catch(const std::exception&){
				try{ registry->DecodeComponent(typeID, view.data, current); } catch(const std::exception&){}
			}
		};
		holdBack("NameComponent", { "Name" });
		holdBack("TransformComponent", { "Position", "Rotation" });
		const bool applied = PrefabSystem::ApplyAll(context, root, &error);
		for(const Kept& item : kept){
			if(!context->entity->IsAlive(root)) break;
			if(const ComponentView view = registry->GetComponentByID(root, item.type)){
				try{ registry->DecodeComponent(item.type, view.data, item.fields); } catch(const std::exception&){}
			}
		}
		if(!applied) return MethodResult::AppError("apply failed: " + error);
		PrefabInspectorPanel::Invalidate();
		return MethodResult::Ok(Json{
			{ "path", sourcePath }, { "root", Summary(target->scene, root) }, { "overrides", OverrideCount(context, root) },
		});
	}

	if(method == "prefab.revert"){
		const std::shared_ptr<const prefab::Expanded> baseline = PrefabSystem::GetExpanded(context, sourcePath, &error);
		if(!baseline) return MethodResult::AppError("cannot read prefab " + sourcePath + ": " + error);
		auto before = std::make_shared<prefab::Expanded>(PrefabSystem::CaptureInstance(context, root, *baseline));
		if(!PrefabSystem::RevertAll(context, root, &error)) return MethodResult::AppError("revert failed: " + error);
		PrefabInspectorPanel::Invalidate();
		editor->commandManager.Push(std::make_unique<FunctionCommand>("Prefab に戻す",
			[context, root](){
				if(context->entity && context->entity->IsAlive(root)) PrefabSystem::RevertAll(context, root);
				PrefabInspectorPanel::Invalidate();
			},
			[context, root, before](){
				if(context->entity && context->entity->IsAlive(root)) PrefabSystem::SyncInstance(context, root, *before);
				PrefabInspectorPanel::Invalidate();
			}));
		return MethodResult::Ok(WithUndo(Json{
			{ "path", sourcePath }, { "root", Summary(target->scene, root) }, { "overrides", OverrideCount(context, root) },
		}, editor));
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchPrefabGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchPrefab(context.scenes, method, params);
}

const MethodGroupRegistration kPrefabGroup({ "prefab", 72, kPrefabMethods, &DispatchPrefabGroup });

// ---------------------------------------------------------------------
// scene.new / save / saveAs
// ---------------------------------------------------------------------

const MethodSpec kSceneMethods[] = {
	{ "scene.new",
	  "Replace the open scenes with a new unsaved scene (File > New). template default = the editor's default scene (floor, light, camera); "
	  "empty = no entities. Clears the undo history, like loading a scene. Open an existing file with scene.load.",
	  R"json({"properties": {
		"name": {"type": "string", "minLength": 1, "description": "Scene name (default Untitled)"},
		"template": {"type": "string", "enum": ["default", "empty"]}
	  }})json",
	  R"json({"$ref": "#/$defs/sceneFile"})json",
	  R"json([{"code": -32000, "when": "not in the stopped state"}])json" },
	{ "scene.save", "Save a scene to its file (File > Save). A new scene has no file yet: use scene.saveAs.",
	  R"json({"properties": {"scene": {"$ref": "#/$defs/sceneFilter"}}})json",
	  R"json({"$ref": "#/$defs/sceneFile", "properties": {
		"bytes": {"type": "integer"}, "guid": {"type": "string", "description": "Asset GUID of the scene file (empty outside Asset/)"}
	  }, "required": ["bytes", "guid"]})json",
	  R"json([{"code": -32000, "when": "not stopped, several scenes are active without params.scene, the scene has no file, or writing failed"}])json" },
	{ "scene.saveAs",
	  "Save a scene to a new file (relative paths are under the project root) and make it the scene's file. The scene is renamed "
	  "after the file name.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Scene file, e.g. Asset/Scene/CoinGarden.scene"},
		"scene": {"$ref": "#/$defs/sceneFilter"}
	  }, "required": ["path"]})json",
	  R"json({"$ref": "#/$defs/sceneFile", "properties": {
		"bytes": {"type": "integer"}, "guid": {"type": "string"}
	  }, "required": ["bytes", "guid"]})json",
	  R"json([{"code": -32000, "when": "not stopped, the path is outside the project / engine roots or not .scene, or writing failed"}])json" },
	{ "scene.recovery",
	  "Unsaved edits left by an editor that did not exit normally. The editor copies unsaved scenes to Library/Recovery while editing and when play starts. "
	  "action status (default) = list them; restore = open them (the scene files stay unchanged until scene.save); discard = delete them.",
	  R"json({"properties": {"action": {"type": "string", "enum": ["status", "restore", "discard"]}}})json",
	  R"json({"type": "object", "properties": {
		"found": {"type": "array", "items": {"type": "object", "properties": {"name": {"type": "string"}, "path": {"type": "string"}}, "required": ["name", "path"]}},
		"time": {"type": "string", "description": "When the copy was made (empty when nothing was found)"},
		"unsaved": {"type": "boolean", "description": "The open scenes have unsaved edits"},
		"copied": {"type": "boolean", "description": "A copy of the unsaved edits exists"}
	  }, "required": ["found", "time", "unsaved", "copied"]})json",
	  R"json([{"code": -32000, "when": "nothing to restore, not in the stopped state, or a copy cannot be read"}])json" },
};

#undef AUTHORING_COMMON_ERRORS

std::size_t EntityCount(const std::shared_ptr<Scene>& scene){
	SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
	return context && context->entity ? context->entity->GetAllAlive().size() : 0;
}

MethodResult SaveSceneTo(SceneManager* scenes, const SceneTarget& target, const std::filesystem::path* newFile){
	const std::shared_ptr<Scene>& scene = target.scene;
	std::filesystem::path file;
	if(newFile){
		file = *newFile;
		scene->ScenePath = PathToUtf8(file);
	} else{
		if(scene->ScenePath.empty()) return MethodResult::AppError("the scene has no file yet; use scene.saveAs");
		file = project::PathFromEngineString(scene->ScenePath);
	}
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	if(!scene->Save()){
		return MethodResult::AppError("writing the scene failed: " + PathToUtf8(file));
	}
	// Scene::Save は SceneName をファイル名にする。Active Scene の登録名も合わせる。
	std::string name = target.name;
	if(scene->SceneName != target.name && scenes->RenameActiveScene(target.name, scene->SceneName)) name = scene->SceneName;
	std::string guid;
	if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		const std::string utf8 = PathToUtf8(file);
		if(!database->FindByPath(utf8) && database->ToLogicalPath(utf8)) database->Refresh(true);
		if(auto record = database->FindByPath(utf8)) guid = record->guid.ToString();
	}
	return MethodResult::Ok(Json{
		{ "name", name },
		{ "path", PathToUtf8(file) },
		{ "entityCount", EntityCount(scene) },
		{ "bytes", static_cast<std::uint64_t>(std::filesystem::file_size(file, ec)) },
		{ "guid", guid },
	});
}

MethodResult DispatchScene(SceneManager* scenes, const std::string& method, const Json& params){
	if(method != "scene.recovery" && !IsStopped(scenes)) return MethodResult::AppError("scene.new / save / saveAs require the stopped state; call play.stop first");
	std::string error;

	if(method == "scene.new"){
		auto scene = std::make_shared<Scene>();
		scene->SceneName = params.value("name", std::string("Untitled"));
		scenes->LoadScene(scene); // 既存 Scene を全部置き換える (Undo 履歴も消える)
		if(params.value("template", std::string("default")) == "empty"){
			if(SceneContext* context = scene->GetSceneContext(); context && context->entity && context->component){
				const std::vector<Entity> entities(context->entity->GetAllAlive().begin(), context->entity->GetAllAlive().end());
				for(Entity entity : entities){
					if(!context->entity->IsAlive(entity)) continue;
					context->component->OnEntityDestroyed(entity);
					context->entity->Destroy(entity);
				}
			}
		}
		if(EditorService* editor = EditorOf(scenes)){
			editor->commandManager.Clear();
			editor->selection.Prune();
		}
		return MethodResult::Ok(Json{ { "name", scene->SceneName }, { "path", "" }, { "entityCount", EntityCount(scene) } });
	}

	if(method == "scene.recovery"){
		EditorService* editor = EditorOf(scenes);
		if(!editor) return MethodResult::AppError("the editor is unavailable");
		const std::string action = params.value("action", std::string("status"));
		if(action == "restore" && !editor->recovery.Restore(&error)) return MethodResult::AppError(error);
		if(action == "discard") editor->recovery.Discard();
		Json found = Json::array();
		for(const SceneRecovery::SavedScene& scene : editor->recovery.Found()) found.push_back({ { "name", scene.name }, { "path", scene.path } });
		return MethodResult::Ok(Json{ { "found", found }, { "time", found.empty() ? "" : editor->recovery.FoundTime() },
			{ "unsaved", editor->commandManager.HasUnsavedChanges() }, { "copied", editor->recovery.HasCopy() } });
	}

	const std::optional<SceneTarget> target = ResolveScene(scenes, params, &error);
	if(!target) return MethodResult::AppError(error);
	if(target->scene->IsPrefabStage()) return MethodResult::AppError("the prefab editing stage is open; close it before saving scenes");

	if(method == "scene.save") return SaveSceneTo(scenes, *target, nullptr);

	if(method == "scene.saveAs"){
		const std::optional<std::filesystem::path> file = ResolveWritablePath(params["path"].get<std::string>(), &error);
		if(!file) return MethodResult::AppError(error);
		std::wstring extension = file->extension().wstring();
		for(auto& c : extension) c = static_cast<wchar_t>(towlower(c));
		if(extension != L".scene") return MethodResult::AppError("the path must end with .scene");
		return SaveSceneTo(scenes, *target, &*file);
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchSceneGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchScene(context.scenes, method, params);
}

const MethodGroupRegistration kSceneGroup({ "scene", 74, kSceneMethods, &DispatchSceneGroup });

} // namespace
} // namespace automation
