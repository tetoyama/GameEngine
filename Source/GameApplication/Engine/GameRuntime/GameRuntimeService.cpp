// =======================================================================
//
// GameRuntimeService.cpp
//
// =======================================================================
#include "GameRuntimeService.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>

#pragma comment(lib, "dxgi.lib")

#include "Config/ConfigSystem.h"
#include "DebugTools/DebugSystem.h"
#include "GameRuntime/CrashReporter.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Platform/WindowSystem/mainWindow.h"
#include "Platform/WindowSystem/windowSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Render/RenderSystem/RenderQuality.h"
#include "Scene/System/Audio/audioSystem.h"
#include "Scene/sceneManager.h"

namespace {

GameRuntimeService* g_active = nullptr;

constexpr const char* kQuality = "GraphicsQuality";

// 遊ぶ人がまだ選んでいない時の画質。専用のビデオメモリを持たない PC では軽くする。
render::QualityLevel DefaultQuality(){
	Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
	Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
	if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) return render::QualityLevel::High;
	size_t memory = 0;
	for(UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i){
		DXGI_ADAPTER_DESC1 desc{};
		if(SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) memory = (std::max)(memory, static_cast<size_t>(desc.DedicatedVideoMemory));
	}
	constexpr size_t kGiB = size_t{1} << 30;
	return memory < kGiB * 3 / 2 ? render::QualityLevel::Low : memory < 3 * kGiB ? render::QualityLevel::Medium : render::QualityLevel::High;
}

std::string SystemLanguage(){
	wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
	if(GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) == 0) return {};
	std::string result;
	for(const wchar_t* c = name; *c; ++c) result += static_cast<char>(*c); // BCP 47 は ASCII
	// 中国語は地域で字体が決まる。
	if(result == "zh-CN" || result == "zh-SG") return "zh-Hans";
	if(result == "zh-TW" || result == "zh-HK" || result == "zh-MO") return "zh-Hant";
	return result;
}

} // namespace

// Script から呼ばれる関数。DLL 境界なので例外を外へ出さない。
struct GameScriptTable {
	static GameRuntimeService* S(){ return g_active; }

	static uint8_t SaveWrite(const char* slot, const void* data, uint64_t size) noexcept {
		if(!S() || !slot) return 0;
		std::string error;
		if(S()->m_saves.Write(slot, data, size, &error)) return 1;
		S()->ReportSaveError(std::string("Save '") + slot + "': " + error);
		return 0;
	}
	static int64_t SaveRead(const char* slot, void* buffer, uint64_t capacity) noexcept {
		if(!S() || !slot) return -1;
		std::string error;
		const auto blob = S()->m_saves.Read(slot, &error);
		if(!blob){
			if(S()->m_saves.Exists(slot)) S()->ReportSaveError(std::string("Load '") + slot + "': " + error);
			return -1;
		}
		if(blob->recovered && capacity == 0) S()->ReportSaveError(std::string("Load '") + slot + "': the save was damaged; using the backup");
		if(buffer && capacity > 0) std::memcpy(buffer, blob->data.data(), (std::min)(static_cast<size_t>(capacity), blob->data.size()));
		return static_cast<int64_t>(blob->data.size());
	}
	static uint8_t SaveExists(const char* slot) noexcept { return S() && slot && S()->m_saves.Exists(slot); }
	static uint8_t SaveDelete(const char* slot) noexcept { return S() && slot && S()->m_saves.Remove(slot); }
	static uint8_t SaveSlotAt(uint32_t index, char* slot, uint32_t capacity, int64_t* modified, uint64_t* size) noexcept {
		if(!S()) return 0;
		const auto slots = S()->m_saves.List();
		if(index >= slots.size()) return 0;
		const auto& info = slots[index];
		if(slot){
			if(capacity <= info.slot.size()) return 0;
			std::memcpy(slot, info.slot.c_str(), info.slot.size() + 1);
		}
		if(modified) *modified = info.modifiedUnixSeconds;
		if(size) *size = info.size;
		return 1;
	}

	static uint8_t IsShippedGame() noexcept { return project::LaunchOptions().gameMode ? 1 : 0; }
	static void Quit() noexcept { if(S()) S()->Quit(); }

