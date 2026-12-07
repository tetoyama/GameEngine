// =======================================================================
//
// PlayerAudio.cpp
//
// =======================================================================
#include "Player/PlayerAudio.h"

#include <algorithm>
#include <map>

#include "Assets/AssetFileSystem.h"
#include "Audio/AudioMath.h"
#include "Audio/AudioMixerYaml.h"

namespace player {

void PlayerAudio::Load(platform::IAudioDevice& device, const assets::AssetFileSystem& files,
	const PlayerScene& scene, LogFunction log){
	m_sources.clear();
	audio::MixerDesc desc = audio::DefaultMixerDesc();
	if(auto blob = files.Read(audio::kDefaultMixerPath)){
		std::string error;
		if(auto parsed = audio::ParseMixerYaml(blob->Text(), &error)) desc = std::move(*parsed);
		else if(log) log("warning", std::string("audio mixer ") + audio::kDefaultMixerPath + ": " + error);
	}
	std::string warnings;
	m_mixer.Build(desc, &warnings);
	if(!warnings.empty() && log) log("warning", "audio mixer: " + warnings);

	std::map<std::string, platform::SoundId> sounds;
	for(const SceneAudioSource& sourceDesc : scene.audioSources){
		Source source;
		source.desc = sourceDesc;
		source.group = m_mixer.Resolve(sourceDesc.group);
		if(device.IsAvailable()){
			auto cached = sounds.find(sourceDesc.filePath);
			if(cached == sounds.end()){
				platform::SoundId id = 0;
				if(auto blob = files.Read(sourceDesc.filePath)) id = device.LoadWave(blob->Bytes());
				if(!id && log) log("warning", "audio clip not playable (WAV PCM/float only): " + sourceDesc.filePath);
				cached = sounds.emplace(sourceDesc.filePath, id).first;
			}
			source.sound = cached->second;
			if(source.sound && sourceDesc.playOnStart){
				source.voice = device.Play(source.sound, sourceDesc.volume, sourceDesc.loop);
			}
		}
		m_sources.push_back(std::move(source));
	}
	if(log && !m_sources.empty()){
		log("info", "audio sources " + std::to_string(m_sources.size()) + ", mixer groups " + std::to_string(m_mixer.Count()) +
			(device.IsAvailable() ? "" : " (no audio device: silent)"));
	}
}

void PlayerAudio::Update(platform::IAudioDevice& device, const audio::ListenerState& listener, float deltaTime){
	m_mixer.ClearActiveVoices();
	for(Source& source : m_sources){
		if(source.voice && !device.IsPlaying(source.voice)) source.voice = 0;
		if(source.voice) m_mixer.AddActiveVoices(source.group);
	}
	m_mixer.Update(deltaTime);

	for(const Source& source : m_sources){
		if(!source.voice) continue;
		audio::EmitterState emitter;
		emitter.position = { source.desc.position.x, source.desc.position.y, source.desc.position.z };
		emitter.forward = { source.desc.forward.x, source.desc.forward.y, source.desc.forward.z };
		const audio::SpatialResult spatial = audio::ComputeSpatial(source.desc.spatial, listener, emitter);
		// 2D (pan 0) の定電力 0.7071 を 1 に戻し、従来の 2D と同じ音量にする。
		constexpr float kUnity = 1.41421356f;
		const float group = m_mixer.EffectiveVolume(source.group);
		device.SetVoiceGains(source.voice, spatial.stereo.left * kUnity * group, spatial.stereo.right * kUnity * group);
	}
}

} // namespace player
