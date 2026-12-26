#include "GameMenu.h"
#include "Net/NetScriptAPI.h"

#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "DebugTools/DebugSystem.h"

#include <cstring>

namespace {
constexpr int kControlRows = 48;
constexpr float kRebindTimeout = 8.0f;    // 秒。押す物が無い人が閉じ込められないように
}

void GameMenu::OnStart(){
	const auto click = [this](const std::string& widget, std::function<void()> action){
		SubscribeUI(widget.c_str(), ScriptUIEventKind::Click, [this, action](const ScriptUIEvent&){
			AudioPlay("UI Sound");
			action();
		});
	};
	const auto option = [this](const char* widget, const char* name){
		SubscribeUI(widget, ScriptUIEventKind::ValueChanged, [this, name](const ScriptUIEvent& e){ Game().SetOption(name, e.value); });
	};
	UnsubscribeUI();
	click("Title Play", [this]{ OnPlayPressed(); });
	click("Title Settings", [this]{ OpenSettings(); });
	click("Title Quit", [this]{ Game().Quit(); });
	click("Pause Resume", [this]{ Show(Screen::Playing); });
	click("Pause Settings", [this]{ OpenSettings(); });
	click("Pause Title", [this]{ Show(Screen::Title); });
	click("Pause Quit", [this]{ Game().Quit(); });
	click("Settings Resolution", [this]{ NextResolution(); });
	click("Settings Quality", [this]{
		const int quality = (static_cast<int>(Game().Option("GraphicsQuality", 2.0f)) + 1) % 4;
		Game().SetOption("GraphicsQuality", static_cast<float>(quality));
		ShowQuality();
	});
	click("Settings Language", [this]{ NextLanguage(); });
	click("Settings Controls", [this]{ OpenControls(); });
	click("Settings Back", [this]{ Show(m_settingsFrom); });
	click("Controls Reset", [this]{ Game().ResetControls(); ShowControls(); });
	click("Controls Back", [this]{ ShowSettings(); });
	click("Result Next", [this]{ OnNextStage(); });
	click("Result Retry", [this]{ StartGame(); });
	click("Result Title", [this]{ Show(Screen::Title); });
	for(int i = 1; i <= kControlRows; ++i){
		click("Control " + std::to_string(i), [this, i]{
			const auto controls = Game().Controls();
			if(i > static_cast<int>(controls.size()) || !Game().StartRebind(controls[i - 1].id.c_str())) return;
			m_waiting = i;
			m_waitTime = 0.0f;
			UISetText(("Control " + std::to_string(i)).c_str(), "@controls.press");
		});
	}

	SubscribeUI("Settings BGM", ScriptUIEventKind::ValueChanged, [this](const ScriptUIEvent& e){ Game().SetVolume("BGM", e.value); });
	SubscribeUI("Settings SE", ScriptUIEventKind::ValueChanged, [this](const ScriptUIEvent& e){ Game().SetVolume("SE", e.value); });
	option("Settings Sensitivity", "MouseSensitivity");
	option("Settings Invert Y", "InvertY");
	SubscribeUI("Settings Vibration", ScriptUIEventKind::ValueChanged, [this](const ScriptUIEvent& e){
		Game().SetOption("Vibration", e.value);
		Game().Rumble(0.6f, 0.6f, 0.15f);      // 強さを手で確かめられるように
	});
	SubscribeUI("Settings Fullscreen", ScriptUIEventKind::ValueChanged, [this](const ScriptUIEvent& e){ SetDisplay(e.value > 0.5f, -1); });
	SubscribeUI("Settings VSync", ScriptUIEventKind::ValueChanged, [this](const ScriptUIEvent& e){ SetDisplay(-1, e.value > 0.5f); });
	// Esc / ゲームパッドの B で 1 つ戻る。
	SubscribeUI("", ScriptUIEventKind::Cancel, [this](const ScriptUIEvent&){
		if(m_updates == m_changedAt) return;   // 画面を変えたのと同じ一押し
		if(m_screen == Screen::Paused) Show(Screen::Playing);
		else if(m_screen == Screen::Settings) Show(m_settingsFrom);
		else if(m_screen == Screen::Controls && !m_waiting) ShowSettings();
	});
	Show(Screen::Title);
}

void GameMenu::OnStop(){
	Game().SetTimeScale(1.0f);
	Game().CancelRebind();
}

void GameMenu::OnUpdate(float dt){
	++m_updates;
	const float real = Game().UnscaledDeltaTime();   // メニューは、ゲームの時間を止めている間も動く
	const bool focused = Game().IsFocused(), lost = m_focused && !focused;
	m_focused = focused;
	if(m_screen == Screen::Playing && (lost || (PausesOnKey() && WasPressed("UI/Pause") && m_updates - m_changedAt >= 2))) Show(Screen::Paused);
	else if(m_screen == Screen::Paused && WasPressed("UI/Pause") && m_updates - m_changedAt >= 2) Show(Screen::Playing);

	if(m_screen == Screen::Playing) OnGameUpdate(dt);
	else if(m_screen == Screen::Loading) UpdateLoading(real);
	else{
		if(m_screen == Screen::Controls) UpdateControls(real);
		OnMenuUpdate(real);
	}
}

