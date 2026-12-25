// =======================================================================
// 
// environmentMapComponent.h
// 
// =======================================================================
#pragma once

#include <algorithm>
#include <string>

#include <DirectXMath.h>

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"

// EnvironmentMapComponent
// Scene の空。背景・環境光・映り込み・霧の設定を持つ (Scene に 1 つ。最初に見つかった有効なものを使う)。
//   Sky = Texture    : 同じ Entity の TextureComponent (Equirect) を空として使う
//   Sky = Procedural : 太陽 (最初の Directional Light) の向きから大気と雲を計算する。Texture は不要
// 空の描画は Features/SceneLook。同じ Entity に空の球 (ModelRenderer) があっても、Scene Look が動く間は描かない。
class EnvironmentMapComponent {
public:
	enum class Sky { Texture = 0, Procedural = 1 };

	bool enabled = true;
	Sky sky = Sky::Texture;
	float intensity = 1.0f;             // 空の明るさ (背景と光の両方)
	DirectX::XMFLOAT3 tint{1.0f, 1.0f, 1.0f};
	float ambientIntensity = 1.0f;      // 空の拡散光
	float reflectionIntensity = 1.0f;   // 空の映り込み

	float sunDisc = 1.0f;               // 太陽の円盤の明るさ (Procedural のみ)
	float haze = 0.25f;                 // かすみ
	float cloudAmount = 0.45f;
	float cloudDensity = 0.9f;
	float cloudSpeed = 1.0f;
	DirectX::XMFLOAT3 groundColor{0.36f, 0.35f, 0.32f};

	bool fog = false;
	float fogDensity = 0.004f;          // 1/m
	float fogHeightFalloff = 0.03f;     // 1/m
	float fogStart = 15.0f;             // m
	float fogBaseHeight = 0.0f;
	float fogMaxOpacity = 1.0f;
	bool fogUseSkyColor = true;
	DirectX::XMFLOAT3 fogColor{1.0f, 1.0f, 1.0f};

	bool fogLight = false;              // 霧に差す光 (影の中には届かないので、光の筋が見える)
	float fogSunLight = 1.0f;           // 太陽の光の強さ
	float fogLocalLight = 1.0f;         // Point / Spot の強さ
	float fogAnisotropy = 0.6f;         // 光の方を向いた時に明るくなる度合い
	float fogLightDistance = 80.0f;     // 計算する距離 (m)

