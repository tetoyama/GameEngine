// =======================================================================
//
// GameRuntimeService.h
//
// 製品に必要な機能をまとめた Service (Module "engine.game")。Script からは GameScriptAPI.h で使う。
//
//   ゲームモード (書き出したゲーム / --game): 起動時に Settings.yaml を反映し、ログ・クラッシュダンプを
//   UserData へ書き、Steam があれば接続する。
//   Editor: 同じ API が動く (セーブは同じ UserData)。ウィンドウや Mixer の変更は再生を止めると元に戻る。
//
// Script は Schedule の途中で呼ぶので、ウィンドウの変更など Frame 途中でできないことは Update() まで遅らせる。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Service/IService.h"
#include "GameRuntime/Achievements.h"
#include "GameRuntime/GameScriptAPI.h"
#include "GameRuntime/Localization.h"
#include "GameRuntime/SaveStore.h"
#include "GameRuntime/SteamClient.h"
#include "GameRuntime/UserSettings.h"

class ConfigService;
class DebugLogService;
class InputService;
class SceneManager;
class WindowService;
struct APPCONFIG;

class GameRuntimeService final : public IService {
public:
	struct Dependencies {
		DebugLogService* debug = nullptr;
		ConfigService* config = nullptr;
		WindowService* window = nullptr;
		InputService* input = nullptr;
		SceneManager* scenes = nullptr;
	};

	GameRuntimeService();
	~GameRuntimeService() override;

	// 他の Service の Initialize より前 (Window の生成前)。設定の読み込みと、ゲームモードならログ・ダンプ・Steam。
	// false なら Steam から起動し直されるので、このプロセスは終了する。
	bool Boot(DebugLogService* debug, ConfigService* config);
	void Initialize(const Dependencies& dependencies);
	// Frame 先頭 (Scene の Update より前)。
	void Update(float deltaTime);
	void Shutdown() override;

	static const ScriptGameAPI* ScriptTable();
	static GameRuntimeService* Active();

	const std::filesystem::path& UserDataDirectory() const { return m_userData; }
	const game::SaveStore& Saves() const { return m_saves; }
	game::Localization& Text() { return m_localization; }
	const game::UserSettings& Settings() const { return m_settings; }
	const game::AchievementRecord& Achievements() const { return m_achievements; }
	const game::SteamClient& Steam() const { return m_steam; }

	void Quit();
	bool SetDisplay(int width, int height, bool fullscreen, bool vsync);
	void SetTimeScale(float scale);
	float TimeScale() const { return m_timeScale; }
	bool SetOption(const std::string& name, float value);
	float GetOption(const std::string& name, float fallback) const;
	bool SetVolume(const std::string& group, float volume);
	float GetVolume(const std::string& group) const;
	bool SetLanguage(const std::string& code);
	bool UnlockAchievement(const std::string& id);
	bool SetStat(const std::string& id, int32_t value);
	std::vector<std::pair<int, int>> DisplayModes() const;

private:
	void ApplyVolumes();
	void ReportSaveError(const std::string& message);

	Dependencies m_dependencies;
	std::filesystem::path m_userData;
	bool m_temporaryUserData = false;
	game::SaveStore m_saves;
	game::UserSettings m_settings;
	game::Localization m_localization;
	game::AchievementRecord m_achievements;
	game::SteamClient m_steam;
	std::map<std::string, float> m_authoredVolumes; // Mixer に書かれていた音量 (設定は倍率として掛ける)
	bool m_displayDirty = false;
	bool m_volumesDirty = false;
	bool m_settingsDirty = false;
	bool m_achievementsDirty = false;
	bool m_steamStatsDirty = false;
	bool m_quitRequested = false;
	bool m_wasStopped = true;
	float m_saveDelay = 0.0f;
	float m_timeScale = 1.0f;

	friend struct GameScriptTable;
};

namespace game {
// Component の文字列 ("@menu.start") を表示用に直す。Service が無ければそのまま。
std::string ResolveText(const std::string& text);
// 言語が変わると増える。ResolveText の結果を画像などに Cache する側が比べる。
uint64_t TextRevision();
}
