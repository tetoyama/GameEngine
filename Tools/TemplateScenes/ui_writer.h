// シーンに UI と音を書く関数 (garden_scene.cpp と pixel_scene.cpp)。
#pragma once
#include "scene_writer.h"

namespace scenes {

// ---- UI (参照解像度 1280x720、左上が原点) ----
struct Rect {
	double anchorX = 0.5, anchorY = 0.5, x = 0, y = 0, width = 0, height = 0;
	bool stretch = false, visible = true, target = false;
};
inline std::string UIRect(const Rect& r){
	auto pair = [](double a, double b){ return "[" + Num(a) + ", " + Num(b) + "]"; };
	return Component("UIRectComponent", {{"AnchorMin", r.stretch ? pair(0, 0) : pair(r.anchorX, r.anchorY)},
		{"AnchorMax", r.stretch ? pair(1, 1) : pair(r.anchorX, r.anchorY)}, {"Pivot", r.stretch ? pair(0.5, 0.5) : pair(r.anchorX, r.anchorY)},
		{"AnchoredPosition", pair(r.x, r.y)}, {"SizeDelta", pair(r.width, r.height)}, {"Visible", Bool(r.visible)}, {"RaycastTarget", Bool(r.target)}});
}
inline std::string Rgba(Vec3 c, double a){ return "[" + Num(c.x) + ", " + Num(c.y) + ", " + Num(c.z) + ", " + Num(a) + "]"; }
inline std::string Image(Vec3 color, double alpha){ return Component("UIImageComponent", {{"Color", Rgba(color, alpha)}}); }
inline std::string Label(const std::string& text, double size, Vec3 color, int alignH = 1){
	return Component("UITextComponent", {{"Text", "\"" + text + "\""}, {"FontSize", Num(size)}, {"Color", Rgba(color, 1)},
		{"AlignH", Num(alignH)}, {"AlignV", "1"}, {"Shadow", "true"}});
}
inline const Vec3 kGold{1.0, 0.78, 0.42}, kPaper{0.94, 0.93, 0.88}, kInk{0.03, 0.035, 0.06}, kButton{0.13, 0.15, 0.22};

inline int Canvas(Scene& scene, const std::string& name, bool visible, double dim){
	std::vector<std::string> parts = {UIRect({.stretch = true, .visible = visible, .target = dim > 0}),
		Component("UICanvasScalerComponent", {{"ScaleMode", "1"}, {"ScaleFactor", "1"}, {"ReferenceResolution", "[1280, 720]"},
			{"ScreenMatchMode", "1"}, {"Match", "0.5"}})};
	if(dim > 0) parts.push_back(Image(kInk, dim));
	return scene.Add(name, {}, parts);
}
inline void Words(Scene& scene, int parent, const std::string& name, Rect rect, const std::string& text, double size, Vec3 color, int alignH = 1){
	scene.Add(name, {.parent = parent}, {UIRect(rect), Label(text, size, color, alignH)});
}
inline Fields Selectable(bool first){
	return {{"Interactable", "true"}, {"HighlightedColor", "[1.6, 1.6, 1.6, 1]"}, {"SelectedColor", "[1.4, 1.4, 1.4, 1]"},
		{"PressedColor", "[0.8, 0.8, 0.8, 1]"}, {"DefaultSelected", Bool(first)}, {"HighlightColor", Rgba(kGold, 1)}};
}
inline void Button(Scene& scene, int parent, const std::string& name, double y, const std::string& text, bool first = false, double height = 48){
	const int id = scene.Add(name, {.parent = parent}, {UIRect({.y = y, .width = 300, .height = height, .target = true}), Image(kButton, 0.92),
		Component("UIButtonComponent", Selectable(first))});
	Words(scene, id, name + " Label", {.stretch = true}, text, 24, kPaper);
}
inline void Slider(Scene& scene, int parent, const std::string& name, double y, const std::string& text, double low = 0, double high = 1){
	Words(scene, parent, name + " Label", {.x = -170, .y = y, .width = 220, .height = 40}, text, 24, kPaper, 0);
	Fields fields = Selectable(false);
	fields.insert(fields.end(), {{"MinValue", Num(low)}, {"MaxValue", Num(high)}, {"Value", "1"}, {"KeyStep", Num((high - low) / 10)}, {"Fill", name + " Fill"}});
	const int id = scene.Add(name, {.parent = parent}, {UIRect({.x = 90, .y = y, .width = 300, .height = 22, .target = true}), Image(kButton, 0.95),
		Component("UISliderComponent", fields)});
	scene.Add(name + " Fill", {.parent = id}, {UIRect({.stretch = true}), Image(kGold, 1)});
}

inline void Toggle(Scene& scene, int parent, const std::string& name, double y, const std::string& text){
	Words(scene, parent, name + " Label", {.x = -170, .y = y, .width = 220, .height = 40}, text, 24, kPaper, 0);
	Fields fields = Selectable(false);
	fields.insert(fields.end(), {{"IsOn", "false"}, {"Checkmark", name + " Mark"}});
	const int box = scene.Add(name, {.parent = parent}, {UIRect({.x = -44, .y = y, .width = 30, .height = 30, .target = true}), Image(Vec3{0.34, 0.38, 0.5}, 1),
		Component("UIToggleComponent", fields)});
	scene.Add(name + " Mark", {.parent = box}, {UIRect({.width = 17, .height = 17}), Image(kGold, 1)});
}

// ---- GameMenu / PauseMenu (Script/Script) が名前で探す画面 ----
struct SettingsOptions {
	bool camera = false, language = false;   // camera: 視点をマウスで回すゲーム
	int controls = 10;                       // 操作の割り当ての行数。10 を超えると 3 列になる
};
inline void SettingsScreens(Scene& scene, const SettingsOptions& options){
	const int settings = Canvas(scene, "Settings UI", false, 0.9);
	double y = options.camera ? -310 : -250;
	Words(scene, settings, "Settings Heading", {.y = y, .width = 800, .height = 60}, "@menu.settings", 44, kGold);
	y += 26;
	const auto next = [&](double step = 42){ return y += step; };
	Slider(scene, settings, "Settings BGM", next(), "@settings.bgm");
	Slider(scene, settings, "Settings SE", next(), "@settings.se");
	Slider(scene, settings, "Settings Vibration", next(), "@settings.vibration");
	if(options.camera){
		Slider(scene, settings, "Settings Sensitivity", next(), "@settings.sensitivity", 0.2, 3);
		Toggle(scene, settings, "Settings Invert Y", next(), "@settings.invert_y");
	}
	Toggle(scene, settings, "Settings Fullscreen", next(), "@settings.fullscreen");
	Toggle(scene, settings, "Settings VSync", next(), "@settings.vsync");
	next(6);
	Button(scene, settings, "Settings Resolution", next(), "", false, 40);
	Button(scene, settings, "Settings Quality", next(46), "", false, 40);
	if(options.language) Button(scene, settings, "Settings Language", next(46), "@settings.language", false, 40);
	Button(scene, settings, "Settings Controls", next(46), "@settings.controls", false, 40);
	Button(scene, settings, "Settings Back", next(52), "@menu.back", false, 40);

	// 操作の割り当て。行はスクリプトが .inputactions から埋め、余った行は隠す。
	const int controls = Canvas(scene, "Controls UI", false, 0.9);
	Words(scene, controls, "Controls Heading", {.y = -290, .width = 800, .height = 60}, "@settings.controls", 44, kGold);
	Words(scene, controls, "Controls Hint", {.y = -244, .width = 900, .height = 30}, "@controls.hint", 18, kPaper);
	const bool wide = options.controls > 10;
	const int perColumn = wide ? (options.controls + 2) / 3 : 10;
	for(int i = 0; i < options.controls; ++i){
		const double row = -198 + 420.0 / perColumn * (i % perColumn), column = wide ? 412 * (i / perColumn - 1) : 0;
		const double width = wide ? 196 : 280, height = wide ? 32 : 36, size = wide ? 17 : 22;
		const std::string name = "Control " + Num(i + 1);
		Words(scene, controls, name + " Name", {.x = column - (wide ? 98 : 140), .y = row, .width = width, .height = height}, "", size, kPaper, 0);
		const int id = scene.Add(name, {.parent = controls}, {UIRect({.x = column + (wide ? 98 : 150), .y = row, .width = width, .height = height, .target = true}), Image(kButton, 0.92),
			Component("UIButtonComponent", Selectable(false))});
		Words(scene, id, name + " Label", {.stretch = true}, "", size - (wide ? 0 : 1), kPaper);
	}
	Button(scene, controls, "Controls Reset", 236, "@controls.reset", false, 40);
	Button(scene, controls, "Controls Back", 286, "@menu.back", false, 40);
}

// ---- 音 ----
inline std::string Sound(const std::string& file, double volume, const std::string& group, bool loop = false){
	return Component("AudioComponent", {{"FilePath", file}, {"Loop", Bool(loop)}, {"Volume", Num(volume)}, {"Pitch", "1"},
		{"PlayOnStart", "false"}, {"Group", group}});
}

// 置くだけのポーズ画面一式 (PauseMenu)。lockCursor: 遊んでいる間カーソルを隠す。open: 始まって 1 秒後に開く画面 (自動の確認用)。
inline void PauseScreens(Scene& scene, const SettingsOptions& options, bool lockCursor = false, const std::string& open = {}, const std::string& titleScene = {}){
	const int pause = Canvas(scene, "Pause UI", false, 0.6);
	scene.Add("Pause Panel", {.parent = pause}, {UIRect({.y = titleScene.empty() ? -20.0 : 6.0, .width = 420, .height = titleScene.empty() ? 320.0 : 376.0}), Image(kInk, 0.94)});   // 後ろに題名などがあっても読めるように
	Words(scene, pause, "Pause Heading", {.y = -130, .width = 800, .height = 60}, "@menu.paused", 48, kGold);
	Button(scene, pause, "Pause Resume", -30, "@menu.resume");
	Button(scene, pause, "Pause Settings", 30, "@menu.settings");
	if(!titleScene.empty()) Button(scene, pause, "Pause Title", 90, "@menu.title");
	Button(scene, pause, "Pause Quit", titleScene.empty() ? 90 : 146, "@menu.quit");
	SettingsScreens(scene, options);
	scene.Add("Menu", {}, {Component("ScriptComponent", {}, std::string("        PauseMenu:\n          lockCursor: ") + Bool(lockCursor) + (titleScene.empty() ? "" : "\n          titleScene: \"" + titleScene + "\"") + "\n          openAtStart: \"" + open + "\"\n")});
	scene.Add("UI Sound", {}, {Sound("Asset/Audio/Synth/Click.wav", 0.4, "UI")});
}

} // namespace scenes
