// =======================================================================
//
// audioSystem.cpp
//
// =======================================================================
#include "audioSystem.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "scene.h"
#include "sceneManager.h"
#include "Registry/systemRegistry.h"
#include "Registry/componentRegistry.h"
#include "Component/transformComponent.h"
#include "Component/cameraComponent.h"
#include "Component/entityNameComponent.h"
#include "Audio/AudioMixerYaml.h"
#include "Project/ProjectAssetPaths.h"
#include "DebugTools/DebugSystem.h"

namespace {

struct WorldPose {
	audio::Vec3 position{};
	audio::Vec3 forward{ 0.0f, 0.0f, 1.0f };
	audio::Vec3 up{ 0.0f, 1.0f, 0.0f };
};

WorldPose PoseOf(const TransformComponent& transform, ComponentRegistry* registry){
	DirectX::XMFLOAT4X4 world{};
	DirectX::XMStoreFloat4x4(&world, TransformMath::CalculateWorldMatrix(transform, registry));
	WorldPose pose;
	pose.position = { world._41, world._42, world._43 };
	pose.forward = audio::Normalize({ world._31, world._32, world._33 }, { 0.0f, 0.0f, 1.0f });
	pose.up = audio::Normalize({ world._21, world._22, world._23 }, { 0.0f, 1.0f, 0.0f });
	return pose;
}

// X3DAudio は Front と Top が直交していることを要求する。
void Orthonormalize(audio::Vec3& front, audio::Vec3& top){
	front = audio::Normalize(front, { 0.0f, 0.0f, 1.0f });
	audio::Vec3 projected = top - front * audio::Dot(top, front);
	if(audio::Length(projected) < 1e-4f){
		const audio::Vec3 helper = std::fabs(front.y) < 0.99f ? audio::Vec3{ 0.0f, 1.0f, 0.0f } : audio::Vec3{ 0.0f, 0.0f, 1.0f };
		projected = helper - front * audio::Dot(helper, front);
	}
	top = audio::Normalize(projected, { 0.0f, 1.0f, 0.0f });
}

X3DAUDIO_VECTOR ToX3D(audio::Vec3 v){ return X3DAUDIO_VECTOR{ v.x, v.y, v.z }; }

AudioSystem* SystemOf(SceneContext* context){
	if(!context) return nullptr;
	if(context->system) return context->system->GetSystem<AudioSystem>();
	if(context->manager && context->manager->systemRegistry) return context->manager->systemRegistry->GetSystem<AudioSystem>();
	return nullptr;
}

AudioComponent* FindSource(SceneContext* context, const char* name){
	if(!context || !context->component || !name) return nullptr;
	for(Entity entity : context->component->FindEntitiesWithComponent<AudioComponent>()){
		const NameComponent* entityName = context->component->GetComponent<NameComponent>(entity);
		if(entityName && entityName->name == name) return context->component->GetComponent<AudioComponent>(entity);
	}
	return nullptr;
}

bool PlaySource(SceneContext* context, AudioComponent& source){
	AudioContext* audio = context && context->manager ? context->manager->audio : nullptr;
	if(!audio) return false;
	if(!source.Stream && !source.m_AudioData && !source.FilePath.empty() && context->manager->resource){
		source.m_AudioData = context->manager->resource->Load<AudioData>(source.FilePath);
	}
	source.isInitialized = true;
	return source.Play(audio);
}

uint8_t ScriptAudioPlay(void* owner, const char* name){
	SceneContext* context = static_cast<SceneContext*>(owner);
	AudioComponent* source = FindSource(context, name);
	return source && PlaySource(context, *source) ? 1 : 0;
}

uint8_t ScriptAudioStop(void* owner, const char* name){
	AudioComponent* source = FindSource(static_cast<SceneContext*>(owner), name);
	if(!source) return 0;
	source->Stop();
	return 1;
}

uint8_t ScriptAudioIsPlaying(void* owner, const char* name){
	const AudioComponent* source = FindSource(static_cast<SceneContext*>(owner), name);
	return source && source->Playing ? 1 : 0;
}

uint8_t ScriptAudioSetVolume(void* owner, const char* name, float volume){
	AudioComponent* source = FindSource(static_cast<SceneContext*>(owner), name);
	if(!source) return 0;
	source->SetVolume(volume);
	return 1;
}

uint8_t ScriptAudioSetPitch(void* owner, const char* name, float pitch){
	AudioComponent* source = FindSource(static_cast<SceneContext*>(owner), name);
	if(!source) return 0;
	source->SetPitch(pitch);
	return 1;
}

uint8_t ScriptAudioSetGroupVolume(void* owner, const char* group, float volume){
	AudioSystem* system = SystemOf(static_cast<SceneContext*>(owner));
	return system && group && system->SetGroupVolume(group, volume) ? 1 : 0;
}

uint8_t ScriptAudioGetGroupVolume(void* owner, const char* group, float* volume){
	AudioSystem* system = SystemOf(static_cast<SceneContext*>(owner));
	if(!system || !group || !volume) return 0;
	return system->GetGroupVolume(group, *volume) ? 1 : 0;
}

uint8_t ScriptAudioSetGroupMute(void* owner, const char* group, uint8_t mute){
	AudioSystem* system = SystemOf(static_cast<SceneContext*>(owner));
	return system && group && system->SetGroupMute(group, mute != 0) ? 1 : 0;
}

} // namespace

