// =======================================================================
//
// PlayerAudio.h
//
// Portable Player の Scene Audio (ISSUE-061)。Editor の AudioSystem と同じ
// AudioMath (距離減衰・パン・Cone・Spread) と AudioMixerGraph (Group の音量チェーン・
// Mute / Solo・Ducking) を使い、結果を SDL3 の CPU Mixer の左右ゲインに入れる。
//
// Editor (XAudio2) との差:
//   - Doppler は掛けない (SDL3 の Mixer に再生速度の変更が無い。Scene も静止スナップショット)。
//   - Streaming しない (WAV はすべて読み込んで再生する)。
//   - 出力は stereo のみ。
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

#include "Audio/AudioMixerGraph.h"
#include "Platform/Abstraction/PlatformInterfaces.h"
#include "Player/PlayerScene.h"

namespace assets { class AssetFileSystem; }

namespace player {

class PlayerAudio {
public:
	using LogFunction = void(*)(const char* level, const std::string& message);

	// Mixer (Asset/Audio/Default.audiomixer があれば) と Source の WAV を読み、PlayOnStart を鳴らす。
	void Load(platform::IAudioDevice& device, const assets::AssetFileSystem& files,
		const PlayerScene& scene, LogFunction log);
	// Listener に合わせて左右ゲインを入れ直し、Ducking を進める。
	void Update(platform::IAudioDevice& device, const audio::ListenerState& listener, float deltaTime);

	const audio::MixerGraph& Mixer() const{ return m_mixer; }
	size_t SourceCount() const{ return m_sources.size(); }

private:
	struct Source {
		SceneAudioSource desc;
		int group = 0;
		platform::SoundId sound = 0;
		platform::VoiceId voice = 0;
	};
	audio::MixerGraph m_mixer;
	std::vector<Source> m_sources;
};

} // namespace player