	static uint8_t SetDisplay(int32_t width, int32_t height, uint8_t fullscreen, uint8_t vsync) noexcept {
		return S() && S()->SetDisplay(width, height, fullscreen != 0, vsync != 0);
	}
	static void GetDisplay(int32_t* width, int32_t* height, uint8_t* fullscreen, uint8_t* vsync) noexcept {
		if(!S()) return;
		if(width) *width = S()->m_settings.width;
		if(height) *height = S()->m_settings.height;
		if(fullscreen) *fullscreen = S()->m_settings.fullscreen;
		if(vsync) *vsync = S()->m_settings.vsync;
	}
	static uint8_t DisplayModeAt(uint32_t index, int32_t* width, int32_t* height) noexcept {
		if(!S()) return 0;
		const auto modes = S()->DisplayModes();
		if(index >= modes.size()) return 0;
		if(width) *width = modes[index].first;
		if(height) *height = modes[index].second;
		return 1;
	}
	static uint8_t SetVolume(const char* group, float volume) noexcept { return S() && group && S()->SetVolume(group, volume); }
	static float GetVolume(const char* group) noexcept { return S() && group ? S()->GetVolume(group) : 1.0f; }

	static const char* Translate(const char* key) noexcept {
		if(!key) return "";
		const std::string* text = S() ? S()->m_localization.Find(key) : nullptr;
		return text ? text->c_str() : key;
	}
	static const char* Language() noexcept { return S() ? S()->m_localization.Current().c_str() : ""; }
	static uint8_t SetLanguage(const char* code) noexcept { return S() && code && S()->SetLanguage(code); }
	static uint8_t LanguageAt(uint32_t index, const char** code, const char** name) noexcept {
		if(!S()) return 0;
		const auto languages = S()->m_localization.Languages();
		if(index >= languages.size()) return 0;
		if(code) *code = languages[index]->code.c_str();
		if(name) *name = languages[index]->name.c_str();
		return 1;
	}

	static uint8_t UnlockAchievement(const char* id) noexcept { return S() && id && S()->UnlockAchievement(id); }
	static uint8_t IsAchievementUnlocked(const char* id) noexcept { return S() && id && S()->m_achievements.unlocked.contains(id); }
	static uint8_t SetStat(const char* id, int32_t value) noexcept { return S() && id && S()->SetStat(id, value); }
	static int32_t GetStat(const char* id) noexcept {
		if(!S() || !id) return 0;
		const auto found = S()->m_achievements.stats.find(id);
		return found == S()->m_achievements.stats.end() ? 0 : found->second;
	}
	static const char* PlayerName() noexcept {
		static std::string name;
		name = S() ? S()->m_steam.PlayerName() : std::string();
		return name.c_str();
	}
	static void Rumble(int32_t gamepad, float low, float high, float seconds) noexcept {
		if(!S() || !S()->m_dependencies.input) return;
		const float strength = (std::clamp)(S()->GetOption("Vibration", 1.0f), 0.0f, 1.0f);
		S()->m_dependencies.input->SetRumble(gamepad, low * strength, high * strength, seconds);
	}
	static void SetCursorLocked(uint8_t locked) noexcept {
		if(S() && S()->m_dependencies.input) S()->m_dependencies.input->SetCursorLocked(locked != 0);
	}
	static uint8_t IsCursorLocked() noexcept { return S() && S()->m_dependencies.input && S()->m_dependencies.input->IsCursorLocked(); }