namespace AudioInspectorBridge {

std::vector<std::string> GroupNames(SceneContext* context){
	if(AudioSystem* system = SystemOf(context)) return system->GroupNames();
	std::vector<std::string> names;
	for(const audio::MixerGroupDesc& group : audio::DefaultMixerDesc().groups) names.push_back(group.name);
	return names;
}

} // namespace AudioInspectorBridge

AudioSystem::AudioSystem(SceneManagerContext* context)
	: m_context(context){}

void AudioSystem::Initialize(){
	m_audioContext = m_context ? m_context->audio : nullptr;
	audio::IMixerBackend* device = m_audioContext && m_audioContext->GetXAudio() ? m_audioContext->GetMixerBackend() : nullptr;
	m_backend = device ? device : &m_nullBackend;
	std::string error;
	if(!LoadMixer(audio::kDefaultMixerPath, &error) && m_context && m_context->debug){
		m_context->debug->Log(LogLevel::Warning, "AudioMixer: " + error, __FUNCTION__, __FILE__, __LINE__);
	}
}

void AudioSystem::Finalize(){
	// Bus (Submix) は AudioContext::Shutdown で解放する (Scene の Source が先に消えるため)。
	StopAllSources();
}

void AudioSystem::RegisterTasks(SystemScheduleBuilder& builder){
	using AudioUpdateQuery = ECSQuery::ComponentQueryView<
		ECSQuery::Read<TransformComponent>,
		ECSQuery::Read<AudioListenerComponent>,
		ECSQuery::Write<AudioComponent>
	>;

	builder.AddQueryTask<AudioUpdateQuery>(
		"AudioSystem.Playback.Commit",
		SystemTaskDomain::Frame,
		SystemPhase::Late,
		0,
		StructuralAccess::None,
		ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext& context){
			Update(context.deltaTime);
		}
	);
}

void AudioSystem::StopAllSources(){
	if(!m_context || !m_context->sceneManager) return;
	for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		SceneContext* context = scene->GetSceneContext();
		for(Entity entity : context->component->FindEntitiesWithComponent<AudioComponent>()){
			if(AudioComponent* source = context->component->GetComponent<AudioComponent>(entity)) source->Stop();
		}
	}
}

