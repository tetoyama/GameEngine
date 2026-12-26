// =======================================================================
//
// cameraLook.h
//
// カメラの明るさの計算 (リニア HDR、AO)。Scene YAML では Camera の `Look`。
// 露出・Bloom・色調整・トーンマップ・AA はポストエフェクトグラフのノード (CameraPostEffectNodes.h)。
// ここに残るそれらの値は、グラフの外にあった頃の Scene と、Look から短く書く時の受け口。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include "Backends/ImGui/imgui.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Scene/Schema/ComponentSchema.h"
#include "Shader/common.hlsl"
#include "Shader/sceneLookDefine.h"

struct CameraLook {
	// false: Scene Look 導入前の描画 (sRGB 値のまま計算し、トーンマップなし)。
	bool enabled = true;

	float exposure = 0.0f;          // EV (+1 で 2 倍)
	int toneMap = SCENE_LOOK_TONEMAP_FILMIC;
	float contrast = 1.05f;
	float saturation = 1.05f;
	float temperature = 0.0f;       // -1 (寒色) .. 1 (暖色)

	float bloomIntensity = 0.35f;   // 0 で無効
	float bloomThreshold = 1.0f;    // 露出後の明るさ
	float bloomScatter = 0.7f;

	float aoIntensity = 1.2f;       // 0 で無効
	float aoRadius = 0.9f;          // m
	float contactShadow = 0.7f;     // 太陽の接触影の濃さ。0 で無効
	float contactLength = 0.2f;     // m
	float giIntensity = 1.5f;       // 画面内の間接光 (1 が 1 回の跳ね返り分。既定は残りの跳ね返りも補う)。0 で無効
	float giRadius = 8.0f;          // m
	float worldGI = 1.0f;           // 場面全体の間接光 (画面の外からも届く)。0 で無効

	float vignette = 0.2f;
	float filmGrain = 0.0f;
	bool antiAliasing = true;       // FXAA (TAA が動く間は使わない)
	float sharpness = 0.3f;

	float ExposureScale() const noexcept { return std::exp2((std::clamp)(exposure, -10.0f, 10.0f)); }
};

