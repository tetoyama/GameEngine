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

#include <algorithm>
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
#include "Editor/editorService.h"
#include "Editor/Selection/MultiEdit.h"
#include "Editor/Selection/SelectionOperations.h"
#include "Editor/UI/SceneViewTools.h"
#include "Editor/UI/ViewWindow.h"
#include "Diagnostics/Profiler/EngineProfiler.h"

#pragma comment(lib, "psapi.lib")

namespace automation {

const std::vector<std::string>& MethodNames(){
	static const std::vector<std::string> names = [](){
		std::vector<std::string> list = {
			"engine.info", "engine.quit", "rpc.discover",
			"scene.list", "scene.load",
			"play.start", "play.stop", "play.state",
			"entity.query", "entity.get", "entity.setTransform",
			"capture.view", "log.tail", "perf.snapshot",
			// エディタのシーンビュー操作 (ISSUE-055)
			"editor.selection.get", "editor.selection.set",
			"editor.selection.delete", "editor.selection.duplicate", "editor.selection.parent",
			"editor.sceneView.get", "editor.sceneView.set",
			"editor.transformSelection", "editor.frameSelected",
			"editor.camera.get", "editor.camera.set",
			"editor.inspector.common", "editor.inspector.values", "editor.inspector.set",
			"editor.undo", "editor.redo",
			// Profiler (ISSUE-073)
			"profiler.start", "profiler.stop", "profiler.status", "profiler.save", "profiler.load", "profiler.frame",
		};
		const std::vector<std::string>& inputNames = InputMethodNames();
		list.insert(list.end(), inputNames.begin(), inputNames.end());
		const std::vector<std::string>& uiNames = UIMethodNames();
		list.insert(list.end(), uiNames.begin(), uiNames.end());
		const std::vector<std::string>& physicsNames = PhysicsMethodNames();
		list.insert(list.end(), physicsNames.begin(), physicsNames.end());
		return list;
	}();
	return names;
}

namespace {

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

} // namespace

namespace {

// ---- profiler.* (ISSUE-073) ----

Json SeriesToJson(const profiler::SeriesSummary& series){
	return Json{ { "avg", series.avg }, { "p50", series.p50 }, { "p95", series.p95 }, { "max", series.max }, { "samples", series.samples } };
}

Json RecordingStatus(const profiler::ProfilerRecording& recording){
	const profiler::RecordingSummary summary = profiler::SummarizeRecording(recording);
	return Json{
		{ "frames", recording.FrameCount() },
		{ "capacity", recording.Capacity() },
		{ "firstSerial", recording.Empty() ? 0 : recording.Frames().front().serial },
		{ "lastSerial", recording.Empty() ? 0 : recording.Frames().back().serial },
		{ "cpuFrameMs", SeriesToJson(summary.cpuFrame) },
		{ "cpuUpdateMs", SeriesToJson(summary.cpuUpdate) },
		{ "cpuRenderMs", SeriesToJson(summary.cpuRender) },
		{ "cpuPresentMs", SeriesToJson(summary.cpuPresent) },
		{ "gpuFrameMs", SeriesToJson(summary.gpuFrame) },
	};
}

Json CallTreeToJson(const profiler::ProfilerRecording& recording, const profiler::CallTreeNode& node, int depthLimit){
	Json children = Json::array();
	if(depthLimit > 0){
		for(const profiler::CallTreeNode& child : node.children) children.push_back(CallTreeToJson(recording, child, depthLimit - 1));
	}
	return Json{
		{ "name", node.name == profiler::kInvalidName ? std::string("(root)") : recording.Name(node.name) },
		{ "totalMs", node.totalMs }, { "selfMs", node.selfMs }, { "calls", node.calls }, { "children", std::move(children) },
	};
}

std::optional<MethodResult> DispatchProfilerMethod(const std::string& method, const Json& params){
	if(method.rfind("profiler.", 0) != 0) return std::nullopt;
	profiler::FrameProfiler& engineProfiler = profiler::EngineProfiler();

	auto readPath = [&](std::filesystem::path& out) -> std::optional<MethodResult> {
		if(!params.contains("path") || !params["path"].is_string()) return MethodResult::InvalidParams("params.path (absolute .json) is required");
		out = Utf8ToPath(params["path"].get<std::string>());
		if(!out.is_absolute()) return MethodResult::InvalidParams("params.path must be absolute");
		return std::nullopt;
	};

	if(method == "profiler.start"){
		if(params.contains("capacity")){
			if(!params["capacity"].is_number_integer() || params["capacity"].get<long long>() < 1) return MethodResult::InvalidParams("params.capacity must be a positive integer");
			engineProfiler.SetCapacity(params["capacity"].get<std::size_t>());
		}
		const bool clear = params.value("clear", true);
		if(params.contains("frames")){
			if(!params["frames"].is_number_integer() || params["frames"].get<long long>() < 1) return MethodResult::InvalidParams("params.frames must be a positive integer");
			std::filesystem::path savePath;
			if(params.contains("path")){
				if(std::optional<MethodResult> error = readPath(savePath)) return std::move(*error);
			}
			engineProfiler.RecordFrames(params["frames"].get<std::uint64_t>(), savePath, clear);
		} else{
			engineProfiler.StartRecording(clear);
		}
		return MethodResult::Ok(Json{ { "recording", true }, { "capacity", engineProfiler.Capacity() },
			{ "autoStopAfter", engineProfiler.FramesUntilAutoStop() } });
	}
	if(method == "profiler.stop"){
		engineProfiler.StopRecording();
		Json status = RecordingStatus(engineProfiler.Live());
		status["recording"] = false;
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.status"){
		Json status = RecordingStatus(engineProfiler.Live());
		status["recording"] = engineProfiler.IsRecording();
		status["autoStopAfter"] = engineProfiler.FramesUntilAutoStop();
		status["hasLoaded"] = engineProfiler.HasLoaded();
		if(engineProfiler.HasLoaded()) status["loaded"] = RecordingStatus(engineProfiler.Loaded());
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.save"){
		std::filesystem::path path;
		if(std::optional<MethodResult> error = readPath(path)) return std::move(*error);
		std::string message;
		if(!engineProfiler.Save(path, &message)) return MethodResult::AppError("save failed: " + message);
		Json status = RecordingStatus(engineProfiler.Live());
		status["path"] = PathToUtf8(path);
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.load"){
		std::filesystem::path path;
		if(std::optional<MethodResult> error = readPath(path)) return std::move(*error);
		std::string message;
		if(!engineProfiler.Load(path, &message)) return MethodResult::AppError("load failed: " + message);
		Json status = RecordingStatus(engineProfiler.Loaded());
		status["path"] = PathToUtf8(path);
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.frame"){
		const bool file = params.value("source", std::string("live")) == "file";
		if(file && !engineProfiler.HasLoaded()) return MethodResult::AppError("no recording loaded (profiler.load)");
		const profiler::ProfilerRecording& recording = file ? engineProfiler.Loaded() : engineProfiler.Live();
		if(recording.Empty()) return MethodResult::AppError("the recording is empty");
		const std::uint64_t serial = params.contains("serial") && params["serial"].is_number_unsigned()
			? params["serial"].get<std::uint64_t>() : recording.Frames().back().serial;
		const profiler::ProfilerFrame* frame = recording.FindFrame(serial);
		if(!frame) return MethodResult::AppError("frame " + std::to_string(serial) + " is not in the recording");
		const int depth = (std::max)(0, params.value("depth", 3));
		Json threads = Json::array();
		profiler::CallTreeBuilder all;
		for(const profiler::ProfilerThreadTrack& track : frame->threads){
			all.Add(track.events);
			threads.push_back(Json{ { "id", track.threadId }, { "name", track.name }, { "events", track.events.size() },
				{ "callTree", CallTreeToJson(recording, profiler::BuildCallTree(track.events), depth) } });
		}
		Json passes = Json::array();
		for(const profiler::ProfilerGpuPass& pass : frame->gpuPasses) passes.push_back(Json{ { "name", recording.Name(pass.name) }, { "ms", pass.ms } });
		Json memory = Json::array();
		if(const auto* categories = recording.LatestMemoryAtOrBefore(frame->serial)){
			for(const profiler::ProfilerMemoryCategory& category : *categories){
				memory.push_back(Json{ { "name", category.name }, { "bytes", category.bytes }, { "count", category.count } });
			}
		}
		return MethodResult::Ok(Json{
			{ "serial", frame->serial },
			{ "cpuMs", Json{ { "frame", frame->cpu.FrameMs() }, { "update", frame->cpu.updateMs }, { "render", frame->cpu.RenderMs() },
				{ "present", frame->cpu.presentMs }, { "framePacingWait", frame->cpu.framePacingWaitMs }, { "drawTotal", frame->cpu.drawTotalMs } } },
			{ "gpu", Json{ { "resolved", frame->gpuResolved }, { "frameMs", frame->gpuFrameMs }, { "arrival", frame->gpuArrivalSerial }, { "passes", std::move(passes) } } },
			{ "memory", Json{ { "privateBytes", frame->processPrivateBytes }, { "workingSetBytes", frame->processWorkingSetBytes }, { "categories", std::move(memory) } } },
			{ "threads", std::move(threads) },
			{ "callTree", CallTreeToJson(recording, all.Build(), depth) },
		});
	}
	return MethodResult::Fail(-32601, "method not found: " + method);
}

} // namespace

MethodResult AutomationService::Impl::Dispatch(const std::string& method, const Json& rawParams){
	const Json params = rawParams.is_object() ? rawParams : Json::object();
	SceneManager* scenes = context.scenes;

	if(method == "rpc.discover"){
		return MethodResult::Ok(Json{ { "methods", MethodNames() } });
	}

	if(std::optional<MethodResult> inputResult = DispatchInputMethod(context.input, method, params)){
		return std::move(*inputResult);
	}
	if(std::optional<MethodResult> physicsResult = DispatchPhysicsMethod(scenes, method, params)){
		return std::move(*physicsResult);
	}

	if(std::optional<MethodResult> uiResult = DispatchUIMethod(scenes, method, params)){
		return std::move(*uiResult);
	}
	if(std::optional<MethodResult> profilerResult = DispatchProfilerMethod(method, params)){
		return std::move(*profilerResult);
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
			{ "methods", MethodNames() },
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
		return MethodResult::Ok(Json{ { "scenes", list }, { "playState", StateName(scenes->State) } });
	}

	if(method == "scene.load"){
		if(!params.contains("path") || !params["path"].is_string()){
			return MethodResult::InvalidParams("params.path (scene file path) is required");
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
		if(!scene) return MethodResult::AppError("scene load failed: " + pathText);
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

	if(method.rfind("editor.", 0) == 0){
		return DispatchEditor(scenes, method, params);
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
