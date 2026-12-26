// =======================================================================
//
// SequenceInspector.cpp
//
// SequenceComponent (タイムライン) の編集画面。
//
//   目盛りをドラッグ : その時刻の姿を画面に出す (下見)。保存や再生には残らない
//   ひし形をドラッグ : Key の時刻を動かす
//   Record           : 下見の時刻に、対象の今の姿を Key として記録する
//   Curves           : 選んだ Track を、値の曲線として編集する画面を開く (SequenceCurveEditor)
//
// Track と Key は増減するので、値ごとの Undo (ポインタを持つ) は使わず、部品全体の YAML を 1 つの操作として積む。
//
// =======================================================================
#include <cmath>
#include <cstdio>
#include <string>
#include <typeindex>

#include "Backends/ImGuiFunc.h"
#include "SequenceCurveEditor.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/ComponentYamlChangeCommand.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/sequenceComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/System/Animation/SequenceSystem.h"

namespace {

struct EditState {
	const SequenceComponent* component = nullptr;
	Entity owner{};
	YAML::Node before;
	bool changed = false;
	bool preview = false;
	float time = 0.0f;
	int track = -1, key = -1;
};
EditState g_edit;
SequenceCurveEditor g_curves;
int g_curveTrack = -1;
SequenceProperty g_curveProperty = SequenceProperty::Position;

const char* const* ChannelNames(SequenceProperty property){
	static constexpr const char* kAxes[] = { "X", "Y", "Z" };
	static constexpr const char* kColor[] = { "R", "G", "B", "A" };
	static constexpr const char* kValue[] = { "Value" };
	switch(property){
	case SequenceProperty::LightColor: case SequenceProperty::MaterialColor: case SequenceProperty::UIColor: return kColor;
	case SequenceProperty::Position: case SequenceProperty::Rotation: case SequenceProperty::Scale: case SequenceProperty::UIPosition: return kAxes;
	default: return kValue;
	}
}

constexpr float kRowHeight = 20.0f;

template<typename Enum, size_t N>
bool EnumCombo(const char* label, Enum& value, const char* const (&names)[N], float width){
	int index = static_cast<int>(value);
	ImGui::SetNextItemWidth(width);
	if(!ImGui::Combo(label, &index, names, static_cast<int>(N))) return false;
	value = static_cast<Enum>(index);
	return true;
}

// Entity の名前。Hierarchy からドラッグして入れられる。
bool NameField(const char* label, const char* hint, std::string& value, SceneContext* context, float width){
	char buffer[128];
	std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
	ImGui::SetNextItemWidth(width);
	bool changed = ImGui::InputTextWithHint(label, hint, buffer, sizeof(buffer));
	if(changed) value = buffer;
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG_DROP"); payload && context){
			if(const NameComponent* name = context->component->GetComponent<NameComponent>(*static_cast<const Entity*>(payload->Data))){
				value = name->name;
				changed = true;
			}
		}
		ImGui::EndDragDropTarget();
	}
	return changed;
}

void SortKeys(SequenceTrack& track, int& selected){
	if(selected < 0 || selected >= static_cast<int>(track.keys.size())) selected = -1;
	while(selected > 0 && track.keys[selected].time < track.keys[selected - 1].time){ std::swap(track.keys[selected], track.keys[selected - 1]); --selected; }
	while(selected >= 0 && selected + 1 < static_cast<int>(track.keys.size()) && track.keys[selected].time > track.keys[selected + 1].time){
		std::swap(track.keys[selected], track.keys[selected + 1]);
		++selected;
	}
}

// 対象の今の姿を、time の Key にする。下見の間は、始めの姿 (base) からの差で記録する。
bool Record(SceneContext* context, Entity owner, SequenceTrack& track, float time, int& selected){
	const Entity target = sequence::FindTarget(context, owner, track.target);
	sequence::Value value;
	if(!sequence::ReadProperty(context, target, track.property, value)) return false;
	if(track.relative){
		sequence::preview::End();
		sequence::Value base;
		sequence::ReadProperty(context, target, track.property, base);
		for(size_t i = 0; i < value.size(); ++i){
			if(sequence::IsAdditive(track.property)) value[i] -= base[i];
			else value[i] = std::fabs(base[i]) > 1.0e-6f ? value[i] / base[i] : 1.0f;
		}
	}
	for(int i = 0; i < static_cast<int>(track.keys.size()); ++i){
		if(std::fabs(track.keys[i].time - time) > 0.005f) continue;
		track.keys[i].value = value;
		selected = i;
		return true;
	}
	sequence::Key key;
	key.time = time;
	key.value = value;
	if(!track.keys.empty()) key.ease = track.keys.back().ease;
	track.keys.push_back(key);
	selected = static_cast<int>(track.keys.size()) - 1;
	SortKeys(track, selected);
	return true;
}

