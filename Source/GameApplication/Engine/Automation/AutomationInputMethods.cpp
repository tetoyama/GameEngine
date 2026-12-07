// =======================================================================
//
// AutomationInputMethods.cpp
//
// input.* JSON-RPC メソッド (ISSUE-058)。外部ツールの入力はキーコードではなく Input Action 経由で入れる。
//
//   input.actions         Map / Action / Binding (Rebind 反映後) と現在の状態の一覧
//   input.action.read     {action}                        状態 (held / pressed / released / value)
//   input.action.press    {action, frames?}               次の Frame から frames Frame 押して離す
//   input.action.hold     {action, value? | x?, y?}       release まで押し続ける (値はデバイスと大きい方)
//   input.action.release  {action?}                       注入をやめる (省略時はすべて)
//   input.map.enable      {map, enabled?}                 Action Map の有効 / 無効
//   input.map.switch      {map}                           その Map だけを有効にする
//   input.binding.set     {map, action, binding?, part?, path}   Rebind (part: Path / Modifier / Up.. / 0..3)
//   input.binding.reset   {map?, action?, binding?, part?}       Override を消す (省略時はすべて)
//   input.bindings.save   {path?}                         User Settings へ保存 (省略時は既定の場所)
//   input.bindings.load   {path?}
//
// Action 名は "Map/Action" か "Action"。注入は Frame 先頭 (Update 前) に入り、次の InputService::Update で効く。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include <filesystem>

#include "Platform/InputSystem/InputSystem.h"
#include "Platform/InputSystem/InputActionsYaml.h"

