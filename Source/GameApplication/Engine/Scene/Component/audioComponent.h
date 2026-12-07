// =======================================================================
//
// audioComponent.h
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <xaudio2.h>

#include "Interface/IComponent.h"

#include "Service/Audio/audioContext.h"
#include "Service/Audio/AudioMath.h"
#include "Service/Audio/AudioStreamVoice.h"
#include "Project/ProjectAssetPaths.h"
#include "Resources/Data/AudioData.h"
#include "scene.h"
#include "sceneManager.h"
#include "Resources/resourceService.h"

class AudioContext;

// Inspector から Mixer Group の名前一覧を引く (実装は AudioSystem.cpp)。
namespace AudioInspectorBridge {
std::vector<std::string> GroupNames(SceneContext* context);
}

// オーディオの再生を管理するコンポーネント (Audio Source)
// XAudio2 の IXAudio2SourceVoice を通じて音声の再生・停止・音量・Pitch制御を行う
// AudioSystem が PlayOnStart と再生終了状態、3D 定位 (X3DAudio)、Mixer Group の音量を管理する
//
// ISSUE-061:
//   Group        出力先の Mixer Group (.audiomixer。既定 SE)。
//   Stream       true なら WAV を Chunk ごとに読みながら再生する (長い BGM 向け。AudioData は読まない)。
//   SpatialBlend 0 = 2D (従来どおり)、1 = 3D。間は補間。
//   距離減衰 (Min/Max Distance, Rolloff, Custom Curve)、Doppler、Spread、Cone。
class AudioComponent: public IComponent {
public:
	std::shared_ptr<AudioData> m_AudioData;
	std::string FilePath;

	bool Loop = false;
	float Volume = 1.0f;
	float Pitch = 1.0f;
	bool PlayOnStart = false;
	bool Playing = false;
	bool isInitialized = false;

	// ---- Mixer / Streaming (ISSUE-061) ----
	std::string Group = "SE";
	bool Stream = false;

	// ---- Spatial (ISSUE-061) ----
	float SpatialBlend = 0.0f;
	float MinDistance = 1.0f;
	float MaxDistance = 50.0f;
	audio::Rolloff Rolloff = audio::Rolloff::Logarithmic;
	std::vector<audio::CurvePoint> CustomCurve{ { 0.0f, 1.0f }, { 0.2f, 0.6f }, { 1.0f, 0.0f } };
	float DopplerLevel = 1.0f;
	float Spread = 0.0f;
	float ConeInnerAngle = 360.0f;
	float ConeOuterAngle = 360.0f;
	float ConeOuterVolume = 1.0f;

	IXAudio2SourceVoice* m_SourceVoice = nullptr;

	// ---- Runtime (AudioSystem が使う。保存しない) ----
	std::shared_ptr<AudioStreamVoice> m_Stream;
	IXAudio2Voice* m_OutputVoice = nullptr;    // Play 時の送り先 (Group の Bus)
	uint32_t m_SourceChannels = 0;
	uint32_t m_OutputChannels = 0;
	float m_MaxFrequencyRatio = XAUDIO2_DEFAULT_FREQ_RATIO;
	std::vector<float> m_FlatMatrix;           // 2D の出力行列 (Play 直後の既定値)
	bool m_SpatialApplied = false;
	audio::Vec3 m_LastPosition{};
	bool m_HasLastPosition = false;
	audio::SpatialResult m_LastSpatial{};       // Inspector 表示用

	AudioComponent() = default;

	~AudioComponent(){
		Stop();
	}

	audio::SpatialSettings GetSpatialSettings() const{
		audio::SpatialSettings settings;
		settings.spatialBlend = SpatialBlend;
		settings.attenuation.minDistance = MinDistance;
		settings.attenuation.maxDistance = MaxDistance;
		settings.attenuation.rolloff = Rolloff;
		settings.attenuation.curve = CustomCurve;
		settings.dopplerLevel = DopplerLevel;
		settings.spread = Spread;
		settings.coneInnerAngle = ConeInnerAngle;
		settings.coneOuterAngle = ConeOuterAngle;
		settings.coneOuterGain = ConeOuterVolume;
		return settings;
	}

