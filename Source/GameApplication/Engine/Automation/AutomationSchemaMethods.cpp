// =======================================================================
//
// AutomationSchemaMethods.cpp
//
// schema.* JSON-RPC メソッド (ISSUE-100)。--export-schema と同じデータを返す (読み取り専用)。
// 登録は ISSUE-098 の MethodSpec 表 + MethodGroupRegistration (group "schema", order 60)。
//
//   schema.components     {name?, format?: "descriptor" | "jsonschema"}
//       descriptor (既定): {components: [{name, category, description, source, complete, fields: [...]}],
//                           componentCount, completeCount, problems}。name 指定時はその Component の記述子 1 件
//       jsonschema: components.schema.json と同じ JSON Schema。name 指定時はその Component の定義だけ。
//   schema.systems        {scene?}  systems.json と同じ形 (tasks / edges)。scene 省略時は名前順で最初のアクティブScene
//   schema.validateScene  {path} | {text, file?}
//       path: 絶対パスのファイルまたはディレクトリ。{fileCount, errors, warnings, files: [...]}
//       text: YAML文字列をそのまま検査する。{file, kind, entities, components, errors, warnings, diagnostics}
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include <filesystem>

#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Scene/Schema/SchemaExport.h"

namespace automation {
namespace {

// ---------------------------------------------------------------------
// schema.* の登録 (ISSUE-098 の形式)。Handler は下の DispatchSchemaGroup。
// ---------------------------------------------------------------------
constexpr const char* kSchemaDefs = R"json({
	"schemaDiagnostic": {"type": "object", "properties": {
		"severity": {"type": "string", "enum": ["error", "warning"]},
		"code": {"type": "string", "description": "unknown-component, unknown-field, type-mismatch, invalid-enum, out-of-range, ..."},
		"message": {"type": "string"},
		"path": {"type": "string", "description": "Location in the document, e.g. Entities[3].Components[1].Mass"},
		"component": {"type": "string"},
		"field": {"type": "string"},
		"line": {"type": "integer", "description": "1-based line (0 = unknown)"},
		"column": {"type": "integer"}
	}, "required": ["severity", "code", "message", "path"]},
	"schemaValidationFile": {"type": "object", "properties": {
		"file": {"type": "string"},
		"kind": {"type": "string", "enum": ["scene", "prefab", "unknown"]},
		"entities": {"type": "integer"},
		"components": {"type": "integer"},
		"errors": {"type": "integer"},
		"warnings": {"type": "integer"},
		"diagnostics": {"type": "array", "items": {"$ref": "#/$defs/schemaDiagnostic"}}
	}, "required": ["file", "kind", "entities", "components", "errors", "warnings", "diagnostics"]},
	"schemaComponentDescriptor": {"type": "object", "properties": {
		"name": {"type": "string", "description": "Component name as written in scene files"},
		"category": {"type": "string"},
		"description": {"type": "string"},
		"source": {"type": "string", "description": "How the fields are described: reflected, declared, reflected+declared, inferred or empty"},
		"complete": {"type": "boolean", "description": "Every key of the default encode is described"},
		"fields": {"type": "array", "items": {"type": "object", "properties": {
			"key": {"type": "string"},
			"type": {"type": "string"},
			"typeText": {"type": "string"},
			"description": {"type": "string"},
			"source": {"type": "string"}
		}, "required": ["key", "type", "typeText"]}},
		"dynamicFields": {"type": "object", "description": "Present when the component takes arbitrary keys"}
	}, "required": ["name", "category", "source", "complete", "fields"]}
})json";

