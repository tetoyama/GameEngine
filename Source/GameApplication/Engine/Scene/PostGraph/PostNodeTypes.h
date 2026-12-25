// =======================================================================
//
// PostNodeTypes.h
//
// カメラのポストエフェクトグラフで使えるノードの一覧 (std のみ)。
// 保存名・入力・調整値・既定値をここだけで決め、Inspector / 保存 / コンパイラ / Schema が共有する。
// 値は float 12 個の並びで持ち、Shader の命令の A / B / C へそのまま渡す。
//
// =======================================================================
#pragma once

#include <array>
#include <span>
#include <string_view>

enum class PostNodeKind : int {
	Shader,           // .cso を直接指定する
	// Source
	Depth, Normal, Albedo, Color, Gradient, Noise, Image, GBuffer,
	// Color
	Exposure, AutoExposure, ColorAdjust, LiftGammaGain, ColorFilter, ToneMap,
	Invert, Posterize, GradientMap, Threshold, Lut,
	// Lens
	Bloom, Vignette, ChromaticAberration, LensDistortion, DepthOfField, MotionBlur, FilmGrain,
	// Blur
	Blur, DirectionalBlur, RadialBlur, Sharpen, AntiAliasing,
	// Stylize
	Pixelate, Outline, Scanlines, Dither, Fog,
	// Combine
	Blend,
	Count
};

inline constexpr int kPostNodeValueCount = 12;
using PostNodeValues = std::array<float, kPostNodeValueCount>;

enum class PostParamType { Number, Color, Choice, Toggle };

struct PostParam {
	const char* key;            // YAML のキー
	int slot;                   // 値の先頭
	PostParamType type = PostParamType::Number;
	float low = 0.0f;
	float high = 1.0f;
	std::array<float, 3> value{};   // 既定値
	const char* choices = nullptr;  // Choice: "A\0B\0" (ImGui::Combo と同じ並び)
	const char* tip = nullptr;
};

struct PostNodeType {
	PostNodeKind kind;
	const char* name;           // YAML の Type
	const char* label;
	const char* category;
	const char* tip;
	std::span<const char* const> inputs;
	std::span<const PostParam> params;
	bool sceneView = false;     // Editor View でも掛ける (色と明るさのノード)
	bool image = false;         // 画像を 1 枚持つ
	std::span<const char* const> outputs{};   // 空なら出力は "Out" 1 つ
};

