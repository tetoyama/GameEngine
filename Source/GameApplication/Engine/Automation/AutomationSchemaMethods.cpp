// =======================================================================
//
// AutomationSchemaMethods.cpp
//
// schema.* JSON-RPC メソッド (ISSUE-100)。--export-schema と同じデータを返す (読み取り専用)。
//
//   schema.components     {name?, format?: "descriptor" | "jsonschema"}
//       descriptor (既定): {components: [{name, category, description, source, complete, fields: [...]}],
//                           componentCount, completeCount, problems}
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

const std::vector<std::string>& SchemaMethodNames(){
	static const std::vector<std::string> names = { "schema.components", "schema.systems", "schema.validateScene" };
	return names;
}

std::optional<MethodResult> DispatchSchemaMethod(SceneManager* scenes, const std::string& method, const Json& params){
	if(method.rfind("schema.", 0) != 0) return std::nullopt;
	const schema::ComponentSchemaCatalog& catalog = schema::GetComponentSchemaCatalog();

	if(method == "schema.components"){
		const std::string name = params.value("name", "");
		const std::string format = params.value("format", "descriptor");
		if(format != "descriptor" && format != "jsonschema"){
			return MethodResult::InvalidParams("params.format must be 'descriptor' or 'jsonschema'");
		}
		if(!name.empty() && !catalog.set.Find(name)){
			return MethodResult::AppError("unknown component name '" + name + "'");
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
		const std::string sceneName = params.value("scene", "");
		SceneContext* context = nullptr;
		if(sceneName.empty()){
			context = schema::FirstActiveSceneContext(scenes);
		} else if(scenes){
			const auto& active = scenes->GetActiveScenes();
			auto found = active.find(sceneName);
			if(found == active.end() || !found->second) return MethodResult::AppError("unknown scene '" + sceneName + "'");
			context = found->second->GetSceneContext();
		}
		if(!context) return MethodResult::AppError("no active scene");
		return MethodResult::Ok(schema::SystemsJson(context));
	}

	if(method == "schema.validateScene"){
		if(params.contains("text")){
			if(!params["text"].is_string()) return MethodResult::InvalidParams("params.text must be a YAML string");
			schema::SceneValidationResult result;
			const std::string file = params.value("file", "<text>");
			try {
				result = schema::ValidateSceneDocument(catalog.set, YAML::Load(params["text"].get<std::string>()), file);
			} catch(const YAML::Exception& exception){
				return MethodResult::InvalidParams(std::string("params.text is not valid YAML: ") + exception.what());
			}
			return MethodResult::Ok(schema::ValidationResultJson(result));
		}
		if(!params.contains("path") || !params["path"].is_string()){
			return MethodResult::InvalidParams("params.path (absolute file or directory) or params.text is required");
		}
		const std::string text = params["path"].get<std::string>();
		const std::filesystem::path path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		if(!path.is_absolute()) return MethodResult::InvalidParams("params.path must be absolute");
		std::error_code ec;
		if(!std::filesystem::exists(path, ec)) return MethodResult::AppError("path not found: " + text);
		return MethodResult::Ok(schema::ValidateSceneFilesJson({ path }));
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

} // namespace automation