std::string TrackLabel(const SequenceTrack& track){
	return (track.target.empty() ? std::string("(self)") : track.target) + "  " + sequence::kPropertyNames[static_cast<int>(track.property)];
}

// 目盛り、行、Key。操作したら true。
bool DrawTimeline(SequenceComponent& sequence, float shownTime, bool playing){
	bool changed = false;
	const float width = (std::max)(ImGui::GetContentRegionAvail().x, 120.0f);
	const float labelWidth = (std::min)(width * 0.4f, 160.0f), left = 8.0f, area = width - labelWidth - left * 2.0f;
	const float length = (std::max)(sequence.Length(), 0.5f) * 1.1f;
	const int rows = static_cast<int>(sequence.tracks.size()) + 2;   // 目盛り + Track + Event
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size(width, rows * kRowHeight);
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
	const ImU32 accent = ImGui::GetColorU32(ImGuiCol_CheckMark), line = ImGui::GetColorU32(ImGuiCol_Border);
	const auto x = [&](float time){ return origin.x + labelWidth + left + area * time / length; };
	const auto timeAt = [&](float mouseX){ return std::round((std::clamp)((mouseX - origin.x - labelWidth - left) / area, 0.0f, 1.0f) * length * 100.0f) / 100.0f; };
	draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);

	// 目盛りの間隔: 40 px 以上あくように 0.1 / 0.2 / 0.5 / 1 / 2 / 5 ... から選ぶ。
	float step = 0.1f;
	for(int i = 0; step * area / length < 40.0f && i < 24; ++i) step *= i % 3 == 1 ? 2.5f : 2.0f;
	for(int i = 0; i * step <= length; ++i){
		const float tickX = x(i * step);
		draw->AddLine(ImVec2(tickX, origin.y + kRowHeight * 0.6f), ImVec2(tickX, origin.y + size.y), line);
		char label[16];
		std::snprintf(label, sizeof(label), "%g", i * step);
		draw->AddText(ImVec2(tickX + 3.0f, origin.y + 1.0f), dim, label);
	}

	ImGui::SetCursorScreenPos(ImVec2(origin.x + labelWidth, origin.y));
	ImGui::InvisibleButton("##Ruler", ImVec2(width - labelWidth, kRowHeight));
	if(ImGui::IsItemActive() && !playing && ImGui::IsMousePosValid()){
		g_edit.time = timeAt(ImGui::GetIO().MousePos.x);
		g_edit.preview = true;
	}

	const auto diamond = [&](float time, float centerY, bool selected){
		const float r = selected ? 6.5f : 5.0f;
		draw->AddQuadFilled(ImVec2(x(time), centerY - r), ImVec2(x(time) + r, centerY), ImVec2(x(time), centerY + r), ImVec2(x(time) - r, centerY), selected ? accent : text);
	};
	const auto handle = [&](const char* id, float time, float centerY){
		ImGui::SetCursorScreenPos(ImVec2(x(time) - 6.0f, centerY - kRowHeight * 0.5f));
		return ImGui::InvisibleButton(id, ImVec2(12.0f, kRowHeight));
	};
	for(int row = 0; row < static_cast<int>(sequence.tracks.size()); ++row){
		SequenceTrack& track = sequence.tracks[row];
		const float top = origin.y + kRowHeight * (row + 1), centerY = top + kRowHeight * 0.5f;
		ImGui::PushID(row);
		ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
		if(ImGui::InvisibleButton("##Row", ImVec2(labelWidth, kRowHeight))){ g_edit.track = row; g_edit.key = -1; }
		if(g_edit.track == row) draw->AddRectFilled(ImVec2(origin.x, top), ImVec2(origin.x + size.x, top + kRowHeight), ImGui::GetColorU32(ImGuiCol_Header, 0.5f));
		draw->PushClipRect(origin, ImVec2(origin.x + labelWidth, origin.y + size.y), true);
		draw->AddText(ImVec2(origin.x + 6.0f, top + 2.0f), text, TrackLabel(track).c_str());
		draw->PopClipRect();
		if(track.keys.size() > 1) draw->AddLine(ImVec2(x(track.keys.front().time), centerY), ImVec2(x(track.keys.back().time), centerY), dim, 2.0f);
		for(int i = 0; i < static_cast<int>(track.keys.size()); ++i){
			ImGui::PushID(i);
			handle("##Key", track.keys[i].time, centerY);
			if(ImGui::IsItemActivated()){ g_edit.track = row; g_edit.key = i; }
			if(ImGui::IsItemHovered()) ImGui::SetTooltip("%.2f s", track.keys[i].time);
			// 隣の Key は追い越さない。ID が番号なので、入れ替わると別の Key をつかむことになる。
			if(ImGui::IsItemActive() && ImGui::IsMousePosValid() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)){
				const float low = i > 0 ? track.keys[i - 1].time + 0.01f : 0.0f;
				const float high = i + 1 < static_cast<int>(track.keys.size()) ? track.keys[i + 1].time - 0.01f : length;
				const float time = low < high ? (std::clamp)(timeAt(ImGui::GetIO().MousePos.x), low, high) : track.keys[i].time;
				if(time != track.keys[i].time){ track.keys[i].time = time; changed = true; }
			}
			diamond(track.keys[i].time, centerY, g_edit.track == row && g_edit.key == i);
			ImGui::PopID();
		}
		ImGui::PopID();
	}
	const float eventY = origin.y + kRowHeight * (rows - 0.5f);
	draw->AddText(ImVec2(origin.x + 6.0f, eventY - kRowHeight * 0.5f + 2.0f), dim, "Events");
	for(int i = 0; i < static_cast<int>(sequence.events.size()); ++i){
		ImGui::PushID(1000 + i);
		SequenceEvent& event = sequence.events[i];
		handle("##Event", event.time, eventY);
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%.2f s  %s %s", event.time, sequence::kActionNames[static_cast<int>(event.action)], event.name.c_str());
		if(ImGui::IsItemActive() && ImGui::IsMousePosValid() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)){
			const float time = timeAt(ImGui::GetIO().MousePos.x);
			if(time != event.time){ event.time = time; changed = true; }
		}
		draw->AddTriangleFilled(ImVec2(x(event.time) - 5.0f, eventY - 5.0f), ImVec2(x(event.time) + 5.0f, eventY - 5.0f), ImVec2(x(event.time), eventY + 6.0f), accent);
		ImGui::PopID();
	}
	const float head = x((std::min)(shownTime, length));
	draw->AddLine(ImVec2(head, origin.y), ImVec2(head, origin.y + size.y), IM_COL32(235, 90, 80, 255), 1.5f);

	ImGui::SetCursorScreenPos(origin);
	ImGui::Dummy(size);
	return changed;
}

