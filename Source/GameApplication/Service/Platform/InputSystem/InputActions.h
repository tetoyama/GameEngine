// =======================================================================
//
// InputActions.h
//
// Input Action System (ISSUE-058)。Unity の Input System に近い 3 層構造:
//
//   Device   : Keyboard / Mouse / Gamepad。OS 実装 (Win32 + XInput / SDL3) は
//              platform::IInput か InputService から DeviceSnapshot を 1 Frame に 1 回作る。
//   Binding  : Control Path ("<Keyboard>/w", "<Gamepad>/leftStick", "<Mouse>/leftButton")、
//              Composite (2DVector = WASD → Vector2, 1DAxis)、Deadzone、Modifier (Ctrl+Z など)。
//   Action   : Button / Value / Vector2。Action Map (Gameplay / UI など) 単位で有効・無効を切り替える。
//
// Asset は YAML の .inputactions (InputActionsYaml.h)。Runtime の Rebind は Override として
// Asset とは別に持ち、User Settings (InputBindings.yaml) へ保存する。
//
// このヘッダと InputActions.cpp は OS / Graphics / yaml-cpp に依存しない
// (Editor, Portable Player, Web Player, 単体 Smoke Test で同じコードを使う)。
//
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Platform/Abstraction/PlatformInterfaces.h"

namespace input {

struct Value2 {
	float x = 0.0f;
	float y = 0.0f;
	float Magnitude() const;
};

// ---------------------------------------------------------------- Devices

enum class DeviceKind : uint8_t { None, Keyboard, Mouse, Gamepad };

inline constexpr size_t kKeyCount = static_cast<size_t>(platform::Key::Count);
inline constexpr size_t kMouseButtonCount = static_cast<size_t>(platform::MouseButton::Count);
inline constexpr int kMaxGamepads = platform::IInput::kMaxGamepads;

// 1 Frame 分のデバイス状態。Action の評価はこれだけを読む (OS に触れない)。
struct DeviceSnapshot {
	std::array<bool, kKeyCount> keys{};
	std::array<bool, kMouseButtonCount> mouseButtons{};
	float mouseX = 0.0f;
	float mouseY = 0.0f;
	float mouseDeltaX = 0.0f;   // この Frame にマウスを動かした量 (カーソルを固定していても届く。右が +)
	float mouseDeltaY = 0.0f;   // Stick と同じく上が +
	float scrollDelta = 0.0f;   // この Frame のホイール量 (ノッチ単位、+ = 奥)
	std::array<platform::GamepadState, kMaxGamepads> gamepads{};

	bool Key(platform::Key key) const;
	void SetKey(platform::Key key, bool down);

	// platform::IInput (Win32 Adapter / SDL3) から作る。scrollDelta には MouseWheel() をそのまま入れる。
	static DeviceSnapshot FromPlatform(const platform::IInput& input);
};

// ---------------------------------------------------------------- Controls

enum class ControlKind : uint8_t {
	Invalid,
	Key,            // a = platform::Key
	AnyKey,         // a, b = platform::Key のどちらか (shift / ctrl / alt)
	MouseButton,    // a = platform::MouseButton
	MouseScroll,    // y = ホイール量。a = 0: 軸, 1: 上だけ, 2: 下だけ
	MouseDelta,     // この Frame の移動量。b = 0: Vector2, 1: x, 2: y
	MousePosition,  // ゲーム画面の左上からの位置 (px、下が +)。b = 0: Vector2, 1: x, 2: y
	GamepadButton,  // a = platform::GamepadButton
	GamepadStick,   // a = 0 left / 1 right。b = 0: Vector2, 1: x, 2: y, 3: up, 4: down, 5: left, 6: right
	GamepadTrigger, // a = 0 left / 1 right
	GamepadDpad,    // Vector2 (D-Pad を十字キーとして)
};

struct Control {
	ControlKind kind = ControlKind::Invalid;
	uint16_t a = 0;
	uint16_t b = 0;
	int8_t gamepad = -1;   // -1 = どのパッドでも (最大の値を採る)