void GameMenu::StartGame(){
	Show(Screen::Playing);
	OnGameStart();
}

bool GameMenu::OpenScene(const std::string& path){
	if(!LoadSceneInBackground(path.c_str())) return false;
	m_loadingFrom = m_screen;
	m_loadingTime = 0.0f;
	Show(Screen::Loading);
	return true;
}

void GameMenu::UpdateLoading(float dt){
	const float progress = BackgroundLoadProgress();
	if(progress < 0.0f){
		Log("the scene could not be loaded");
		Show(m_loadingFrom);
		return;
	}
	// すぐに終わる読み込みで、画面をちらつかせない。
	m_loadingTime += dt;
	if(m_loadingTime < 0.15f) return;
	UISetVisible("Loading UI", true);
	UISetValue("Loading Bar", progress);
}

void GameMenu::FinishGame(bool won, const std::string& detail){
	UISetText("Result Heading", won ? "@result.won" : "@result.lost");
	UISetText("Result Detail", detail.c_str());
	const bool next = won && HasNextStage();
	UISetVisible("Result Next", next);
	Show(Screen::Result);
	if(next) UISelect("Result Next");
}

void GameMenu::Show(Screen screen){
	m_screen = screen;
	m_changedAt = m_updates;
	if(m_waiting) Game().CancelRebind();
	m_waiting = 0;
	UISetVisible("Title UI", screen == Screen::Title);
	UISetVisible("HUD UI", screen == Screen::Playing || screen == Screen::Paused);
	UISetVisible("Pause UI", screen == Screen::Paused);
	UISetVisible("Settings UI", screen == Screen::Settings);
	UISetVisible("Controls UI", screen == Screen::Controls);
	UISetVisible("Result UI", screen == Screen::Result);
	if(screen != Screen::Loading) UISetVisible("Loading UI", false); // 出すのは UpdateLoading
	const bool paused = screen == Screen::Paused || ((screen == Screen::Settings || screen == Screen::Controls) && m_settingsFrom == Screen::Paused);
	// 部屋にいる間は、自分だけ時間を止められない。
	const bool together = NetAPI(GetModuleTable<ScriptNetAPI>(), ref).State() != NetState::Offline;
	Game().SetTimeScale(paused && !together ? 0.0f : 1.0f);
	if(LocksCursor()) Game().SetCursorLocked(screen == Screen::Playing);
	switch(screen){
	case Screen::Title: UISelect("Title Play"); break;
	case Screen::Paused: UISelect("Pause Resume"); break;
	case Screen::Settings: UISelect("Settings Back"); break;
	case Screen::Controls: UISelect("Controls Back"); break;
	case Screen::Result: UISelect("Result Retry"); break;
	default: break;
	}
	static const char* const names[] = { "title", "playing", "paused", "settings", "controls", "result", "loading" };
	Log(std::string("screen ") + names[static_cast<int>(screen)]);
}

void GameMenu::OpenSettings(){
	m_settingsFrom = m_screen;
	ShowSettings();
}

void GameMenu::ShowQuality(){
	const std::string key = "quality." + std::to_string(static_cast<int>(Game().Option("GraphicsQuality", 2.0f)));
	UISetText("Settings Quality", Text("settings.quality", { Text(key.c_str()) }).c_str());
}

void GameMenu::ShowSettings(){
	ShowQuality();
	UISetValue("Settings BGM", Game().Volume("BGM"));
	UISetValue("Settings SE", Game().Volume("SE"));
	UISetValue("Settings Vibration", Game().Option("Vibration", 1.0f));
	UISetValue("Settings Sensitivity", Game().Option("MouseSensitivity", 1.0f));
	UISetValue("Settings Invert Y", Game().Option("InvertY", 0.0f));
	if(const ScriptGameAPI* table = Game().Table()){
		int32_t width = 0, height = 0;
		uint8_t fullscreen = 0, vsync = 0;
		table->getDisplay(&width, &height, &fullscreen, &vsync);
		UISetValue("Settings Fullscreen", fullscreen ? 1.0f : 0.0f);
		UISetValue("Settings VSync", vsync ? 1.0f : 0.0f);
		// 全画面は常に画面と同じ大きさなので、選べるのはウィンドウの時だけ。
		UISetText("Settings Resolution", (std::to_string(width) + " x " + std::to_string(height)).c_str());
		UISetInteractable("Settings Resolution", !fullscreen);
	}
	Show(Screen::Settings);
}

