// =======================================================================
// 
// environmentMapComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"

// EnvironmentMapComponent
// このコンポーネントを持つエンティティの TextureComponent テクスチャを
// 環境マップ（PBRメタリック反射）として使用する
class EnvironmentMapComponent {
public:
	YAML::Node encode(){
		YAML::Node node;
		node["enabled"] = enabled;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		(void)context;
		if(node["enabled"]){
			enabled = node["enabled"].as<bool>();
		}
		return true;
	}

	void inspector(SceneContext* context){
		(void)context;
		ImGui::Checkbox("Enabled", &enabled);
		ImGui::TextDisabled("TextureComponent のテクスチャが環境マップとして使われます");
	}

	bool enabled = true;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<EnvironmentMapComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Lighting";
	desc.description = "Marks the entity as the environment map (sky) source.";
	desc.Add({
		sc::Bool("enabled"),
	});
}