	static input::InputActionSystem* Actions(){ return S() && S()->m_dependencies.input ? &S()->m_dependencies.input->Actions() : nullptr; }
	static void CopyText(const std::string& text, char* buffer, uint32_t capacity){
		if(!buffer || capacity == 0) return;
		const size_t size = (std::min)(text.size(), static_cast<size_t>(capacity) - 1);
		std::memcpy(buffer, text.data(), size);
		buffer[size] = 0;
	}
	static std::string ControlId(const input::InputActionSystem::PlayerControl& control){
		return control.map + "/" + control.action + (control.partName.empty() ? "" : "/" + control.partName);
	}
	static void SetTimeScale(float scale) noexcept { if(S()) S()->SetTimeScale(scale); }
	static float GetTimeScale() noexcept { return S() ? S()->m_timeScale : 1.0f; }
	static float UnscaledDeltaTime() noexcept {
		const SceneManager* scenes = S() ? S()->m_dependencies.scenes : nullptr;
		return scenes ? S()->m_dependencies.scenes->GetContext()->unscaledDeltaTime : 0.0f;
	}
	static uint8_t IsFocused() noexcept { return S() && S()->m_dependencies.input && S()->m_dependencies.input->IsFocused(); }
	static uint8_t SetOption(const char* name, float value) noexcept { return S() && name && S()->SetOption(name, value); }
	static float GetOption(const char* name, float fallback) noexcept { return S() && name ? S()->GetOption(name, fallback) : fallback; }
	static uint8_t ControlAt(uint32_t index, char* id, uint32_t idCapacity, char* keyboard, uint32_t keyboardCapacity, char* gamepad, uint32_t gamepadCapacity) noexcept {
		const input::InputActionSystem* actions = Actions();
		if(!actions) return 0;
		const auto controls = actions->PlayerControls();
		if(index >= controls.size()) return 0;
		CopyText(ControlId(controls[index]), id, idCapacity);
		CopyText(input::ControlPromptName(controls[index].keyboard), keyboard, keyboardCapacity);
		CopyText(input::ControlPromptName(controls[index].gamepad), gamepad, gamepadCapacity);
		return 1;
	}
	static uint8_t StartRebind(const char* id) noexcept {
		input::InputActionSystem* actions = Actions();
		if(!actions || !id) return 0;
		for(const auto& control : actions->PlayerControls()) if(ControlId(control) == id) return actions->StartPlayerRebind(control.map, control.action, control.part);
		return 0;
	}
	static void CancelRebind() noexcept { if(auto* actions = Actions()) actions->CancelPlayerRebind(); }
	static uint8_t IsRebinding() noexcept { const auto* actions = Actions(); return actions && actions->IsPlayerRebinding(); }
	static void ResetControls() noexcept { if(auto* actions = Actions()) actions->ClearBindingOverrides(); }
	static uint8_t UsingGamepad() noexcept { const auto* actions = Actions(); return actions && actions->UsingGamepad(); }
};

const ScriptGameAPI* GameRuntimeService::ScriptTable(){
	static const ScriptGameAPI table = {
		sizeof(ScriptGameAPI),
		&GameScriptTable::SaveWrite, &GameScriptTable::SaveRead, &GameScriptTable::SaveExists, &GameScriptTable::SaveDelete, &GameScriptTable::SaveSlotAt,
		&GameScriptTable::IsShippedGame, &GameScriptTable::Quit,
		&GameScriptTable::SetDisplay, &GameScriptTable::GetDisplay, &GameScriptTable::DisplayModeAt, &GameScriptTable::SetVolume, &GameScriptTable::GetVolume,
		&GameScriptTable::Translate, &GameScriptTable::Language, &GameScriptTable::SetLanguage, &GameScriptTable::LanguageAt,
		&GameScriptTable::UnlockAchievement, &GameScriptTable::IsAchievementUnlocked, &GameScriptTable::SetStat, &GameScriptTable::GetStat, &GameScriptTable::PlayerName,
		&GameScriptTable::Rumble,
		&GameScriptTable::SetCursorLocked, &GameScriptTable::IsCursorLocked,
		&GameScriptTable::SetTimeScale, &GameScriptTable::GetTimeScale, &GameScriptTable::UnscaledDeltaTime, &GameScriptTable::IsFocused,
		&GameScriptTable::SetOption, &GameScriptTable::GetOption,
		&GameScriptTable::ControlAt, &GameScriptTable::StartRebind, &GameScriptTable::CancelRebind, &GameScriptTable::IsRebinding, &GameScriptTable::ResetControls, &GameScriptTable::UsingGamepad,
	};
	return &table;
}

GameRuntimeService* GameRuntimeService::Active(){ return g_active; }

GameRuntimeService::GameRuntimeService(){ g_active = this; }
GameRuntimeService::~GameRuntimeService(){ if(g_active == this) g_active = nullptr; }