namespace automation {
namespace {

Json StateJson(const input::ActionState& state){
	return Json{
		{ "held", state.held },
		{ "pressed", state.pressed },
		{ "released", state.released },
		{ "value", Json::array({ state.value.x, state.value.y }) },
		{ "magnitude", state.magnitude },
	};
}

std::filesystem::path Utf8Path(const std::string& text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string PathText(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

bool ReadPart(const Json& params, int& part){
	part = input::kPathPart;
	if(!params.contains("part")) return true;
	const Json& value = params["part"];
	if(value.is_number_integer()){
		part = value.get<int>();
		return part >= input::kModifierPart && part < input::kMaxCompositeParts;
	}
	if(!value.is_string()) return false;
	const std::string text = value.get<std::string>();
	if(text == "Path" || text.empty()) return true;
	if(text == "Modifier"){ part = input::kModifierPart; return true; }
	for(input::CompositeType type : { input::CompositeType::Vector2D, input::CompositeType::Axis1D }){
		const int index = input::ParseCompositePart(type, text);
		if(index >= 0){ part = index; return true; }
	}
	return false;
}

const char* PartName(const input::InputBinding& binding, int part){
	if(part == input::kPathPart) return "Path";
	if(part == input::kModifierPart) return "Modifier";
	return input::CompositePartName(binding.composite, part);
}

} // namespace

const std::vector<std::string>& InputMethodNames(){
	static const std::vector<std::string> names = {
		"input.actions", "input.action.read", "input.action.press", "input.action.hold", "input.action.release",
		"input.map.enable", "input.map.switch", "input.binding.set", "input.binding.reset",
		"input.bindings.save", "input.bindings.load",
	};
	return names;
}

std::optional<MethodResult> DispatchInputMethod(InputService* service, const std::string& method, const Json& params){
	if(method.rfind("input.", 0) != 0) return std::nullopt;
	if(!service) return MethodResult::AppError("input service unavailable");
	input::InputActionSystem& actions = service->Actions();

	if(method == "input.actions"){
		Json maps = Json::array();
		for(const std::string& mapName : actions.MapNames()){
			const input::InputActionMap* map = actions.FindMap(mapName);
			Json list = Json::array();
			for(const input::InputAction& action : map->actions){
				Json bindings = Json::array();
				for(size_t i = 0; i < action.bindings.size(); ++i){
					const input::InputBinding& binding = action.bindings[i];
					const int index = static_cast<int>(i);
					Json entry{ { "index", index }, { "composite", input::CompositeTypeName(binding.composite) } };
					if(binding.composite == input::CompositeType::None){
						entry["path"] = actions.EffectivePath(mapName, action.name, index, input::kPathPart);
					} else {
						Json parts = Json::object();
						for(int p = 0; p < input::CompositePartCount(binding.composite); ++p){
							parts[PartName(binding, p)] = actions.EffectivePath(mapName, action.name, index, p);
						}
						entry["parts"] = parts;
					}
					const std::string modifier = actions.EffectivePath(mapName, action.name, index, input::kModifierPart);
					if(!modifier.empty()) entry["modifier"] = modifier;
					bindings.push_back(std::move(entry));
				}
				const std::string qualified = mapName + "/" + action.name;
				list.push_back(Json{
					{ "name", action.name },
					{ "type", input::ActionTypeName(action.type) },
					{ "bindings", bindings },
					{ "state", StateJson(actions.State(qualified)) },
				});
			}
			maps.push_back(Json{ { "name", mapName }, { "enabled", actions.IsMapEnabled(mapName) }, { "actions", list } });
		}
		return MethodResult::Ok(Json{
			{ "maps", maps },
			{ "overrides", static_cast<std::uint64_t>(actions.BindingOverrides().size()) },
			{ "userBindingsPath", PathText(service->UserBindingsPath()) },
			{ "rebinding", actions.IsRebinding() },
		});
	}

	if(method == "input.map.enable" || method == "input.map.switch"){
		const std::string map = params.value("map", std::string{});
		if(map.empty()) return MethodResult::InvalidParams("map is required");
		const bool ok = method == "input.map.switch" ? actions.SwitchToMap(map) : actions.EnableMap(map, params.value("enabled", true));
		if(!ok) return MethodResult::AppError("unknown action map: " + map);
		return MethodResult::Ok(Json{ { "map", map }, { "enabled", actions.IsMapEnabled(map) } });
	}

	if(method == "input.action.release" && !params.contains("action")){
		actions.ReleaseAllInjected();
		return MethodResult::Ok(Json{ { "released", "all" } });
	}

	if(method == "input.action.read" || method == "input.action.press" || method == "input.action.hold" ||
		method == "input.action.release"){
		const std::string action = params.value("action", std::string{});
		if(action.empty()) return MethodResult::InvalidParams("action is required (\"Map/Action\" or \"Action\")");
		if(!actions.HasAction(action)) return MethodResult::AppError("unknown action: " + action);
		if(method == "input.action.press"){
			actions.TapInjected(action, (std::max)(1, params.value("frames", 1)));
		} else if(method == "input.action.hold"){
			input::Value2 value{ 1.0f, 0.0f };
			if(params.contains("value")){
				const Json& v = params["value"];
				if(v.is_number()) value = { v.get<float>(), 0.0f };
				else if(v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number()) value = { v[0].get<float>(), v[1].get<float>() };
				else return MethodResult::InvalidParams("value must be a number or [x, y]");
			} else if(params.contains("x") || params.contains("y")){
				value = { params.value("x", 0.0f), params.value("y", 0.0f) };
			}
			actions.HoldInjected(action, value);
		} else if(method == "input.action.release"){
			actions.ReleaseInjected(action);
		}
		Json result{ { "action", action }, { "state", StateJson(actions.State(action)) }, { "frame", actions.FrameCount() } };
		return MethodResult::Ok(std::move(result));
	}

	if(method == "input.binding.set"){
		input::BindingOverride value;
		value.map = params.value("map", std::string{});
		value.action = params.value("action", std::string{});
		value.binding = params.value("binding", 0);
		value.path = params.value("path", std::string{});
		if(value.map.empty() || value.action.empty()) return MethodResult::InvalidParams("map and action are required");
		if(!ReadPart(params, value.part)) return MethodResult::InvalidParams("part must be Path, Modifier, a composite part name or 0..3");
		if(!value.path.empty() && !input::IsValidControlPath(value.path)) return MethodResult::InvalidParams("unknown control path: " + value.path);
		if(!actions.SetBindingOverride(value)) return MethodResult::AppError("no such binding (map / action / binding / part)");
		return MethodResult::Ok(Json{
			{ "map", value.map }, { "action", value.action }, { "binding", value.binding }, { "part", value.part },
			{ "path", actions.EffectivePath(value.map, value.action, value.binding, value.part) },
		});
	}

	if(method == "input.binding.reset"){
		if(!params.contains("map")){
			actions.ClearBindingOverrides();
			return MethodResult::Ok(Json{ { "cleared", "all" } });
		}
		int part = input::kPathPart;
		if(!ReadPart(params, part)) return MethodResult::InvalidParams("bad part");
		const bool removed = actions.RemoveBindingOverride(params.value("map", std::string{}), params.value("action", std::string{}),
			params.value("binding", 0), part);
		return MethodResult::Ok(Json{ { "removed", removed } });
	}

	if(method == "input.bindings.save" || method == "input.bindings.load"){
		const std::filesystem::path path = params.contains("path") ? Utf8Path(params.value("path", std::string{})) : service->UserBindingsPath();
		if(path.empty()) return MethodResult::AppError("no path (user settings are not used in non-interactive launches; pass path)");
		std::string error;
		if(method == "input.bindings.save"){
			if(!input::SaveBindingOverridesFile(path, actions.BindingOverrides(), &error)) return MethodResult::AppError(error);
		} else {
			std::vector<input::BindingOverride> overrides;
			if(!input::LoadBindingOverridesFile(path, overrides, &error)) return MethodResult::AppError(error);
			actions.SetBindingOverrides(overrides);
		}
		return MethodResult::Ok(Json{ { "path", PathText(path) }, { "overrides", static_cast<std::uint64_t>(actions.BindingOverrides().size()) } });
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

} // namespace automation
