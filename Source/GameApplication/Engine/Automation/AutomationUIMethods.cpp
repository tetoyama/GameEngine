// =======================================================================
//
// AutomationUIMethods.cpp
//
// ui.* JSON-RPC メソッド (ISSUE-059)。Runtime UI の Widget を Entity 名で操作する (自動テスト用)。
//
//   ui.widgets   {scene?, visibleOnly?}          UIRect を持つ Entity の一覧 (描画順、Rect は Player View の物理ピクセル)
//   ui.click     {name, scene?}                  次の UI 更新で Click (Button: Click、Toggle: 反転)
//   ui.focus     {name, scene?}                  フォーカス (選択) を移す
//   ui.navigate  {direction, scene?}             選択中の Widget から up / down / left / right へ移す (次の UI 更新で)
//   ui.selected  {scene?}                        選択中の Widget 名
//   ui.value     {name, scene?, value?}          Slider / Toggle / ScrollView の値を読む (value があれば書く)
//   ui.events    {}                              直前の UI 更新で出たイベント
//   ui.pointer   {x, y, down?} | {release:true}  Pointer をデバイスの代わりに使う / やめる
//
// scene を省略すると、名前の Widget を持つ最初のアクティブ Scene。UI の Frame 更新は再生中だけ動く。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Registry/systemRegistry.h"
#include "System/UI/UISystem.h"

namespace automation {
namespace {

const char* EventKindName(ScriptUIEventKind kind){
	switch(kind){
	case ScriptUIEventKind::PointerEnter: return "PointerEnter";
	case ScriptUIEventKind::PointerExit: return "PointerExit";
	case ScriptUIEventKind::PointerDown: return "PointerDown";
	case ScriptUIEventKind::PointerUp: return "PointerUp";
	case ScriptUIEventKind::Click: return "Click";
	case ScriptUIEventKind::ValueChanged: return "ValueChanged";
	case ScriptUIEventKind::Select: return "Select";
	case ScriptUIEventKind::Deselect: return "Deselect";
	case ScriptUIEventKind::Submit: return "Submit";
	case ScriptUIEventKind::Cancel: return "Cancel";
	case ScriptUIEventKind::Scroll: return "Scroll";
	default: return "Unknown";
	}
}

bool ParseDirection(const std::string& text, ui::NavDirection& out){
	if(text == "up") out = ui::NavDirection::Up;
	else if(text == "down") out = ui::NavDirection::Down;
	else if(text == "left") out = ui::NavDirection::Left;
	else if(text == "right") out = ui::NavDirection::Right;
	else return false;
	return true;
}

struct SceneEntry {
	std::string name;
	SceneContext* context = nullptr;
};

std::vector<SceneEntry> Scenes(SceneManager* scenes, const std::string& filter){
	std::vector<SceneEntry> result;
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(!scene || (!filter.empty() && name != filter)) continue;
		SceneContext* context = scene->GetSceneContext();
		if(context && context->component) result.push_back({ name, context });
	}
	return result;
}

// name の Widget を持つ Scene (scene 指定があればそれだけ)。
SceneEntry FindWidgetScene(UISystem& uiSystem, SceneManager* scenes, const std::string& filter, const std::string& name){
	for(const SceneEntry& entry : Scenes(scenes, filter)){
		for(const UISystem::WidgetInfo& widget : uiSystem.Widgets(entry.context)){
			if(widget.name == name) return entry;
		}
	}
	return {};
}

Json WidgetJson(const UISystem::WidgetInfo& widget, const std::string& scene){
	return Json{
		{ "name", widget.name },
		{ "scene", scene },
		{ "id", widget.entity.GetPackedValue() },
		{ "kind", widget.kind },
		{ "rect", Json::array({ widget.rect.x, widget.rect.y, widget.rect.w, widget.rect.h }) },
		{ "visible", widget.visible },
		{ "interactable", widget.interactable },
		{ "selected", widget.selected },
		{ "hovered", widget.hovered },
		{ "pressed", widget.pressed },
		{ "value", widget.value },
		{ "text", widget.text },
		{ "drawOrder", widget.drawOrder },
	};
}

} // namespace

const std::vector<std::string>& UIMethodNames(){
	static const std::vector<std::string> names = {
		"ui.widgets", "ui.click", "ui.focus", "ui.navigate", "ui.selected", "ui.value", "ui.events", "ui.pointer",
	};
	return names;
}