namespace CameraLookOperations {

inline constexpr const char* ToneMapNames[] = {"Filmic", "ACES", "Neutral", "None"};

inline YAML::Node Encode(const CameraLook& look){
	YAML::Node node;
	node["Enabled"] = look.enabled;
	node["AOIntensity"] = look.aoIntensity;
	node["AORadius"] = look.aoRadius;
	node["ContactShadow"] = look.contactShadow;
	node["ContactLength"] = look.contactLength;
	node["GIIntensity"] = look.giIntensity;
	node["GIRadius"] = look.giRadius;
	node["WorldGI"] = look.worldGI;
	return node;
}

inline void Decode(CameraLook& look, const YAML::Node& node){
	look = {};
	if(!node || !node.IsMap()) return;
	auto number = [&](const char* key, float& value, float low, float high){
		if(node[key]) value = (std::clamp)(node[key].as<float>(value), low, high);
	};
	if(node["Enabled"]) look.enabled = node["Enabled"].as<bool>(look.enabled);
	number("Exposure", look.exposure, -10.0f, 10.0f);
	if(node["ToneMap"]){
		const std::string name = node["ToneMap"].as<std::string>("");
		for(int index = 0; index < 4; ++index){
			if(name == ToneMapNames[index]) look.toneMap = index;
		}
	}
	number("Contrast", look.contrast, 0.0f, 3.0f);
	number("Saturation", look.saturation, 0.0f, 3.0f);
	number("Temperature", look.temperature, -1.0f, 1.0f);
	number("BloomIntensity", look.bloomIntensity, 0.0f, 10.0f);
	number("BloomThreshold", look.bloomThreshold, 0.0f, 100.0f);
	number("BloomScatter", look.bloomScatter, 0.0f, 1.0f);
	number("AOIntensity", look.aoIntensity, 0.0f, 8.0f);
	number("AORadius", look.aoRadius, 0.01f, 50.0f);
	number("ContactShadow", look.contactShadow, 0.0f, 1.0f);
	number("ContactLength", look.contactLength, 0.01f, 5.0f);
	number("GIIntensity", look.giIntensity, 0.0f, 8.0f);
	number("GIRadius", look.giRadius, 0.1f, 50.0f);
	number("WorldGI", look.worldGI, 0.0f, 4.0f);
	number("Vignette", look.vignette, 0.0f, 1.0f);
	number("FilmGrain", look.filmGrain, 0.0f, 1.0f);
	if(node["AntiAliasing"]) look.antiAliasing = node["AntiAliasing"].as<bool>(look.antiAliasing);
	number("Sharpness", look.sharpness, 0.0f, 1.0f);
}

inline schema::FieldDesc Schema(){
	namespace sc = schema;
	return sc::Object("Look", {
		sc::Bool("Enabled", "Linear HDR lighting with sky light, bloom and tone mapping. false = the old non-linear look."),
		sc::Float("Exposure", "Exposure in stops (+1 = twice as bright).").Range(-10, 10).Legacy(),
		sc::NameEnum("ToneMap", {"Filmic", "ACES", "Neutral", "None"}, "Curve that maps HDR to the screen.").Legacy(),
		sc::Float("Contrast").Range(0, 3).Legacy(),
		sc::Float("Saturation").Range(0, 3).Legacy(),
		sc::Float("Temperature", "White balance. Positive = warmer.").Range(-1, 1).Legacy(),
		sc::Float("BloomIntensity", "0 = off.").Range(0, 10).Legacy(),
		sc::Float("BloomThreshold", "Brightness (after exposure) where bloom starts.").Range(0, 100).Legacy(),
		sc::Float("BloomScatter", "How far the glow spreads.").Range(0, 1).Legacy(),
		sc::Float("AOIntensity", "Screen-space ambient occlusion. 0 = off.").Range(0, 8),
		sc::Float("AORadius", "Ambient occlusion radius in metres.").Range(0.01, 50),
		sc::Float("ContactShadow", "Strength of the short sun shadows where objects touch, traced on screen. 0 = off.").Range(0, 1),
		sc::Float("ContactLength", "Length of the contact shadows in metres.").Range(0.01, 5),
		sc::Float("GIIntensity", "Light bounced between surfaces on screen (one bounce, PBR materials). 0 = off.").Range(0, 8),
		sc::Float("GIRadius", "How far bounced light reaches, in metres.").Range(0.1, 50),
		sc::Float("WorldGI", "Light bounced around the whole scene within about 60 m, also from surfaces off screen, and sky light blocked by walls and roofs. Fine detail comes from GIIntensity. 0 = off.").Range(0, 4),
		sc::Float("Vignette").Range(0, 1).Legacy(),
		sc::Float("FilmGrain").Range(0, 1).Legacy(),
		sc::Bool("AntiAliasing", "FXAA. Not used while temporal anti-aliasing runs.").Legacy(),
		sc::Float("Sharpness", "Edge sharpening after anti-aliasing.").Range(0, 1).Legacy(),
	}, "Linear HDR lighting and ambient occlusion. The other keys are shortcuts that set the matching post-effect nodes when loaded.");
}

inline void Inspect(CameraLook& look){
	if(!ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen)) return;
	ImGui::PushID("CameraLook");
	ImGui::PushItemWidth(-130.0f);
	ImGui::UndoCheckbox("Linear HDR", &look.enabled);
	ImGui::BeginDisabled(!look.enabled);
	ImGui::SeparatorText("Ambient Occlusion");
	ImGui::UndoDragFloat("Intensity##AO", &look.aoIntensity, 0.01f, 0.0f, 8.0f);
	ImGui::UndoDragFloat("Radius (m)##AO", &look.aoRadius, 0.01f, 0.01f, 50.0f);
	ImGui::SeparatorText("Contact Shadow");
	ImGui::UndoDragFloat("Strength##Contact", &look.contactShadow, 0.01f, 0.0f, 1.0f);
	ImGui::UndoDragFloat("Length (m)##Contact", &look.contactLength, 0.005f, 0.01f, 5.0f);
	ImGui::SeparatorText("Indirect Light");
	ImGui::UndoDragFloat("Intensity##GI", &look.giIntensity, 0.01f, 0.0f, 8.0f);
	ImGui::UndoDragFloat("Radius (m)##GI", &look.giRadius, 0.05f, 0.1f, 50.0f);
	ImGui::SetItemTooltip("Light bounced between surfaces on the screen");
	ImGui::UndoDragFloat("Whole scene##GI", &look.worldGI, 0.01f, 0.0f, 4.0f);
	ImGui::SetItemTooltip("Bounced light from surfaces off screen too, and sky light blocked by walls and roofs");
	ImGui::EndDisabled();
	ImGui::PopItemWidth();
	ImGui::PopID();
}

} // namespace CameraLookOperations