bool DrawTrack(SequenceComponent& sequence, SceneContext* context, Entity owner, bool canRecord){
	SequenceTrack& track = sequence.tracks[g_edit.track];
	bool changed = NameField("Target", "(self)", track.target, context, 160.0f);
	const SequenceProperty before = track.property;
	if(EnumCombo("Property", track.property, sequence::kPropertyNames, 160.0f)){
		changed = true;
		// 前の値は別の意味になるので、足し算なら 0、掛け算なら 1 にそろえる。
		if(before != track.property) for(sequence::Key& key : track.keys) key.value.fill(track.relative && !sequence::IsAdditive(track.property) ? 1.0f : 0.0f);
	}
	changed |= ImGui::Checkbox("Relative", &track.relative);
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("On: offset from (or multiple of) the value at the start.\nOff: the value itself.");

	const Entity target = sequence::FindTarget(context, owner, track.target);
	sequence::Value current;
	const bool usable = sequence::ReadProperty(context, target, track.property, current);
	if(!usable) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), target ? "The target has no such property." : "The target entity does not exist.");

	ImGui::BeginDisabled(!usable || !canRecord);
	if(ImGui::Button("Record")) changed |= Record(context, owner, track, g_edit.time, g_edit.key);
	ImGui::EndDisabled();
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Store how the target looks now as a key at %.2f s.", g_edit.time);
	ImGui::SameLine();
	if(ImGui::Button("Curves")) g_curves.open = true;
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Edit this track as curves in a separate window.");
	ImGui::SameLine();
	if(ImGui::Button("Remove Track")){
		sequence.tracks.erase(sequence.tracks.begin() + g_edit.track);
		g_edit.track = g_edit.key = -1;
		return true;
	}

	if(g_edit.key < 0 || g_edit.key >= static_cast<int>(track.keys.size())) return changed;
	ImGui::SeparatorText("Key");
	sequence::Key& key = track.keys[g_edit.key];
	ImGui::SetNextItemWidth(160.0f);
	bool moved = ImGui::DragFloat("Time", &key.time, 0.01f, 0.0f, 3600.0f, "%.2f s");
	const int count = sequence::Components(track.property);
	const bool color = count == 4 && !track.relative;
	ImGui::SetNextItemWidth(220.0f);
	const float speed = track.property == SequenceProperty::Rotation || track.property == SequenceProperty::UIPosition ? 1.0f : 0.02f;
	changed |= color ? ImGui::ColorEdit4("Value", key.value.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)
		: ImGui::DragScalarN("Value", ImGuiDataType_Float, key.value.data(), count, speed, nullptr, nullptr, "%.3f");
	sequence::Ease ease = key.ease;
	if(EnumCombo("Ease to next", ease, sequence::kEaseNames, 160.0f)){
		if(ease == sequence::Ease::Curve) sequence::MakeCurve(track.keys, g_edit.key);
		else key.ease = ease;
		changed = true;
	}
	const auto slope = [&](const char* label, sequence::Value& value){
		ImGui::SetNextItemWidth(220.0f);
		changed |= ImGui::DragScalarN(label, ImGuiDataType_Float, value.data(), count, speed, nullptr, nullptr, "%.3f /s");
	};
	if(g_edit.key > 0 && track.keys[g_edit.key - 1].ease == sequence::Ease::Curve) slope("Slope in", key.in);
	if(key.ease == sequence::Ease::Curve) slope("Slope out", key.out);
	if(ImGui::Button("Remove Key")){
		track.keys.erase(track.keys.begin() + g_edit.key);
		g_edit.key = -1;
		return true;
	}
	if(moved){
		key.time = (std::max)(key.time, 0.0f);
		SortKeys(track, g_edit.key);
	}
	return changed || moved;
}

} // namespace