bool GameRuntimeService::Boot(DebugLogService* debug, ConfigService* config){
	m_dependencies.debug = debug;
	m_dependencies.config = config;
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	const project::ProjectManifest& manifest = project::ActiveManifest();

	std::error_code ec;
	if(!launch.userDataPath.empty()) m_userData = launch.userDataPath;
	else if(project::IsInteractiveLaunch()) m_userData = project::DefaultUserDataDirectory();
	else{
		// 自動検証: 人のセーブや設定を読みも書きもしない。終了時に消す。
		m_userData = std::filesystem::temp_directory_path(ec) / "GameEngine" / ("user-" + std::to_string(GetCurrentProcessId()));
		m_temporaryUserData = true;
		std::filesystem::remove_all(m_userData, ec);
	}
	m_saves = game::SaveStore(m_userData.empty() ? std::filesystem::path{} : m_userData / "Saves");

	if(launch.gameMode && !m_userData.empty()){
		if(auto sink = game::OpenPlayerLog(m_userData / "Logs")) debug->AddSink(sink);
		std::wstring title = project::PathFromEngineString(manifest.name).wstring();
		game::InstallCrashReporter(m_userData / "Crashes", project::IsInteractiveLaunch(), title);
		debug->Info(manifest.name + " " + manifest.game.version, "GameRuntime");
	}

	game::UserSettings defaults;
	defaults.width = config->appConfig.Width;
	defaults.height = config->appConfig.Height;
	defaults.fullscreen = config->appConfig.FullScreen;
	// Project の既定 (Editor 向け) は VSync off なので、製品では on から始める。
	defaults.vsync = launch.gameMode ? true : config->appConfig.Vsync;
	m_settings = game::UserSettings::Load(m_userData / "Settings.yaml", defaults);
	m_achievements = game::AchievementRecord::Load(m_userData / "Achievements.yaml");

	if(launch.gameMode){
		config->appConfig.Width = m_settings.width;
		config->appConfig.Height = m_settings.height;
		config->appConfig.FullScreen = m_settings.fullscreen;
		if(project::IsInteractiveLaunch()) m_settings.options.try_emplace(kQuality, static_cast<float>(DefaultQuality()));
		render::QualityState::Instance().Set(static_cast<int>(GetOption(kQuality, 2.0f)));
		config->appConfig.Vsync = m_settings.vsync;

		std::string message;
		const auto result = m_steam.Start(project::EngineRoot() / "steam_api64.dll",
			project::IsInteractiveLaunch() ? manifest.game.steamAppId : 0, &message);
		if(!message.empty()) debug->Info("Steam: " + message, "GameRuntime");
		if(result == game::SteamClient::StartResult::Restarting) return false;
		if(m_steam.Available()){
			// Steam 無しで遊んだ間の記録を送る。
			for(const std::string& id : m_achievements.unlocked) if(!m_steam.IsAchievementUnlocked(id.c_str())) m_steam.UnlockAchievement(id.c_str());
			for(const auto& [id, value] : m_achievements.stats) m_steam.SetStat(id.c_str(), value);
			m_steamStatsDirty = !m_achievements.unlocked.empty() || !m_achievements.stats.empty();
		}
	}

	std::vector<std::string> errors;
	const std::string assetDirectory = project::HasProject() ? manifest.assetDirectory : std::string("Asset");
	const int languages = m_localization.LoadDirectory(project::ResolveProjectPath(assetDirectory + "/Localization"), &errors);
	for(const std::string& error : errors) debug->Error("Localization: " + error, "GameRuntime");
	if(languages > 0){
		std::string wanted = launch.language;
		if(wanted.empty()) wanted = m_settings.language;
		if(wanted.empty()) wanted = m_steam.Language();
		if(wanted.empty()) wanted = SystemLanguage();
		m_localization.SetLanguage(m_localization.Pick(wanted));
		debug->Info("Localization: " + std::to_string(languages) + " language(s), using " + m_localization.Current(), "GameRuntime");
		for(const auto* language : m_localization.Languages()){
			const auto missing = m_localization.MissingKeys(language->code);
			if(!missing.empty()) debug->Log(LogLevel::Warning, "Localization: " + language->code + ".yaml is missing " + std::to_string(missing.size()) +
				" key(s), e.g. " + missing.front(), "GameRuntime", __FILE__, __LINE__);
		}
	}
	return true;
}

void GameRuntimeService::Initialize(const Dependencies& dependencies){
	m_dependencies = dependencies;
	m_volumesDirty = project::LaunchOptions().gameMode && !m_settings.volumes.empty();
}