void AudioSystem::UpdateListener(float deltaTime){
	bool found = false;
	WorldPose pose;
	m_explicitListener = false;
	if(m_context && m_context->sceneManager){
		const auto& scenes = m_context->sceneManager->GetActiveScenes();
		// 1. 有効な AudioListener。
		for(auto& [name, scene] : scenes){
			(void)name;
			SceneContext* context = scene->GetSceneContext();
			for(Entity entity : context->component->FindEntitiesWithComponent<AudioListenerComponent>()){
				const AudioListenerComponent* listener = context->component->GetComponent<AudioListenerComponent>(entity);
				const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
				if(!listener || !listener->Enabled || !transform) continue;
				pose = PoseOf(*transform, context->component);
				found = true;
				m_explicitListener = true;
				break;
			}
			if(found) break;
		}
		// 2. Main Camera (最初の CameraComponent。RenderSystem と同じ選び方)。
		if(!found){
			for(auto& [name, scene] : scenes){
				(void)name;
				SceneContext* context = scene->GetSceneContext();
				for(Entity entity : context->component->FindEntitiesWithComponent<CameraComponent>()){
					const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
					if(!transform) continue;
					pose = PoseOf(*transform, context->component);
					found = true;
					break;
				}
				if(found) break;
			}
		}
	}
	m_listener.position = pose.position;
	m_listener.forward = pose.forward;
	m_listener.up = pose.up;
	if(found && m_hasListenerHistory && deltaTime > 1e-5f){
		m_listener.velocity = (pose.position - m_lastListenerPosition) * (1.0f / deltaTime);
	} else{
		m_listener.velocity = {};
	}
	m_lastListenerPosition = pose.position;
	m_hasListenerHistory = found;
}

