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

// ---------------------------------------------------------------------
// input.* の登録 (ISSUE-098)。Handler は下の DispatchInputMethod。
// ---------------------------------------------------------------------
constexpr const char* kInputDefs = R"json({
	"actionName": {"type": "string", "minLength": 1, "description": "\"Map/Action\" or \"Action\" (input.actions lists them)"},
	"actionState": {
		"type": "object",
		"properties": {
			"held": {"type": "boolean"},
			"pressed": {"type": "boolean", "description": "Went down this frame"},
			"released": {"type": "boolean", "description": "Went up this frame"},
			"value": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2, "description": "[x, y]"},
			"magnitude": {"type": "number"}
		},
		"required": ["held", "pressed", "released", "value", "magnitude"]
	},
	"actionResult": {
		"type": "object",
		"properties": {
			"action": {"type": "string"},
			"state": {"$ref": "#/$defs/actionState"},
			"frame": {"type": "integer", "description": "Input frame counter"}
		},
		"required": ["action", "state", "frame"]
	},
	"bindingPart": {
		"type": ["string", "integer"], "minimum": -2, "maximum": 3,
		"description": "Path (default), Modifier, a composite part (Up / Down / Left / Right, Negative / Positive), or -2 Modifier, -1 Path, 0..3 part index"
	},
	"bindingsFile": {
		"type": "object",
		"properties": {"path": {"type": "string"}, "overrides": {"type": "integer", "description": "Binding overrides now active"}},
		"required": ["path", "overrides"]
	}
})json";

#define INPUT_UNAVAILABLE R"json({"code": -32000, "when": "the input service is unavailable"})json"

