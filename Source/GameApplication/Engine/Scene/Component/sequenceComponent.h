// =======================================================================
//
// sequenceComponent.h
//
// タイムライン。扉・足場・カメラ・光・UI の動きを、時刻と値 (Key) の並びで作る。
//
//   Track : どの Entity の、どの値を、どう変えるか
//   Event : ある時刻に音・エフェクト・別の Sequence を始める、Script へ合図を送る
//
// 再生は SequenceSystem が Script の Update の後に行うので、動かしている間はこちらの値が勝つ。
//
//   if(auto* door = GetComponent<SequenceComponent>(FindEntity("Door"))) door->Play();
//   if(door->Signaled("opened")) ...            // OnUpdate で毎 Frame 見る
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Entity/Entity.h"
#include "Scene/System/Animation/SequenceMath.h"

enum class SequenceProperty : uint8_t {
	Position, Rotation, Scale, CameraFov, LightColor, MaterialColor, Emissive, UIPosition, UIColor, Volume, Count
};

struct SequenceTrack {
	std::string target;                                 // Entity の名前。空なら自分。子孫を先に探す
	SequenceProperty property = SequenceProperty::Position;
	bool relative = true;                               // 始めた時の値からの差 (位置・角度は足し算、大きさ・色は掛け算)
	std::vector<sequence::Key> keys;

	// ---- 実行時 ----
	Entity entity{};
	bool captured = false;
	sequence::Value base{};
};

enum class SequenceAction : uint8_t { Signal, PlayAudio, PlayEffect, PlaySequence, Count };

struct SequenceEvent {
	float time = 0.0f;
	SequenceAction action = SequenceAction::Signal;
	std::string name;                                   // 合図の名前、または始める Entity の名前
};

struct SequenceComponent {
	bool playOnStart = true;
	sequence::Wrap wrap = sequence::Wrap::Once;
	float speed = 1.0f;
	float duration = 0.0f;                              // 0 = 最後の Key か Event まで
	std::string nearEntity;                             // この Entity が近づいたら始める (PlayOnStart より優先)
	float nearDistance = 2.5f;
	bool reverseWhenAway = true;                        // 離れたら逆再生で戻る
	std::vector<SequenceTrack> tracks;
	std::vector<SequenceEvent> events;

	// ---- 実行時。Script からは下の関数を使う ----
	sequence::Clock clock;
	bool started = false;
	bool applyOnce = false;                             // 止まっていても 1 度だけ値を反映する
	bool edited = true;                                 // 読み込み直された (Undo など)。下見を描き直す合図
	float origin[3] = {};                               // 近さを測る基準。始めた時の自分の位置
	std::vector<uint32_t> signals;                      // 直前の Frame に通り過ぎた Event の番号

	void Play(){
		if(clock.direction > 0.0f && clock.time >= Length()) Rewind();
		clock.direction = 1.0f;
		clock.playing = true;
		started = true;
	}
	void PlayBackwards(){
		clock.direction = -1.0f;
		clock.playing = true;
		started = true;
	}
	void Stop(){ clock.playing = false; started = true; }
	void Seek(float seconds){
		clock.time = (std::clamp)(seconds, 0.0f, Length());
		clock.fresh = true;
		applyOnce = started = true;
	}
	void Rewind(){ Seek(0.0f); }
	bool IsPlaying() const { return clock.playing; }

	bool Signaled(const char* name) const {
		for(const uint32_t index : signals) if(index < events.size() && events[index].name == name) return true;
		return false;
	}

	float Length() const {
		if(duration > 0.0f) return duration;
		float length = 0.0f;
		for(const SequenceTrack& track : tracks) if(!track.keys.empty()) length = (std::max)(length, track.keys.back().time);
		for(const SequenceEvent& event : events) length = (std::max)(length, event.time);
		return length;
	}

	YAML::Node encode();
	bool decode(SceneContext* context, const YAML::Node& node);
	void inspector(SceneContext* context);              // Editor/UI/SequenceInspector.cpp
};

namespace sequence {
inline constexpr const char* kPropertyNames[] = { "Position", "Rotation", "Scale", "CameraFov", "LightColor", "MaterialColor", "Emissive", "UIPosition", "UIColor", "Volume" };
inline constexpr const char* kActionNames[] = { "Signal", "PlayAudio", "PlayEffect", "PlaySequence" };
inline constexpr int Components(SequenceProperty property){
	switch(property){
	case SequenceProperty::Position: case SequenceProperty::Rotation: case SequenceProperty::Scale: case SequenceProperty::LightColor: return 3;
	case SequenceProperty::MaterialColor: case SequenceProperty::UIColor: return 4;
	case SequenceProperty::UIPosition: return 2;
	default: return 1;
	}
}
inline constexpr bool IsAdditive(SequenceProperty property){
	return property == SequenceProperty::Position || property == SequenceProperty::Rotation || property == SequenceProperty::CameraFov || property == SequenceProperty::UIPosition;
}
}

// ---- Schema (ISSUE-100) ----
#include "Scene/Schema/ComponentSchema.h"
inline void DescribeComponentSchema(schema::Tag<SequenceComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	const auto names = [](const auto& list){ return std::vector<std::string>(std::begin(list), std::end(list)); };
	desc.category = "Animation";
	desc.description = "Timeline: animates properties of entities with keys and fires events (doors, moving platforms, cutscene cameras, lights, UI). "
		"It runs after the scripts, so its values win while it plays.";
	desc.Add({
		sc::Bool("PlayOnStart", "Start when the scene starts (ignored when NearEntity is set)."),
		sc::NameEnum("Wrap", names(sequence::kWrapNames)),
		sc::Float("Speed").Min(0),
		sc::Float("Duration", "Length; 0 = up to the last key or event.").Min(0).Units("s"),
		sc::String("NearEntity", "Name of an entity that starts the sequence when it comes near. Empty = not used."),
		sc::Float("NearDistance").Min(0).Units("m"),
		sc::Bool("ReverseWhenAway", "Play backwards when NearEntity leaves."),
		sc::Array("Tracks", sc::ItemObject({
			sc::String("Target", "Entity name; empty = this entity. Descendants are searched first."),
			sc::NameEnum("Property", names(sequence::kPropertyNames), "Rotation is in degrees, CameraFov in radians."),
			sc::Bool("Relative", "Values are offsets from the value at the start (position, rotation, fov, UI position) or multipliers of it (scale, colors, emissive, volume)."),
			sc::Array("Keys", sc::ItemObject({
				sc::Float("Time").Min(0).Units("s"),
				sc::Array("Value", sc::Float({}), "1 to 4 numbers, depending on Property."),
				sc::NameEnum("Ease", names(sequence::kEaseNames), "How the value moves from this key to the next one. Smooth = a curve through the keys (camera paths). Curve = shaped by Out of this key and In of the next one."),
				sc::Array("In", sc::Float({}), "Slope (change per second) arriving at this key. Used when the previous key's Ease is Curve."),
				sc::Array("Out", sc::Float({}), "Slope (change per second) leaving this key. Used when Ease is Curve."),
			})),
		})),
		sc::Array("Events", sc::ItemObject({
			sc::Float("Time").Min(0).Units("s"),
			sc::NameEnum("Action", names(sequence::kActionNames), "Signal is read by scripts with SequenceComponent::Signaled."),
			sc::String("Name", "Signal name, or the name of the entity whose audio, effect or sequence starts."),
		}), "Fired when the time passes them forwards."),
	});
}