void AudioSystem::ApplySpatial(AudioComponent& source, const audio::EmitterState& emitter){
	IXAudio2SourceVoice* voice = source.m_SourceVoice;
	if(!voice) return;
	const uint32_t src = source.m_SourceChannels;
	const uint32_t dst = source.m_OutputChannels;
	const bool matrixReady = source.m_OutputVoice && src > 0 && dst > 0 && source.m_FlatMatrix.size() == static_cast<size_t>(src) * dst;

	if(source.SpatialBlend <= 0.0f){
		// 2D: 以前 3D を入れていたら既定の行列と Pitch に戻す。
		if(source.m_SpatialApplied){
			if(matrixReady) voice->SetOutputMatrix(source.m_OutputVoice, src, dst, source.m_FlatMatrix.data());
			voice->SetFrequencyRatio(std::clamp(source.Pitch, XAUDIO2_MIN_FREQ_RATIO, source.m_MaxFrequencyRatio));
			source.m_SpatialApplied = false;
		}
		source.m_LastSpatial = audio::SpatialResult{};
		return;
	}

	const audio::SpatialSettings settings = source.GetSpatialSettings();
	source.m_LastSpatial = audio::ComputeSpatial(settings, m_listener, emitter);
	const float blend = std::clamp(settings.spatialBlend, 0.0f, 1.0f);
	float doppler = audio::ComputeDopplerRatio(m_listener, emitter, settings.dopplerLevel);

	if(matrixReady){
		std::vector<float> matrix(static_cast<size_t>(src) * dst, 0.0f);
		bool calculated = false;
		if(m_audioContext && m_audioContext->HasX3DAudio() && src <= 8 && dst <= 8){
			audio::Vec3 listenerFront = m_listener.forward, listenerTop = m_listener.up;
			Orthonormalize(listenerFront, listenerTop);
			X3DAUDIO_LISTENER listener{};
			listener.OrientFront = ToX3D(listenerFront);
			listener.OrientTop = ToX3D(listenerTop);
			listener.Position = ToX3D(m_listener.position);
			listener.Velocity = ToX3D(m_listener.velocity);

			audio::Vec3 emitterFront = emitter.forward, emitterTop{ 0.0f, 1.0f, 0.0f };
			Orthonormalize(emitterFront, emitterTop);
			float azimuths[8] = {};
			if(src == 2){
				azimuths[0] = X3DAUDIO_PI * 1.5f;   // 左
				azimuths[1] = X3DAUDIO_PI * 0.5f;   // 右
			} else{
				for(uint32_t i = 0; i < src; ++i) azimuths[i] = X3DAUDIO_2PI * static_cast<float>(i) / static_cast<float>(src);
			}
			// 距離減衰は AudioMath の曲線を標本化して渡す (Player / Smoke Test と同じ形)。
			const std::vector<audio::CurvePoint> samples = audio::SampleAttenuationCurve(settings.attenuation, 32);
			X3DAUDIO_DISTANCE_CURVE_POINT points[32] = {};
			for(size_t i = 0; i < samples.size() && i < 32; ++i) points[i] = { samples[i].distance, samples[i].gain };
			X3DAUDIO_DISTANCE_CURVE curve{ points, static_cast<UINT32>((std::min)(samples.size(), static_cast<size_t>(32))) };
			X3DAUDIO_CONE cone{};
			const bool useCone = settings.coneInnerAngle < 360.0f;
			if(useCone){
				cone.InnerAngle = std::clamp(settings.coneInnerAngle, 0.0f, 360.0f) * (X3DAUDIO_PI / 180.0f);
				cone.OuterAngle = std::clamp((std::max)(settings.coneOuterAngle, settings.coneInnerAngle), 0.0f, 360.0f) * (X3DAUDIO_PI / 180.0f);
				cone.InnerVolume = 1.0f;
				cone.OuterVolume = std::clamp(settings.coneOuterGain, 0.0f, 1.0f);
				cone.InnerLPF = 0.0f;
				cone.OuterLPF = 0.0f;
				cone.InnerReverb = 0.0f;
				cone.OuterReverb = 0.0f;
			}

			X3DAUDIO_EMITTER x3dEmitter{};
			x3dEmitter.pCone = useCone ? &cone : nullptr;
			x3dEmitter.OrientFront = ToX3D(emitterFront);
			x3dEmitter.OrientTop = ToX3D(emitterTop);
			x3dEmitter.Position = ToX3D(emitter.position);
			x3dEmitter.Velocity = ToX3D(emitter.velocity);
			x3dEmitter.ChannelCount = src;
			x3dEmitter.ChannelRadius = src > 1 ? 1.0f : 0.0f;
			x3dEmitter.pChannelAzimuths = src > 1 ? azimuths : nullptr;
			x3dEmitter.pVolumeCurve = &curve;
			x3dEmitter.CurveDistanceScaler = (std::max)(settings.attenuation.maxDistance, 0.01f);
			x3dEmitter.DopplerScaler = (std::max)(settings.dopplerLevel, 0.0f);

			X3DAUDIO_DSP_SETTINGS dsp{};
			dsp.SrcChannelCount = src;
			dsp.DstChannelCount = dst;
			dsp.pMatrixCoefficients = matrix.data();
			X3DAudioCalculate(m_audioContext->GetX3DAudio(), &listener, &x3dEmitter,
				X3DAUDIO_CALCULATE_MATRIX | X3DAUDIO_CALCULATE_DOPPLER, &dsp);
			doppler = settings.dopplerLevel > 0.0f ? dsp.DopplerFactor : 1.0f;
			calculated = true;
		}
		if(!calculated){
			// ソフトウェア: 定電力パン * 距離減衰 * Cone を前 2ch へ。
			const audio::StereoGains stereo = audio::PanToStereo(audio::ComputePan(m_listener, emitter.position));
			const float gain = source.m_LastSpatial.attenuation * source.m_LastSpatial.cone;
			for(uint32_t s = 0; s < src; ++s){
				if(dst >= 2){
					matrix[0 * src + s] = stereo.left * gain;
					matrix[1 * src + s] = stereo.right * gain;
				} else{
					matrix[s] = gain;
				}
			}
		}
		// Spread (前 2ch の左右を中央へ寄せる) と 2D との Blend。
		for(uint32_t s = 0; s < src; ++s){
			if(dst >= 2 && settings.spread > 0.0f){
				audio::StereoGains pair{ matrix[0 * src + s], matrix[1 * src + s] };
				pair = audio::ApplySpread(pair, settings.spread);
				matrix[0 * src + s] = pair.left;
				matrix[1 * src + s] = pair.right;
			}
			for(uint32_t d = 0; d < dst; ++d){
				const size_t index = static_cast<size_t>(d) * src + s;
				matrix[index] = source.m_FlatMatrix[index] + (matrix[index] - source.m_FlatMatrix[index]) * blend;
			}
		}
		voice->SetOutputMatrix(source.m_OutputVoice, src, dst, matrix.data());
	}

	const float ratio = source.Pitch * (1.0f + (doppler - 1.0f) * blend);
	voice->SetFrequencyRatio(std::clamp(ratio, XAUDIO2_MIN_FREQ_RATIO, source.m_MaxFrequencyRatio));
	source.m_SpatialApplied = true;
}

