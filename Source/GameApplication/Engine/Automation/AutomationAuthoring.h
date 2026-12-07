// =======================================================================
//
// AutomationAuthoring.h
//
// 制作操作メソッド (ISSUE-099: entity / component / prefab / scene / assets / script / project) が
// 共有する補助。AutomationAuthoringMethods.cpp と AutomationProjectMethods.cpp だけが使う。
//
//   - Component の値は各 Component の YAML encode / decode (Scene ファイルと同じ形) を JSON にして読み書きする。
//     部分更新 = encode 結果に JSON を深くマージして decode し直す (ISSUE-100 の Field 記述子が入ったら
//     型の検査をそちらへ移せるよう、変換はここに閉じ込めておく)。
//   - 変更はすべて EditorService の CommandManager に 1 回の Undo 単位として積む。
//     失敗しうる操作は先に直接適用し、成功したら CommandManager::Push (適用済みとして積む) する。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <yaml-cpp/yaml.h>

#include "Automation/AutomationInternal.h"
#include "Editor/Command/ICommand.h"
#include "Editor/editorService.h"
#include "Project/ProjectPaths.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Script/ScriptSystem.h"

namespace automation::authoring {

// ---------------------------------------------------------------------
// JSON <-> YAML
// ---------------------------------------------------------------------

// YAML (Component の encode 結果) → JSON。スカラーは bool / 数値 / 文字列へ推定する (entity.get と同じ規則)。
inline Json YamlToJson(const YAML::Node& node){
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
		if(node.Tag() != "!"){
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

inline std::string JsonScalarText(const Json& value){
	if(value.is_boolean()) return value.get<bool>() ? "true" : "false";
	if(value.is_number_unsigned()) return std::to_string(value.get<unsigned long long>());
	if(value.is_number_integer()) return std::to_string(value.get<long long>());
	if(value.is_number()){
		char buffer[64]{};
		std::snprintf(buffer, sizeof(buffer), "%.9g", value.get<double>());
		return buffer;
	}
	if(value.is_string()) return value.get<std::string>();
	return value.dump();
}

inline YAML::Node JsonToYaml(const Json& value){
	if(value.is_object()){
		YAML::Node node(YAML::NodeType::Map);
		for(auto item = value.begin(); item != value.end(); ++item) node[item.key()] = JsonToYaml(item.value());
		return node;
	}
	if(value.is_array()){
		YAML::Node node(YAML::NodeType::Sequence);
		for(const Json& item : value) node.push_back(JsonToYaml(item));
		return node;
	}
	if(value.is_null()) return YAML::Node(YAML::NodeType::Null);
	return YAML::Node(JsonScalarText(value));
}

// patch (JSON object) を target (YAML Map) へ深くマージする。object 同士は再帰、それ以外 (配列を含む) は置き換え。
inline void MergeInto(YAML::Node target, const Json& patch){
	for(auto item = patch.begin(); item != patch.end(); ++item){
		YAML::Node child = target[item.key()];
		if(item.value().is_object() && child.IsDefined() && child.IsMap()){
			MergeInto(child, item.value());
		} else{
			target[item.key()] = JsonToYaml(item.value());
		}
	}
}

// patch の葉のパス ("Position.x", "colliders") のうち、result (decode 後に encode し直した値) に無いもの。
// = Component が受け付けなかった (知らない) フィールド。
inline void CollectIgnored(const Json& patch, const Json& result, const std::string& prefix, std::vector<std::string>* ignored){
	for(auto item = patch.begin(); item != patch.end(); ++item){
		const std::string path = prefix.empty() ? item.key() : prefix + "." + item.key();
		if(!result.is_object() || !result.contains(item.key())){
			ignored->push_back(path);
			continue;
		}
		if(item.value().is_object() && !item.value().empty()){
			CollectIgnored(item.value(), result[item.key()], path, ignored);
		}
	}
}

// ---------------------------------------------------------------------
// Entity / Scene
// ---------------------------------------------------------------------

inline std::uint64_t PackedId(Entity entity){ return entity.GetPackedValue(); }

inline Entity UnpackId(std::uint64_t value){
	return Entity(static_cast<uint32_t>(value & 0xffffffffu), static_cast<uint32_t>(value >> 32));
}

inline Json Vec3Json(const Vector3& value){ return Json::array({ value.x, value.y, value.z }); }

inline bool ReadVec3(const Json& node, Vector3& out){
	if(!node.is_array() || node.size() != 3) return false;
	for(const Json& item : node) if(!item.is_number()) return false;
	out = Vector3(node[0].get<float>(), node[1].get<float>(), node[2].get<float>());
	return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

struct SceneTarget {
	std::string name;                // Active Scene の登録名 (scene.list の name)
	std::shared_ptr<Scene> scene;
	SceneContext* context = nullptr;
};

struct EntityTarget {
	SceneTarget scene;
	Entity entity;
};

inline EditorService* EditorOf(SceneManager* scenes){
	SceneManagerContext* managerContext = scenes ? scenes->GetContext() : nullptr;
	return managerContext ? managerContext->editor : nullptr;
}

// params.scene があればその Scene、無ければ Active Scene が 1 つのときそれ。
inline std::optional<SceneTarget> ResolveScene(SceneManager* scenes, const Json& params, std::string* error){
	const std::string filter = params.value("scene", "");
	std::optional<SceneTarget> found;
	int count = 0;
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->entity || !context->component) continue;
		if(!filter.empty() && name != filter) continue;
		++count;
		if(!found) found = SceneTarget{ name, scene, context };
	}
	if(!found){
		*error = filter.empty() ? "no active scene" : "scene not found: " + filter + " (scene.list lists the active scenes)";
		return std::nullopt;
	}
	if(count > 1){
		*error = "several scenes are active; pass params.scene";
		return std::nullopt;
	}
	return found;
}

// params[key] の Entity id を探す (params.scene があればその Scene だけ)。
inline std::optional<EntityTarget> ResolveEntity(SceneManager* scenes, const Json& params, const char* key, std::string* error){
	if(!params.contains(key) || !params[key].is_number_integer()){
		*error = std::string("params.") + key + " (entity id) is required";
		return std::nullopt;
	}
	const Entity entity = UnpackId(params[key].get<std::uint64_t>());
	const std::string filter = params.value("scene", "");
	std::optional<EntityTarget> found;
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(!scene || (!filter.empty() && name != filter)) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->entity || !context->component || !context->entity->IsAlive(entity)) continue;
		if(found){
			*error = "entity id exists in several scenes; pass params.scene";
			return std::nullopt;
		}
		found = EntityTarget{ SceneTarget{ name, scene, context }, entity };
	}
	if(!found){
		*error = "entity " + std::to_string(params[key].get<std::uint64_t>()) +
			" not found (destroyed, or its id changed: undo / redo and scene reloads give entities new ids; re-query by name)";
	}
	return found;
}

