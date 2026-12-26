#pragma once

// ゲームの外側 (タイトル / ポーズ / 設定 / 操作の割り当て / 結果) をまとめた土台。継承して中身だけを書く。
//
//   class MyGame : public GameMenu {
//       void OnGameStart() override;            // 「はじめる」「もう一度」
//       void OnGameUpdate(float dt) override;   // 遊んでいる間だけ呼ばれる (ポーズ中は呼ばれない)
//   };
//   勝敗が決まったら FinishGame(true / false)。タイトルや結果の要らないゲームは PauseMenu を置くだけでよい。
//
// 画面は Scene に置いた UI を名前で探す。配置や色は Scene で自由に変えてよい。無い物は使われないだけ:
//   Title UI   : Title Play / Title Settings / Title Quit
//   HUD UI     : 遊んでいる間だけ表示
//   Pause UI   : Pause Resume / Pause Settings / Pause Title / Pause Quit
//   Settings UI: Settings BGM / Settings SE / Settings Vibration (Slider 0..1)、Settings Sensitivity (Slider)、
//                Settings Invert Y / Settings Fullscreen / Settings VSync (Toggle)、
//                Settings Resolution / Settings Quality / Settings Language / Settings Controls / Settings Back
//   Controls UI: Control 1 〜 (Button) と Control 1 Name 〜 (Text)、Controls Reset / Controls Back。
//                行は .inputactions から埋める。名前は文字列表の action.<Map>.<Action> (移動などは .Up まで)
//   Result UI  : Result Heading / Result Detail (Text)、Result Next (次のステージがある時だけ) / Result Retry / Result Title
//   Loading UI : 別の Scene を読む間。Loading Bar (Slider 0..1)
// ポーズは Esc / パッドの Menu と、ウィンドウが前面から外れた時。その間はゲームの時間が止まる。
// 設定は Engine が UserData に保存し、次の起動で反映する。
// マウスの感度と上下の反転は GameAPI の Option("MouseSensitivity", 1) と Option("InvertY", 0) で読む。

#include "Scene/Interface/IScriptComponent.h"
#include "GameRuntime/GameScriptAPI.h"

#include <string>
#include <vector>

class GameMenu : public IScriptComponent {
public:
	enum class Screen { Title, Playing, Paused, Settings, Controls, Result, Loading };

protected:
	virtual void OnGameStart() = 0;
	virtual void OnGameUpdate(float dt) = 0;
	virtual void OnMenuUpdate(float) {}
	virtual void OnPlayPressed() { StartGame(); }      // ステージ選択などで別の Scene へ移る時に差し替える
	virtual bool HasNextStage() const { return false; }
	virtual void OnNextStage() {}
	virtual void OnTitlePressed() { Show(Screen::Title); }   // ポーズ画面の「タイトルへ」
	virtual bool LocksCursor() const { return false; } // 遊んでいる間、カーソルを隠して留める (マウスで見回すゲーム)
	virtual bool PausesOnKey() const { return true; }  // false の間、Esc はポーズを出さない (持ち物などの画面を閉じるのに使う)
	virtual const char* LogName() const { return "menu"; }

	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnStop() override;

	void StartGame();
	void FinishGame(bool won, const std::string& detail);
	// ロード画面を出し、別の Scene を裏で読んで移る。読めなければ元の画面に戻る。
	bool OpenScene(const std::string& path);
	void Show(Screen screen);
	void OpenSettings();
	void OpenControls();
	Screen CurrentScreen() const { return m_screen; }

	GameAPI Game() const { return GameAPI(GetModuleTable<ScriptGameAPI>()); }
	// 文字列表のキーを今の言語にし、{0} {1} ... を置き換える。
	std::string Text(const char* key, const std::vector<std::string>& arguments = {}) const;
	// 文字列表の {Player/Jump} などを、今の割り当て ("Space" や "A") に置き換える。操作の説明に使う。
	std::string ControlsText(const char* key) const;
	void Log(const std::string& message) const;

private:
	void UpdateLoading(float dt);
	void ShowQuality();
	void ShowSettings();
	void UpdateControls(float dt);
	void ShowControls();
	void NextLanguage();
	void NextResolution();
	void SetDisplay(int fullscreen, int vsync);   // -1 = 変えない
	std::string ControlName(const std::string& id) const;

	Screen m_screen = Screen::Title;
	Screen m_settingsFrom = Screen::Title;
	Screen m_loadingFrom = Screen::Title;
	float m_loadingTime = 0.0f, m_waitTime = 0.0f;
	int m_waiting = 0;                             // 割り当てを待っている行 (1 から)。0 = 待っていない
	uint32_t m_updates = 0, m_changedAt = 0;       // 画面を変えたのと同じ入力で、もう一度変えない
	bool m_focused = false;
};