void GameRuntimeService::Update(float deltaTime){
	const bool gameMode = project::LaunchOptions().gameMode;

	// Editor の再生を止めたら、Script が変えた音量を元に戻す。
	if(!gameMode && m_dependencies.scenes){
		const bool stopped = m_dependencies.scenes->State == SceneManagerState::Stopped;
		if(stopped && !m_wasStopped){
			m_settings.volumes.clear();
			m_settings.options.clear();
			m_timeScale = 1.0f;
			render::QualityState::Instance().Set(static_cast<int>(render::QualityLevel::High));
			ApplyVolumes();
			m_authoredVolumes.clear();
			if(m_dependencies.input){
				m_dependencies.input->StopRumble();
				m_dependencies.input->SetCursorLocked(false);
				m_dependencies.input->Actions().CancelPlayerRebind();
			}
		}
		m_wasStopped = stopped;
	}

	if(m_quitRequested){
		m_quitRequested = false;
		if(gameMode){
			if(auto window = m_dependencies.window ? m_dependencies.window->GetMainWindow() : nullptr) window->Close();
		} else if(m_dependencies.scenes){
			m_dependencies.scenes->State = SceneManagerState::Stopped;
		}
	}
	if(m_displayDirty){
		m_displayDirty = false;
		// Editor のウィンドウは動かさない (値は GetDisplay で読める)。
		if(gameMode){
			m_dependencies.config->appConfig.Vsync = m_settings.vsync;
			if(auto window = m_dependencies.window ? m_dependencies.window->GetMainWindow() : nullptr){
				window->SetDisplayMode(m_settings.width, m_settings.height, m_settings.fullscreen);
			}
		}
	}
	if(m_volumesDirty) ApplyVolumes();

	m_steam.RunCallbacks();
	if(m_steamStatsDirty){
		m_steamStatsDirty = false;
		m_steam.StoreStats();
	}

	// スライダーを動かしている間に毎 Frame 書かないよう、少し待ってまとめて保存する。
	if(m_settingsDirty || m_achievementsDirty){
		m_saveDelay += deltaTime;
		if(m_saveDelay >= 0.5f){
			m_saveDelay = 0.0f;
			if(m_settingsDirty && gameMode && !m_settings.Save(m_userData / "Settings.yaml")) ReportSaveError("Settings.yaml could not be written");
			if(m_achievementsDirty && !m_achievements.Save(m_userData / "Achievements.yaml")) ReportSaveError("Achievements.yaml could not be written");
			m_settingsDirty = m_achievementsDirty = false;
		}
	}
}

void GameRuntimeService::Shutdown(){
	if(!m_userData.empty()){
		if(m_settingsDirty && project::LaunchOptions().gameMode) m_settings.Save(m_userData / "Settings.yaml");
		if(m_achievementsDirty) m_achievements.Save(m_userData / "Achievements.yaml");
	}
	m_settingsDirty = m_achievementsDirty = false;
	if(m_steamStatsDirty) m_steam.StoreStats();
	m_steam.Shutdown();
	if(m_temporaryUserData){
		// ログは開いたままなので残ることがある (次回の同じ PID で消える)。
		std::error_code ec;
		std::filesystem::remove_all(m_userData, ec);
	}
	m_dependencies = {};
	if(g_active == this) g_active = nullptr;
}

void GameRuntimeService::ReportSaveError(const std::string& message){
	if(m_dependencies.debug) m_dependencies.debug->Error(message, "GameRuntime");
}

void GameRuntimeService::Quit(){ m_quitRequested = true; }

bool GameRuntimeService::SetDisplay(int width, int height, bool fullscreen, bool vsync){
	if(width < 320 || height < 200 || width > 16384 || height > 16384) return false;
	m_settings.width = width;
	m_settings.height = height;
	m_settings.fullscreen = fullscreen;
	m_settings.vsync = vsync;
	m_displayDirty = m_settingsDirty = true;
	return true;
}

std::vector<std::pair<int, int>> GameRuntimeService::DisplayModes() const {
	std::vector<std::pair<int, int>> modes;
	auto window = m_dependencies.window ? m_dependencies.window->GetMainWindow() : nullptr;
	MONITORINFOEXW monitor{};
	monitor.cbSize = sizeof(monitor);
	const wchar_t* device = nullptr;
	if(window && GetMonitorInfoW(MonitorFromWindow(window->GetHWND(), MONITOR_DEFAULTTOPRIMARY), &monitor)) device = monitor.szDevice;
	DEVMODEW mode{};
	mode.dmSize = sizeof(mode);
	for(DWORD i = 0; EnumDisplaySettingsW(device, i, &mode); ++i){
		if(mode.dmPelsWidth >= 1024 && mode.dmPelsHeight >= 720) modes.emplace_back(static_cast<int>(mode.dmPelsWidth), static_cast<int>(mode.dmPelsHeight));
	}
	if(modes.empty()) modes.emplace_back(1280, 720);
	std::sort(modes.begin(), modes.end());
	modes.erase(std::unique(modes.begin(), modes.end()), modes.end());
	return modes;
}

