// =======================================================================
// 
// InputSystem.h
// 
// =======================================================================
#pragma once
#include <unordered_map>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>
#include <xinput.h>
#include "Service/IService.h"
#include "keyState.h"
#include "Platform/InputSystem/InputActions.h"

constexpr int MouseButtonCount = 5; // LEFT, RIGHT, MIDDLE, XBUTTON1, XBUTTON2
constexpr int GamepadCount = 4;

// ウィンドウごとの入力状態
struct WindowInputState {
	MouseState mouseState;
	std::unordered_map<int, KeyState> keyStates;
};

// キーボード・マウス・ゲームパッドの入力を管理するサービス
class InputService: public IService{
public:
	InputService();
	~InputService();

	// ウィンドウ登録・解除
	void RegisterWindow(HWND hwnd);
	void UnregisterWindow(HWND hwnd);

	// 初期化
	void Initialize(HWND window);
	void Shutdown()override {}

	// Win32メッセージ処理
	void MessageUpdateInput(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);

	// 毎フレーム呼び出し
	void Update();

	// キーボード
	bool IsKeyDown(HWND hwnd, int key) const;
	bool IsKeyUp(HWND hwnd, int key) const;
	bool IsKey(HWND hwnd, int key) const;

	// マウス
	bool IsMouseDown(HWND hwnd, int mouse) const;
	bool IsMouseUp(HWND hwnd, int mouse) const;
	bool IsMouse(HWND hwnd, int mouse) const;
	int GetMouseX(HWND hwnd) const;
	int GetMouseY(HWND hwnd) const;
	int GetMouseWheel(HWND hwnd) const;
	int GetMouseX() const { return GetMouseX(m_window); }
	int GetMouseY() const { return GetMouseY(m_window); }

	// Editor でゲーム画面を描いた所 (Main Window の client 座標)。描いた Frame ごとに呼ぶ。GetMouseX / Y はこの左上が原点で、
	// ボタンはこの中で押した時だけゲームへ届く。host は載っている Window、covered は別の Panel が上に重なっている時。
	void ShowPlayerView(const RECT& rect, HWND host, bool covered);
	// ゲーム画面の位置。ゲームモードと製品では Window 全体。Editor で画面が出ていなければ無し。
	std::optional<RECT> PlayerView() const;

	// ゲームパッド（グローバル管理）
	bool IsGamepadConnected(int id) const;
	bool GetGamepadButton(int id, int button) const;
	POINT GetGamepadLeftStick(int id) const;
	POINT GetGamepadRightStick(int id) const;
	bool GetGamepadTrigger(int id, int trigger) const;

	// 正規化したパッド状態 (Stick -1..1 / Trigger 0..1、Deadzone なし。Deadzone は Input Action 側で掛ける)。
	platform::GamepadState GetGamepadState(int id) const;

	// 振動 (low = 低周波の大きいモーター、high = 高周波。0..1)。seconds 後 (最大 10 秒) に止まる。
	void SetRumble(int id, float low, float high, float seconds);
	void StopRumble();

	// マウスクリップ
	void ClipToWindow(HWND hwnd);

	// カーソルを隠して画面の中央に留める (視点をマウスで回すゲーム用)。動かした量は <Mouse>/delta で読む。
	// ウィンドウが前面でない間は留めない。Editor では Esc で一時的に放し、Play View をクリックするとまた留める。
	void SetCursorLocked(bool locked);
	bool IsCursorLocked() const { return m_lockApplied; }
	// Main Window (か Editor の子ウィンドウ) が前面にあるか。
	bool IsFocused() const;
	// Editor の Esc 用。留めていたら放して true。
	bool SuspendCursorLock();

	// ---- Input Actions (ISSUE-058)
	// Update() の最後で Main Window のキーボード / マウスと XInput から DeviceSnapshot を作って評価する。
	input::InputActionSystem& Actions() { return m_actions; }
	const input::InputActionSystem& Actions() const { return m_actions; }
	// directory 直下の *.inputactions を読み込む (Project の <AssetDirectory>/Input)。読めた数を返す。
	int LoadInputActions(const std::filesystem::path& directory, std::vector<std::string>* errors = nullptr);
	// Rebind の Override (User Settings) の保存先。空なら保存しない。
	void SetUserBindingsPath(std::filesystem::path path, bool autoSave);
	const std::filesystem::path& UserBindingsPath() const { return m_userBindingsPath; }
	bool LoadUserBindings(std::string* error = nullptr);
	bool SaveUserBindings(std::string* error = nullptr);
	// 既定の User Settings の場所: %APPDATA%/GameEngine/<projectName>/InputBindings.yaml
	static std::filesystem::path DefaultUserBindingsPath(const std::string& projectName);

private:
	// ウィンドウごとの入力状態
	std::unordered_map<HWND, WindowInputState> m_windowStates;

	// ゲームパッド
	struct GamepadState {
		bool connected = false;
		XINPUT_GAMEPAD pad = {};
	};
	std::array<GamepadState, GamepadCount> m_gamepads;

	// ウィンドウ・モード管理（必要に応じて複数ウィンドウ対応へ拡張可）
	HWND m_window = nullptr;
	int m_lastX = 0;
	int m_lastY = 0;
	int m_relativeX = INT32_MAX;
	int m_relativeY = INT32_MAX;
	bool m_inFocus = true;

	enum MousePositionMode {
		MousePositionMode_ABSOLUTE, MousePositionMode_RELATIVE
	} m_mode = MousePositionMode_ABSOLUTE;

	// 内部処理
	void OnKeyDown(WindowInputState& state, int key);
	void OnKeyUp(WindowInputState& state, int key);
	void OnMouseMove(WindowInputState& state, int x, int y);
	void OnMouseButtonDown(WindowInputState& state, int button);
	void OnMouseButtonUp(WindowInputState& state, int button);
	void OnMouseWheel(WindowInputState& state, int delta);
	void UpdateGamepads();
	void ReleaseAllInputs(WindowInputState& state);
	struct Rumble { std::chrono::steady_clock::time_point until{}; bool active = false; };
	std::array<Rumble, GamepadCount> m_rumble{};
	std::array<int, GamepadCount> m_gamepadRetry{}; // 未接続の番号を次に調べるまでの Frame 数
	input::DeviceSnapshot CaptureDevices();
	bool IsOverPlayerView(const WindowInputState& state) const;
	void ReadFloatingView();
	void OnRawInput(HRAWINPUT handle);
	void ApplyCursorLock();
	void FreeCursor();

	static constexpr int kNowhere = -100000;             // 画面が出ていない時の座標
	RECT m_view{};
	HWND m_viewHost = nullptr;
	bool m_viewCovered = false;
	uint64_t m_updates = 1, m_viewUpdate = 0;
	std::array<bool, 8> m_floatingDown{};

	bool m_lockRequested = false, m_lockSuspended = false, m_lockApplied = false;
	POINT m_lockReturn{};                 // 放した時に戻す位置
	int m_deltaX = 0, m_deltaY = 0;       // 前の Update から動かした量

	input::InputActionSystem m_actions;
	int m_lastWheel = 0;
	std::filesystem::path m_userBindingsPath;
	bool m_autoSaveUserBindings = false;
	uint64_t m_savedOverrideRevision = 0;
};
