// =======================================================================
//
// audioSystem.h
//
// =======================================================================
#pragma once
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Interface/ISystem.h"
#include "Scene/scene.h"
#include "Registry/componentRegistry.h"
#include "Component/audioComponent.h"
#include "Component/audioListenerComponent.h"
#include "Audio/audioContext.h"
#include "Audio/AudioMath.h"
#include "Audio/AudioMixerGraph.h"

// オーディオの再生・停止を管理するシステム
//
// ISSUE-061:
//   - Listener: 有効な AudioListenerComponent を持つ最初の Entity、無ければ最初の Camera。
//   - 3D: SpatialBlend > 0 の Source に X3DAudio (無ければ AudioMath のソフトウェア計算) で
//     出力行列 (パン・距離減衰・Cone・Spread) と周波数比 (Doppler) を毎 Frame 入れる。
//   - Mixer: .audiomixer (既定 Asset/Audio/Default.audiomixer) の Group 木を持ち、
//     XAudio2 があれば Submix Voice、無ければ Null Backend に音量を入れる。
//     再生中の Source 数を Group ごとに数えて Ducking を進める。
//   - Script: SceneContext::scriptAudio (InstallScriptAPI)。
class AudioSystem: public ISystem {
public:
	explicit AudioSystem(SceneManagerContext* context);
	~AudioSystem() override = default;

	const char* GetSystemName() const override{
		return "AudioSystem";
	}

	void Initialize() override;
	void Finalize() override;
	void Start() override{}
	void RegisterTasks(SystemScheduleBuilder& builder) override;

	void Update(float deltaTime);

	// ---- Mixer ----
	// mutex を取ってから graph を触る (Editor の Mixer Panel / Script は別 Thread から来る)。
	std::mutex& MixerMutex() const{ return m_mixerMutex; }
	audio::MixerGraph& Mixer(){ return m_mixer; }
	const audio::MixerGraph& Mixer() const{ return m_mixer; }
	const char* MixerBackendName() const{ return m_backend ? m_backend->Name() : "none"; }
	const std::string& MixerPath() const{ return m_mixerPath; }
	const std::string& MixerWarnings() const{ return m_mixerWarnings; }

	// path の .audiomixer を読んで Group 木と Bus を作り直す (再生中の Source は止める)。
	bool LoadMixer(const std::string& path, std::string* error = nullptr);
	// 現在の Group 木を path (空なら MixerPath) へ保存する。
	bool SaveMixer(const std::string& path = {}, std::string* error = nullptr);
	// Group の追加・削除・付け替えの後に呼ぶ (再生中の Source は止める)。
	// AudioSystem の Update と同じ Thread から呼ぶこと。Editor からは Request* を使う。
	void RebuildMixer(const audio::MixerDesc& desc);
	// 次の Update の先頭で作り直す / 読み直す (Editor の Mixer Panel 用)。
	void RequestRebuild(audio::MixerDesc desc);
	void RequestLoad(std::string path);
	// 現在の音量・Mute・Solo を Bus へすぐ入れる (Update が走らない停止中の Mixer Panel 用)。
	void ApplyMixerVolumesNow();

	bool SetGroupVolume(std::string_view group, float volume);
	bool GetGroupVolume(std::string_view group, float& volume) const;
	bool SetGroupMute(std::string_view group, bool mute);
	bool SetGroupSolo(std::string_view group, bool solo);
	std::vector<std::string> GroupNames() const;

	const audio::ListenerState& Listener() const{ return m_listener; }
	bool HasExplicitListener() const{ return m_explicitListener; }

	static void InstallScriptAPI(SceneContext* context);

private:
	void StopAllSources();
	void UpdateListener(float deltaTime);
	void ApplySpatial(AudioComponent& source, const audio::EmitterState& emitter);

	SceneManagerContext* m_context = nullptr;
	AudioContext* m_audioContext = nullptr;

	mutable std::mutex m_mixerMutex;
	audio::MixerGraph m_mixer;
	audio::NullMixerBackend m_nullBackend;
	audio::IMixerBackend* m_backend = nullptr;
	std::string m_mixerPath;
	std::string m_mixerWarnings;
	std::optional<audio::MixerDesc> m_pendingRebuild;
	std::optional<std::string> m_pendingLoad;

	audio::ListenerState m_listener{};
	audio::Vec3 m_lastListenerPosition{};
	bool m_hasListenerHistory = false;
	bool m_explicitListener = false;
};
