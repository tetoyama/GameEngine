// =======================================================================
//
// PlatformInterfaces.h
//
// Game runtime (Player) が OS に触れる窓口。Window / Input / Audio /
// File I/O / Time をここで定義したインターフェース越しにだけ使う。
//
//   Windows  : Win32 / XInput / XAudio2 (Platform/Windows/Win32Platform.*)
//              既存の WindowService / InputService / AudioContext を包む Adapter。
//   Portable : SDL3 (Platform/SDL3/SDLPlatform.*)。CMake の GameEnginePlayer が使う。
//
// このヘッダは OS / Graphics API / Engine Service に依存してはならない。
// (Emscripten / WebGPU ビルドでもそのままコンパイルされる前提)
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform {

// ---------------------------------------------------------------- Window

// Graphics backend へ渡す生ハンドル。種類で解釈を分ける。
struct NativeWindow {
	enum class Kind : uint8_t { None, Win32, SDL };
	Kind kind = Kind::None;
	void* handle = nullptr;   // HWND / SDL_Window*
};

struct WindowDesc {
	std::string title = "GameEngine Player";
	uint32_t width = 1280;
	uint32_t height = 720;
	bool hidden = false;      // --hidden: 表示せずに描画ループだけ回す
	bool resizable = true;
};

class IWindow {
public:
	virtual ~IWindow() = default;
	// 描画解像度 (High DPI では論理サイズと異なる)。
	virtual uint32_t PixelWidth() const = 0;
	virtual uint32_t PixelHeight() const = 0;
	virtual bool ShouldClose() const = 0;
	virtual void RequestClose() = 0;
	virtual bool IsVisible() const = 0;
	virtual void SetTitle(std::string_view title) = 0;
	virtual NativeWindow Native() const = 0;
};

// ---------------------------------------------------------------- Input

// 物理キー位置 (US 配列基準)。OS 固有のキーコードは実装側で変換する。
enum class Key : uint16_t {
	Unknown = 0,
	A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
	Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
	Space, Enter, Escape, Tab, Backspace,
	Left, Right, Up, Down,
	LeftShift, RightShift, LeftControl, RightControl, LeftAlt, RightAlt,
	F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
	// ISSUE-058: Input Action の Binding で使う追加キー (末尾に追加して既存の値を変えない)。
	Comma, Period, Minus, Equals, Slash, Semicolon, Quote, LeftBracket, RightBracket, Backslash, Backquote,
	Home, End, PageUp, PageDown, Insert, Delete,
	Count
};

enum class MouseButton : uint8_t { Left, Right, Middle, Count };

enum class GamepadButton : uint8_t {
	South, East, West, North,        // XInput: A, B, X, Y
	Back, Start, LeftStick, RightStick,
	LeftShoulder, RightShoulder,
	DPadUp, DPadDown, DPadLeft, DPadRight,
	Count
};

struct GamepadState {
	bool connected = false;
	float leftX = 0, leftY = 0, rightX = 0, rightY = 0;   // -1..1, +Y = 上
	float leftTrigger = 0, rightTrigger = 0;             // 0..1
	uint32_t buttons = 0;                                 // bit = GamepadButton
	bool Pressed(GamepadButton button) const {
		return (buttons & (1u << static_cast<uint32_t>(button))) != 0;
	}
};

class IInput {
public:
	virtual ~IInput() = default;
	virtual bool IsKeyHeld(Key key) const = 0;
	// 直前の PumpEvents で押された / 離された。
	virtual bool WasKeyPressed(Key key) const = 0;
	virtual bool WasKeyReleased(Key key) const = 0;
	virtual bool IsMouseHeld(MouseButton button) const = 0;
	virtual float MouseX() const = 0;
	virtual float MouseY() const = 0;
	virtual float MouseWheel() const = 0;
	static constexpr int kMaxGamepads = 4;
	virtual GamepadState Gamepad(int index) const = 0;
};

// ---------------------------------------------------------------- Audio

using SoundId = uint32_t;   // 0 = invalid
using VoiceId = uint32_t;   // 0 = invalid

class IAudioDevice {
public:
	virtual ~IAudioDevice() = default;
	// 出力デバイスが無い環境 (CI / --hidden) でも false で動き続けられること。
	virtual bool IsAvailable() const = 0;
	// RIFF WAVE (PCM 8/16bit, float32) をメモリから読む。File I/O は呼び出し側 (Asset 層) の責務。
	virtual SoundId LoadWave(std::span<const std::byte> riffWave) = 0;
	virtual void UnloadSound(SoundId sound) = 0;
	virtual VoiceId Play(SoundId sound, float volume = 1.0f, bool loop = false) = 0;
	virtual void Stop(VoiceId voice) = 0;
	virtual void SetMasterVolume(float volume) = 0;
	// ISSUE-061: 左右のゲイン (Volume に掛かる。距離減衰・パン・Mixer Group の音量はここへ入れる)。
	// 既定は何もしない (対応しない Device は従来どおり中央・Volume のみ)。
	virtual void SetVoiceGains(VoiceId, float /*left*/, float /*right*/) {}
	// 再生中か (Ducking の判定用)。分からない Device は false。
	virtual bool IsPlaying(VoiceId) const { return false; }
};

// ---------------------------------------------------------------- Files

// OS のファイルシステム。Game の資産は Asset 層 (Engine/Assets/AssetFileSystem.h)
// 経由で読むこと。こちらは保存データ・設定・ログなど、Project 外の読み書き用。
class IFileSystem {
public:
	virtual ~IFileSystem() = default;
	virtual bool Exists(const std::filesystem::path& path) const = 0;
	virtual std::optional<std::vector<std::byte>> ReadFile(const std::filesystem::path& path) const = 0;
	virtual bool WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes) = 0;
	// ユーザーごとの書き込み可能ディレクトリ (Windows: %APPDATA%, Web: IndexedDB 上の仮想 FS)。
	virtual std::filesystem::path UserDataDirectory() const = 0;
	// 実行ファイルのあるディレクトリ (Engine 同梱の Shader などを探す起点)。
	virtual std::filesystem::path BaseDirectory() const = 0;
};

// ---------------------------------------------------------------- Time

class IClock {
public:
	virtual ~IClock() = default;
	// 単調増加。起点は実装依存。
	virtual double NowSeconds() const = 0;
	// Web では Main Loop がブラウザ駆動になるため、呼び出し側は Sleep に依存しないこと。
	virtual void SleepSeconds(double seconds) = 0;
};

// ---------------------------------------------------------------- Platform

class IPlatform {
public:
	virtual ~IPlatform() = default;
	virtual std::string_view Name() const = 0;     // "Win32" / "SDL3"
	virtual IWindow* Window() = 0;                  // CreateMainWindow 前は nullptr
	virtual IInput& Input() = 0;
	virtual IAudioDevice& Audio() = 0;
	virtual IFileSystem& Files() = 0;
	virtual IClock& Clock() = 0;
	virtual IWindow* CreateMainWindow(const WindowDesc& desc) = 0;
	// OS イベントを処理して入力の "今フレーム" 状態を確定する。1 Frame に 1 回。
	virtual void PumpEvents() = 0;
};

// 共通の std::filesystem 実装 (Win32 / SDL の両方が使う)。
std::unique_ptr<IFileSystem> CreateStdFileSystem(std::filesystem::path userDataDirectory, std::filesystem::path baseDirectory);

} // namespace platform