	DeviceKind Device() const;
	// Stick / Trigger など連続値の Control か (Deadzone の対象)。
	bool IsAnalog() const;
	// Vector2 を返す Control か (Stick 全体 / D-Pad)。
	bool IsVector() const;
};

// "<Keyboard>/w" 形式を解析する。大文字小文字は区別しない。
bool ParseControlPath(std::string_view path, Control& out);
bool IsValidControlPath(std::string_view path);
// 正規化した Control Path (表示・保存用)。解析できなければ空文字。
std::string CanonicalControlPath(std::string_view path);
// 表示名 ("W", "Left Stick", "Space")。
std::string ControlDisplayName(std::string_view path);
// 遊ぶ人に見せる短い名前 ("W", "Space", "Left Click", "A", "LT")。パッドは Xbox の刻印。
std::string ControlPromptName(std::string_view path);
// 値を読む。ボタンは 0 / 1、Stick は -1..1。スカラーは x に入る。
Value2 ReadControl(const DeviceSnapshot& snapshot, const Control& control);
// Inspector の候補一覧用。
const std::vector<std::string>& KnownControlPaths();

// 前 Frame から新しく押された Control (Rebind 用)。キー / マウスボタン / パッドのボタン・Stick・Trigger。
std::optional<std::string> DetectPressedControl(const DeviceSnapshot& previous, const DeviceSnapshot& current,
	float analogThreshold = 0.6f);

// ---------------------------------------------------------------- Deadzone

// |v| < min → 0、|v| > max → 1、間は 0..1 へ伸ばす (符号は保つ)。
float ApplyAxisDeadzone(float value, float min, float max);
// 大きさに対して同じ処理を行う (方向は保つ)。
Value2 ApplyRadialDeadzone(Value2 value, float min, float max);

// ---------------------------------------------------------------- Asset model

enum class ActionType : uint8_t { Button, Value, Vector2 };
const char* ActionTypeName(ActionType type);
bool ParseActionType(std::string_view text, ActionType& out);

enum class CompositeType : uint8_t { None, Axis1D, Vector2D };
const char* CompositeTypeName(CompositeType type);
bool ParseCompositeType(std::string_view text, CompositeType& out);

// Composite の Part。Vector2D は Up/Down/Left/Right、Axis1D は Negative/Positive (= 0, 1)。
inline constexpr int kPartUp = 0, kPartDown = 1, kPartLeft = 2, kPartRight = 3;
inline constexpr int kPartNegative = 0, kPartPositive = 1;
inline constexpr int kMaxCompositeParts = 4;
int CompositePartCount(CompositeType type);
const char* CompositePartName(CompositeType type, int part);
int ParseCompositePart(CompositeType type, std::string_view name);   // -1 = 不明

struct InputBinding {
	CompositeType composite = CompositeType::None;
	std::string path;                                           // composite == None のとき
	std::array<std::vector<std::string>, kMaxCompositeParts> parts{};  // Part ごとの Path (いずれかが押されていれば 1)
	std::string modifier;      // 空でなければ、この Control が押されている間だけ有効
	float scale = 1.0f;
	bool normalize = true;     // Vector2D: 斜めの長さを 1 にする
	bool hasDeadzone = false;  // 未指定なら Action の Deadzone
	float deadzoneMin = 0.0f;
	float deadzoneMax = 1.0f;
};

struct InputAction {
	std::string name;
	ActionType type = ActionType::Button;
	std::vector<InputBinding> bindings;
	float pressPoint = 0.5f;     // Button: これ以上で押下
	float deadzoneMin = 0.2f;    // Analog Control (Stick / Trigger) に掛ける
	float deadzoneMax = 0.95f;
};

struct InputActionMap {
	std::string name;
	bool enabledByDefault = true;
	std::vector<InputAction> actions;

	const InputAction* FindAction(std::string_view actionName) const;
	InputAction* FindAction(std::string_view actionName);
};

struct InputActionAsset {
	std::string name;
	std::vector<InputActionMap> maps;

