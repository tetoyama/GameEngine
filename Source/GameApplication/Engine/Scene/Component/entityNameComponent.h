// =======================================================================
// 
// entityNameComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"

#include <string>

// エンティティの名前を管理するコンポーネント
class NameComponent {
public:
	YAML::Node encode(){
		YAML::Node node;
		node["Name"] = name;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		(void)context;
		if(node["Name"]){
			name = node["Name"].as<std::string>();
		}
		return true;
	}

	void inspector(SceneContext* context){
		(void)context;
		ImGui::TextUnformatted(name.c_str());
	}

	std::string name;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<NameComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Core";
	desc.description = "Entity name (shown in the hierarchy, used by name lookups).";
	desc.Add({
		sc::String("Name"),
	});
}
