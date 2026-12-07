// =======================================================================
//
// audioListenerComponent.h
//
// 3D Audio の耳の位置 (ISSUE-061)。AudioSystem は有効な AudioListener を持つ
// 最初の Entity の Transform (位置・前方・上方・速度) を使う。
// どの Entity にも無ければ、最初の CameraComponent (Main Camera) を Listener にする。
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include "Interface/IComponent.h"

class AudioListenerComponent: public IComponent {
public:
	bool Enabled = true;

	YAML::Node encode() override{
		YAML::Node node;
		node["Enabled"] = Enabled;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		if(!node.IsMap()) return false;
		if(node["Enabled"]) Enabled = node["Enabled"].as<bool>();
		return true;
	}

	void inspector(SceneContext*) override{
		ImGui::PushID(this);
		ImGui::UndoCheckbox("Enabled", &Enabled);
		ImGui::TextDisabled("Without an enabled listener, the main camera is used.");
		ImGui::PopID();
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<AudioListenerComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Audio";
	desc.description = "3D audio listener (the first enabled one is used).";
	desc.Add({
		sc::Bool("Enabled"),
	});
}
