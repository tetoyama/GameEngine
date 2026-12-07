// =======================================================================
//
// Win32Platform.cpp
//
// =======================================================================
#include "Platform/Windows/Win32Platform.h"
#include "Platform/Abstraction/WaveFile.h"

#include <windows.h>
#include <shlobj.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Platform/WindowSystem/windowSystem.h"
#include "Platform/WindowSystem/mainWindow.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Platform/Windows/Win32KeyMap.h"
#include "Audio/audioContext.h"

namespace platform {
namespace {

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id){
	PWSTR path = nullptr;
	std::filesystem::path result;
	if(SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) result = path;
	CoTaskMemFree(path);
	return result;
}

std::filesystem::path ExecutableDirectory(){
	std::wstring buffer(MAX_PATH, L'\0');
	for(;;){
		const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
		if(length == 0) return {};
		if(length < buffer.size()){ buffer.resize(length); break; }
		buffer.resize(buffer.size() * 2);
	}
	return std::filesystem::path(buffer).parent_path();
}

// ---------------------------------------------------------------- Window
class Win32Window final : public IWindow {
public:
	explicit Win32Window(WindowService& windows) : m_windows(windows) {}
	uint32_t PixelWidth() const override { auto w = m_windows.GetMainWindow(); return w ? w->GetWidth() : 0; }
	uint32_t PixelHeight() const override { auto w = m_windows.GetMainWindow(); return w ? w->GetHeight() : 0; }
	bool ShouldClose() const override { auto w = m_windows.GetMainWindow(); return !w || w->ShouldClose(); }
	void RequestClose() override { if(auto w = m_windows.GetMainWindow()) w->Close(); }
	bool IsVisible() const override {
		auto w = m_windows.GetMainWindow();
		return w && IsWindowVisible(w->GetHWND()) && !IsIconic(w->GetHWND());
	}
	void SetTitle(std::string_view title) override {
		auto w = m_windows.GetMainWindow();
		if(!w) return;
		const int size = MultiByteToWideChar(CP_UTF8, 0, title.data(), static_cast<int>(title.size()), nullptr, 0);
		std::wstring wide(static_cast<size_t>(size), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, title.data(), static_cast<int>(title.size()), wide.data(), size);
		SetWindowTextW(w->GetHWND(), wide.c_str());
	}
	NativeWindow Native() const override {
		auto w = m_windows.GetMainWindow();
		return { NativeWindow::Kind::Win32, w ? static_cast<void*>(w->GetHWND()) : nullptr };
	}
private:
	WindowService& m_windows;
};

// ---------------------------------------------------------------- Input (Win32 Message + XInput)
class Win32Input final : public IInput {
public:
	Win32Input(InputService& input, WindowService& windows) : m_input(input), m_windows(windows) {}
	bool IsKeyHeld(Key key) const override { const int vk = ToVirtualKey(key); return vk && m_input.IsKey(Hwnd(), vk); }
	bool WasKeyPressed(Key key) const override { const int vk = ToVirtualKey(key); return vk && m_input.IsKeyDown(Hwnd(), vk); }
	bool WasKeyReleased(Key key) const override { const int vk = ToVirtualKey(key); return vk && m_input.IsKeyUp(Hwnd(), vk); }
	bool IsMouseHeld(MouseButton button) const override { return m_input.IsMouseDown(Hwnd(), static_cast<int>(button)); }
	float MouseX() const override { return static_cast<float>(m_input.GetMouseX(Hwnd())); }
	float MouseY() const override { return static_cast<float>(m_input.GetMouseY(Hwnd())); }
	float MouseWheel() const override { return static_cast<float>(m_input.GetMouseWheel(Hwnd())) / WHEEL_DELTA; }
	GamepadState Gamepad(int index) const override { return m_input.GetGamepadState(index); }
private:
	HWND Hwnd() const { auto w = m_windows.GetMainWindow(); return w ? w->GetHWND() : nullptr; }
	InputService& m_input;
	WindowService& m_windows;
};

// ---------------------------------------------------------------- Audio (XAudio2)
class XAudio2Device final : public IAudioDevice {
public:
	explicit XAudio2Device(AudioContext* audio) : m_audio(audio) {}
	~XAudio2Device() override {
		std::lock_guard lock(m_mutex);
		for(auto& [id, voice] : m_voices) if(voice.source) voice.source->DestroyVoice();
	}
	bool IsAvailable() const override { return m_audio && m_audio->GetXAudio() && m_audio->GetMasteringVoice(); }
	SoundId LoadWave(std::span<const std::byte> bytes) override {
		auto wave = ParseWave(bytes);
		if(!wave) return 0;
		Sound sound;
		sound.format.wFormatTag = wave->formatTag == 3 ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
		sound.format.nChannels = wave->channels;
		sound.format.nSamplesPerSec = wave->sampleRate;
		sound.format.wBitsPerSample = wave->bitsPerSample;
		sound.format.nBlockAlign = wave->blockAlign ? wave->blockAlign : static_cast<WORD>(wave->channels * wave->bitsPerSample / 8);
		sound.format.nAvgBytesPerSec = sound.format.nSamplesPerSec * sound.format.nBlockAlign;
		sound.samples = std::make_shared<std::vector<BYTE>>(reinterpret_cast<const BYTE*>(wave->samples.data()),
			reinterpret_cast<const BYTE*>(wave->samples.data()) + wave->samples.size());
		std::lock_guard lock(m_mutex);
		const SoundId id = ++m_nextSound;
		m_sounds.emplace(id, std::move(sound));
		return id;
	}
	void UnloadSound(SoundId id) override {
		std::lock_guard lock(m_mutex);
		for(auto it = m_voices.begin(); it != m_voices.end();){
			if(it->second.sound == id){ it->second.source->DestroyVoice(); it = m_voices.erase(it); }
			else ++it;
		}
		m_sounds.erase(id);
	}
	VoiceId Play(SoundId id, float volume, bool loop) override {
		if(!IsAvailable()) return 0;
		std::lock_guard lock(m_mutex);
		auto found = m_sounds.find(id);
		if(found == m_sounds.end()) return 0;
		Sound& sound = found->second;
		IXAudio2SourceVoice* source = m_audio->CreateSourceVoice(&sound.format);
		if(!source) return 0;
		XAUDIO2_BUFFER buffer{};
		buffer.AudioBytes = static_cast<UINT32>(sound.samples->size());
		buffer.pAudioData = sound.samples->data();
		buffer.Flags = XAUDIO2_END_OF_STREAM;
		buffer.LoopCount = loop ? XAUDIO2_LOOP_INFINITE : 0;
		source->SetVolume(volume);
		source->SubmitSourceBuffer(&buffer);
		source->Start();
		const VoiceId voice = ++m_nextVoice;
		m_voices.emplace(voice, Voice{ source, id, sound.samples });
		return voice;
	}
	void Stop(VoiceId voice) override {
		std::lock_guard lock(m_mutex);
		auto found = m_voices.find(voice);
		if(found == m_voices.end()) return;
		found->second.source->DestroyVoice();
		m_voices.erase(found);
	}
	void SetMasterVolume(float volume) override {
		if(IsAvailable()) m_audio->GetMasteringVoice()->SetVolume(volume);
	}
private:
	struct Sound { WAVEFORMATEX format{}; std::shared_ptr<std::vector<BYTE>> samples; };
	struct Voice { IXAudio2SourceVoice* source; SoundId sound; std::shared_ptr<std::vector<BYTE>> samples; };
	AudioContext* m_audio;
	std::mutex m_mutex;
	std::unordered_map<SoundId, Sound> m_sounds;
	std::unordered_map<VoiceId, Voice> m_voices;
	SoundId m_nextSound = 0;
	VoiceId m_nextVoice = 0;
};

// ---------------------------------------------------------------- Clock
class Win32Clock final : public IClock {
public:
	Win32Clock(){ QueryPerformanceFrequency(&m_frequency); }
	double NowSeconds() const override {
		LARGE_INTEGER counter;
		QueryPerformanceCounter(&counter);
		return static_cast<double>(counter.QuadPart) / static_cast<double>(m_frequency.QuadPart);
	}
	void SleepSeconds(double seconds) override {
		if(seconds > 0) Sleep(static_cast<DWORD>(seconds * 1000.0));
	}
private:
	LARGE_INTEGER m_frequency{};
};

// ---------------------------------------------------------------- Platform
class Win32Platform final : public IPlatform {
public:
	explicit Win32Platform(const Win32PlatformDesc& desc)
		: m_windows(*desc.windows), m_inputService(*desc.input),
		  m_window(*desc.windows), m_input(*desc.input, *desc.windows), m_audio(desc.audio),
		  m_files(CreateStdFileSystem(KnownFolder(FOLDERID_RoamingAppData) / L"GameEngine", ExecutableDirectory())) {}
	std::string_view Name() const override { return "Win32"; }
	IWindow* Window() override { return m_windows.GetMainWindow() ? &m_window : nullptr; }
	IInput& Input() override { return m_input; }
	IAudioDevice& Audio() override { return m_audio; }
	IFileSystem& Files() override { return *m_files; }
	IClock& Clock() override { return m_clock; }
	// Main Window は WindowService::Initialize (APPCONFIG) が作る。ここでは既存 Window を返すだけ。
	IWindow* CreateMainWindow(const WindowDesc&) override { return Window(); }
	void PumpEvents() override {
		m_windows.PollEvents();
		m_inputService.Update();
	}
private:
	WindowService& m_windows;
	InputService& m_inputService;
	Win32Window m_window;
	Win32Input m_input;
	XAudio2Device m_audio;
	std::unique_ptr<IFileSystem> m_files;
	Win32Clock m_clock;
};

} // namespace

std::unique_ptr<IPlatform> CreateWin32Platform(const Win32PlatformDesc& desc){
	if(!desc.windows || !desc.input) return nullptr;
	return std::make_unique<Win32Platform>(desc);
}

} // namespace platform
