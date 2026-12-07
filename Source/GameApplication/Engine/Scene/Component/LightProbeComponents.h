// =======================================================================
//
// LightProbeComponents.h
//
// ISSUE-064: Bake 済み間接光の Component。
//
//   LightProbeGroupComponent : Entity 位置を中心とする AABB (Size × World Scale、回転は無視) を Dims 個の
//                              Cell に分け、各 Cell の中心に Probe を置いて L2 SH の放射照度を Bake する。
//                              描画時は Pixel の World 位置で 8 Probe を Trilinear 補間し Ambient を置き換える。
//   ReflectionProbeComponent : Entity 位置で Cubemap を Bake し、Box Projection 付きで鏡面反射に使う。
//                              範囲 (Box) が重なる所は Blend Distance で重み付け、残りは従来の環境マップ。
//
//   Bake 結果は資産ファイル (.lprobe / .rprobe、Bake/BakedProbeFormat.h) で、BakedData にパスを持つ。
//   Scene 保存時に AssetDatabase が GUID 参照へ変換する (移動・リネームに追従)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <string>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Backends/myVector3.h"
#include "Scene/System/Render/Bake/LightingBakeRequest.h"

struct LightProbeGroupComponent {
	bool enabled = true;
	// World 単位の範囲 (Entity の Scale を掛ける)。
	Vector3 size = Vector3(10.0f, 4.0f, 10.0f);
	// 各軸の Probe 数 (2..16)。
	int dimsX = 4;
	int dimsY = 2;
	int dimsZ = 4;
	float intensity = 1.0f;
	// 範囲の外へこの距離 (m) をかけて従来の Ambient へ戻す。
	float blendDistance = 1.0f;
	// Bake 結果 (.lprobe)。空なら未 Bake (描画に影響しない)。
	std::string bakedData;

	// 実行時の表示用 (保存しない)。
	std::string runtimeStatus;

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["Size"] = size;
		node["DimsX"] = dimsX;
		node["DimsY"] = dimsY;
		node["DimsZ"] = dimsZ;
		node["Intensity"] = intensity;
		node["BlendDistance"] = blendDistance;
		node["BakedData"] = bakedData;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["Size"]) size = node["Size"].as<Vector3>();
		if(node["DimsX"]) dimsX = node["DimsX"].as<int>();
		if(node["DimsY"]) dimsY = node["DimsY"].as<int>();
		if(node["DimsZ"]) dimsZ = node["DimsZ"].as<int>();
		if(node["Intensity"]) intensity = node["Intensity"].as<float>();
		if(node["BlendDistance"]) blendDistance = node["BlendDistance"].as<float>();
		if(node["BakedData"]) bakedData = node["BakedData"].as<std::string>();
		ClampDims();
		return true;
	}

	void ClampDims(){
		dimsX = (std::clamp)(dimsX, 2, 16);
		dimsY = (std::clamp)(dimsY, 2, 16);
		dimsZ = (std::clamp)(dimsZ, 2, 16);
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoDragVec3("Size", size);
		ImGui::UndoDragInt("Probes X", &dimsX, 0.1f, 2, 16);
		ImGui::UndoDragInt("Probes Y", &dimsY, 0.1f, 2, 16);
		ImGui::UndoDragInt("Probes Z", &dimsZ, 0.1f, 2, 16);
		ClampDims();
		ImGui::UndoDragFloat("Intensity", &intensity, 0.01f, 0.0f, 16.0f);
		ImGui::UndoDragFloat("Blend Distance", &blendDistance, 0.01f, 0.0f, 100.0f);
		ImGui::UndoInputText("Baked Data", &bakedData);
		if(!runtimeStatus.empty()) ImGui::TextDisabled("%s", runtimeStatus.c_str());
		if(ImGui::Button("Bake Lighting (all probes)")){
			LightingBakeRequest::Request(LightingBakeRequest::Scope::All);
		}
		ImGui::SameLine();
		if(ImGui::Button("Bake Light Probes")){
			LightingBakeRequest::Request(LightingBakeRequest::Scope::LightProbes);
		}
	}
};