	YAML::Node encode(){
		YAML::Node node;
		node["enabled"] = enabled;
		node["Sky"] = sky == Sky::Procedural ? "Procedural" : "Texture";
		node["Intensity"] = intensity;
		node["Tint"] = tint;
		node["AmbientIntensity"] = ambientIntensity;
		node["ReflectionIntensity"] = reflectionIntensity;
		node["SunDisc"] = sunDisc;
		node["Haze"] = haze;
		node["CloudAmount"] = cloudAmount;
		node["CloudDensity"] = cloudDensity;
		node["CloudSpeed"] = cloudSpeed;
		node["GroundColor"] = groundColor;
		node["Fog"] = fog;
		node["FogDensity"] = fogDensity;
		node["FogHeightFalloff"] = fogHeightFalloff;
		node["FogStart"] = fogStart;
		node["FogBaseHeight"] = fogBaseHeight;
		node["FogMaxOpacity"] = fogMaxOpacity;
		node["FogUseSkyColor"] = fogUseSkyColor;
		node["FogColor"] = fogColor;
		node["FogLight"] = fogLight;
		node["FogSunLight"] = fogSunLight;
		node["FogLocalLight"] = fogLocalLight;
		node["FogAnisotropy"] = fogAnisotropy;
		node["FogLightDistance"] = fogLightDistance;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node){
		(void)context;
		auto number = [&](const char* key, float& value, float low, float high){
			if(node[key]) value = (std::clamp)(node[key].as<float>(value), low, high);
		};
		auto flag = [&](const char* key, bool& value){
			if(node[key]) value = node[key].as<bool>(value);
		};
		auto color = [&](const char* key, DirectX::XMFLOAT3& value){
			if(node[key]) value = node[key].as<DirectX::XMFLOAT3>();
		};
		flag("enabled", enabled);
		if(node["Sky"]) sky = node["Sky"].as<std::string>("") == "Procedural" ? Sky::Procedural : Sky::Texture;
		number("Intensity", intensity, 0.0f, 100.0f);
		color("Tint", tint);
		number("AmbientIntensity", ambientIntensity, 0.0f, 100.0f);
		number("ReflectionIntensity", reflectionIntensity, 0.0f, 100.0f);
		number("SunDisc", sunDisc, 0.0f, 100.0f);
		number("Haze", haze, 0.0f, 1.0f);
		number("CloudAmount", cloudAmount, 0.0f, 1.0f);
		number("CloudDensity", cloudDensity, 0.0f, 1.0f);
		number("CloudSpeed", cloudSpeed, -100.0f, 100.0f);
		color("GroundColor", groundColor);
		flag("Fog", fog);
		number("FogDensity", fogDensity, 0.0f, 10.0f);
		number("FogHeightFalloff", fogHeightFalloff, 0.0f, 10.0f);
		number("FogStart", fogStart, 0.0f, 100000.0f);
		number("FogBaseHeight", fogBaseHeight, -100000.0f, 100000.0f);
		number("FogMaxOpacity", fogMaxOpacity, 0.0f, 1.0f);
		flag("FogUseSkyColor", fogUseSkyColor);
		color("FogColor", fogColor);
		flag("FogLight", fogLight);
		number("FogSunLight", fogSunLight, 0.0f, 100.0f);
		number("FogLocalLight", fogLocalLight, 0.0f, 100.0f);
		number("FogAnisotropy", fogAnisotropy, -0.95f, 0.95f);
		number("FogLightDistance", fogLightDistance, 1.0f, 2000.0f);
		return true;
	}

