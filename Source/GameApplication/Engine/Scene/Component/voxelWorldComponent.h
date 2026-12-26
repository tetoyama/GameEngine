// =======================================================================
//
// voxelWorldComponent.h
//
// ブロックでできた、どこまでも続く世界。1 ブロック = 1 m。見る場所の周りだけを作り、離れた所は捨てる。
//
//   ・決まり (地形・バイオーム・ブロック・構造物) は World の YAML に書く。書き方は Docs/Voxel_World.md。
//   ・世界の座標 0 が Entity の位置に来る。Entity を動かすと、世界の別の場所から始められる (x と z は 16 m 単位)。
//   ・遊んでいる間、キャラクターと Dynamic な Collider の周りに当たり判定ができる。
//     地面に埋まっているキャラクターは、始めに地表へ上げる。
//   ・Edits は、エディタの Voxel Structures で世界を変えた所のファイル。Scene はいつもそれを入れた所から始まる。
//   ・ブロックを読む / 変えるのは Script の VoxelAPI (System/Voxel/VoxelScriptAPI.h)。変更は遊び終えると元に戻る (Save と Load で残せる)。
//
// =======================================================================
#pragma once

#include <string>

#include "Interface/IComponent.h"
#include "Scene/Schema/ComponentSchema.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"

struct VoxelWorldComponent {
	bool enabled = true;
	std::string worldPath = "Asset/Voxel/Default/World.yaml";
	std::string edits;                          // エディタで変えた所 (Asset/Voxel/Edits/*.voxels)。空 = 無し
	int seed = 0;                               // 0 = World の YAML の種
	float viewDistance = 208.0f;                // ブロックを描く距離 (m)
	float farDistance = 6000.0f;                // その先の、形だけの景色を描く距離 (m)。0 = 描かない
	float plantDistance = 72.0f;                // 草花と葉のはみ出しを描く距離 (m)
	bool collision = true;
	float wind = 1.0f;
	float windDirection = 30.0f;                // 風の吹く向き (度。0 = +Z)
	float waves = 1.0f;
	float waterColor[3] = {0.02f, 0.10f, 0.12f};    // 水の濁り (リニア)
	float waterClarity = 9.0f;                      // 底が見える深さの目安 (m)

	bool pixelLight = true;                         // 影と明かりを、画像の画素 (1/16 m) にそろえる
	float rain = 0.0f;                              // 荒れ具合 (0..1)。上がるほど広い範囲で降る。どこで降るかは雲と一緒に流れる (Voxel/VoxelWeather.h)。寒い所では雪
	float season = 0.25f;                           // 季節 (0..1)。0 = 春の初め, 0.25 = 夏, 0.5 = 秋, 0.75 = 冬
	float clouds = 0.0f;                            // 四角い雲の量 (0..1)。0 = 描かない
	float cloudHeight = 210.0f;                     // 雲の底の高さ (m)
	float bladeDistance = 30.0f;                    // 草のブロックに 1 本ずつ葉を生やす距離 (m)。0 = 生やさない
	float bladeDensity = 1.0f;                      // その本数の倍率 (0..1)
	float wetness = 0.0f;                           // 地面のぬれ具合 (0..1)。雨が降っている間は、少なくともその強さ