	const InputActionMap* FindMap(std::string_view mapName) const;
	InputActionMap* FindMap(std::string_view mapName);
};

// ---------------------------------------------------------------- Runtime

struct ActionState {
	Value2 value;
	float magnitude = 0.0f;
	bool held = false;
	bool pressed = false;    // この Frame で押された
	bool released = false;   // この Frame で離された
};

// Rebind の結果。part: -1 = Binding の path、0.. = Composite の Part、kModifierPart = Modifier。
inline constexpr int kPathPart = -1;
inline constexpr int kModifierPart = -2;
struct BindingOverride {
	std::string map;
	std::string action;
	int binding = 0;
	int part = kPathPart;
	std::string path;
};

class InputActionSystem {
public:
	// ---- Asset
	// Map を名前で追加する。同名の Map があれば replace=true で置き換え、false なら残す。
	void AddAsset(const InputActionAsset& asset, bool replaceExisting = true);
	void AddMap(const InputActionMap& map, bool replaceExisting = true);
	bool RemoveMap(std::string_view mapName);
	void Clear();
	bool HasMap(std::string_view mapName) const;
	const InputActionMap* FindMap(std::string_view mapName) const;
	std::vector<std::string> MapNames() const;

	// ---- Map の切り替え
	bool EnableMap(std::string_view mapName, bool enable = true);
	bool DisableMap(std::string_view mapName) { return EnableMap(mapName, false); }
	// mapName だけを有効にし、他の Map をすべて無効にする。
	bool SwitchToMap(std::string_view mapName);
	bool IsMapEnabled(std::string_view mapName) const;

	// ---- Frame 更新 (Frame 先頭で 1 回)
	void Update(const DeviceSnapshot& snapshot);
	const DeviceSnapshot& Snapshot() const { return m_snapshot; }
	uint64_t FrameCount() const { return m_frame; }

	// ---- 読み取り。名前は "Map/Action" か "Action" (有効な Map から最初に見つかったもの)。
	bool HasAction(std::string_view name) const;
	ActionState State(std::string_view name) const;
	bool WasPressed(std::string_view name) const;
	bool WasReleased(std::string_view name) const;
	bool IsHeld(std::string_view name) const;
	float ReadValue(std::string_view name) const;     // Button / Value: 値、Vector2: 大きさ
	Value2 ReadVector2(std::string_view name) const;

	// ---- 入力の注入 (Automation / Autopilot)
	// 即時: 現在 Frame の状態を上書きする。次の Update で消える。Autopilot がその Step の入力を
	// Action 経由で渡すために使う (pressed / released は明示)。
	bool Drive(std::string_view name, Value2 value, bool pressed, bool released = false);
	bool Drive(std::string_view name, bool held, bool pressed, bool released = false);
	// 持続: ReleaseInjected まで、毎 Update でデバイスの値と合成される (大きい方)。
	bool HoldInjected(std::string_view name, Value2 value);
	// 次の Update から frames 回の Update の間押し、その次で離す。
	bool TapInjected(std::string_view name, int frames = 1);
	bool ReleaseInjected(std::string_view name);
	void ReleaseAllInjected();

	// ---- Rebind
	bool SetBindingOverride(const BindingOverride& value);
	bool RemoveBindingOverride(std::string_view map, std::string_view action, int binding, int part);
	void ClearBindingOverrides();
	const std::vector<BindingOverride>& BindingOverrides() const { return m_overrides; }
	void SetBindingOverrides(const std::vector<BindingOverride>& overrides);
	// Override を反映した実際の Path。
	std::string EffectivePath(std::string_view map, std::string_view action, int binding, int part) const;

	// 次に押された Control をこの Binding へ割り当てる。Escape で取り消し。
	bool StartInteractiveRebind(std::string_view map, std::string_view action, int binding, int part);
	void CancelInteractiveRebind();
	bool IsRebinding() const { return m_rebind.active; }
	// 直前の対話 Rebind の結果 (完了した Frame だけ true を返す)。
	std::optional<BindingOverride> TakeCompletedRebind();
	// Override が変わるたびに増える (保存のトリガー用)。
	uint64_t OverrideRevision() const { return m_overrideRevision; }