	void inspector(SceneContext* context){
		(void)context;
		ImGui::PushID(this);
		ImGui::PushItemWidth(-140.0f);
		ImGui::UndoCheckbox("Enabled", &enabled);
		int mode = static_cast<int>(sky);
		if(ImGui::Combo("Sky", &mode, "Texture\0Procedural\0")) sky = static_cast<Sky>(mode);
		if(sky == Sky::Texture){
			ImGui::TextDisabled("TextureComponent のテクスチャ (Equirect) を空として使います");
		} else {
			ImGui::TextDisabled("最初の Directional Light の向きが太陽になります");
		}
		ImGui::UndoDragFloat("Intensity", &intensity, 0.01f, 0.0f, 100.0f);
		ImGui::ColorEdit3("Tint", &tint.x, ImGuiColorEditFlags_Float);
		ImGui::UndoDragFloat("Ambient", &ambientIntensity, 0.01f, 0.0f, 100.0f);
		ImGui::UndoDragFloat("Reflection", &reflectionIntensity, 0.01f, 0.0f, 100.0f);
		if(sky == Sky::Procedural){
			ImGui::SeparatorText("Atmosphere");
			ImGui::UndoDragFloat("Sun Disc", &sunDisc, 0.01f, 0.0f, 100.0f);
			ImGui::UndoDragFloat("Haze", &haze, 0.01f, 0.0f, 1.0f);
			ImGui::UndoDragFloat("Cloud Amount", &cloudAmount, 0.01f, 0.0f, 1.0f);
			ImGui::UndoDragFloat("Cloud Density", &cloudDensity, 0.01f, 0.0f, 1.0f);
			ImGui::UndoDragFloat("Cloud Speed", &cloudSpeed, 0.05f, -100.0f, 100.0f);
			ImGui::ColorEdit3("Ground Color", &groundColor.x, ImGuiColorEditFlags_Float);
		}
		ImGui::SeparatorText("Fog");
		ImGui::UndoCheckbox("Fog", &fog);
		ImGui::BeginDisabled(!fog);
		ImGui::UndoDragFloat("Density (1/m)", &fogDensity, 0.0002f, 0.0f, 10.0f);
		ImGui::UndoDragFloat("Height Falloff", &fogHeightFalloff, 0.001f, 0.0f, 10.0f);
		ImGui::UndoDragFloat("Start (m)", &fogStart, 0.1f, 0.0f, 100000.0f);
		ImGui::UndoDragFloat("Base Height", &fogBaseHeight, 0.1f, -100000.0f, 100000.0f);
		ImGui::UndoDragFloat("Max Opacity", &fogMaxOpacity, 0.01f, 0.0f, 1.0f);
		ImGui::UndoCheckbox("Use Sky Color", &fogUseSkyColor);
		ImGui::ColorEdit3(fogUseSkyColor ? "Color (tint)" : "Color", &fogColor.x, ImGuiColorEditFlags_Float);
		ImGui::UndoCheckbox("Light Shafts", &fogLight);
		ImGui::SetItemTooltip("ライトの光を霧に当てます。影になった所は暗いままなので、光の筋が見えます");
		if(fogLight){
			ImGui::UndoDragFloat("Sun Light", &fogSunLight, 0.02f, 0.0f, 100.0f);
			ImGui::UndoDragFloat("Point / Spot Light", &fogLocalLight, 0.02f, 0.0f, 100.0f);
			ImGui::UndoDragFloat("Anisotropy", &fogAnisotropy, 0.01f, -0.95f, 0.95f);
			ImGui::UndoDragFloat("Light Distance (m)", &fogLightDistance, 1.0f, 1.0f, 2000.0f);
		}
		ImGui::EndDisabled();
		ImGui::PopItemWidth();
		ImGui::PopID();
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<EnvironmentMapComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Lighting";
	desc.description = "Scene sky: background, sky light, reflections and fog. The first enabled one is used.";
	desc.Add({
		sc::Bool("enabled"),
		sc::NameEnum("Sky", {"Texture", "Procedural"},
			"Texture = equirectangular TextureComponent of this entity. Procedural = atmosphere and clouds computed from the first directional light."),
		sc::Float("Intensity", "Brightness of the sky (background and light).").Range(0, 100),
		sc::Color("Tint", 3, "Multiplies the sky colour."),
		sc::Float("AmbientIntensity", "Diffuse light from the sky. Replaces the lights' Ambient on PBR materials.").Range(0, 100),
		sc::Float("ReflectionIntensity", "Sky reflections on PBR materials.").Range(0, 100),
		sc::Float("SunDisc", "Brightness of the visible sun (Procedural).").Range(0, 100),
		sc::Float("Haze", "Atmospheric haze (Procedural).").Range(0, 1),
		sc::Float("CloudAmount", "Cloud cover (Procedural).").Range(0, 1),
		sc::Float("CloudDensity", "Cloud opacity (Procedural).").Range(0, 1),
		sc::Float("CloudSpeed", "Cloud movement (Procedural). 0 = still.").Range(-100, 100),
		sc::Color("GroundColor", 3, "Colour below the horizon (Procedural)."),
		sc::Bool("Fog", "Exponential height fog."),
		sc::Float("FogDensity", "Fog density at the base height (1/m).").Range(0, 10),
		sc::Float("FogHeightFalloff", "How quickly fog thins with height (1/m).").Range(0, 10),
		sc::Float("FogStart", "Distance where fog starts (m).").Min(0),
		sc::Float("FogBaseHeight", "Height of full density (m)."),
		sc::Float("FogMaxOpacity").Range(0, 1),
		sc::Bool("FogUseSkyColor", "Take the fog colour from the horizon; FogColor then tints it."),
		sc::Color("FogColor", 3),
		sc::Bool("FogLight", "Light the fog with the scene's lights. Shadows cut it, which makes light shafts. Needs Fog."),
		sc::Float("FogSunLight", "Strength of directional light in the fog.").Range(0, 100),
		sc::Float("FogLocalLight", "Strength of point and spot lights in the fog.").Range(0, 100),
		sc::Float("FogAnisotropy", "Forward scattering: 0 = even, near 1 = bright only when looking towards the light.").Range(-0.95, 0.95),
		sc::Float("FogLightDistance", "How far the lit fog is computed (m).").Range(1, 2000),
	});
}