void GameMenu::SetDisplay(int fullscreen, int vsync){
	const ScriptGameAPI* table = Game().Table();
	if(!table) return;
	int32_t width = 0, height = 0;
	uint8_t wasFullscreen = 0, hadVsync = 0;
	table->getDisplay(&width, &height, &wasFullscreen, &hadVsync);
	const uint8_t full = fullscreen < 0 ? wasFullscreen : static_cast<uint8_t>(fullscreen);
	table->setDisplay(width, height, full, vsync < 0 ? hadVsync : static_cast<uint8_t>(vsync));
	UISetInteractable("Settings Resolution", !full);
}

void GameMenu::NextResolution(){
	const ScriptGameAPI* table = Game().Table();
	if(!table) return;
	int32_t width = 0, height = 0, w = 0, h = 0;
	uint8_t fullscreen = 0, vsync = 0;
	table->getDisplay(&width, &height, &fullscreen, &vsync);
	uint32_t next = 0;
	for(uint32_t i = 0; table->displayModeAt(i, &w, &h); ++i) if(w < width || (w == width && h <= height)) next = i + 1;
	if(!table->displayModeAt(next, &w, &h) && !table->displayModeAt(0, &w, &h)) return;
	table->setDisplay(w, h, fullscreen, vsync);
	UISetText("Settings Resolution", (std::to_string(w) + " x " + std::to_string(h)).c_str());
	Log("resolution " + std::to_string(w) + "x" + std::to_string(h));
}

void GameMenu::OpenControls(){
	ShowControls();
	Show(Screen::Controls);
}

// 文字列表に無ければ、id の "Player/Move/Up" から "Move Up" を作る。
std::string GameMenu::ControlName(const std::string& id) const {
	std::string key = "action." + id;
	for(char& c : key) if(c == '/') c = '.';
	const std::string text = Game().Text(key.c_str());
	if(text != key) return text;
	std::string name = id.substr(id.find('/') + 1);
	for(char& c : name) if(c == '/') c = ' ';
	return name;
}

void GameMenu::ShowControls(){
	const auto controls = Game().Controls();
	for(int i = 1; i <= kControlRows; ++i){
		const std::string row = "Control " + std::to_string(i), name = row + " Name";
		const bool used = i <= static_cast<int>(controls.size());
		if(!UISetVisible(row.c_str(), used)){
			if(used) Log("the Controls UI has no row for " + controls[i - 1].id);
			break;
		}
		UISetVisible(name.c_str(), used);
		if(!used) continue;
		const auto& control = controls[i - 1];
		UISetText(name.c_str(), ControlName(control.id).c_str());
		std::string keys = control.keyboard;
		if(!control.gamepad.empty()) keys += (keys.empty() ? "" : "  /  ") + control.gamepad;
		UISetText(row.c_str(), keys.empty() ? "-" : keys.c_str());
	}
}

void GameMenu::UpdateControls(float dt){
	if(!m_waiting) return;
	m_waitTime += dt;
	if(m_waitTime > kRebindTimeout) Game().CancelRebind();
	if(Game().IsRebinding()) return;
	m_waiting = 0;
	m_changedAt = m_updates;
	ShowControls();
}

void GameMenu::NextLanguage(){
	const ScriptGameAPI* table = Game().Table();
	if(!table) return;
	const std::string current = Game().Language();
	const char* code = nullptr;
	const char* name = nullptr;
	uint32_t next = 0;
	for(uint32_t i = 0; table->languageAt(i, &code, &name); ++i) if(current == code) next = i + 1;
	if(!table->languageAt(next, &code, &name) && !table->languageAt(0, &code, &name)) return;
	const std::string chosen = code;
	Game().SetLanguage(chosen.c_str());
	Log("language " + chosen);
	ShowQuality();     // 文字を組み立てているので、自分で作り直す
}

std::string GameMenu::Text(const char* key, const std::vector<std::string>& arguments) const {
	std::string text = Game().Text(key);
	for(size_t i = 0; i < arguments.size(); ++i){
		const std::string mark = "{" + std::to_string(i) + "}";
		for(size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + arguments[i].size())) text.replace(at, mark.size(), arguments[i]);
	}
	return text;
}

std::string GameMenu::ControlsText(const char* key) const {
	std::string text = Game().Text(key);
	// ControlText は呼ぶたびに割り当ての一覧を作り直すので、一覧は 1 回だけ作る。
	if(text.find('{') == std::string::npos) return text;
	const bool pad = Game().Table() && Game().Table()->usingGamepad();
	for(const auto& control : Game().Controls()){
		const std::string mark = "{" + control.id + "}", & first = pad ? control.gamepad : control.keyboard;
		if(const size_t at = text.find(mark); at != std::string::npos) text.replace(at, mark.size(), first.empty() ? (pad ? control.keyboard : control.gamepad) : first);
	}
	return text;
}

void GameMenu::Log(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO(std::string("[") + LogName() + "] " + message);
}