void AudioSystem::Update(float deltaTime){
	if(!m_context || !m_context->sceneManager) return;
	// Editor からの作り直しは Source の Voice を触るので、この Task の中で行う。
	std::optional<audio::MixerDesc> rebuild;
	std::optional<std::string> load;
	{
		std::lock_guard lock(m_mixerMutex);
		rebuild.swap(m_pendingRebuild);
		load.swap(m_pendingLoad);
	}
	if(load){
		std::string error;
		if(!LoadMixer(*load, &error) && m_context->debug){
			m_context->debug->Log(LogLevel::Warning, "AudioMixer: " + error, __FUNCTION__, __FILE__, __LINE__);
		}
	} else if(rebuild){
		RebuildMixer(*rebuild);
	}
	UpdateListener(deltaTime);

	std::lock_guard lock(m_mixerMutex);
	m_mixer.ClearActiveVoices();
	for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		SceneContext* context = scene->GetSceneContext();
		for(Entity entity : context->component->FindEntitiesWithComponent<AudioComponent>()){
			AudioComponent* source = context->component->GetComponent<AudioComponent>(entity);
			if(!source) continue;

			if(!source->isInitialized){
				source->isInitialized = true;
				// Streaming は Clip を読まない (再生時にファイルを開く)。
				if(!source->Stream && !source->m_AudioData && !source->FilePath.empty()){
					source->m_AudioData = m_context->resource->Load<AudioData>(source->FilePath);
				}

				if(source->PlayOnStart && !source->Playing){
					source->Play(m_audioContext);
				}
			}

			// One-shot完了を検出してVoiceを回収する。Streaming は次の Chunk を読む。
			// これにより固定個数のAudioComponentを安全に再利用できる。
			source->RefreshPlaybackState();
			if(!source->Playing || !source->m_SourceVoice) continue;

			m_mixer.AddActiveVoices(m_mixer.Resolve(source->Group));

			audio::EmitterState emitter;
			if(const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity)){
				const WorldPose pose = PoseOf(*transform, context->component);
				emitter.position = pose.position;
				emitter.forward = pose.forward;
			}
			if(source->m_HasLastPosition && deltaTime > 1e-5f){
				emitter.velocity = (emitter.position - source->m_LastPosition) * (1.0f / deltaTime);
			}
			source->m_LastPosition = emitter.position;
			source->m_HasLastPosition = true;
			ApplySpatial(*source, emitter);
		}
	}
	m_mixer.Update(deltaTime);
	if(m_backend) audio::ApplyMixerVolumes(m_mixer, *m_backend);
}

// ---------------------------------------------------------------- Mixer

bool AudioSystem::LoadMixer(const std::string& path, std::string* error){
	audio::MixerDesc desc = audio::DefaultMixerDesc();
	bool ok = true;
	const std::filesystem::path file = project::ResolveAssetFsPath(path);
	std::ifstream stream(file, std::ios::binary);
	if(stream){
		std::stringstream text;
		text << stream.rdbuf();
		std::string parseError;
		if(auto parsed = audio::ParseMixerYaml(text.str(), &parseError)) desc = std::move(*parsed);
		else{
			ok = false;
			if(error) *error = path + ": " + parseError + " (using the default Master/BGM/SE mixer)";
		}
	} else{
		ok = false;
		if(error) *error = path + " not found (using the default Master/BGM/SE mixer)";
	}
	m_mixerPath = path;
	RebuildMixer(desc);
	return ok;
}

