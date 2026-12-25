// =======================================================================
//
// decalComponent.h
//
// 地面や壁に貼る絵 (汚れ・ひび・標識・水たまり)。Entity の Transform が箱になり、箱の中の不透明な面に、
// 局所の -Y の向きへ投影する (回転 0 なら真下の床)。画像の上は +Z。光と影は貼られた面と同じに受ける。
//
//   ・箱の中にある物すべてに付く。人や動く物に付けたくなければ、箱を薄くする (Scale の Y)。
//   ・半透明の物、水面、空には付かない。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <memory>
#include <string>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Resources/Data/TextureData.h"
#include "Resources/Loader/textureLoader.h"
#include "Resources/resourceService.h"
#include "scene.h"
#include "sceneManager.h"

struct DecalComponent {
	bool enabled = true;
	std::string texturePath;                 // 色と不透明度。空なら Color だけで塗る
	std::string normalMapPath;               // +Y が画像の上 (OpenGL / glTF 形式)
	float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
	float normalStrength = 1.0f;
	float roughness = 0.8f;
	float metallic = 0.0f;
	float surfaceStrength = 1.0f;            // 下の面の粗さ・金属・凹凸を置き換える強さ。0 なら下の面のまま
	float maxAngle = 60.0f;                  // 投影の向きからこの角度 (度) まで傾いた面に貼る
	float tilingX = 1.0f, tilingY = 1.0f;
	int order = 0;                           // 大きいほど上に重なる

	std::shared_ptr<TextureData> texture, normalMap;

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["Texture"] = texturePath;
		node["NormalMap"] = normalMapPath;
		YAML::Node colorNode;
		for(const float value : color) colorNode.push_back(value);
		node["Color"] = colorNode;
		node["NormalStrength"] = normalStrength;
		node["Roughness"] = roughness;
		node["Metallic"] = metallic;
		node["SurfaceStrength"] = surfaceStrength;
		node["MaxAngle"] = maxAngle;
		node["TilingX"] = tilingX;
		node["TilingY"] = tilingY;
		node["Order"] = order;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["Texture"]) texturePath = node["Texture"].as<std::string>();
		if(node["NormalMap"]) normalMapPath = node["NormalMap"].as<std::string>();
		if(const YAML::Node value = node["Color"]; value && value.IsSequence() && value.size() == 4){
			for(int i = 0; i < 4; ++i) color[i] = value[i].as<float>();
		}
		if(node["NormalStrength"]) normalStrength = node["NormalStrength"].as<float>();
		if(node["Roughness"]) roughness = node["Roughness"].as<float>();
		if(node["Metallic"]) metallic = node["Metallic"].as<float>();
		if(node["SurfaceStrength"]) surfaceStrength = node["SurfaceStrength"].as<float>();
		if(node["MaxAngle"]) maxAngle = node["MaxAngle"].as<float>();
		if(node["TilingX"]) tilingX = node["TilingX"].as<float>();
		if(node["TilingY"]) tilingY = node["TilingY"].as<float>();
		if(node["Order"]) order = node["Order"].as<int>();
		LoadTextures(context);
		return true;
	}

	void LoadTextures(SceneContext* context){
		ResourceService* resources = context && context->manager ? context->manager->resource : nullptr;
		texture = resources && !texturePath.empty() ? resources->Load<TextureData>(texturePath) : nullptr;
		normalMap = resources && !normalMapPath.empty() ? resources->Load<TextureData>(normalMapPath) : nullptr;
	}

	void inspector(SceneContext* context){
		ImGui::UndoCheckbox("Enabled", &enabled);
		TextureField(context, "Texture", texturePath, texture);
		TextureField(context, "Normal Map", normalMapPath, normalMap);
		// Undo や自動化でパスだけが変わった時も読み直す。
		if((texture ? texture->FilePath : std::string()) != texturePath || (normalMap ? normalMap->FilePath : std::string()) != normalMapPath){
			if(texturePath != m_requested[0] || normalMapPath != m_requested[1]){
				m_requested[0] = texturePath;
				m_requested[1] = normalMapPath;
				LoadTextures(context);
			}
		}
		ImGui::UndoColorEdit4("Color", color);
		ImGui::UndoSliderFloat("Normal Strength", &normalStrength, 0.0f, 4.0f);
		ImGui::UndoSliderFloat("Surface Strength", &surfaceStrength, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Roughness", &roughness, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Metallic", &metallic, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Max Angle", &maxAngle, 5.0f, 89.0f, "%.0f");
		ImGui::UndoDragFloat("Tiling X", &tilingX, 0.05f, 0.01f, 100.0f);
		ImGui::UndoDragFloat("Tiling Y", &tilingY, 0.05f, 0.01f, 100.0f);
		ImGui::UndoDragInt("Order", &order);
		ImGui::TextDisabled("Projects along local -Y into the entity's box.");
	}

private:
	std::string m_requested[2];

	static void TextureField(SceneContext*, const char* label, std::string& path, const std::shared_ptr<TextureData>& data){
		ImGui::PushID(label);
		if(data && data->pTexture) ImGui::Image((ImTextureID)data->pTexture.Get(), ImVec2(48.0f, 48.0f));
		else ImGui::Button("##Empty", ImVec2(48.0f, 48.0f));
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) path = static_cast<const char*>(payload->Data);
			ImGui::EndDragDropTarget();
		}
		ImGui::SameLine();
		ImGui::UndoInputText(label, &path);
		ImGui::PopID();
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<DecalComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Projects a picture (stain, crack, sign, puddle) along the entity's local -Y onto the opaque surfaces inside its box "
		"(the entity scale is the box size; keep Y small so that it does not mark moving objects).";
	desc.Add({
		sc::Bool("Enabled"),
		sc::AssetRef("Texture", "texture", "Color and opacity. Empty = plain Color."),
		sc::AssetRef("NormalMap", "texture", "Tangent-space normal map, +Y = up in the picture. Empty = keep the surface's normal."),
		sc::Color("Color", 4, "Multiplies the texture; alpha = opacity.").Seq(),
		sc::Float("NormalStrength").Min(0),
		sc::Float("Roughness").Range(0, 1),
		sc::Float("Metallic").Range(0, 1),
		sc::Float("SurfaceStrength", "How much the decal replaces the roughness, metallic and bumps of the surface below (1 = puddle or paint, 0 = crack or dirt that follows the surface).").Range(0, 1),
		sc::Float("MaxAngle", "Surfaces tilted further than this from the projection direction are skipped.").Range(0, 90).Units("deg"),
		sc::Float("TilingX", "Repeats across the box."),
		sc::Float("TilingY", "Repeats along the box."),
		sc::Int("Order", "Higher values are drawn on top."),
	});
}