void GameRuntimeService::SetTimeScale(float scale){
	if(std::isfinite(scale)) m_timeScale = (std::clamp)(scale, 0.0f, 10.0f);
}

bool GameRuntimeService::SetOption(const std::string& name, float value){
	const bool valid = !name.empty() && name.size() <= 64 && std::all_of(name.begin(), name.end(), [](unsigned char c){
		return c < 128 && (std::isalnum(c) || c == 95 || c == 45 || c == 46);   // _ - .
	});
	if(!valid || !std::isfinite(value)) return false;
	m_settings.options[name] = value;
	if(name == kQuality) render::QualityState::Instance().Set(static_cast<int>(value));
	m_settingsDirty = true;
	return true;
}

float GameRuntimeService::GetOption(const std::string& name, float fallback) const {
	const auto found = m_settings.options.find(name);
	return found == m_settings.options.end() ? fallback : found->second;
}

bool GameRuntimeService::SetVolume(const std::string& group, float volume){
	if(!std::isfinite(volume)) return false;
	AudioSystem* audio = m_dependencies.scenes && m_dependencies.scenes->GetContext()->systemRegistry
		? m_dependencies.scenes->GetContext()->systemRegistry->GetSystem<AudioSystem>() : nullptr;
	float current = 1.0f;
	if(!audio || !audio->GetGroupVolume(group, current)) return false;
	m_settings.volumes[group] = (std::clamp)(volume, 0.0f, 1.0f);
	m_volumesDirty = m_settingsDirty = true;
	return true;
}

float GameRuntimeService::GetVolume(const std::string& group) const {
	const auto found = m_settings.volumes.find(group);
	return found == m_settings.volumes.end() ? 1.0f : found->second;
}

void GameRuntimeService::ApplyVolumes(){
	m_volumesDirty = false;
	AudioSystem* audio = m_dependencies.scenes && m_dependencies.scenes->GetContext()->systemRegistry
		? m_dependencies.scenes->GetContext()->systemRegistry->GetSystem<AudioSystem>() : nullptr;
	if(!audio) return;
	for(const auto& [group, volume] : m_settings.volumes){
		if(!m_authoredVolumes.contains(group)){
			float authored = 1.0f;
			if(!audio->GetGroupVolume(group, authored)) continue; // 今の Project に無い Group
			m_authoredVolumes[group] = authored;
		}
	}
	for(const auto& [group, authored] : m_authoredVolumes) audio->SetGroupVolume(group, authored * GetVolume(group));
}

bool GameRuntimeService::SetLanguage(const std::string& code){
	if(!m_localization.SetLanguage(code)) return false;
	m_settings.language = code;
	m_settingsDirty = true;
	return true;
}

bool GameRuntimeService::UnlockAchievement(const std::string& id){
	if(!game::AchievementRecord::IsValidId(id)) return false;
	if(!m_achievements.unlocked.insert(id).second) return true; // 毎 Frame 呼ばれても 1 回だけ
	m_achievementsDirty = true;
	if(m_steam.Available()){
		m_steam.UnlockAchievement(id.c_str());
		m_steamStatsDirty = true;
	}
	if(m_dependencies.debug) m_dependencies.debug->Info("Achievement unlocked: " + id, "GameRuntime");
	return true;
}

bool GameRuntimeService::SetStat(const std::string& id, int32_t value){
	if(!game::AchievementRecord::IsValidId(id)) return false;
	const auto [entry, inserted] = m_achievements.stats.try_emplace(id, value);
	if(!inserted && entry->second == value) return true;
	entry->second = value;
	m_achievementsDirty = true;
	if(m_steam.Available()){
		m_steam.SetStat(id.c_str(), value);
		m_steamStatsDirty = true;
	}
	return true;
}

namespace game {

std::string ResolveText(const std::string& text){
	if(text.empty() || text[0] != '@' || !g_active) return text;
	return g_active->Text().Resolve(text);
}

uint64_t TextRevision(){ return g_active ? g_active->Text().Revision() : 0; }

} // namespace game
