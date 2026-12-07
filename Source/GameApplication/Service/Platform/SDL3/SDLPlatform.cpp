// =======================================================================
//
// SDLPlatform.cpp
//
// =======================================================================
#include "Platform/SDL3/SDLPlatform.h"
#include "Platform/Abstraction/WaveFile.h"

#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace platform {
namespace {

Key FromScancode(SDL_Scancode code){
	if(code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z)
		return static_cast<Key>(static_cast<int>(Key::A) + (code - SDL_SCANCODE_A));
	if(code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9)
		return static_cast<Key>(static_cast<int>(Key::Num1) + (code - SDL_SCANCODE_1));
	if(code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F12)
		return static_cast<Key>(static_cast<int>(Key::F1) + (code - SDL_SCANCODE_F1));
	switch(code){
	case SDL_SCANCODE_0: return Key::Num0;
	case SDL_SCANCODE_SPACE: return Key::Space;
	case SDL_SCANCODE_RETURN: return Key::Enter;
	case SDL_SCANCODE_ESCAPE: return Key::Escape;
	case SDL_SCANCODE_TAB: return Key::Tab;
	case SDL_SCANCODE_BACKSPACE: return Key::Backspace;
	case SDL_SCANCODE_LEFT: return Key::Left;
	case SDL_SCANCODE_RIGHT: return Key::Right;
	case SDL_SCANCODE_UP: return Key::Up;
	case SDL_SCANCODE_DOWN: return Key::Down;
	case SDL_SCANCODE_LSHIFT: return Key::LeftShift;
	case SDL_SCANCODE_RSHIFT: return Key::RightShift;
	case SDL_SCANCODE_LCTRL: return Key::LeftControl;
	case SDL_SCANCODE_RCTRL: return Key::RightControl;
	case SDL_SCANCODE_LALT: return Key::LeftAlt;
	case SDL_SCANCODE_RALT: return Key::RightAlt;
	case SDL_SCANCODE_COMMA: return Key::Comma;
	case SDL_SCANCODE_PERIOD: return Key::Period;
	case SDL_SCANCODE_MINUS: return Key::Minus;
	case SDL_SCANCODE_EQUALS: return Key::Equals;
	case SDL_SCANCODE_SLASH: return Key::Slash;
	case SDL_SCANCODE_SEMICOLON: return Key::Semicolon;
	case SDL_SCANCODE_APOSTROPHE: return Key::Quote;
	case SDL_SCANCODE_LEFTBRACKET: return Key::LeftBracket;
	case SDL_SCANCODE_RIGHTBRACKET: return Key::RightBracket;
	case SDL_SCANCODE_BACKSLASH: return Key::Backslash;
	case SDL_SCANCODE_GRAVE: return Key::Backquote;
	case SDL_SCANCODE_HOME: return Key::Home;
	case SDL_SCANCODE_END: return Key::End;
	case SDL_SCANCODE_PAGEUP: return Key::PageUp;
	case SDL_SCANCODE_PAGEDOWN: return Key::PageDown;
	case SDL_SCANCODE_INSERT: return Key::Insert;
	case SDL_SCANCODE_DELETE: return Key::Delete;
	default: return Key::Unknown;
	}
}

// ---------------------------------------------------------------- Window
class SDLWindow final : public IWindow {
public:
	explicit SDLWindow(SDL_Window* window) : m_window(window) {}
	~SDLWindow() override { if(m_window) SDL_DestroyWindow(m_window); }
	uint32_t PixelWidth() const override { int w = 0, h = 0; SDL_GetWindowSizeInPixels(m_window, &w, &h); return static_cast<uint32_t>(std::max(w, 0)); }
	uint32_t PixelHeight() const override { int w = 0, h = 0; SDL_GetWindowSizeInPixels(m_window, &w, &h); return static_cast<uint32_t>(std::max(h, 0)); }
	bool ShouldClose() const override { return m_close; }
	void RequestClose() override { m_close = true; }
	bool IsVisible() const override { return (SDL_GetWindowFlags(m_window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0; }
	void SetTitle(std::string_view title) override { SDL_SetWindowTitle(m_window, std::string(title).c_str()); }
	NativeWindow Native() const override { return { NativeWindow::Kind::SDL, m_window }; }
	SDL_WindowID Id() const { return SDL_GetWindowID(m_window); }
private:
	SDL_Window* m_window = nullptr;
	bool m_close = false;
};

// ---------------------------------------------------------------- Input
class SDLInput final : public IInput {
public:
	~SDLInput() override { for(auto* pad : m_pads) if(pad) SDL_CloseGamepad(pad); }
	void BeginFrame(){
		m_pressed.fill(false); m_released.fill(false); m_wheel = 0;
	}
	void OnEvent(const SDL_Event& event){
		switch(event.type){
		case SDL_EVENT_KEY_DOWN:
			if(!event.key.repeat) Set(FromScancode(event.key.scancode), true);
			break;
		case SDL_EVENT_KEY_UP: Set(FromScancode(event.key.scancode), false); break;
		case SDL_EVENT_MOUSE_MOTION: m_mouseX = event.motion.x; m_mouseY = event.motion.y; break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			const int index = event.button.button == SDL_BUTTON_LEFT ? 0 : event.button.button == SDL_BUTTON_RIGHT ? 1 :
				event.button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
			if(index >= 0) m_mouse[index] = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
			break;
		}
		case SDL_EVENT_MOUSE_WHEEL: m_wheel += event.wheel.y; break;
		case SDL_EVENT_GAMEPAD_ADDED:
			for(auto*& pad : m_pads){
				if(!pad){ pad = SDL_OpenGamepad(event.gdevice.which); break; }
			}
			break;
		case SDL_EVENT_GAMEPAD_REMOVED:
			for(auto*& pad : m_pads){
				if(pad && SDL_GetGamepadID(pad) == event.gdevice.which){ SDL_CloseGamepad(pad); pad = nullptr; }
			}
			break;
		default: break;
		}
	}
	bool IsKeyHeld(Key key) const override { return m_held[Index(key)]; }
	bool WasKeyPressed(Key key) const override { return m_pressed[Index(key)]; }
	bool WasKeyReleased(Key key) const override { return m_released[Index(key)]; }
	bool IsMouseHeld(MouseButton button) const override { return m_mouse[static_cast<size_t>(button)]; }
	float MouseX() const override { return m_mouseX; }
	float MouseY() const override { return m_mouseY; }
	float MouseWheel() const override { return m_wheel; }
	GamepadState Gamepad(int index) const override {
		GamepadState state;
		if(index < 0 || index >= kMaxGamepads || !m_pads[index]) return state;
		SDL_Gamepad* pad = m_pads[index];
		auto axis = [pad](SDL_GamepadAxis a){ return std::clamp(SDL_GetGamepadAxis(pad, a) / 32767.0f, -1.0f, 1.0f); };
		state.connected = true;
		state.leftX = axis(SDL_GAMEPAD_AXIS_LEFTX); state.leftY = -axis(SDL_GAMEPAD_AXIS_LEFTY);
		state.rightX = axis(SDL_GAMEPAD_AXIS_RIGHTX); state.rightY = -axis(SDL_GAMEPAD_AXIS_RIGHTY);
		state.leftTrigger = std::max(0.0f, axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
		state.rightTrigger = std::max(0.0f, axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
		static constexpr std::array<SDL_GamepadButton, static_cast<size_t>(GamepadButton::Count)> map{
			SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
			SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
			SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
			SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT };
		for(size_t i = 0; i < map.size(); ++i) if(SDL_GetGamepadButton(pad, map[i])) state.buttons |= 1u << i;
		return state;
	}
private:
	static size_t Index(Key key){ return static_cast<size_t>(key); }
	void Set(Key key, bool down){
		if(key == Key::Unknown) return;
		const size_t i = Index(key);
		if(down && !m_held[i]) m_pressed[i] = true;
		if(!down && m_held[i]) m_released[i] = true;
		m_held[i] = down;
	}
	static constexpr size_t kKeys = static_cast<size_t>(Key::Count);
	std::array<bool, kKeys> m_held{}, m_pressed{}, m_released{};
	std::array<bool, static_cast<size_t>(MouseButton::Count)> m_mouse{};
	float m_mouseX = 0, m_mouseY = 0, m_wheel = 0;
	std::array<SDL_Gamepad*, kMaxGamepads> m_pads{};
};

// ---------------------------------------------------------------- Audio
// 1 本の出力 Stream (float32 stereo 48 kHz) に Voice を CPU で混ぜる。
// Sound は Load 時に出力形式へ変換しておくので、Callback は加算だけ。
class SDLAudio final : public IAudioDevice {
public:
	SDLAudio() = default;
	~SDLAudio() override { if(m_stream) SDL_DestroyAudioStream(m_stream); }
	bool Open(){
		const SDL_AudioSpec spec{ SDL_AUDIO_F32, 2, kRate };
		m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SDLAudio::Callback, this);
		if(!m_stream) return false;
		SDL_ResumeAudioStreamDevice(m_stream);
		return true;
	}
	bool IsAvailable() const override { return m_stream != nullptr; }
	SoundId LoadWave(std::span<const std::byte> bytes) override {
		auto wave = ParseWave(bytes);
		if(!wave) return 0;
		SDL_AudioFormat format = SDL_AUDIO_UNKNOWN;
		if(wave->formatTag == 3 && wave->bitsPerSample == 32) format = SDL_AUDIO_F32;
		else if(wave->formatTag == 1 && wave->bitsPerSample == 16) format = SDL_AUDIO_S16;
		else if(wave->formatTag == 1 && wave->bitsPerSample == 8) format = SDL_AUDIO_U8;
		else if(wave->formatTag == 1 && wave->bitsPerSample == 32) format = SDL_AUDIO_S32;
		if(format == SDL_AUDIO_UNKNOWN) return 0;
		const SDL_AudioSpec src{ format, static_cast<int>(wave->channels), static_cast<int>(wave->sampleRate) };
		const SDL_AudioSpec dst{ SDL_AUDIO_F32, 2, kRate };
		Uint8* converted = nullptr; int length = 0;
		if(!SDL_ConvertAudioSamples(&src, reinterpret_cast<const Uint8*>(wave->samples.data()),
			static_cast<int>(wave->samples.size()), &dst, &converted, &length)) return 0;
		std::vector<float> samples(static_cast<size_t>(length) / sizeof(float));
		std::memcpy(samples.data(), converted, samples.size() * sizeof(float));
		SDL_free(converted);
		std::lock_guard lock(m_mutex);
		const SoundId id = ++m_nextSound;
		m_sounds.emplace(id, std::make_shared<std::vector<float>>(std::move(samples)));
		return id;
	}
	void UnloadSound(SoundId sound) override {
		std::lock_guard lock(m_mutex);
		m_sounds.erase(sound);
		std::erase_if(m_voices, [sound](const Voice& v){ return v.sound == sound; });
	}
	VoiceId Play(SoundId sound, float volume, bool loop) override {
		std::lock_guard lock(m_mutex);
		auto found = m_sounds.find(sound);
		if(found == m_sounds.end()) return 0;
		const VoiceId id = ++m_nextVoice;
		m_voices.push_back({ id, sound, found->second, 0, volume, loop, 1.0f, 1.0f });
		return id;
	}
	void Stop(VoiceId voice) override {
		std::lock_guard lock(m_mutex);
		std::erase_if(m_voices, [voice](const Voice& v){ return v.id == voice; });
	}
	void SetMasterVolume(float volume) override { m_master.store(volume); }
	// ISSUE-061: 左右別のゲイン (距離減衰・パン・Mixer Group は呼び出し側 = PlayerAudio が計算する)。
	void SetVoiceGains(VoiceId voice, float left, float right) override {
		std::lock_guard lock(m_mutex);
		for(Voice& v : m_voices){
			if(v.id == voice){ v.gainLeft = left; v.gainRight = right; }
		}
	}
	bool IsPlaying(VoiceId voice) const override {
		std::lock_guard lock(m_mutex);
		for(const Voice& v : m_voices) if(v.id == voice) return true;
		return false;
	}
private:
	static constexpr int kRate = 48000;
	struct Voice {
		VoiceId id; SoundId sound; std::shared_ptr<std::vector<float>> samples;
		size_t cursor; float volume; bool loop;
		float gainLeft; float gainRight;   // 出力は interleaved stereo (偶数 = 左, 奇数 = 右)
	};
	static void SDLCALL Callback(void* user, SDL_AudioStream* stream, int additional, int){
		static_cast<SDLAudio*>(user)->Mix(stream, additional);
	}
	void Mix(SDL_AudioStream* stream, int bytes){
		if(bytes <= 0) return;
		m_mix.assign(static_cast<size_t>(bytes) / sizeof(float), 0.0f);
		{
			std::lock_guard lock(m_mutex);
			const float master = m_master.load();
			for(Voice& voice : m_voices){
				const auto& src = *voice.samples;
				for(float& out : m_mix){
					if(voice.cursor >= src.size()){
						if(!voice.loop || src.empty()) break;
						voice.cursor = 0;
					}
					const float gain = (voice.cursor & 1u) ? voice.gainRight : voice.gainLeft;
					out += src[voice.cursor++] * voice.volume * gain * master;
				}
			}
			std::erase_if(m_voices, [](const Voice& v){ return !v.loop && v.cursor >= v.samples->size(); });
		}
		SDL_PutAudioStreamData(stream, m_mix.data(), bytes);
	}
	SDL_AudioStream* m_stream = nullptr;
	mutable std::mutex m_mutex;
	std::unordered_map<SoundId, std::shared_ptr<std::vector<float>>> m_sounds;
	std::vector<Voice> m_voices;
	std::vector<float> m_mix;
	std::atomic<float> m_master{ 1.0f };
	SoundId m_nextSound = 0;
	VoiceId m_nextVoice = 0;
};

// Audio が無効 / 初期化失敗時の無音実装。
class SilentAudio final : public IAudioDevice {
public:
	bool IsAvailable() const override { return false; }
	SoundId LoadWave(std::span<const std::byte>) override { return 0; }
	void UnloadSound(SoundId) override {}
	VoiceId Play(SoundId, float, bool) override { return 0; }
	void Stop(VoiceId) override {}
	void SetMasterVolume(float) override {}
};

// ---------------------------------------------------------------- Clock
class SDLClock final : public IClock {
public:
	double NowSeconds() const override {
		return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency());
	}
	void SleepSeconds(double seconds) override {
		if(seconds > 0) SDL_DelayNS(static_cast<Uint64>(seconds * 1e9));
	}
};

// ---------------------------------------------------------------- Platform
class SDLPlatform final : public IPlatform {
public:
	SDLPlatform(Uint32 subsystems, Uint32 deferredSubsystems, std::unique_ptr<IAudioDevice> audio, std::filesystem::path userData, std::filesystem::path base)
		: m_subsystems(subsystems), m_deferredSubsystems(deferredSubsystems), m_audio(std::move(audio)), m_files(CreateStdFileSystem(std::move(userData), std::move(base))) {}
	~SDLPlatform() override {
		m_window.reset();
		m_audio.reset();
		m_input.reset();
		SDL_QuitSubSystem(m_subsystems);
		SDL_Quit();
	}
	std::string_view Name() const override { return "SDL3"; }
	IWindow* Window() override { return m_window.get(); }
	IInput& Input() override { return *m_input; }
	IAudioDevice& Audio() override { return *m_audio; }
	IFileSystem& Files() override { return *m_files; }
	IClock& Clock() override { return m_clock; }
	IWindow* CreateMainWindow(const WindowDesc& desc) override {
		if(m_window) return m_window.get();
		SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
		if(desc.hidden) flags |= SDL_WINDOW_HIDDEN;
		if(desc.resizable) flags |= SDL_WINDOW_RESIZABLE;
		SDL_Window* window = SDL_CreateWindow(desc.title.c_str(), static_cast<int>(desc.width), static_cast<int>(desc.height), flags);
		if(!window) return nullptr;
		m_window = std::make_unique<SDLWindow>(window);
		return m_window.get();
	}
	void PumpEvents() override {
		if(m_deferredSubsystems != 0 && ++m_pumpCount >= 2){
			if(SDL_InitSubSystem(m_deferredSubsystems)) m_subsystems |= m_deferredSubsystems;
			m_deferredSubsystems = 0;
		}
		m_input->BeginFrame();
		SDL_Event event;
		while(SDL_PollEvent(&event)){
			if(event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED){
				if(m_window) m_window->RequestClose();
			}
			m_input->OnEvent(event);
		}
	}
private:
	Uint32 m_subsystems;
	Uint32 m_deferredSubsystems = 0;
	int m_pumpCount = 0;
	std::unique_ptr<SDLWindow> m_window;
	std::unique_ptr<SDLInput> m_input = std::make_unique<SDLInput>();
	std::unique_ptr<IAudioDevice> m_audio;
	std::unique_ptr<IFileSystem> m_files;
	SDLClock m_clock;
};

} // namespace

std::unique_ptr<IPlatform> CreateSDLPlatform(const SDLPlatformDesc& desc, std::string* error){
	SDL_SetMainReady();
	Uint32 subsystems = SDL_INIT_VIDEO | SDL_INIT_EVENTS;
	Uint32 deferred = 0;
	if(desc.enableGamepad){
		if(desc.deferGamepad) deferred |= SDL_INIT_GAMEPAD;
		else subsystems |= SDL_INIT_GAMEPAD;
	}
	if(!SDL_Init(subsystems)){
		if(error) *error = SDL_GetError();
		return nullptr;
	}
	std::unique_ptr<IAudioDevice> audio;
	if(desc.enableAudio && SDL_InitSubSystem(SDL_INIT_AUDIO)){
		subsystems |= SDL_INIT_AUDIO;
		auto device = std::make_unique<SDLAudio>();
		if(device->Open()) audio = std::move(device);
	}
	if(!audio) audio = std::make_unique<SilentAudio>();
	std::filesystem::path userData;
	if(char* pref = SDL_GetPrefPath("GameEngine", "Player")){
		userData = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(pref)));
		SDL_free(pref);
	}
	std::filesystem::path base;
	if(const char* basePath = SDL_GetBasePath()) base = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(basePath)));
	return std::make_unique<SDLPlatform>(subsystems, deferred, std::move(audio), std::move(userData), std::move(base));
}

} // namespace platform