namespace postnode {

inline constexpr const char* kIn[] = {"Color"};
inline constexpr const char* kBlendIn[] = {"A", "B", "Mask"};
// 並びは PostEffectGBufferSlot_* と同じ。
inline constexpr const char* kGBufferOut[] = {"Albedo", "Normal", "Position", "Material", "Emissive", "Param", "Depth"};

inline constexpr PostParam Num(const char* key, int slot, float value, float low, float high, const char* tip = nullptr){
	return {key, slot, PostParamType::Number, low, high, {value, 0, 0}, nullptr, tip};
}
inline constexpr PostParam Rgb(const char* key, int slot, float r, float g, float b, float high = 1.0f){
	return {key, slot, PostParamType::Color, 0, high, {r, g, b}};
}

inline constexpr PostParam kDepth[] = {Num("Near", 0, 0, 0, 10000, "Distance drawn as black (m)"), Num("Far", 1, 50, 0.01f, 10000, "Distance drawn as white (m)")};
inline constexpr PostParam kColor[] = {Rgb("Color", 0, 1, 1, 1)};
inline constexpr PostParam kGradient[] = {Rgb("Start", 0, 0, 0, 0), Num("Angle", 3, 90, -360, 360, "Degrees. 90 = top to bottom"), Rgb("End", 4, 1, 1, 1),
	{"Shape", 7, PostParamType::Choice, 0, 1, {}, "Linear\0Radial\0"}};
inline constexpr PostParam kNoise[] = {Num("Scale", 0, 8, 0.1f, 500), Num("Speed", 1, 0, 0, 20), Num("Contrast", 2, 1, 0, 8)};
inline constexpr PostParam kImage[] = {Num("TilingX", 0, 1, 0.01f, 100), Num("TilingY", 1, 1, 0.01f, 100), Num("ScrollX", 2, 0, -10, 10), Num("ScrollY", 3, 0, -10, 10)};

inline constexpr PostParam kExposure[] = {Num("EV", 0, 0, -10, 10, "+1 = twice as bright")};
inline constexpr PostParam kAutoExposure[] = {Num("Compensation", 0, 0, -8, 8, "Extra stops after metering"), Num("MinEV", 1, -2, -10, 10, "Most it may darken"),
	Num("MaxEV", 2, 2, -10, 10, "Most it may brighten"), Num("Speed", 3, 1.5f, 0.05f, 20, "How fast it adapts")};
inline constexpr PostParam kColorAdjust[] = {Num("Contrast", 0, 1, 0, 3), Num("Saturation", 1, 1, 0, 3), Num("Temperature", 2, 0, -1, 1, "+ = warmer"),
	Num("Tint", 3, 0, -1, 1, "+ = magenta, - = green"), Num("Hue", 4, 0, -180, 180, "Degrees"), Num("Brightness", 5, 1, 0, 8)};
inline constexpr PostParam kLiftGammaGain[] = {Rgb("Lift", 0, 0, 0, 0), Rgb("Gamma", 4, 1, 1, 1, 4), Rgb("Gain", 8, 1, 1, 1, 4)};
inline constexpr PostParam kColorFilter[] = {Rgb("Color", 0, 1, 1, 1), Num("Amount", 3, 1, 0, 1)};
inline constexpr PostParam kToneMap[] = {{"Mode", 0, PostParamType::Choice, 0, 3, {}, "Filmic\0ACES\0Neutral\0None\0"}};
inline constexpr PostParam kAmount[] = {Num("Amount", 0, 1, 0, 1)};
inline constexpr PostParam kPosterize[] = {Num("Levels", 0, 6, 2, 64)};
inline constexpr PostParam kGradientMap[] = {Rgb("Dark", 0, 0.05f, 0.03f, 0.2f), Num("Amount", 3, 1, 0, 1), Rgb("Light", 4, 1, 0.85f, 0.6f)};
inline constexpr PostParam kThreshold[] = {Num("Level", 0, 0.5f, 0, 1), Num("Softness", 1, 0.1f, 0, 1)};
inline constexpr PostParam kLut[] = {Num("Amount", 0, 1, 0, 1)};

inline constexpr PostParam kBloom[] = {Num("Intensity", 0, 0.35f, 0, 10), Num("Threshold", 1, 1, 0, 100), Num("Scatter", 2, 0.7f, 0, 1, "How far the glow spreads")};
inline constexpr PostParam kVignette[] = {Num("Amount", 0, 0.2f, 0, 1), Num("Size", 1, 1, 0.1f, 4, "Larger keeps more of the middle clear"), Rgb("Color", 4, 0, 0, 0)};
inline constexpr PostParam kChromatic[] = {Num("Amount", 0, 0.004f, 0, 0.1f)};
inline constexpr PostParam kDistortion[] = {Num("Amount", 0, 0.15f, -1, 1, "+ = barrel, - = pincushion"), Num("Zoom", 1, 1, 0.5f, 2)};
inline constexpr PostParam kDof[] = {Num("Focus", 0, 10, 0.01f, 10000, "Sharp distance (m)"), Num("Range", 1, 5, 0, 1000, "Depth that stays sharp (m)"),
	Num("Falloff", 2, 15, 0.01f, 1000, "Distance to full blur (m)"), Num("Radius", 3, 12, 0, 40, "Blur size in pixels at 1080p")};
inline constexpr PostParam kGrain[] = {Num("Amount", 0, 0.2f, 0, 1)};

inline constexpr PostParam kBlur[] = {Num("Radius", 0, 8, 0, 64, "Pixels at 1080p")};
inline constexpr PostParam kDirectional[] = {Num("Length", 0, 24, 0, 200, "Pixels at 1080p"), Num("Angle", 1, 0, -360, 360, "Degrees")};
inline constexpr PostParam kRadial[] = {Num("Amount", 0, 0.1f, 0, 1), Num("CenterX", 1, 0.5f, 0, 1), Num("CenterY", 2, 0.5f, 0, 1)};
inline constexpr PostParam kSharpen[] = {Num("Amount", 0, 0.3f, 0, 1)};
inline constexpr PostParam kAntiAlias[] = {{"FXAA", 0, PostParamType::Toggle, 0, 1, {1, 0, 0}, nullptr, "Skipped while temporal anti-aliasing runs"},
	Num("Sharpness", 1, 0.3f, 0, 1)};

inline constexpr PostParam kPixelate[] = {Num("Size", 0, 6, 1, 128, "Pixels at 1080p")};
inline constexpr PostParam kOutline[] = {Num("Thickness", 0, 1, 0.5f, 8, "Pixels at 1080p"), Num("Depth", 1, 1, 0, 10, "Edges between near and far"),
	Num("Normal", 2, 1, 0, 10, "Edges between faces"), Num("Amount", 3, 1, 0, 1), Rgb("Color", 4, 0, 0, 0)};
inline constexpr PostParam kScanlines[] = {Num("Count", 0, 270, 10, 2000), Num("Strength", 1, 0.25f, 0, 1), Num("Speed", 2, 0, -10, 10)};
inline constexpr PostParam kDither[] = {Num("Levels", 0, 4, 2, 32), Num("Size", 1, 2, 1, 16, "Pixels at 1080p")};
inline constexpr PostParam kFog[] = {Num("Start", 0, 10, 0, 10000), Num("End", 1, 100, 0.01f, 10000), Num("Density", 2, 1, 0, 1), Num("Curve", 3, 1, 0.1f, 8),
	Rgb("Color", 4, 0.7f, 0.75f, 0.8f)};
inline constexpr PostParam kBlend[] = {{"Mode", 0, PostParamType::Choice, 0, 7, {}, "Normal\0Add\0Multiply\0Screen\0Overlay\0Lighten\0Darken\0Difference\0"},
	Num("Amount", 1, 1, 0, 1)};

inline constexpr PostParam kMotion[] = {Num("Shutter", 0, 0.5f, 0, 1, "How much of the frame the shutter stays open. 0.5 = film camera"),
	Num("MaxLength", 1, 5, 0.1f, 20, "Longest streak, in percent of the picture height")};

using K = PostNodeKind;
inline constexpr PostNodeType kTypes[] = {
	{K::Shader, "Shader", "Custom Shader", "Shader", "Runs a compiled pixel shader (.cso)", kIn, {}},
	{K::Depth, "Depth", "Depth", "Source", "Distance from the camera, black to white", {}, kDepth},
	{K::Normal, "Normal", "Normal", "Source", "Surface direction", {}, {}},
	{K::Albedo, "Albedo", "Base Color", "Source", "Surface colour without lighting", {}, {}},
	{K::Color, "Color", "Color", "Source", "One flat colour", {}, kColor},
	{K::Gradient, "Gradient", "Gradient", "Source", "Two colours, straight or round", {}, kGradient},
	{K::Noise, "Noise", "Noise", "Source", "Soft moving noise", {}, kNoise},
	{K::Image, "Image", "Image", "Source", "A picture file (dirt, frame, pattern)", {}, kImage, false, true},
	{K::GBuffer, "GBuffer", "GBuffer", "Source", "Every surface buffer on its own pin, unprocessed. Connect them to the texture inputs of a Custom Shader", {}, {}, false, false, kGBufferOut},

	{K::Exposure, "Exposure", "Exposure", "Color", "Brightness in stops", kIn, kExposure, true},
	{K::AutoExposure, "AutoExposure", "Auto Exposure", "Color", "Adapts to how bright the picture is", kIn, kAutoExposure},
	{K::ColorAdjust, "ColorAdjust", "Color Adjust", "Color", "Contrast, saturation, white balance, hue", kIn, kColorAdjust, true},
	{K::LiftGammaGain, "LiftGammaGain", "Lift Gamma Gain", "Color", "Tints shadows, middle tones and highlights", kIn, kLiftGammaGain, true},
	{K::ColorFilter, "ColorFilter", "Color Filter", "Color", "Multiplies by a colour", kIn, kColorFilter, true},
	{K::ToneMap, "ToneMap", "Tone Map", "Color", "Turns HDR into the colours of the screen", kIn, kToneMap, true},
	{K::Invert, "Invert", "Invert", "Color", "Negative", kIn, kAmount},
	{K::Posterize, "Posterize", "Posterize", "Color", "Fewer colour steps", kIn, kPosterize},
	{K::GradientMap, "GradientMap", "Gradient Map", "Color", "Replaces dark and light with two colours", kIn, kGradientMap},
	{K::Threshold, "Threshold", "Threshold", "Color", "Black and white by brightness. Useful as a mask", kIn, kThreshold},
	{K::Lut, "LUT", "Color LUT", "Color", "Colour table in a strip image (256x16, 1024x32)", kIn, kLut, true, true},

	{K::Bloom, "Bloom", "Bloom", "Lens", "Glow around bright parts", kIn, kBloom, true},
	{K::Vignette, "Vignette", "Vignette", "Lens", "Darkens the corners", kIn, kVignette, true},
	{K::ChromaticAberration, "ChromaticAberration", "Chromatic Aberration", "Lens", "Colour fringes towards the edges", kIn, kChromatic},
	{K::LensDistortion, "LensDistortion", "Lens Distortion", "Lens", "Bends the picture", kIn, kDistortion},
	{K::DepthOfField, "DepthOfField", "Depth of Field", "Lens", "Blurs what is out of focus", kIn, kDof},
	{K::MotionBlur, "MotionBlur", "Motion Blur", "Lens", "Streaks along the movement of the camera and of objects", kIn, kMotion},
	{K::FilmGrain, "FilmGrain", "Film Grain", "Lens", "Moving grain", kIn, kGrain, true},

	{K::Blur, "Blur", "Blur", "Blur", "Soft round blur", kIn, kBlur},
	{K::DirectionalBlur, "DirectionalBlur", "Directional Blur", "Blur", "Streaks in one direction", kIn, kDirectional},
	{K::RadialBlur, "RadialBlur", "Radial Blur", "Blur", "Streaks from a point", kIn, kRadial},
	{K::Sharpen, "Sharpen", "Sharpen", "Blur", "Crisper edges", kIn, kSharpen},
	{K::AntiAliasing, "AntiAliasing", "Anti-Aliasing", "Blur", "Smooths jagged edges (FXAA)", kIn, kAntiAlias, true},

	{K::Pixelate, "Pixelate", "Pixelate", "Stylize", "Big square pixels", kIn, kPixelate},
	{K::Outline, "Outline", "Outline", "Stylize", "Lines around shapes", kIn, kOutline},
	{K::Scanlines, "Scanlines", "Scanlines", "Stylize", "Old display lines", kIn, kScanlines},
	{K::Dither, "Dither", "Dither", "Stylize", "Retro dot pattern with few colours", kIn, kDither},
	{K::Fog, "Fog", "Distance Fog", "Stylize", "Fades to a colour with distance", kIn, kFog},

	{K::Blend, "Blend", "Blend", "Combine", "Puts B over A. Mask limits where", kBlendIn, kBlend},
};
static_assert(std::size(kTypes) == static_cast<std::size_t>(PostNodeKind::Count));

constexpr bool TypesInOrder(){
	for(std::size_t index = 0; index < std::size(kTypes); ++index){
		if(kTypes[index].kind != static_cast<PostNodeKind>(index)) return false;
	}
	return true;
}
static_assert(TypesInOrder());

// 既製の Shader (Custom Shader ノードに入れる値)。
struct ShaderPreset {
	const char* label;
	const char* file;
	int inputs;
	std::array<float, 4> param;
	std::array<const char*, 4> names;
	float scale = 1.0f;
	std::array<int, 4> gbuffer{-1, -1, -1, -1};   // t1.. へつなぐ GBuffer の出力
};
inline constexpr ShaderPreset kPresets[] = {
	{"God Rays", "GodLay", 1, {0.3f, 0, 1, 0.97f}, {"Intensity", nullptr, "Exposure", "Decay"}},
	{"Lens Flare", "LensFlare", 1, {1, 0.4f, 0.4f, 0.35f}, {"Intensity", "Halo", "Ghosts", "Spacing"}},
	{"Reflections (SSR)", "SSR", 1, {32, 0.25f, 0.6f, 0}, {"Steps", "Step Size", "Thickness", nullptr}},
	{"Occlusion Mask (SSAO)", "SSAO", 1, {0.6f, 0.03f, 1.6f, 0}, {"Radius", "Bias", "Strength", "Distance"}, 0.5f},
	{"Occlusion Apply", "SSAOComposite", 2, {0, 0, 0, 0}, {"Distance", nullptr, nullptr, nullptr}},
	{"Oil Painting", "Kuwahara", 1, {4, 0, 0, 0}, {"Radius", nullptr, nullptr, nullptr}},
	{"Glitch", "Glitch", 1, {0, 0, 0, 0}, {nullptr, nullptr, nullptr, nullptr}},
	{"Outline by Shader ID", "OutlineByShaderID", 1, {1, 1, 0, 0}, {"Shader ID", "Width", nullptr, nullptr}},
	{"Bright Pass", "BrightPass", 1, {0.9f, 0.45f, 0, 0}, {"Threshold", "Softness", nullptr, nullptr}, 0.5f},
	{"Height Fog", "HeightFog", 1, {0, 0, 0, 0}, {nullptr, nullptr, nullptr, nullptr}, 1.0f, {2, 6, -1, -1}},
};

} // namespace postnode

constexpr const PostNodeType& PostNodeInfo(PostNodeKind kind){
	const int index = static_cast<int>(kind);
	return postnode::kTypes[index >= 0 && index < static_cast<int>(PostNodeKind::Count) ? index : 0];
}

constexpr const PostNodeType* FindPostNode(std::string_view name){
	for(const PostNodeType& type : postnode::kTypes){
		if(name == type.name) return &type;
	}
	return nullptr;
}

constexpr PostNodeValues DefaultPostNodeValues(PostNodeKind kind){
	PostNodeValues values{};
	for(const PostParam& param : PostNodeInfo(kind).params){
		const int count = param.type == PostParamType::Color ? 3 : 1;
		for(int index = 0; index < count; ++index) values[param.slot + index] = param.value[index];
	}
	return values;
}
