// =======================================================================
//
// grassComponent.h
//
// 地面の Entity に付けると、その面 (ModelRenderer か Terrain) に草が生える。
//
//   ・上に載っている物 (Dynamic な Collider とキャラクター、遊んでいる間に動いた物を除く) の下には生えない。
//     道や建物を置くだけでよく、塗り分けは要らない。
//   ・見えている所だけを、近くは密に、遠くはまばらに太く描く。
//   ・キャラクターと Dynamic な物の足元では倒れる。影は受けるが落とさない。
//
// =======================================================================
#pragma once

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"

struct GrassComponent {
	bool enabled = true;
	float density = 90.0f;                      // 近くの 1 平方 m の本数
	float height = 0.32f;
	float heightVariation = 0.45f;              // 0 = 全部同じ高さ
	float width = 0.028f;                       // 根元の幅
	float rootColor[3] = {0.16f, 0.24f, 0.07f}; // 地面の色に近づけると、遠くの境目が目立たない
	float tipColor[3] = {0.42f, 0.56f, 0.18f};
	float patchiness = 0.5f;                    // 場所による色と高さのむら
	float viewDistance = 45.0f;
	float wind = 1.0f;
	float windDirection = 30.0f;                // 風の吹く向き (度。0 = +Z)
	float maxSlope = 40.0f;
	float clearance = 0.5f;                     // 上にこれより低く物があれば生えない
	int seed = 1;

	YAML::Node encode(){
		YAML::Node node;
		const auto color = [](const float (&value)[3]){
			YAML::Node result;
			for(const float channel : value) result.push_back(channel);
			return result;
		};
		node["Enabled"] = enabled;
		node["Density"] = density;
		node["Height"] = height;
		node["HeightVariation"] = heightVariation;
		node["Width"] = width;
		node["RootColor"] = color(rootColor);
		node["TipColor"] = color(tipColor);
		node["Patchiness"] = patchiness;
		node["ViewDistance"] = viewDistance;
		node["Wind"] = wind;
		node["WindDirection"] = windDirection;
		node["MaxSlope"] = maxSlope;
		node["Clearance"] = clearance;
		node["Seed"] = seed;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		const auto number = [&](const char* key, float& value){ if(node[key]) value = node[key].as<float>(); };
		const auto color = [&](const char* key, float (&value)[3]){
			const YAML::Node source = node[key];
			if(source && source.IsSequence() && source.size() == 3) for(int i = 0; i < 3; ++i) value[i] = source[i].as<float>();
		};
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		number("Density", density);
		number("Height", height);
		number("HeightVariation", heightVariation);
		number("Width", width);
		color("RootColor", rootColor);
		color("TipColor", tipColor);
		number("Patchiness", patchiness);
		number("ViewDistance", viewDistance);
		number("Wind", wind);
		number("WindDirection", windDirection);
		number("MaxSlope", maxSlope);
		number("Clearance", clearance);
		if(node["Seed"]) seed = node["Seed"].as<int>();
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoSliderFloat("Density", &density, 0.0f, 200.0f, "%.0f / m2");
		ImGui::UndoSliderFloat("Height", &height, 0.02f, 2.0f);
		ImGui::UndoSliderFloat("Height Variation", &heightVariation, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Width", &width, 0.002f, 0.1f, "%.3f");
		ImGui::UndoDragFloat3("Root Color", rootColor, 0.005f, 0.0f, 1.0f);
		ImGui::UndoDragFloat3("Tip Color", tipColor, 0.005f, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Patchiness", &patchiness, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("View Distance", &viewDistance, 5.0f, 120.0f, "%.0f m");
		ImGui::UndoSliderFloat("Wind", &wind, 0.0f, 3.0f);
		ImGui::UndoSliderFloat("Wind Direction", &windDirection, 0.0f, 360.0f, "%.0f");
		ImGui::UndoSliderFloat("Max Slope", &maxSlope, 0.0f, 80.0f, "%.0f");
		ImGui::UndoSliderFloat("Clearance", &clearance, 0.05f, 3.0f);
		ImGui::UndoDragInt("Seed", &seed);
		ImGui::TextDisabled("Grows on this entity's surface, not under other models.");
	}
};

// ---- Schema (ISSUE-100) ----
inline void DescribeComponentSchema(schema::Tag<GrassComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Grows grass on the surface of this entity (its model or Terrain). Skips every place covered by another model "
		"(except dynamic bodies, characters and things that move during play), so paths and buildings need no mask. Bends in the wind and around characters.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Float("Density", "Blades per square meter near the camera; thins out with distance.").Min(0),
		sc::Float("Height").Min(0).Units("m"),
		sc::Float("HeightVariation").Range(0, 1),
		sc::Float("Width").Min(0).Units("m"),
		sc::Color("RootColor", 3, "Close to the ground color hides where the grass ends in the distance.").Seq(),
		sc::Color("TipColor", 3).Seq(),
		sc::Float("Patchiness", "Variation of color and height from place to place.").Range(0, 1),
		sc::Float("ViewDistance").Min(0).Units("m"),
		sc::Float("Wind", "0 = still.").Min(0),
		sc::Float("WindDirection", "0 = towards +Z.").Units("deg"),
		sc::Float("MaxSlope", "No grass on steeper surfaces.").Range(0, 90).Units("deg"),
		sc::Float("Clearance", "No grass where another model is lower than this above the ground.").Min(0).Units("m"),
		sc::Int("Seed"),
	});
}