	bool Play(AudioContext* audioContext){
		if(!audioContext) return false;

		Stop();

		// Doppler で上がる分の余裕 (3D の時だけ。2D は従来どおり既定値)。
		m_MaxFrequencyRatio = SpatialBlend > 0.0f ? 4.0f : XAUDIO2_DEFAULT_FREQ_RATIO;

		if(Stream){
			if(FilePath.empty()) return false;
			auto stream = std::make_shared<AudioStreamVoice>();
			if(!stream->Open(audioContext, project::ResolveAssetFsPath(FilePath), Group, Loop, m_MaxFrequencyRatio)){
				return false;
			}
			m_Stream = stream;
			m_SourceVoice = stream->Voice();
			m_SourceChannels = stream->Info().channels;
		} else{
			if(!m_AudioData || !m_AudioData->m_SoundData) return false;

			m_SourceVoice = audioContext->CreateSourceVoice(&m_AudioData->m_Format, Group, nullptr, m_MaxFrequencyRatio);
			if(!m_SourceVoice) return false;

			XAUDIO2_BUFFER buffer = {};
			buffer.AudioBytes = m_AudioData->m_Length;
			buffer.pAudioData = m_AudioData->m_SoundData;
			buffer.PlayBegin = 0;
			buffer.PlayLength = m_AudioData->m_PlayLength;
			buffer.Flags = XAUDIO2_END_OF_STREAM;

			if(Loop){
				buffer.LoopBegin = 0;
				buffer.LoopLength = m_AudioData->m_PlayLength;
				buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
			}

			HRESULT hr = m_SourceVoice->SubmitSourceBuffer(&buffer);
			if(FAILED(hr)){
				m_SourceVoice->DestroyVoice();
				m_SourceVoice = nullptr;
				return false;
			}
			m_SourceChannels = m_AudioData->m_Format.nChannels;
		}

		m_OutputVoice = audioContext->GetGroupVoice(Group);
		m_OutputChannels = audioContext->GetOutputChannels();
		m_FlatMatrix.assign(static_cast<size_t>(m_SourceChannels) * m_OutputChannels, 0.0f);
		if(m_OutputVoice && !m_FlatMatrix.empty()){
			m_SourceVoice->GetOutputMatrix(m_OutputVoice, m_SourceChannels, m_OutputChannels, m_FlatMatrix.data());
		}
		m_SpatialApplied = false;
		m_HasLastPosition = false;

		m_SourceVoice->SetVolume((std::max)(0.0f, Volume));
		m_SourceVoice->SetFrequencyRatio(ClampPitch(Pitch));
		HRESULT hr = m_SourceVoice->Start();
		if(FAILED(hr)){
			Stop();
			return false;
		}

		Playing = true;
		return true;
	}

	// One-shot終了後のSourceVoiceを回収し、固定Voice Poolから再利用可能にする。
	// Streaming の時は空いた Buffer に次の Chunk を読む (AudioSystem が毎 Frame 呼ぶ)。
	void RefreshPlaybackState(){
		if(!Playing || !m_SourceVoice) return;

		if(m_Stream){
			m_Stream->Pump();
			if(m_Stream->Failed() || m_Stream->Finished()){
				Stop();
			}
			return;
		}

		XAUDIO2_VOICE_STATE state{};
		m_SourceVoice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		if(!Loop && state.BuffersQueued == 0){
			Stop();
		}
	}

	void SetPitch(float pitch){
		Pitch = ClampPitch(pitch);
		if(m_SourceVoice){
			m_SourceVoice->SetFrequencyRatio(Pitch);
		}
	}

	void SetVolume(float volume){
		Volume = (std::max)(0.0f, volume);
		if(m_SourceVoice){
			m_SourceVoice->SetVolume(Volume);
		}
	}

	void Stop(){
		if(m_Stream){
			m_Stream->Close();   // Voice もここで破棄する
			m_Stream.reset();
			m_SourceVoice = nullptr;
		}
		if(m_SourceVoice){
			m_SourceVoice->Stop();
			m_SourceVoice->FlushSourceBuffers();
			m_SourceVoice->DestroyVoice();
			m_SourceVoice = nullptr;
		}
		m_OutputVoice = nullptr;
		m_SpatialApplied = false;
		Playing = false;
	}