void SequenceComponent::inspector(SceneContext* context){
	if(!context || !context->component) return;
	// Inspector は所有 Entity を受け取らないため、Component のアドレスから逆引きする。
	Entity owner{};
	for(const Entity entity : context->component->FindEntitiesWithComponent<SequenceComponent>()){
		if(context->component->GetComponent<SequenceComponent>(entity) == this){ owner = entity; break; }
	}
	if(g_edit.component != this || g_edit.owner != owner){
		sequence::preview::End();
		g_edit = {};
		g_edit.component = this;
		g_edit.owner = owner;
		g_curveTrack = -1;
	}
	if(g_edit.track >= static_cast<int>(tracks.size())) g_edit.track = g_edit.key = -1;
	if(!g_edit.changed) g_edit.before = encode();

	const SceneManager* scenes = context->manager ? context->manager->sceneManager : nullptr;
	const bool stopped = scenes && scenes->State == SceneManagerState::Stopped && scenes->OldState == SceneManagerState::Stopped;
	bool changed = false;

	changed |= EnumCombo("Wrap", wrap, sequence::kWrapNames, 160.0f);
	ImGui::SetNextItemWidth(160.0f);
	changed |= ImGui::DragFloat("Speed", &speed, 0.01f, 0.0f, 100.0f, "%.2f");
	ImGui::SetNextItemWidth(160.0f);
	changed |= ImGui::DragFloat("Duration", &duration, 0.05f, 0.0f, 3600.0f, duration > 0.0f ? "%.2f s" : "Automatic");
	changed |= NameField("Start when near", "(not used)", nearEntity, context, 160.0f);
	if(nearEntity.empty()) changed |= ImGui::Checkbox("Play On Start", &playOnStart);
	else{
		ImGui::SetNextItemWidth(160.0f);
		changed |= ImGui::DragFloat("Distance", &nearDistance, 0.05f, 0.0f, 1000.0f, "%.2f m");
		changed |= ImGui::Checkbox("Reverse when away", &reverseWhenAway);
	}

	ImGui::SeparatorText("Timeline");
	if(stopped){
		if(ImGui::Checkbox("Preview", &g_edit.preview) && !g_edit.preview) sequence::preview::End();
		ImGui::SameLine();
		ImGui::Text("%.2f s", g_edit.time);
	} else{
		if(ImGui::Button("Play")) Play();
		ImGui::SameLine();
		if(ImGui::Button("Backwards")) PlayBackwards();
		ImGui::SameLine();
		if(ImGui::Button("Stop")) Stop();
		ImGui::SameLine();
		ImGui::Text("%.2f s", clock.time);
	}
	const float previousTime = g_edit.time;
	const bool previousPreview = g_edit.preview;
	changed |= DrawTimeline(*this, stopped ? g_edit.time : clock.time, !stopped);

	if(ImGui::Button("+ Track")){
		SequenceTrack track;
		track.keys = { sequence::Key{ 0.0f, {} }, sequence::Key{ 1.0f, {} } };
		tracks.push_back(std::move(track));
		g_edit.track = static_cast<int>(tracks.size()) - 1;
		g_edit.key = 1;
		changed = true;
	}
	ImGui::SameLine();
	if(ImGui::Button("+ Event")){
		events.push_back({ g_edit.time, SequenceAction::Signal, "signal" });
		changed = true;
	}

	if(g_edit.track >= 0){
		ImGui::SeparatorText("Track");
		changed |= DrawTrack(*this, context, owner, stopped);
	}
	if(g_edit.track >= 0 && owner){
		SequenceTrack& track = tracks[g_edit.track];
		if(g_curveTrack != g_edit.track || g_curveProperty != track.property){
			g_curveTrack = g_edit.track;
			g_curveProperty = track.property;
			g_curves.Reset();
		}
		const std::string title = TrackLabel(track);
		const SequenceCurveEditor::Target target{ title.c_str(), ChannelNames(track.property), sequence::Components(track.property), &track.keys, Length(), stopped };
		float shown = stopped ? g_edit.time : clock.time;
		bool scrubbed = false;
		changed |= g_curves.Draw(target, g_edit.key, shown, scrubbed);
		if(scrubbed){
			g_edit.time = shown;
			g_edit.preview = true;
		}
	}
	if(!events.empty()) ImGui::SeparatorText("Events");
	int removed = -1;
	for(int i = 0; i < static_cast<int>(events.size()); ++i){
		ImGui::PushID(2000 + i);
		ImGui::SetNextItemWidth(64.0f);
		changed |= ImGui::DragFloat("##Time", &events[i].time, 0.01f, 0.0f, 3600.0f, "%.2f s");
		events[i].time = (std::max)(events[i].time, 0.0f);
		ImGui::SameLine();
		changed |= EnumCombo("##Action", events[i].action, sequence::kActionNames, 110.0f);
		ImGui::SameLine();
		changed |= NameField("##Name", "name", events[i].name, context, (std::max)(ImGui::GetContentRegionAvail().x - 28.0f, 60.0f));
		ImGui::SameLine();
		if(ImGui::SmallButton("x")) removed = i;
		ImGui::PopID();
	}
	if(removed >= 0){ events.erase(events.begin() + removed); changed = true; }

	// 下見は時刻か中身が変わった時だけ描き直す。その間に動かした物は、Record するまでそのまま。
	if(!stopped){
		g_edit.preview = false;
	} else if(g_edit.preview){
		if(changed || edited || g_edit.time != previousTime || !previousPreview || !sequence::preview::Active()) sequence::preview::Show(context, owner, *this, g_edit.time);
		edited = false;
		sequence::preview::KeepAlive();
	}

	g_edit.changed |= changed;
	if(g_edit.changed && !ImGui::IsAnyItemActive()){
		g_edit.changed = false;
		// 複数選択の一括編集では Entity の無い写しが渡る。Undo はそちらが積む。
		if(CommandManager* manager = ImGui::GetCommandManager(); manager && owner && stopped){
			manager->Push(std::make_unique<ComponentYamlChangeCommand>(context, owner,
				context->component->GetComponentIDByTypeIndex(std::type_index(typeid(SequenceComponent))), g_edit.before, encode()));
		}
	}
}