std::optional<MethodResult> DispatchUIMethod(SceneManager* scenes, const std::string& method, const Json& params){
	if(method.rfind("ui.", 0) != 0) return std::nullopt;
	if(!scenes || !scenes->GetSystemRegistry()) return MethodResult::AppError("SceneManager is unavailable");
	UISystem* system = scenes->GetSystemRegistry()->GetSystem<UISystem>();
	if(!system) return MethodResult::AppError("UISystem is unavailable");
	UISystem& uiSystem = *system;
	const std::string sceneFilter = params.value("scene", std::string{});

	if(method == "ui.widgets"){
		const bool visibleOnly = params.value("visibleOnly", false);
		Json list = Json::array();
		for(const SceneEntry& entry : Scenes(scenes, sceneFilter)){
			for(const UISystem::WidgetInfo& widget : uiSystem.Widgets(entry.context)){
				if(visibleOnly && !widget.visible) continue;
				list.push_back(WidgetJson(widget, entry.name));
			}
		}
		return MethodResult::Ok(Json{ { "widgets", list }, { "frame", uiSystem.Frame() } });
	}

	if(method == "ui.events"){
		Json list = Json::array();
		for(const UISystem::EventRecord& record : uiSystem.Events()){
			list.push_back(Json{
				{ "kind", EventKindName(record.event.kind) },
				{ "widget", std::string(record.event.widget) },
				{ "value", record.event.value },
				{ "pointer", Json::array({ record.event.pointerX, record.event.pointerY }) },
			});
		}
		return MethodResult::Ok(Json{ { "events", list }, { "frame", uiSystem.Frame() } });
	}

	if(method == "ui.selected"){
		Json list = Json::array();
		for(const SceneEntry& entry : Scenes(scenes, sceneFilter)){
			const std::string name = uiSystem.SelectedName(entry.context);
			if(!name.empty()) list.push_back(Json{ { "scene", entry.name }, { "name", name } });
		}
		return MethodResult::Ok(Json{ { "selected", list } });
	}

	if(method == "ui.pointer"){
		if(params.value("release", false)){
			uiSystem.ClearPointerOverride();
			return MethodResult::Ok(Json{ { "override", false } });
		}
		if(!params.contains("x") || !params.contains("y") || !params["x"].is_number() || !params["y"].is_number()){
			return MethodResult::InvalidParams("x and y (player view pixels) are required, or release: true");
		}
		uiSystem.SetPointerOverride(params["x"].get<float>(), params["y"].get<float>(), params.value("down", false));
		return MethodResult::Ok(Json{ { "override", true } });
	}

	if(method == "ui.navigate"){
		ui::NavDirection direction = ui::NavDirection::None;
		if(!ParseDirection(params.value("direction", std::string{}), direction)){
			return MethodResult::InvalidParams("direction must be up / down / left / right");
		}
		int count = 0;
		for(const SceneEntry& entry : Scenes(scenes, sceneFilter)){
			if(uiSystem.RequestNavigate(entry.context, direction)) ++count;
		}
		return MethodResult::Ok(Json{ { "queued", count } });
	}

	const std::string name = params.value("name", std::string{});
	if(name.empty()) return MethodResult::InvalidParams("name (widget entity name) is required");
	const SceneEntry entry = FindWidgetScene(uiSystem, scenes, sceneFilter, name);
	if(!entry.context) return MethodResult::AppError("widget not found: " + name);

	if(method == "ui.click"){
		if(!uiSystem.RequestClick(entry.context, name)){
			return MethodResult::AppError("widget is not a visible, interactable Button / Toggle: " + name);
		}
		return MethodResult::Ok(Json{ { "queued", true }, { "scene", entry.name } });
	}

	if(method == "ui.focus"){
		if(!uiSystem.Select(entry.context, name)) return MethodResult::AppError("widget is not a visible, interactable selectable: " + name);
		return MethodResult::Ok(Json{ { "selected", name }, { "scene", entry.name } });
	}

	if(method == "ui.value"){
		if(params.contains("value")){
			if(!params["value"].is_number() && !params["value"].is_boolean()) return MethodResult::InvalidParams("value must be a number or bool");
			const float value = params["value"].is_boolean() ? (params["value"].get<bool>() ? 1.0f : 0.0f) : params["value"].get<float>();
			if(!uiSystem.SetValue(entry.context, name, value)) return MethodResult::AppError("widget has no value: " + name);
		}
		const std::optional<float> value = uiSystem.GetValue(entry.context, name);
		if(!value) return MethodResult::AppError("widget has no value: " + name);
		return MethodResult::Ok(Json{ { "name", name }, { "value", *value }, { "scene", entry.name } });
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

} // namespace automation
