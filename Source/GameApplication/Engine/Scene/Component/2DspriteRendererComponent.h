// =======================================================================
// 
// 2DspriteRendererComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include "Backends/myVector2.h"

// 2Dスプライトの描画を管理するコンポーネント
class SpriteRendererComponent: public IComponent {
public:
	Vector2 anchor = {0.5f, 0.5f}; // Viewport中央
	Vector2 pivot = {0.5f, 0.5f};  // Rect中央

	YAML::Node encode() override{
		YAML::Node node;
		node["anchor"] = anchor;
		node["pivot"] = pivot;

		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override{
		if(node["anchor"])
			anchor = node["anchor"].as<Vector2>();

		if(node["pivot"])
			pivot = node["pivot"].as<Vector2>();
		return true;
	}

	void inspector(SceneContext* context) override{
		ImGui::Text("RectTransform");

		ImGui::UndoDragFloat2("Anchor", &anchor.x, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::UndoDragFloat2("Pivot", &pivot.x, 0.01f, 0.0f, 1.0f, "%.2f");
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<SpriteRendererComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Draws the entity as a screen-space 2D sprite.";
	desc.Add({
		sc::Vec2("anchor", "Viewport anchor (0..1, 0.5 = center)."),
		sc::Vec2("pivot", "Sprite pivot (0..1, 0.5 = center)."),
	});
}