const MethodSpec kSchemaMethods[] = {
	{ "schema.components",
	  "Describe the scene-file shape of every registered component (fields, YAML keys, types, defaults, ranges, units, "
	  "flags), or one component with name. format jsonschema returns the JSON Schema (components.schema.json) instead.",
	  R"json({"properties": {
		"name": {"type": "string", "minLength": 1, "description": "Only this component (scene-file name, e.g. LightComponent)"},
		"format": {"type": "string", "enum": ["descriptor", "jsonschema"], "description": "Default descriptor"}
	  }})json",
	  R"json({"type": "object", "anyOf": [
		{"type": "object", "description": "All descriptors", "properties": {
			"components": {"type": "array", "items": {"$ref": "#/$defs/schemaComponentDescriptor"}},
			"componentCount": {"type": "integer"},
			"completeCount": {"type": "integer"},
			"problems": {"type": "array", "items": {"$ref": "#/$defs/schemaDiagnostic"}, "description": "Default-encode round-trip problems; empty when every component is described"}
		}, "required": ["components", "componentCount", "completeCount", "problems"]},
		{"$ref": "#/$defs/schemaComponentDescriptor"},
		{"type": "object", "description": "JSON Schema (format jsonschema)"}
	  ]})json",
	  R"json([{"code": -32000, "when": "unknown component name"}])json" },
	{ "schema.systems",
	  "System tasks of a scene: domain, phase, priority, thread affinity, component reads / writes, and the ordering "
	  "edges of the compiled schedule (same as systems.json).",
	  R"json({"properties": {
		"scene": {"$ref": "#/$defs/sceneFilter", "description": "Active scene name; default the first active scene by name"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"description": {"type": "string"},
		"edgeNote": {"type": "string"},
		"taskCount": {"type": "integer"},
		"tasks": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string"},
			"domain": {"type": "string", "enum": ["Fixed", "Frame", "Editor", "Render", "Unknown"]},
			"phase": {"type": "string"},
			"priority": {"type": "integer"},
			"threadAffinity": {"type": "string"},
			"structuralAccess": {"type": "string"},
			"worldAccess": {"type": "string"},
			"componentReads": {"type": "array", "items": {"type": "string"}},
			"componentWrites": {"type": "array", "items": {"type": "string"}}
		}, "required": ["name", "domain", "phase", "priority", "componentReads", "componentWrites"]}},
		"edges": {"type": "array", "items": {"type": "object", "properties": {
			"domain": {"type": "string"}, "from": {"type": "string"}, "to": {"type": "string"}
		}, "required": ["domain", "from", "to"]}}
	  }, "required": ["taskCount", "tasks", "edges"]})json",
	  R"json([{"code": -32000, "when": "the scene is not active, or no scene is active"}])json" },
	{ "schema.validateScene",
	  "Validate scene / prefab YAML against the component schemas: unknown components and fields, type mismatches, "
	  "bad enum values, out-of-range values, unresolved entity references. Give path (absolute file or directory, "
	  "searched recursively) or text (YAML).",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Absolute .scene / .prefab / .yaml file, or a directory"},
		"text": {"type": "string", "description": "YAML document to validate instead of a file"},
		"file": {"type": "string", "description": "Name to report for text (default <text>)"}
	  }})json",
	  R"json({"type": "object", "anyOf": [
		{"type": "object", "description": "path", "properties": {
			"fileCount": {"type": "integer"},
			"errors": {"type": "integer"},
			"warnings": {"type": "integer"},
			"files": {"type": "array", "items": {"$ref": "#/$defs/schemaValidationFile"}}
		}, "required": ["fileCount", "errors", "warnings", "files"]},
		{"$ref": "#/$defs/schemaValidationFile"}
	  ]})json",
	  R"json([{"code": -32602, "when": "neither path nor text is given, path is not absolute, or text is not valid YAML"},
		{"code": -32000, "when": "path does not exist"}])json" },
};

std::optional<MethodResult> DispatchSchemaGroup(const AutomationContext& context, const std::string& method, const Json& params){
	const schema::ComponentSchemaCatalog& catalog = schema::GetComponentSchemaCatalog();

	if(method == "schema.components"){
		const std::string name = params.value("name", "");
		const std::string format = params.value("format", "descriptor");
		if(!name.empty() && !catalog.set.Find(name)){
			return MethodResult::AppError("unknown component name '" + name + "' (schema.components lists the names)");
		}
		if(format == "jsonschema"){
			Json full = schema::ComponentsJsonSchema(catalog);
			if(name.empty()) return MethodResult::Ok(std::move(full));
			return MethodResult::Ok(full["$defs"][name]);
		}
		if(name.empty()) return MethodResult::Ok(schema::ComponentDescriptorsJson(catalog));
		return MethodResult::Ok(schema::ComponentDescriptorJson(*catalog.set.Find(name), catalog));
	}

	if(method == "schema.systems"){
		SceneManager* scenes = context.scenes;
		const std::string sceneName = params.value("scene", "");
		SceneContext* sceneContext = nullptr;
		if(sceneName.empty()){
			sceneContext = schema::FirstActiveSceneContext(scenes);
		} else if(scenes){
			const auto& active = scenes->GetActiveScenes();
			auto found = active.find(sceneName);
			if(found == active.end() || !found->second) return MethodResult::AppError("unknown scene '" + sceneName + "' (scene.list)");
			sceneContext = found->second->GetSceneContext();
		}
		if(!sceneContext) return MethodResult::AppError("no active scene");
		return MethodResult::Ok(schema::SystemsJson(sceneContext));
	}

	if(method == "schema.validateScene"){
		if(params.contains("text")){
			const std::string file = params.value("file", "<text>");
			try {
				const schema::SceneValidationResult result =
					schema::ValidateSceneDocument(catalog.set, YAML::Load(params["text"].get<std::string>()), file);
				return MethodResult::Ok(schema::ValidationResultJson(result));
			} catch(const YAML::Exception& exception){
				return MethodResult::InvalidParams(std::string("params.text is not valid YAML: ") + exception.what());
			}
		}
		if(!params.contains("path")){
			return MethodResult::InvalidParams("params.path (absolute file or directory) or params.text is required");
		}
		const std::string text = params["path"].get<std::string>();
		const std::filesystem::path path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		if(!path.is_absolute()) return MethodResult::InvalidParams("params.path must be absolute");
		std::error_code ec;
		if(!std::filesystem::exists(path, ec)) return MethodResult::AppError("path not found: " + text);
		return MethodResult::Ok(schema::ValidateSceneFilesJson({ path }));
	}

	return std::nullopt;
}

// assets / profiler が 50 なので schema は 60。
const MethodGroupRegistration kSchemaGroup({ "schema", 60, kSchemaMethods, &DispatchSchemaGroup, kSchemaDefs });

} // namespace
} // namespace automation