inline std::string EntityName(SceneContext* context, Entity entity){
	const NameComponent* name = context && context->component ? context->component->GetComponent<NameComponent>(entity) : nullptr;
	return name ? name->name : std::string{};
}

// $defs/entitySummary と同じ形。
inline Json EntitySummaryJson(const std::string& sceneName, SceneContext* context, Entity entity){
	Json transform = nullptr;
	if(TransformComponent* component = context->component->GetComponent<TransformComponent>(entity)){
		transform = Json{
			{ "position", Vec3Json(component->position) },
			{ "rotationEuler", Vec3Json(component->GetRotationEuler()) },
			{ "scale", Vec3Json(component->scale) },
			{ "worldPosition", Vec3Json(component->GetWorldPosition(context->component)) },
		};
	}
	return Json{
		{ "id", PackedId(entity) },
		{ "index", entity.GetIndex() },
		{ "scene", sceneName },
		{ "name", EntityName(context, entity) },
		{ "transform", transform },
	};
}

// Component 名の一覧 (Inspector 順、Scene ファイルの名前)。
inline Json ComponentNames(SceneContext* context, Entity entity){
	Json names = Json::array();
	for(ComponentView view : context->component->GetAllComponentsOfEntitySorted(entity)){
		const std::string name = context->component->GetComponentName(view);
		if(!name.empty()) names.push_back(name);
	}
	return names;
}

inline bool IsStopped(SceneManager* scenes){
	return scenes->State == SceneManagerState::Stopped && scenes->OldState == SceneManagerState::Stopped;
}

