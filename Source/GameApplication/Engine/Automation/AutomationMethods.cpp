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
		};
		const std::vector<std::string>& inputNames = InputMethodNames();
		list.insert(list.end(), inputNames.begin(), inputNames.end());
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
