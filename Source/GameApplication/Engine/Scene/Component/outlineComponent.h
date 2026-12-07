// =======================================================================
// 
// outlineComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/myVector3.h"
#include "Backends/YAMLConverters.h"
#include "Registry/componentRegistry.h"
#include "DebugTools/ImGuiSystem.h"


// アウトライン描画を管理するコンポーネント
class OutlineComponent: public IComponent{

public:
	YAML::Node encode() override{
		YAML::Node node;

		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override{

		return true;
	}
	void inspector(SceneContext* context) override{

	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<OutlineComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Draws an outline around the entity's model.";
}
