// =======================================================================
//
// AudioMixerPanel.cpp
//
// =======================================================================
#include "AudioMixerPanel.h"

#include <algorithm>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Audio/audioSystem.h"

namespace {

const ImVec4 kWarningColor(1.0f, 0.75f, 0.3f, 1.0f);
const ImVec4 kErrorColor(1.0f, 0.4f, 0.4f, 1.0f);
const ImVec4 kOkColor(0.5f, 0.9f, 0.5f, 1.0f);

} // namespace

void AudioMixerPanel::Initialize(EditorService* editor){
	m_editor = editor;
}

AudioSystem* AudioMixerPanel::FindSystem() const{
	if(!m_editor || !m_editor->sceneManager) return nullptr;
	SystemRegistry* registry = m_editor->sceneManager->GetSystemRegistry();
	return registry ? registry->GetSystem<AudioSystem>() : nullptr;
}

void AudioMixerPanel::Draw(const EditorDrawContext){
	MenuBar* menu = m_editor ? m_editor->GetUI<MenuBar>() : nullptr;
	if(!menu || !menu->showAudioMixer) return;

	ImGui::SetNextWindowSize(ImVec2(520.0f, 420.0f), ImGuiCond_FirstUseEver);
	if(!ImGui::Begin("Audio Mixer", &menu->showAudioMixer)){
		ImGui::End();
		return;
	}

	AudioSystem* system = FindSystem();
	if(!system){
		ImGui::TextColored(kWarningColor, "AudioSystem is not available.");
		ImGui::End();
		return;
	}

	std::optional<audio::MixerDesc> rebuild;
	bool volumesChanged = false;
	{
		std::lock_guard lock(system->MixerMutex());
		audio::MixerGraph& mixer = system->Mixer();

		ImGui::Text("%s", system->MixerPath().c_str());
		ImGui::SameLine();
		ImGui::TextDisabled("(backend: %s)", system->MixerBackendName());
		if(!system->MixerWarnings().empty()){
			ImGui::TextColored(kWarningColor, "%s", system->MixerWarnings().c_str());
		}
		ImGui::Separator();

		if(ImGui::BeginTable("##MixerGroups", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)){
			ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableSetupColumn("Volume (dB)", ImGuiTableColumnFlags_WidthStretch, 1.6f);
			ImGui::TableSetupColumn("M", ImGuiTableColumnFlags_WidthFixed, 24.0f);
			ImGui::TableSetupColumn("S", ImGuiTableColumnFlags_WidthFixed, 24.0f);
			ImGui::TableSetupColumn("Output", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 24.0f);
			ImGui::TableHeadersRow();

			int removeGroup = -1;
			// 親 → 子の順で、深さだけ字下げして描く。
			std::function<void(int)> drawGroup = [&](int index){
				const audio::MixerGraph::Group& group = mixer.At(static_cast<size_t>(index));
				ImGui::PushID(index);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				ImGui::Indent(12.0f * static_cast<float>(mixer.Depth(index)));
				ImGui::TextUnformatted(group.name.c_str());
				ImGui::Unindent(12.0f * static_cast<float>(mixer.Depth(index)));

				ImGui::TableSetColumnIndex(1);
				float decibels = audio::LinearToDecibels(group.volume);
				ImGui::SetNextItemWidth(-FLT_MIN);
				if(ImGui::SliderFloat("##Volume", &decibels, -60.0f, 6.0f, "%.1f dB")){
					mixer.SetVolume(index, decibels <= -59.9f ? 0.0f : audio::DecibelsToLinear(decibels));
					volumesChanged = true;
				}
				if(ImGui::IsItemHovered()) ImGui::SetTooltip("linear %.3f (double-click to type)", group.volume);

				ImGui::TableSetColumnIndex(2);
				bool mute = group.mute;
				if(ImGui::Checkbox("##Mute", &mute)){ mixer.SetMute(index, mute); volumesChanged = true; }
				ImGui::TableSetColumnIndex(3);
				bool solo = group.solo;
				if(ImGui::Checkbox("##Solo", &solo)){ mixer.SetSolo(index, solo); volumesChanged = true; }

				ImGui::TableSetColumnIndex(4);
				const float output = mixer.EffectiveVolume(index);
				char overlay[48];
				snprintf(overlay, sizeof(overlay), "%.0f%%%s  %u", output * 100.0f, group.duck < 0.999f ? " duck" : "",
					mixer.SubtreeActiveVoices(index));
				ImGui::ProgressBar((std::min)(output, 1.0f), ImVec2(-FLT_MIN, 0.0f), overlay);

				ImGui::TableSetColumnIndex(5);
				if(index != 0 && ImGui::SmallButton("x")) removeGroup = index;
				ImGui::PopID();

				for(size_t child = 0; child < mixer.Count(); ++child){
					if(mixer.At(child).parent == index) drawGroup(static_cast<int>(child));
				}
			};
			drawGroup(0);
			ImGui::EndTable();

			if(removeGroup > 0){
				audio::MixerDesc desc = mixer.ToDesc();
				const std::string removed = mixer.At(static_cast<size_t>(removeGroup)).name;
				const std::string parent = mixer.At(static_cast<size_t>(mixer.At(static_cast<size_t>(removeGroup)).parent)).name;
				desc.groups.erase(std::remove_if(desc.groups.begin(), desc.groups.end(),
					[&](const audio::MixerGroupDesc& group){ return group.name == removed; }), desc.groups.end());
				for(audio::MixerGroupDesc& group : desc.groups) if(group.parent == removed) group.parent = parent;
				desc.ducking.erase(std::remove_if(desc.ducking.begin(), desc.ducking.end(),
					[&](const audio::DuckRule& rule){ return rule.target == removed || rule.trigger == removed; }), desc.ducking.end());
				rebuild = desc;
			}
		}
		ImGui::TextDisabled("Output = volume chain to the device. The number is the voices playing in the group and its children.");

		// ---- Group の追加 ----
		ImGui::Separator();
		ImGui::SetNextItemWidth(160.0f);
		ImGui::InputTextWithHint("##NewGroup", "new group", m_newGroup, sizeof(m_newGroup));
		ImGui::SameLine();
		m_newParent = std::clamp(m_newParent, 0, static_cast<int>(mixer.Count()) - 1);
		ImGui::SetNextItemWidth(120.0f);
		if(ImGui::BeginCombo("##NewParent", mixer.At(static_cast<size_t>(m_newParent)).name.c_str())){
			for(size_t i = 0; i < mixer.Count(); ++i){
				if(ImGui::Selectable(mixer.At(i).name.c_str(), static_cast<int>(i) == m_newParent)) m_newParent = static_cast<int>(i);
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if(ImGui::Button("Add Group") && m_newGroup[0] != '\0'){
			if(mixer.Find(m_newGroup) >= 0){
				m_status = std::string("group '") + m_newGroup + "' already exists";
				m_statusIsError = true;
			} else{
				audio::MixerDesc desc = rebuild ? *rebuild : mixer.ToDesc();
				desc.groups.push_back({ m_newGroup, mixer.At(static_cast<size_t>(m_newParent)).name, 1.0f, false, false });
				rebuild = desc;
				m_newGroup[0] = '\0';
			}
		}

		// ---- Ducking ----
		if(ImGui::CollapsingHeader("Ducking", ImGuiTreeNodeFlags_DefaultOpen)){
			audio::MixerDesc desc = rebuild ? *rebuild : mixer.ToDesc();
			bool duckingChanged = false;
			int removeRule = -1;
			auto groupCombo = [&](const char* id, std::string& value){
				ImGui::SetNextItemWidth(90.0f);
				if(ImGui::BeginCombo(id, value.c_str())){
					for(size_t i = 0; i < mixer.Count(); ++i){
						if(ImGui::Selectable(mixer.At(i).name.c_str(), mixer.At(i).name == value)){
							value = mixer.At(i).name;
							duckingChanged = true;
						}
					}
					ImGui::EndCombo();
				}
			};
			for(size_t i = 0; i < desc.ducking.size(); ++i){
				audio::DuckRule& rule = desc.ducking[i];
				ImGui::PushID(static_cast<int>(i));
				groupCombo("##Target", rule.target);
				ImGui::SameLine();
				ImGui::TextUnformatted("ducks while");
				ImGui::SameLine();
				groupCombo("##Trigger", rule.trigger);
				ImGui::SameLine();
				ImGui::SetNextItemWidth(70.0f);
				duckingChanged |= ImGui::DragFloat("##Duck", &rule.duckVolume, 0.01f, 0.0f, 1.0f, "x%.2f");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(60.0f);
				duckingChanged |= ImGui::DragFloat("##Attack", &rule.attack, 0.01f, 0.0f, 5.0f, "a %.2fs");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(60.0f);
				duckingChanged |= ImGui::DragFloat("##Release", &rule.release, 0.01f, 0.0f, 10.0f, "r %.2fs");
				ImGui::SameLine();
				if(ImGui::SmallButton("x")) removeRule = static_cast<int>(i);
				if(i < mixer.Ducks().size()){
					ImGui::SameLine();
					ImGui::TextDisabled("%.2f", mixer.Ducks()[i].envelope);
				}
				ImGui::PopID();
			}
			if(removeRule >= 0){
				desc.ducking.erase(desc.ducking.begin() + removeRule);
				duckingChanged = true;
			}
			if(ImGui::SmallButton("Add Ducking") && mixer.Count() >= 2){
				const std::string target = mixer.Find("BGM") >= 0 ? "BGM" : mixer.At(1).name;
				std::string trigger = mixer.Find("Voice") >= 0 ? "Voice" : (mixer.Find("SE") >= 0 ? "SE" : mixer.At(0).name);
				if(trigger == target) trigger = mixer.At(0).name;
				desc.ducking.push_back({ target, trigger, 0.35f, 0.08f, 0.6f });
				duckingChanged = true;
			}
			// Ducking は Group の木を変えないので、Source を止めずにその場で差し替える。
			if(duckingChanged){
				if(rebuild) rebuild->ducking = desc.ducking;
				else mixer.SetDuckRules(desc.ducking);
			}
		}
	}

	if(volumesChanged) system->ApplyMixerVolumesNow();
	if(rebuild){
		system->RequestRebuild(*rebuild);
		m_status = "mixer rebuilt (playing sources were stopped)";
		m_statusIsError = false;
	}

	ImGui::Separator();
	if(ImGui::Button("Save")){
		std::string error;
		if(system->SaveMixer({}, &error)){ m_status = "saved " + system->MixerPath(); m_statusIsError = false; }
		else{ m_status = error; m_statusIsError = true; }
	}
	ImGui::SameLine();
	if(ImGui::Button("Reload")){
		system->RequestLoad(system->MixerPath());
		m_status = "reloaded " + system->MixerPath();
		m_statusIsError = false;
	}
	if(!m_status.empty()){
		ImGui::SameLine();
		ImGui::TextColored(m_statusIsError ? kErrorColor : kOkColor, "%s", m_status.c_str());
	}

	ImGui::End();
}