struct ReflectionProbeComponent {
	bool enabled = true;
	// 影響範囲 (World 単位、Entity の Scale を掛ける)。Box Projection の箱でもある。
	Vector3 boxSize = Vector3(10.0f, 5.0f, 10.0f);
	bool boxProjection = true;
	// 箱の外へこの距離 (m) をかけて重みを 1 → 0 にする。
	float blendDistance = 1.0f;
	float intensity = 1.0f;
	// 面の解像度 (16..256、Bake 時)。
	int resolution = 64;
	// Bake 結果 (.rprobe)。空なら未 Bake。
	std::string bakedData;

	std::string runtimeStatus;

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["BoxSize"] = boxSize;
		node["BoxProjection"] = boxProjection;
		node["BlendDistance"] = blendDistance;
		node["Intensity"] = intensity;
		node["Resolution"] = resolution;
		node["BakedData"] = bakedData;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["BoxSize"]) boxSize = node["BoxSize"].as<Vector3>();
		if(node["BoxProjection"]) boxProjection = node["BoxProjection"].as<bool>();
		if(node["BlendDistance"]) blendDistance = node["BlendDistance"].as<float>();
		if(node["Intensity"]) intensity = node["Intensity"].as<float>();
		if(node["Resolution"]) resolution = node["Resolution"].as<int>();
		if(node["BakedData"]) bakedData = node["BakedData"].as<std::string>();
		resolution = (std::clamp)(resolution, 16, 256);
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoDragVec3("Box Size", boxSize);
		ImGui::UndoCheckbox("Box Projection", &boxProjection);
		ImGui::UndoDragFloat("Blend Distance", &blendDistance, 0.01f, 0.0f, 100.0f);
		ImGui::UndoDragFloat("Intensity", &intensity, 0.01f, 0.0f, 16.0f);
		ImGui::UndoDragInt("Resolution", &resolution, 1.0f, 16, 256);
		resolution = (std::clamp)(resolution, 16, 256);
		ImGui::UndoInputText("Baked Data", &bakedData);
		if(!runtimeStatus.empty()) ImGui::TextDisabled("%s", runtimeStatus.c_str());
		if(ImGui::Button("Bake Lighting (all probes)")){
			LightingBakeRequest::Request(LightingBakeRequest::Scope::All);
		}
		ImGui::SameLine();
		if(ImGui::Button("Bake Reflection Probes")){
			LightingBakeRequest::Request(LightingBakeRequest::Scope::ReflectionProbes);
		}
	}
};

// ---- Schema (ISSUE-100) ----
#include "Scene/Schema/ComponentSchema.h"
inline void DescribeComponentSchema(schema::Tag<LightProbeGroupComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Grid of baked L2 SH irradiance probes around the entity (replaces the ambient term inside the box).";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Vec3("Size", "Box size, multiplied by the entity scale (rotation ignored).").Units("m"),
		sc::Int("DimsX", "Probes along X.").Range(2, 16),
		sc::Int("DimsY", "Probes along Y.").Range(2, 16),
		sc::Int("DimsZ", "Probes along Z.").Range(2, 16),
		sc::Float("Intensity").Min(0),
		sc::Float("BlendDistance", "Distance outside the box over which it fades back to the regular ambient.").Min(0).Units("m"),
		sc::AssetRef("BakedData", "lprobe", "Baked probe data (.lprobe); empty = not baked."),
	});
}

inline void DescribeComponentSchema(schema::Tag<ReflectionProbeComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Baked cubemap reflection probe with optional box projection.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Vec3("BoxSize", "Influence / projection box, multiplied by the entity scale.").Units("m"),
		sc::Bool("BoxProjection"),
		sc::Float("BlendDistance", "Distance outside the box over which the weight goes from 1 to 0.").Min(0).Units("m"),
		sc::Float("Intensity").Min(0),
		sc::Int("Resolution", "Cubemap face size used when baking.").Range(16, 256).Units("px"),
		sc::AssetRef("BakedData", "rprobe", "Baked cubemap (.rprobe); empty = not baked."),
	});
}