	// 保存しない。風と雲の流れた距離 (m) は VoxelSystem が進める。press は草を踏む物の足元と、その広さ (Script が決める)。
	float drift[2]{}, cloudDrift[2]{}, press[4]{};

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["World"] = worldPath;
		if(!edits.empty()) node["Edits"] = edits;
		node["Seed"] = seed;
		node["ViewDistance"] = viewDistance;
		node["FarDistance"] = farDistance;
		node["PlantDistance"] = plantDistance;
		node["Collision"] = collision;
		node["Wind"] = wind;
		node["WindDirection"] = windDirection;
		node["Waves"] = waves;
		YAML::Node color;
		for(const float channel : waterColor) color.push_back(channel);
		node["WaterColor"] = color;
		node["WaterClarity"] = waterClarity;
		node["PixelLight"] = pixelLight;
		node["Rain"] = rain;
		node["Season"] = season;
		node["Clouds"] = clouds;
		node["CloudHeight"] = cloudHeight;
		node["BladeDistance"] = bladeDistance;
		node["BladeDensity"] = bladeDensity;
		node["Wetness"] = wetness;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		const auto number = [&](const char* key, float& value){ if(node[key]) value = node[key].as<float>(); };
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["World"]) worldPath = node["World"].as<std::string>();
		edits = node["Edits"] ? node["Edits"].as<std::string>() : std::string{};
		if(node["Seed"]) seed = node["Seed"].as<int>();
		number("ViewDistance", viewDistance);
		number("FarDistance", farDistance);
		number("PlantDistance", plantDistance);
		if(node["Collision"]) collision = node["Collision"].as<bool>();
		number("Wind", wind);
		number("WindDirection", windDirection);
		number("Waves", waves);
		if(const YAML::Node color = node["WaterColor"]; color && color.IsSequence() && color.size() == 3) for(int i = 0; i < 3; ++i) waterColor[i] = color[i].as<float>();
		number("WaterClarity", waterClarity);
		if(node["PixelLight"]) pixelLight = node["PixelLight"].as<bool>();
		number("Rain", rain);
		number("Season", season);
		number("Clouds", clouds);
		number("CloudHeight", cloudHeight);
		number("BladeDistance", bladeDistance);
		number("BladeDensity", bladeDensity);
		number("Wetness", wetness);
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoInputText("World", &worldPath);
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) worldPath = static_cast<const char*>(payload->Data);
			ImGui::EndDragDropTarget();
		}
		ImGui::UndoInputText("Edits", &edits);
		ImGui::SetItemTooltip("Blocks changed in the editor (Tool > Voxel Structures). Empty = the world as generated");
		ImGui::UndoDragInt("Seed", &seed);
		ImGui::UndoSliderFloat("View Distance", &viewDistance, 48.0f, 512.0f, "%.0f m");
		ImGui::UndoSliderFloat("Far Distance", &farDistance, 0.0f, 16000.0f, "%.0f m");
		ImGui::UndoSliderFloat("Plant Distance", &plantDistance, 0.0f, 200.0f, "%.0f m");
		ImGui::UndoCheckbox("Collision", &collision);
		ImGui::UndoSliderFloat("Wind", &wind, 0.0f, 3.0f);
		ImGui::UndoSliderFloat("Wind Direction", &windDirection, 0.0f, 360.0f, "%.0f");
		ImGui::UndoSliderFloat("Waves", &waves, 0.0f, 3.0f);
		ImGui::UndoDragFloat3("Water Color", waterColor, 0.005f, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Water Clarity", &waterClarity, 0.5f, 60.0f, "%.1f m");
		ImGui::UndoCheckbox("Pixel Light", &pixelLight);
		ImGui::SetItemTooltip("Shadows and light in steps of one texture pixel");
		ImGui::UndoSliderFloat("Rain", &rain, 0.0f, 1.0f);
		ImGui::SetItemTooltip("How stormy it is. Rain falls in patches that travel with the clouds; it snows where it is cold");
		ImGui::UndoSliderFloat("Wetness", &wetness, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Season", &season, 0.0f, 1.0f);
		ImGui::SetItemTooltip("0 spring, 0.25 summer, 0.5 autumn, 0.75 winter");
		ImGui::UndoSliderFloat("Clouds", &clouds, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Cloud Height", &cloudHeight, 60.0f, 500.0f, "%.0f m");
		ImGui::UndoSliderFloat("Blade Distance", &bladeDistance, 0.0f, 48.0f, "%.0f m");
		ImGui::SetItemTooltip("Blades of grass grow on grass blocks this near the camera");
		ImGui::UndoSliderFloat("Blade Density", &bladeDensity, 0.0f, 1.0f);
		ImGui::TextDisabled("The entity position is the origin of the world. Move it to start somewhere else.");
	}
};

// ---- Schema (ISSUE-100) ----
inline void DescribeComponentSchema(schema::Tag<VoxelWorldComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "An endless block world (1 block = 1 m) generated from a rules file: continents, climate, rivers, caves, biomes, trees and structures. "
		"Only the surroundings of the cameras are generated. The entity position is the world origin (y = 0 is the bottom of the world); move the entity to start somewhere else. "
		"During play, blocks around characters and dynamic bodies are solid, and characters buried at the start are lifted to the surface.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::AssetRef("World", "voxelWorld", "Rules file (terrain, blocks, biomes, structures)."),
		sc::String("Edits", "Blocks changed in the editor (.voxels), applied when the scene starts. Empty = the world as generated.").Conditional(),
		sc::Int("Seed", "0 = the seed in the rules file."),
		sc::Float("ViewDistance", "Blocks are drawn up to here.").Min(0).Units("m"),
		sc::Float("FarDistance", "Simplified landscape is drawn up to here. 0 = none.").Min(0).Units("m"),
		sc::Float("PlantDistance", "Grass, flowers and leaf cards are drawn up to here.").Min(0).Units("m"),
		sc::Bool("Collision"),
		sc::Float("Wind", "0 = still.").Min(0),
		sc::Float("WindDirection", "0 = towards +Z.").Units("deg"),
		sc::Float("Waves", "Height of the ripples on water.").Min(0),
		sc::Color("WaterColor", 3, "Colour of deep water (linear).").Seq(),
		sc::Float("WaterClarity", "Roughly how deep the bottom stays visible.").Min(0).Units("m"),
		sc::Bool("PixelLight", "Shadows and light in steps of one texture pixel."),
		sc::Float("Rain", "How stormy it is, 0 to 1. Rain falls in patches that travel with the clouds, and as snow where it is cold.").Min(0).Max(1),
		sc::Float("Wetness", "How wet the ground is, 0 to 1.").Min(0).Max(1),
		sc::Float("Season", "0 = spring, 0.25 = summer, 0.5 = autumn, 0.75 = winter. Hot lands do not change.").Min(0).Max(1),
		sc::Float("Clouds", "Amount of blocky clouds. 0 = none.").Min(0).Max(1),
		sc::Float("CloudHeight", "Height of the bottom of the clouds.").Units("m"),
		sc::Float("BladeDistance", "Blades of grass grow on grass blocks up to here. 0 = none.").Min(0).Units("m"),
		sc::Float("BladeDensity", "How many of the blades, 0 to 1.").Min(0).Max(1),
	});
}