	// ---- 遊ぶ人が割り当てを変える画面 (ゲーム内の設定)
	// 1 行 = 1 つの操作。キーボード / マウスとパッドの割り当てを一緒に持ち、押された方を変える。
	struct PlayerControl {
		std::string map, action;
		int part = kPathPart;          // Composite なら Up / Down など
		std::string partName;
		std::string keyboard, gamepad; // 今の Path。無ければ空
	};
	// 変えられる操作の一覧 (UI の Map と、Escape 固定の操作は除く)。Asset に書いた順。
	std::vector<PlayerControl> PlayerControls() const;
	// 次に押された物を、同じ種類のデバイスの割り当てに入れる。同じ Map で既に使われていれば、その操作と入れ替える。
	// 終わって、押した物を離すまでは、どの Action も反応しない。Escape と、割り当て先の無いデバイスは取り消し。
	bool StartPlayerRebind(std::string_view map, std::string_view action, int part);
	void CancelPlayerRebind();
	bool IsPlayerRebinding() const { return m_playerRebind.active || m_mute; }
	// 最後に使ったのがパッドか (操作の説明をどちらで出すか)。
	bool UsingGamepad() const { return m_usingGamepad; }
	// 文の中の {Map/Action} や {Map/Action/Up} を、今の割り当ての短い名前に置き換える ("{Play/Jump} to jump" → "Space to jump")。
	// 最後に使ったのがパッドならパッドの名前。Composite の Action 全体は、キーを並べる ("W S A D")。知らない物はそのまま残す。
	std::string FillPrompts(std::string_view text) const;

private:
	struct ResolvedBinding {
		InputBinding source;
		bool valid = false;
		Control control;
		Control modifier;
		bool hasModifier = false;
		std::array<std::vector<Control>, kMaxCompositeParts> parts{};
	};
	struct ActionRuntime {
		const InputAction* definition = nullptr;   // m_maps 内を指す (Rebuild で更新)
		std::string mapName;
		std::string actionName;   // definition は m_maps の変更で無効になるので名前も持つ
		std::vector<ResolvedBinding> bindings;
		ActionState state;
		bool deviceHeld = false;        // 直前 Update のデバイス + 持続注入の held
		bool primed = false;            // 有効化直後は押下エッジを出さない
		bool hasHold = false;
		Value2 hold;
		int tapFrames = 0;              // 残り押下 Frame
	};
	struct MapRuntime {
		bool enabled = true;
		std::vector<ActionRuntime> actions;
	};
	struct RebindRequest {
		bool active = false;
		BindingOverride target;
		bool armed = false;   // 開始 Frame の入力 (Rebind ボタンを押したクリック等) を無視する
	};

	void Rebuild();
	void ResolveAction(ActionRuntime& runtime) const;
	Value2 EvaluateBinding(const ActionRuntime& runtime, const ResolvedBinding& binding) const;
	Value2 EvaluateDevice(const ActionRuntime& runtime) const;
	void Prime(ActionRuntime& runtime) const;
	ActionRuntime* Find(std::string_view name);
	const ActionRuntime* Find(std::string_view name) const;
	void ProcessRebind();
	void ProcessPlayerRebind();
	int FindPlayerBinding(const InputAction& action, int part, bool gamepad) const;
	std::vector<std::string> EffectivePaths(const InputActionMap& map, const InputAction& action, int binding, int part) const;
	void AssignPlayerBinding(const BindingOverride& target);
	static bool Actuated(const InputAction& action, float magnitude);

	std::vector<InputActionMap> m_maps;
	std::vector<MapRuntime> m_runtime;
	std::unordered_map<std::string, bool> m_mapEnabled;   // Rebuild をまたいで有効・無効を保つ
	// "Map/Action" と "Action" → (map, action) index。
	std::unordered_map<std::string, std::vector<std::pair<size_t, size_t>>> m_index;
	std::vector<BindingOverride> m_overrides;
	uint64_t m_overrideRevision = 0;
	DeviceSnapshot m_snapshot;
	DeviceSnapshot m_previousSnapshot;
	uint64_t m_frame = 0;
	RebindRequest m_rebind;
	RebindRequest m_playerRebind;
	bool m_mute = false;            // 割り当てに使った物を離すまで
	Control m_muteUntil;
	bool m_usingGamepad = false;
	std::optional<BindingOverride> m_completedRebind;
};

} // namespace input