inline constexpr const char* kStoppedError = "authoring requires the stopped state; call play.stop and wait for play.state 'stopped'";
inline constexpr const char* kNoEditorError = "the editor is not available (authoring methods need the editor build)";

// ---------------------------------------------------------------------
// Script DLL
// ---------------------------------------------------------------------

inline ScriptSystem* ScriptSystemOf(SceneManager* scenes){
	SystemRegistry* registry = scenes ? scenes->GetSystemRegistry() : nullptr;
	return registry ? registry->GetSystem<ScriptSystem>() : nullptr;
}

// 読み込み中の Script DLL に登録された Script 名 (dllmain.cpp の GetRegisteredScriptCount / Name)。
inline std::vector<std::string> LoadedScriptNames(SceneManager* scenes, bool* loaded){
	std::vector<std::string> names;
	*loaded = false;
	ScriptSystem* system = ScriptSystemOf(scenes);
	HMODULE module = system ? system->GetScriptModule() : nullptr;
	if(!module) return names;
	*loaded = true;
	using CountFunction = int (*)();
	using NameFunction = const char* (*)(int);
	const auto count = reinterpret_cast<CountFunction>(GetProcAddress(module, "GetRegisteredScriptCount"));
	const auto name = reinterpret_cast<NameFunction>(GetProcAddress(module, "GetRegisteredScriptName"));
	if(!count || !name) return names;
	const int total = count();
	for(int index = 0; index < total; ++index){
		if(const char* text = name(index)) names.emplace_back(text);
	}
	std::sort(names.begin(), names.end());
	return names;
}

// ---------------------------------------------------------------------
// Undo
// ---------------------------------------------------------------------

// 関数で Execute (Redo) / Undo を与えるコマンド。ファイル操作 (資産・Script の作成など) に使う。
class FunctionCommand final : public ICommand {
public:
	FunctionCommand(std::string description, std::function<void()> redo, std::function<void()> undo)
		: m_description(std::move(description)), m_redo(std::move(redo)), m_undo(std::move(undo)) {}
	void Execute() override { if(m_redo) m_redo(); }
	void Undo() override { if(m_undo) m_undo(); }
	std::string GetDescription() const override { return m_description; }
private:
	std::string m_description;
	std::function<void()> m_redo;
	std::function<void()> m_undo;
};

// ---------------------------------------------------------------------
// Path
// ---------------------------------------------------------------------

inline std::filesystem::path Utf8ToPath(const std::string& text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

inline std::string PathToUtf8(const std::filesystem::path& path){ return project::PathToUtf8(path); }

inline bool IsUnder(const std::filesystem::path& path, const std::filesystem::path& root){
	if(root.empty()) return false;
	const std::filesystem::path normalPath = path.lexically_normal();
	const std::filesystem::path normalRoot = root.lexically_normal();
	auto rootIterator = normalRoot.begin();
	auto pathIterator = normalPath.begin();
	for(; rootIterator != normalRoot.end(); ++rootIterator, ++pathIterator){
		if(rootIterator->empty()) continue; // 末尾の区切り
		if(pathIterator == normalPath.end()) return false;
		std::wstring a = rootIterator->wstring(), b = pathIterator->wstring();
		for(auto& c : a) c = static_cast<wchar_t>(towlower(c));
		for(auto& c : b) c = static_cast<wchar_t>(towlower(c));
		if(a != b) return false;
	}
	return true;
}

// 書き込み先のパス。相対パスは Project Root 基準。Project Root / Engine Root の外は拒否する
// (Automation は認証の無い localhost サーバーなので、書けるのは Project と Engine の中だけ)。
inline std::optional<std::filesystem::path> ResolveWritablePath(const std::string& requested, std::string* error){
	if(requested.empty()){
		*error = "path is empty";
		return std::nullopt;
	}
	const std::filesystem::path given = Utf8ToPath(requested);
	const std::filesystem::path resolved = (given.is_absolute() ? given : project::ProjectRoot() / given).lexically_normal();
	if(!IsUnder(resolved, project::ProjectRoot()) && !IsUnder(resolved, project::EngineRoot())){
		*error = "path must be inside the project root or the engine root: " + requested;
		return std::nullopt;
	}
	return resolved;
}

} // namespace automation::authoring