	void Reset(){
		Stop();
		isInitialized = false;
		m_AudioData.reset();
	}

	YAML::Node encode() override{
		YAML::Node node;
		node["FilePath"] = FilePath;
		node["Loop"] = Loop;
		node["Volume"] = Volume;
		node["Pitch"] = Pitch;
		node["PlayOnStart"] = PlayOnStart;
		node["Group"] = Group;
		node["Stream"] = Stream;
		node["SpatialBlend"] = SpatialBlend;
		node["MinDistance"] = MinDistance;
		node["MaxDistance"] = MaxDistance;
		node["Rolloff"] = std::string(audio::RolloffName(Rolloff));
		YAML::Node curve(YAML::NodeType::Sequence);
		for(const audio::CurvePoint& point : CustomCurve){
			YAML::Node key(YAML::NodeType::Sequence);
			key.SetStyle(YAML::EmitterStyle::Flow);
			key.push_back(point.distance);
			key.push_back(point.gain);
			curve.push_back(key);
		}
		node["CustomCurve"] = curve;
		node["DopplerLevel"] = DopplerLevel;
		node["Spread"] = Spread;
		node["ConeInnerAngle"] = ConeInnerAngle;
		node["ConeOuterAngle"] = ConeOuterAngle;
		node["ConeOuterVolume"] = ConeOuterVolume;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override{
		(void)context;
		if(!node.IsMap()) return false;
		if(node["FilePath"]) FilePath = node["FilePath"].as<std::string>();
		if(node["Loop"]) Loop = node["Loop"].as<bool>();
		if(node["Volume"]) Volume = node["Volume"].as<float>();
		if(node["Pitch"]) Pitch = ClampPitch(node["Pitch"].as<float>());
		if(node["PlayOnStart"]) PlayOnStart = node["PlayOnStart"].as<bool>();
		if(node["Group"]) Group = node["Group"].as<std::string>();
		if(node["Stream"]) Stream = node["Stream"].as<bool>();
		if(node["SpatialBlend"]) SpatialBlend = std::clamp(node["SpatialBlend"].as<float>(), 0.0f, 1.0f);
		if(node["MinDistance"]) MinDistance = (std::max)(0.01f, node["MinDistance"].as<float>());
		if(node["MaxDistance"]) MaxDistance = (std::max)(MinDistance + 0.01f, node["MaxDistance"].as<float>());
		if(node["Rolloff"]) Rolloff = audio::RolloffFromName(node["Rolloff"].as<std::string>().c_str());
		if(const YAML::Node curve = node["CustomCurve"]; curve && curve.IsSequence()){
			CustomCurve.clear();
			for(const YAML::Node& key : curve){
				if(key.IsSequence() && key.size() >= 2){
					CustomCurve.push_back({ std::clamp(key[0].as<float>(), 0.0f, 1.0f), std::clamp(key[1].as<float>(), 0.0f, 1.0f) });
				}
			}
		}
		if(node["DopplerLevel"]) DopplerLevel = (std::max)(0.0f, node["DopplerLevel"].as<float>());
		if(node["Spread"]) Spread = std::clamp(node["Spread"].as<float>(), 0.0f, 360.0f);
		if(node["ConeInnerAngle"]) ConeInnerAngle = std::clamp(node["ConeInnerAngle"].as<float>(), 0.0f, 360.0f);
		if(node["ConeOuterAngle"]) ConeOuterAngle = std::clamp(node["ConeOuterAngle"].as<float>(), 0.0f, 360.0f);
		if(node["ConeOuterVolume"]) ConeOuterVolume = std::clamp(node["ConeOuterVolume"].as<float>(), 0.0f, 1.0f);
		return true;
	}

	void inspector(SceneContext* context) override{
		ImGui::PushID(this);

		char filepathBuffer[256] = "";
		strncpy_s(filepathBuffer, sizeof(filepathBuffer), FilePath.c_str(), _TRUNCATE);

		ImGui::BeginGroup();
		ImGui::Text("Audio");
		ImGui::SameLine(100);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 24.0f);
		if(ImGui::InputText("##AudioInput", filepathBuffer, sizeof(filepathBuffer))){
			Reset();
			FilePath = std::string(filepathBuffer);
		}
		ImGui::PopItemWidth();

		ImGui::SameLine();
		if(ImGui::SmallButton("x")){
			Reset();
			FilePath.clear();
		}
		ImGui::EndGroup();

		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
				Reset();
				FilePath = (const char*)payload->Data;
			}
			ImGui::EndDragDropTarget();
		}

		if(ImGui::UndoCheckbox("Loop", &Loop)){
			Reset();
		}
		ImGui::SameLine();
		if(ImGui::UndoCheckbox("Play On Start", &PlayOnStart)){
			Reset();
		}
		ImGui::SameLine();
		if(ImGui::UndoCheckbox("Stream", &Stream)){
			Reset();
		}
		if(ImGui::IsItemHovered()){
			ImGui::SetTooltip("Read the WAV in chunks while playing (long BGM). The clip is not loaded into memory.");
		}

		// Mixer Group
		ImGui::AlignTextToFramePadding();
		ImGui::Text("Group");
		ImGui::SameLine(100);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
		const std::vector<std::string> groups = AudioInspectorBridge::GroupNames(context);
		if(ImGui::BeginCombo("##AudioGroup", Group.c_str())){
			for(const std::string& name : groups){
				const bool selected = name == Group;
				if(ImGui::Selectable(name.c_str(), selected) && !selected){
					const std::string previous = Group;
					ImGui::RecordStringChange(&Group, previous, name, "Audio Group");
					Group = name;
					if(Playing) Stop();
				}
				if(selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		ImGui::PopItemWidth();

		ImGui::AlignTextToFramePadding();
		ImGui::Text("Volume");
		ImGui::SameLine(100);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
		if(ImGui::UndoSliderFloat("##VolumeSlider", &Volume, 0.0f, 1.0f)){
			if(m_SourceVoice){
				m_SourceVoice->SetVolume(Volume);
			}
		}
		ImGui::PopItemWidth();

		ImGui::AlignTextToFramePadding();
		ImGui::Text("Pitch");
		ImGui::SameLine(100);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
		float editedPitch = Pitch;
		if(ImGui::UndoSliderFloat("##PitchSlider", &editedPitch, 0.5f, 2.0f)){
			SetPitch(editedPitch);
		}
		ImGui::PopItemWidth();

		if(ImGui::CollapsingHeader("3D Sound", ImGuiTreeNodeFlags_DefaultOpen)){
			ImGui::UndoSliderFloat("Spatial Blend (2D-3D)", &SpatialBlend, 0.0f, 1.0f, "%.2f");
			ImGui::BeginDisabled(SpatialBlend <= 0.0f);
			if(ImGui::UndoDragFloat("Min Distance", &MinDistance, 0.05f, 0.01f, 10000.0f, "%.2f")){
				MinDistance = (std::max)(0.01f, MinDistance);
				MaxDistance = (std::max)(MaxDistance, MinDistance + 0.01f);
			}
			if(ImGui::UndoDragFloat("Max Distance", &MaxDistance, 0.1f, 0.02f, 100000.0f, "%.2f")){
				MaxDistance = (std::max)(MaxDistance, MinDistance + 0.01f);
			}
			int rolloff = static_cast<int>(Rolloff);
			const char* rolloffNames[] = { "Linear", "Logarithmic", "Custom" };
			if(ImGui::Combo("Rolloff", &rolloff, rolloffNames, 3)){
				Rolloff = static_cast<audio::Rolloff>(std::clamp(rolloff, 0, 2));
			}
			if(Rolloff == audio::Rolloff::Custom){
				ImGui::TextDisabled("Custom curve (distance / max distance, volume)");
				int removeIndex = -1;
				for(size_t i = 0; i < CustomCurve.size(); ++i){
					ImGui::PushID(static_cast<int>(i));
					float key[2] = { CustomCurve[i].distance, CustomCurve[i].gain };
					ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 28.0f);
					if(ImGui::UndoDragFloat2("##Key", key, 0.01f, 0.0f, 1.0f, "%.2f")){
						CustomCurve[i] = { std::clamp(key[0], 0.0f, 1.0f), std::clamp(key[1], 0.0f, 1.0f) };
					}
					ImGui::PopItemWidth();
					ImGui::SameLine();
					if(ImGui::SmallButton("-") && CustomCurve.size() > 1) removeIndex = static_cast<int>(i);
					ImGui::PopID();
				}
				if(removeIndex >= 0) CustomCurve.erase(CustomCurve.begin() + removeIndex);
				if(ImGui::SmallButton("Add Key")){
					const float last = CustomCurve.empty() ? 0.0f : CustomCurve.back().distance;
					CustomCurve.push_back({ (std::min)(1.0f, last + 0.1f), 0.0f });
				}
			}
			// 減衰の形 (0 .. Max Distance)。
			const std::vector<audio::CurvePoint> samples = audio::SampleAttenuationCurve(GetSpatialSettings().attenuation, 48);
			float plot[48] = {};
			for(size_t i = 0; i < samples.size() && i < 48; ++i) plot[i] = samples[i].gain;
			ImGui::PlotLines("##Attenuation", plot, 48, 0, "attenuation", 0.0f, 1.0f, ImVec2(ImGui::GetContentRegionAvail().x, 48.0f));

			ImGui::UndoDragFloat("Doppler Level", &DopplerLevel, 0.01f, 0.0f, 5.0f, "%.2f");
			ImGui::UndoSliderFloat("Spread", &Spread, 0.0f, 360.0f, "%.0f deg");
			if(ImGui::UndoSliderFloat("Cone Inner Angle", &ConeInnerAngle, 0.0f, 360.0f, "%.0f deg")){
				ConeOuterAngle = (std::max)(ConeOuterAngle, ConeInnerAngle);
			}
			if(ImGui::UndoSliderFloat("Cone Outer Angle", &ConeOuterAngle, 0.0f, 360.0f, "%.0f deg")){
				ConeInnerAngle = (std::min)(ConeInnerAngle, ConeOuterAngle);
			}
			ImGui::UndoSliderFloat("Cone Outer Volume", &ConeOuterVolume, 0.0f, 1.0f, "%.2f");
			ImGui::EndDisabled();
			if(Playing && SpatialBlend > 0.0f){
				ImGui::TextDisabled("distance %.2f  attenuation %.2f  cone %.2f  pan %+.2f  doppler %.3f",
					m_LastSpatial.distance, m_LastSpatial.attenuation, m_LastSpatial.cone, m_LastSpatial.pan, m_LastSpatial.dopplerRatio);
			}
		}

		ImGui::PopID();
	}

private:
	static float ClampPitch(float pitch){
		return std::clamp(pitch, 0.5f, 2.0f);
	}
};

