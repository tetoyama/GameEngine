// =======================================================================
//
// spriteAnimatorComponent.h
//
// 2D のコマ送りアニメーション。同じ Entity の TextureComponent のコマ番号を、時間で進める。
//
//   ・画像の分け方は TextureComponent の UV Slice (横と縦のコマ数) で決める。
//   ・左右の向きは TextureComponent の Flip X。
//   ・Script からは Play("Run") を毎フレーム呼んでよい。同じ動きなら続きから、違えば最初から始まる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "scene.h"

struct SpriteClip {
	std::string name = "Idle";
	int first = 0;              // 最初のコマ
	int count = 1;              // コマ数
	float framesPerSecond = 8.0f;
	bool loop = true;           // false なら最後のコマで止まる
};

struct SpriteAnimatorComponent {
	std::vector<SpriteClip> clips = {SpriteClip{}};
	std::string clip = "Idle";  // 今の (最初に流す) 動き
	float speed = 1.0f;

	// ---- 実行時 (保存しない) ----
	float time = 0.0f;
	std::string playing;

	const SpriteClip* Find(const std::string& name) const {
		for(const SpriteClip& entry : clips) if(entry.name == name) return &entry;
		return nullptr;
	}
	void Play(const std::string& name, bool restart = false){
		if(clip == name && !restart) return;
		clip = name;
		time = 0.0f;
	}
	// 繰り返さない動きが、最後のコマまで終わったか。
	bool IsFinished() const {
		const SpriteClip* entry = Find(clip);
		return !entry || (!entry->loop && time * entry->framesPerSecond >= static_cast<float>(entry->count));
	}
	// 今のコマ番号。動きが見つからなければ -1。
	int Frame() const {
		const SpriteClip* entry = Find(clip);
		if(!entry) return -1;
		const int count = (std::max)(entry->count, 1);
		const int step = static_cast<int>(std::floor((std::max)(time, 0.0f) * (std::max)(entry->framesPerSecond, 0.0f) + 1e-4f));
		return entry->first + (entry->loop ? step % count : (std::min)(step, count - 1));
	}

	YAML::Node encode(){
		YAML::Node node;
		node["Clip"] = clip;
		node["Speed"] = speed;
		YAML::Node list(YAML::NodeType::Sequence);
		for(const SpriteClip& entry : clips){
			YAML::Node item;
			item["Name"] = entry.name;
			item["First"] = entry.first;
			item["Count"] = entry.count;
			item["FramesPerSecond"] = entry.framesPerSecond;
			item["Loop"] = entry.loop;
			list.push_back(item);
		}
		node["Clips"] = list;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Clip"]) clip = node["Clip"].as<std::string>();
		if(node["Speed"]) speed = node["Speed"].as<float>();
		if(const YAML::Node list = node["Clips"]; list && list.IsSequence()){
			clips.clear();
			for(const YAML::Node& item : list){
				SpriteClip entry;
				if(item["Name"]) entry.name = item["Name"].as<std::string>();
				if(item["First"]) entry.first = (std::max)(item["First"].as<int>(), 0);
				if(item["Count"]) entry.count = (std::max)(item["Count"].as<int>(), 1);
				if(item["FramesPerSecond"]) entry.framesPerSecond = (std::max)(item["FramesPerSecond"].as<float>(), 0.0f);
				if(item["Loop"]) entry.loop = item["Loop"].as<bool>();
				clips.push_back(entry);
			}
		}
		time = 0.0f;
		return true;
	}

	void inspector(SceneContext*){
		if(ImGui::BeginCombo("Clip", clip.c_str())){
			for(const SpriteClip& entry : clips) if(ImGui::Selectable(entry.name.c_str(), entry.name == clip)) Play(entry.name);
			ImGui::EndCombo();
		}
		ImGui::UndoDragFloat("Speed", &speed, 0.01f, 0.0f, 10.0f);
		ImGui::SeparatorText("Clips");
		int remove = -1;
		for(int i = 0; i < static_cast<int>(clips.size()); ++i){
			SpriteClip& entry = clips[static_cast<size_t>(i)];
			ImGui::PushID(i);
			const bool current = entry.name == clip;
			if(ImGui::UndoInputText("Name", &entry.name) && current) clip = entry.name;
			ImGui::UndoDragInt("First Frame", &entry.first, 0.1f, 0, 4096);
			ImGui::UndoDragInt("Frames", &entry.count, 0.1f, 1, 4096);
			ImGui::UndoDragFloat("Frames / s", &entry.framesPerSecond, 0.1f, 0.0f, 120.0f);
			ImGui::UndoCheckbox("Loop", &entry.loop);
			ImGui::SameLine();
			if(ImGui::SmallButton("Remove")) remove = i;
			ImGui::Separator();
			ImGui::PopID();
		}
		if(remove >= 0) clips.erase(clips.begin() + remove);
		if(ImGui::Button("Add Clip")) clips.push_back({"Clip " + std::to_string(clips.size() + 1)});
		if(!Find(clip)) ImGui::TextUnformatted("The current clip is not in the list.");
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<SpriteAnimatorComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Animation";
	desc.description = "Plays sprite-sheet clips by changing the AnimationNum of the TextureComponent on the same entity.";
	desc.Add({
		sc::String("Clip", "Name of the clip to play."),
		sc::Float("Speed", "Playback speed.").Min(0),
		sc::Array("Clips", sc::ItemObject({
			sc::String("Name"),
			sc::Int("First", "First frame in the sheet.").Min(0),
			sc::Int("Count", "Number of frames.").Min(1),
			sc::Float("FramesPerSecond").Min(0),
			sc::Bool("Loop", "Off = stop on the last frame."),
		})),
	});
}