bool AudioSystem::SaveMixer(const std::string& path, std::string* error){
	const std::string target = path.empty() ? m_mixerPath : path;
	if(target.empty()){ if(error) *error = "no mixer path"; return false; }
	std::string text;
	{
		std::lock_guard lock(m_mixerMutex);
		text = audio::EmitMixerYaml(m_mixer.ToDesc());
	}
	const std::filesystem::path file = project::ResolveAssetFsPath(target);
	std::error_code ignored;
	if(file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ignored);
	std::ofstream stream(file, std::ios::binary | std::ios::trunc);
	if(!stream){ if(error) *error = "could not write " + target; return false; }
	stream << text;
	m_mixerPath = target;
	return static_cast<bool>(stream);
}

void AudioSystem::RebuildMixer(const audio::MixerDesc& desc){
	// Submix を作り直すので、送っている Source を先に止める。
	StopAllSources();
	std::lock_guard lock(m_mixerMutex);
	m_mixer.Build(desc, &m_mixerWarnings);
	if(m_backend){
		m_backend->BuildBuses(m_mixer);
		audio::ApplyMixerVolumes(m_mixer, *m_backend);
	}
}

namespace {
// Playing / Step 以外では System の Task が走らないので、その場で作り直してよい。
bool SystemsAreRunning(SceneManagerContext* context){
	if(!context || !context->sceneManager) return false;
	const SceneManagerState state = context->sceneManager->State;
	return state == SceneManagerState::Playing || state == SceneManagerState::Step;
}
} // namespace

void AudioSystem::RequestRebuild(audio::MixerDesc desc){
	if(!SystemsAreRunning(m_context)){
		RebuildMixer(desc);
		return;
	}
	std::lock_guard lock(m_mixerMutex);
	m_pendingRebuild = std::move(desc);
}

void AudioSystem::RequestLoad(std::string path){
	if(!SystemsAreRunning(m_context)){
		LoadMixer(path);
		return;
	}
	std::lock_guard lock(m_mixerMutex);
	m_pendingLoad = std::move(path);
}

void AudioSystem::ApplyMixerVolumesNow(){
	std::lock_guard lock(m_mixerMutex);
	if(m_backend) audio::ApplyMixerVolumes(m_mixer, *m_backend);
}

bool AudioSystem::SetGroupVolume(std::string_view group, float volume){
	std::lock_guard lock(m_mixerMutex);
	const int index = m_mixer.Find(group);
	if(index < 0) return false;
	m_mixer.SetVolume(index, volume);
	return true;
}

bool AudioSystem::GetGroupVolume(std::string_view group, float& volume) const{
	std::lock_guard lock(m_mixerMutex);
	const int index = m_mixer.Find(group);
	if(index < 0) return false;
	volume = m_mixer.At(static_cast<size_t>(index)).volume;
	return true;
}

bool AudioSystem::SetGroupMute(std::string_view group, bool mute){
	std::lock_guard lock(m_mixerMutex);
	const int index = m_mixer.Find(group);
	if(index < 0) return false;
	m_mixer.SetMute(index, mute);
	return true;
}

bool AudioSystem::SetGroupSolo(std::string_view group, bool solo){
	std::lock_guard lock(m_mixerMutex);
	const int index = m_mixer.Find(group);
	if(index < 0) return false;
	m_mixer.SetSolo(index, solo);
	return true;
}

std::vector<std::string> AudioSystem::GroupNames() const{
	std::lock_guard lock(m_mixerMutex);
	std::vector<std::string> names;
	for(const audio::MixerGraph::Group& group : m_mixer.Groups()) names.push_back(group.name);
	return names;
}

void AudioSystem::InstallScriptAPI(SceneContext* context){
	if(!context) return;
	context->scriptAudio = ScriptAudioAPI{
		context,
		&ScriptAudioPlay,
		&ScriptAudioStop,
		&ScriptAudioIsPlaying,
		&ScriptAudioSetVolume,
		&ScriptAudioSetPitch,
		&ScriptAudioSetGroupVolume,
		&ScriptAudioGetGroupVolume,
		&ScriptAudioSetGroupMute
	};
}