// ISSUE-061 の呼び名 (Scene の YAML は従来どおり AudioComponent)。
using AudioSourceComponent = AudioComponent;

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<AudioComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Audio";
	desc.description = "XAudio2 sound source (2D or 3D).";
	desc.Add({
		sc::AssetRef("FilePath", "audio", "Sound file (.wav / streamed)."),
		sc::Bool("Loop"),
		sc::Float("Volume").Min(0),
		sc::Float("Pitch", "Frequency ratio."),
		sc::Bool("PlayOnStart"),
		sc::String("Group", "Mixer group (bus) name, e.g. SE / BGM."),
		sc::Bool("Stream", "Stream from disk instead of loading into memory."),
		sc::Float("SpatialBlend", "0 = 2D, 1 = fully 3D.").Range(0, 1),
		sc::Float("MinDistance").Min(0.01).Units("m"),
		sc::Float("MaxDistance").Units("m"),
		sc::NameEnum("Rolloff", { "Logarithmic", "Linear", "Custom" }, "Distance attenuation curve."),
		sc::Array("CustomCurve", sc::FloatArray({}, 2), "Custom rolloff keys [distance01, gain] (Rolloff Custom)."),
		sc::Float("DopplerLevel").Min(0),
		sc::Float("Spread").Range(0, 360).Units("deg"),
		sc::Float("ConeInnerAngle").Range(0, 360).Units("deg"),
		sc::Float("ConeOuterAngle").Range(0, 360).Units("deg"),
		sc::Float("ConeOuterVolume").Range(0, 1),
	});
}
