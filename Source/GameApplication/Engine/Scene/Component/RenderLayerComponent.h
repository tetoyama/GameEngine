// =======================================================================
// 
// RenderLayerComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include "System/Render/RenderSystem/renderLayer.h"

// 描画レイヤーを管理するコンポーネント
class RenderLayerComponent {
public:
	YAML::Node encode(){
		YAML::Node node;
		node["layer"] = static_cast<int>(layer);
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		(void)context;
		if(!node["layer"]) return false;
		layer = static_cast<RenderLayer>(node["layer"].as<int>());
		return true;
	}

	void inspector(SceneContext* context){
		(void)context;
		static const char* items[] = {
			"Background2D", "Opaque3D", "Transparent3D",
			"SortTransparent3D", "OverlayUI", "Debug"
		};
		int currentLayer = static_cast<int>(layer);

		if(ImGui::Combo("Render Layer", &currentLayer, items, IM_ARRAYSIZE(items))){
			layer = static_cast<RenderLayer>(currentLayer);
		}
	}

	RenderLayer layer = RenderLayer::Opaque3D;
};

// レイヤー内の描画順序を管理するコンポーネント
class OrderInLayerComponent {
public:
	int order = 0;

	YAML::Node encode(){
		YAML::Node node;
		node["order"] = order;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		(void)context;
		// 後方互換: 旧キー "layer" もフォールバックで読み込む
		if(node["order"]){
			order = node["order"].as<int>();
		} else if(node["layer"]){
			order = node["layer"].as<int>();
		} else {
			return false;
		}
		return true;
	}

	void inspector(SceneContext* context){
		(void)context;
		ImGui::UndoDragInt("Order In Layer", &order, 1.0f, -1000, 1000);
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<RenderLayerComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Render layer (pass) of the entity.";
	desc.Add({
		sc::IntEnum("layer", { { "0", "Background2D" }, { "1", "Opaque3D" }, { "2", "Transparent3D" }, { "3", "SortTransparent3D" }, { "4", "OverlayUI" }, { "5", "Debug" } }),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<OrderInLayerComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Draw order inside the render layer.";
	desc.Add({
		sc::Int("order", "Lower draws first."),
		sc::Int("layer", "Old name of 'order'; read only when 'order' is absent.").Legacy(),
	});
}