const MethodSpec kInputMethods[] = {
	{ "input.actions",
	  "Action maps, actions, their bindings (after rebinds) and current states.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"maps": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string"},
			"enabled": {"type": "boolean"},
			"actions": {"type": "array", "items": {"type": "object", "properties": {
				"name": {"type": "string"},
				"type": {"type": "string", "enum": ["Button", "Value", "Vector2"]},
				"bindings": {"type": "array", "items": {"type": "object", "properties": {
					"index": {"type": "integer"},
					"composite": {"type": "string", "enum": ["None", "1DAxis", "2DVector"]},
					"path": {"type": "string", "description": "Control path (non-composite bindings)"},
					"parts": {"type": "object", "additionalProperties": {"type": "string"}, "description": "Part name -> control path (composites)"},
					"modifier": {"type": "string"}
				}, "required": ["index", "composite"]}},
				"state": {"$ref": "#/$defs/actionState"}
			}, "required": ["name", "type", "bindings", "state"]}}
		}, "required": ["name", "enabled", "actions"]}},
		"overrides": {"type": "integer", "description": "Active binding overrides (rebinds)"},
		"userBindingsPath": {"type": "string"},
		"rebinding": {"type": "boolean", "description": "An interactive rebind is waiting for input"}
	  }, "required": ["maps", "overrides", "userBindingsPath", "rebinding"]})json",
	  "[" INPUT_UNAVAILABLE "]" },
	{ "input.action.read", "State of one action this frame.",
	  R"json({"properties": {"action": {"$ref": "#/$defs/actionName"}}, "required": ["action"]})json",
	  R"json({"$ref": "#/$defs/actionResult"})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action"}])json" },
	{ "input.action.press",
	  "Press an action from the next frame for frames frames, then release it (a tap). Injected input goes through the action, not a key.",
	  R"json({"properties": {
		"action": {"$ref": "#/$defs/actionName"},
		"frames": {"type": "integer", "minimum": 1, "description": "Frames to hold (default 1)"}
	  }, "required": ["action"]})json",
	  R"json({"$ref": "#/$defs/actionResult"})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action"}])json" },
	{ "input.action.hold",
	  "Hold an action until input.action.release. value is a number (Value) or [x, y] (Vector2); x / y may be given separately. "
	  "Default 1. The larger of the injected and device values wins.",
	  R"json({"properties": {
		"action": {"$ref": "#/$defs/actionName"},
		"value": {"anyOf": [
			{"type": "number"},
			{"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}
		]},
		"x": {"type": "number"},
		"y": {"type": "number"}
	  }, "required": ["action"]})json",
	  R"json({"$ref": "#/$defs/actionResult"})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action"}])json" },
	{ "input.action.release", "Stop injecting an action, or every injected action when action is omitted.",
	  R"json({"properties": {"action": {"$ref": "#/$defs/actionName"}}})json",
	  R"json({"type": "object", "description": "{released: \"all\"} without action, otherwise {action, state, frame}", "properties": {
		"released": {"type": "string", "const": "all"},
		"action": {"type": "string"},
		"state": {"$ref": "#/$defs/actionState"},
		"frame": {"type": "integer"}
	  }})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action"}])json" },
	{ "input.map.enable", "Enable or disable an action map.",
	  R"json({"properties": {
		"map": {"type": "string", "minLength": 1},
		"enabled": {"type": "boolean", "description": "Default true"}
	  }, "required": ["map"]})json",
	  R"json({"type": "object", "properties": {"map": {"type": "string"}, "enabled": {"type": "boolean"}}, "required": ["map", "enabled"]})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action map"}])json" },
	{ "input.map.switch", "Enable only this action map (all others are disabled).",
	  R"json({"properties": {"map": {"type": "string", "minLength": 1}}, "required": ["map"]})json",
	  R"json({"type": "object", "properties": {"map": {"type": "string"}, "enabled": {"type": "boolean"}}, "required": ["map", "enabled"]})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "unknown action map"}])json" },
	{ "input.binding.set",
	  "Rebind one binding (or one composite part / its modifier) to a control path such as <Keyboard>/space. "
	  "An empty path unbinds it. Overrides are kept until input.binding.reset and can be saved with input.bindings.save.",
	  R"json({"properties": {
		"map": {"type": "string", "minLength": 1},
		"action": {"type": "string", "minLength": 1, "description": "Action name within map"},
		"binding": {"type": "integer", "minimum": 0, "description": "Binding index (default 0)"},
		"part": {"$ref": "#/$defs/bindingPart"},
		"path": {"type": "string", "description": "Control path, e.g. <Keyboard>/space or <Gamepad>/buttonSouth; empty unbinds"}
	  }, "required": ["map", "action"]})json",
	  R"json({"type": "object", "properties": {
		"map": {"type": "string"}, "action": {"type": "string"}, "binding": {"type": "integer"},
		"part": {"type": "integer", "description": "-2 Modifier, -1 Path, 0..3 composite part"},
		"path": {"type": "string", "description": "Effective path after the rebind"}
	  }, "required": ["map", "action", "binding", "part", "path"]})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32602, "when": "bad part or unknown control path"},
		{"code": -32000, "when": "no such map / action / binding / part"}])json" },
	{ "input.binding.reset", "Remove one binding override, or every override when map is omitted.",
	  R"json({"properties": {
		"map": {"type": "string"},
		"action": {"type": "string"},
		"binding": {"type": "integer", "minimum": 0},
		"part": {"$ref": "#/$defs/bindingPart"}
	  }})json",
	  R"json({"type": "object", "description": "{cleared: \"all\"} without map, otherwise {removed}", "properties": {
		"cleared": {"type": "string", "const": "all"},
		"removed": {"type": "boolean"}
	  }})json",
	  "[" INPUT_UNAVAILABLE "]" },
	{ "input.bindings.save", "Save the binding overrides to a file (default: the user settings file).",
	  R"json({"properties": {"path": {"type": "string", "minLength": 1}}})json",
	  R"json({"$ref": "#/$defs/bindingsFile"})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "no path in a non-interactive launch, or the file cannot be written"}])json" },
	{ "input.bindings.load", "Load binding overrides from a file (default: the user settings file), replacing the current ones.",
	  R"json({"properties": {"path": {"type": "string", "minLength": 1}}})json",
	  R"json({"$ref": "#/$defs/bindingsFile"})json",
	  "[" INPUT_UNAVAILABLE R"json(, {"code": -32000, "when": "no path in a non-interactive launch, or the file cannot be read"}])json" },
};

#undef INPUT_UNAVAILABLE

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

std::optional<MethodResult> DispatchInputGroup(const AutomationContext& context, const std::string& method, const Json& params){
	return DispatchInputMethod(context.input, method, params);
}

const MethodGroupRegistration kInputGroup({ "input", 20, kInputMethods, &DispatchInputGroup, kInputDefs });

} // namespace

} // namespace automation
