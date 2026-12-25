// =======================================================================
//
// MaterialNodeTypes.h
//
// 材質グラフ (.matgraph) で使えるノードの一覧 (std のみ)。
// 保存名・入出力・既定値・HLSL をここだけで決め、エディタ / 保存 / コンパイラが共有する。
//
//   code の書き方
//     "$0 * $1"          入力から出力を作る式。出力が複数なら ; で区切る
//     "@MG_Fresnel"      Shader/MaterialGraph/Nodes.hlsli の関数。(入力..., 出力...) の順に渡す
//     $m = mode の番号、$t = 画像、g = 画素の情報 (GraphInput)
//   大きさ 0 のピンは、つないだ物に合わせて 1 - 4 成分になる。
//
// =======================================================================
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <span>
#include <string_view>

namespace matgraph {

struct Pin {
	const char* name;
	int size = 1;                        // 成分の数。0 = つないだ物に合わせる
	std::array<float, 4> value{};        // つないでいない時の値
	const char* source = nullptr;        // つないでいない時に使う式 (値の欄は出さない)
	bool color = false;
};

struct NodeType {
	const char* name;                    // 保存名
	const char* label;
	const char* category;
	const char* tip;
	std::span<const Pin> inputs;
	std::span<const Pin> outputs;
	const char* code = "";
	const char* modes = nullptr;         // "A\0B\0" (ImGui::Combo と同じ並び)
	bool image = false;                  // 画像を 1 枚持つ
	bool parameter = false;              // 名前を付けると、材質ごとに変えられる値になる
	bool text = false;                   // HLSL を書き込むノード
	bool scene = false;                  // 後ろに描かれた画面を読む (Forward で描く)
};

namespace types {

inline constexpr Pin Dyn(const char* name, float value = 0.0f){ return {name, 0, {value, value, value, value}}; }
inline constexpr Pin Num(const char* name, float value = 0.0f){ return {name, 1, {value}}; }
inline constexpr Pin Vec2(const char* name, float x, float y){ return {name, 2, {x, y}}; }
inline constexpr Pin Rgb(const char* name, float r, float g, float b){ return {name, 3, {r, g, b}, nullptr, true}; }
inline constexpr Pin From(const char* name, int size, const char* source){ return {name, size, {}, source}; }

// ---- 出力 ----
inline constexpr Pin kSurface[] = {From("BaseColor", 3, ""), From("Normal", 3, ""), From("Metallic", 1, ""), From("Roughness", 1, ""),
	From("AO", 1, ""), From("Emissive", 3, ""), From("Opacity", 1, ""), From("WorldOffset", 3, "")};

inline constexpr Pin kOut1[] = {Num("Out")};
inline constexpr Pin kOut2[] = {Vec2("Out", 0, 0)};
inline constexpr Pin kOut3[] = {Rgb("Out", 0, 0, 0)};
inline constexpr Pin kOut4[] = {{"Out", 4}};
inline constexpr Pin kOutD[] = {Dyn("Out")};
inline constexpr Pin kOutUv[] = {Vec2("UV", 0, 0)};
inline constexpr Pin kOutNormal[] = {{"Normal", 3}};

// ---- 値 ----
inline constexpr Pin kNumber[] = {Num("Value", 1)};
inline constexpr Pin kVector2[] = {Vec2("Value", 0, 0)};
inline constexpr Pin kVector3[] = {{"Value", 3}};
inline constexpr Pin kColor[] = {Rgb("Color", 1, 1, 1), Num("Strength", 1)};

// ---- 画素の情報 ----
inline constexpr Pin kXyz[] = {{"XYZ", 3}, Num("X"), Num("Y"), Num("Z")};
inline constexpr Pin kVertexColor[] = {{"RGB", 3}, Num("R"), Num("G"), Num("B"), Num("A")};
inline constexpr Pin kUvOut[] = {Vec2("UV", 0, 0), Num("U"), Num("V")};
inline constexpr Pin kTimeIn[] = {Num("Speed", 1)};
inline constexpr Pin kTimeOut[] = {Num("Time"), Num("Sine"), Num("Pulse")};
inline constexpr Pin kDistanceIn[] = {Num("Near", 0), Num("Far", 50)};
inline constexpr Pin kDistanceOut[] = {Num("Meters"), Num("Fade")};
inline constexpr Pin kSceneColorIn[] = {Vec2("Offset", 0, 0), Num("Blur", 0)};
inline constexpr Pin kMaterialOut[] = {{"BaseColor", 3}, Num("Metallic"), Num("Roughness"), Num("AO"), {"Emissive", 3}, Num("Opacity")};

// ---- 画像 ----
inline constexpr Pin kUvIn[] = {From("UV", 2, "g.uv")};
inline constexpr Pin kImageOut[] = {{"RGB", 3}, Num("R"), Num("G"), Num("B"), Num("A")};
inline constexpr Pin kNormalMapIn[] = {From("UV", 2, "g.uv"), Num("Strength", 1)};
inline constexpr Pin kTriplanarIn[] = {From("Position", 3, "g.worldPosition"), From("WorldNormal", 3, "g.worldNormal"), Num("Tiling", 1), Num("Sharpness", 4)};
inline constexpr Pin kFlipbookIn[] = {From("UV", 2, "g.uv"), Num("Columns", 4), Num("Rows", 4), Num("Frame", 0)};

// ---- UV ----
inline constexpr Pin kTilingIn[] = {From("UV", 2, "g.uv"), Vec2("Tiling", 1, 1), Vec2("Offset", 0, 0)};
inline constexpr Pin kPannerIn[] = {From("UV", 2, "g.uv"), Vec2("Speed", 0.1f, 0)};
inline constexpr Pin kRotateIn[] = {From("UV", 2, "g.uv"), Num("Degrees", 0), Vec2("Center", 0.5f, 0.5f)};
inline constexpr Pin kPolarIn[] = {From("UV", 2, "g.uv"), Vec2("Center", 0.5f, 0.5f)};
inline constexpr Pin kPolarOut[] = {Vec2("UV", 0, 0), Num("Radius"), Num("Angle")};
inline constexpr Pin kTwirlIn[] = {From("UV", 2, "g.uv"), Num("Strength", 4), Vec2("Center", 0.5f, 0.5f)};
inline constexpr Pin kWorldUvIn[] = {Num("Tiling", 1)};
inline constexpr Pin kParallaxIn[] = {From("UV", 2, "g.uv"), Num("Height", 0.5f), Num("Depth", 0.05f)};

// ---- 計算 ----
inline constexpr Pin kOne[] = {Dyn("In")};
inline constexpr Pin kAdd[] = {Dyn("A"), Dyn("B")};
inline constexpr Pin kMul[] = {Dyn("A", 1), Dyn("B", 1)};
inline constexpr Pin kPower[] = {Dyn("In"), Num("Exponent", 2)};
inline constexpr Pin kLerp[] = {Dyn("A"), Dyn("B", 1), Num("T", 0.5f)};
inline constexpr Pin kClamp[] = {Dyn("In"), Num("Min", 0), Num("Max", 1)};
inline constexpr Pin kStep[] = {Num("Edge", 0.5f), Dyn("In")};
inline constexpr Pin kSmooth[] = {Dyn("In"), Num("Low", 0), Num("High", 1)};
inline constexpr Pin kRemap[] = {Dyn("In"), Num("InLow", 0), Num("InHigh", 1), Num("OutLow", 0), Num("OutHigh", 1)};
inline constexpr Pin kWave[] = {Dyn("In"), Num("Frequency", 1)};
inline constexpr Pin kCompare[] = {Num("A"), Num("B", 0.5f), Dyn("Greater", 1), Dyn("Less")};
inline constexpr Pin kSplitIn[] = {{"In", 4}};
inline constexpr Pin kSplitOut[] = {Num("X"), Num("Y"), Num("Z"), Num("W")};
inline constexpr Pin kCombineIn[] = {Num("X"), Num("Y"), Num("Z"), Num("W")};
inline constexpr Pin kCombineOut[] = {{"XYZW", 4}, {"XYZ", 3}, {"XY", 2}};
inline constexpr Pin kVectorPair[] = {{"A", 3}, {"B", 3}};
inline constexpr Pin kVectorOne[] = {{"In", 3}};

// ---- 色 ----
inline constexpr Pin kAdjustIn[] = {Rgb("Color", 1, 1, 1), Num("Hue", 0), Num("Saturation", 1), Num("Contrast", 1), Num("Brightness", 1)};
inline constexpr Pin kBlendIn[] = {Rgb("Base", 0, 0, 0), Rgb("Top", 1, 1, 1), Num("Amount", 1)};
inline constexpr Pin kGradientIn[] = {Num("T", 0.5f), Rgb("Low", 0, 0, 0), Rgb("Middle", 0.5f, 0.5f, 0.5f), Rgb("High", 1, 1, 1), Num("Center", 0.5f)};

// ---- 模様 ----
inline constexpr Pin kNoiseIn[] = {From("UV", 2, "g.uv"), Num("Scale", 8), Num("Detail", 4)};
inline constexpr Pin kNoise3In[] = {From("Position", 3, "g.worldPosition"), Num("Scale", 1), Num("Detail", 4)};
inline constexpr Pin kVoronoiIn[] = {From("UV", 2, "g.uv"), Num("Scale", 8), Num("Phase", 0)};
inline constexpr Pin kVoronoiOut[] = {Num("Distance"), Num("Edge"), Num("Cell")};
inline constexpr Pin kCheckerIn[] = {From("UV", 2, "g.uv"), Num("Scale", 4)};
inline constexpr Pin kBrickIn[] = {From("UV", 2, "g.uv"), Vec2("Count", 4, 8), Num("Gap", 0.05f), Num("Shift", 0.5f)};
inline constexpr Pin kBrickOut[] = {Num("Mask"), Num("Cell")};
inline constexpr Pin kStripesIn[] = {From("UV", 2, "g.uv"), Num("Count", 8), Num("Degrees", 0), Num("Width", 0.5f)};
inline constexpr Pin kDotsIn[] = {From("UV", 2, "g.uv"), Num("Count", 8), Num("Radius", 0.3f), Num("Softness", 0.02f)};

// ---- 表面 ----
inline constexpr Pin kFresnelIn[] = {From("WorldNormal", 3, "g.worldNormal"), Num("Power", 4)};
inline constexpr Pin kSlopeIn[] = {From("WorldNormal", 3, "g.worldNormal"), Num("Level", 0.7f), Num("Softness", 0.15f)};
inline constexpr Pin kNormalPair[] = {{"A", 3, {0, 0, 1}}, {"B", 3, {0, 0, 1}}};
inline constexpr Pin kNormalStrength[] = {{"Normal", 3, {0, 0, 1}}, Num("Strength", 1)};
inline constexpr Pin kHeightNormal[] = {Num("Height"), Num("Depth", 0.02f)};
inline constexpr Pin kToWorld[] = {{"Normal", 3, {0, 0, 1}}};
inline constexpr Pin kDissolveIn[] = {Num("Pattern", 0.5f), Num("Amount", 0.5f), Num("EdgeWidth", 0.06f)};
inline constexpr Pin kDissolveOut[] = {Num("Opacity"), Num("Edge")};

inline constexpr Pin kCustomIn[] = {{"A", 4}, {"B", 4}, {"C", 4}, {"D", 4}};

inline constexpr NodeType kAll[] = {
	{"Output", "Surface", "Output", "What the surface looks like. Pins left empty keep the values of the material and its textures", kSurface, {}},

	{"Number", "Number", "Value", "One number. Give it a name to change it per material", kNumber, kOut1, "$0", nullptr, false, true},
	{"Vector2", "Vector 2", "Value", "Two numbers", kVector2, kOut2, "$0", nullptr, false, true},
	{"Vector3", "Vector 3", "Value", "Three numbers", kVector3, kOut3, "$0", nullptr, false, true},
	{"Color", "Color", "Value", "A colour. Strength above 1 glows when used as Emissive", kColor, kOut3, "$0 * $1", nullptr, false, true},

	{"UV", "UV", "Input", "Texture coordinates of the model", {}, kUvOut, "g.uv; g.uv.x; g.uv.y"},
	{"Time", "Time", "Input", "Seconds since the start, a wave (-1 to 1) and a pulse (0 to 1)", kTimeIn, kTimeOut, "g.time * $0; sin(g.time * $0); sin(g.time * $0) * 0.5f + 0.5f"},
	{"WorldPosition", "World Position", "Input", "Where the surface is in the scene (m)", {}, kXyz, "g.worldPosition; g.worldPosition.x; g.worldPosition.y; g.worldPosition.z"},
	{"WorldNormal", "World Normal", "Input", "Which way the surface faces", {}, kXyz, "g.worldNormal; g.worldNormal.x; g.worldNormal.y; g.worldNormal.z"},
	{"ViewDirection", "View Direction", "Input", "From the surface to the camera", {}, kXyz, "g.viewDirection; g.viewDirection.x; g.viewDirection.y; g.viewDirection.z"},
	{"VertexColor", "Vertex Color", "Input", "Colour painted on the model", {}, kVertexColor, "g.vertexColor.rgb; g.vertexColor.r; g.vertexColor.g; g.vertexColor.b; g.vertexColor.a"},
	{"CameraDistance", "Camera Distance", "Input", "Metres from the camera, and 0 to 1 between Near and Far", kDistanceIn, kDistanceOut,
		"distance(CameraPosition.xyz, g.worldPosition); saturate((distance(CameraPosition.xyz, g.worldPosition) - $0) / max($1 - $0, 1.0e-4f))"},
	{"SceneColor", "Scene Color", "Input", "What is already drawn behind the surface, for glass, heat haze and lenses. Offset and Blur are parts of the screen height (0.02 = 2%). Connect to Emissive with a black BaseColor",
		kSceneColorIn, kOut3, "MG_SceneColor(s, $0, $1)", nullptr, false, false, false, true},
	{"Material", "Material Values", "Input", "The colour, maps and layers already set on the material and texture components", {}, kMaterialOut,
		"g.baseColor; g.metallic; g.roughness; g.ao; g.emissive; g.opacity"},

	{"Image", "Image", "Texture", "A picture", kUvIn, kImageOut, "@MG_Image", nullptr, true, true},
	{"NormalMap", "Normal Map", "Texture", "Bumps from a normal map. Connect to Normal", kNormalMapIn, kOutNormal, "@MG_NormalMap", nullptr, true, true},
	{"Triplanar", "Triplanar Image", "Texture", "A picture laid on from three sides, so no UV is needed", kTriplanarIn, kImageOut, "@MG_Triplanar", nullptr, true, true},
	{"Flipbook", "Flipbook", "Texture", "One frame of a picture with many frames", kFlipbookIn, kOutUv, "MG_Flipbook($0, $1, $2, $3)"},

	{"TilingOffset", "Tiling Offset", "UV", "Repeats and moves the picture", kTilingIn, kOutUv, "$0 * $1 + $2"},
	{"Panner", "Panner", "UV", "Scrolls with time", kPannerIn, kOutUv, "$0 + $1 * g.time"},
	{"Rotate", "Rotate", "UV", "Turns the picture", kRotateIn, kOutUv, "MG_Rotate($0, $1, $2)"},
	{"Polar", "Polar", "UV", "Wraps the picture around a point", kPolarIn, kPolarOut, "@MG_Polar"},
	{"Twirl", "Twirl", "UV", "Twists the picture around a point", kTwirlIn, kOutUv, "MG_Twirl($0, $1, $2)"},
	{"WorldUV", "World UV", "UV", "Flat coordinates on the ground, joined across objects", kWorldUvIn, kOutUv, "g.worldPosition.xz * $0"},
	{"Parallax", "Parallax", "UV", "Shifts the picture so high parts stand out", kParallaxIn, kOutUv, "MG_Parallax(g, $0, $1, $2)"},

	{"Add", "Add", "Math", "A + B", kAdd, kOutD, "$0 + $1"},
	{"Subtract", "Subtract", "Math", "A - B", kAdd, kOutD, "$0 - $1"},
	{"Multiply", "Multiply", "Math", "A x B", kMul, kOutD, "$0 * $1"},
	{"Divide", "Divide", "Math", "A / B (0 when B is 0)", kMul, kOutD, "MG_Divide($0, $1)"},
	{"Power", "Power", "Math", "In to the power of Exponent", kPower, kOutD, "pow(max($0, 0.0f), $1)"},
	{"Minimum", "Minimum", "Math", "The smaller one", kAdd, kOutD, "min($0, $1)"},
	{"Maximum", "Maximum", "Math", "The larger one", kAdd, kOutD, "max($0, $1)"},
	{"Modulo", "Modulo", "Math", "What is left of A after dividing by B", kMul, kOutD, "$0 - $1 * floor(MG_Divide($0, $1))"},
	{"Lerp", "Mix", "Math", "A at 0, B at 1", kLerp, kOutD, "lerp($0, $1, $2)"},
	{"OneMinus", "One Minus", "Math", "1 - In", kOne, kOutD, "1.0f - $0"},
	{"Negate", "Negate", "Math", "-In", kOne, kOutD, "-($0)"},
	{"Absolute", "Absolute", "Math", "Without the sign", kOne, kOutD, "abs($0)"},
	{"Floor", "Floor", "Math", "Rounds down", kOne, kOutD, "floor($0)"},
	{"Round", "Round", "Math", "Rounds to the nearest", kOne, kOutD, "round($0)"},
	{"Fraction", "Fraction", "Math", "Only the part after the point. Makes a repeat", kOne, kOutD, "frac($0)"},
	{"SquareRoot", "Square Root", "Math", "", kOne, kOutD, "sqrt(max($0, 0.0f))"},
	{"Saturate", "Clamp 0-1", "Math", "Keeps the value between 0 and 1", kOne, kOutD, "saturate($0)"},
	{"Clamp", "Clamp", "Math", "Keeps the value between Min and Max", kClamp, kOutD, "clamp($0, $1, $2)"},
	{"Step", "Step", "Math", "0 below Edge, 1 above", kStep, kOutD, "step($0, $1)"},
	{"SmoothStep", "Smooth Step", "Math", "Soft change from 0 at Low to 1 at High", kSmooth, kOutD, "smoothstep($1, $2, $0)"},
	{"Remap", "Remap", "Math", "Stretches one range onto another", kRemap, kOutD, "$3 + ($0 - $1) * MG_Divide($4 - $3, $2 - $1)"},
	{"Sine", "Sine", "Math", "Wave from -1 to 1", kWave, kOutD, "sin($0 * $1)"},
	{"Cosine", "Cosine", "Math", "Wave from -1 to 1", kWave, kOutD, "cos($0 * $1)"},
	{"Compare", "Compare", "Math", "Greater when A > B, otherwise Less", kCompare, kOutD, "($0 > $1 ? $2 : $3)"},
	{"Split", "Split", "Math", "Takes a vector apart", kSplitIn, kSplitOut, "$0.x; $0.y; $0.z; $0.w"},
	{"Combine", "Combine", "Math", "Puts numbers together", kCombineIn, kCombineOut, "float4($0, $1, $2, $3); float3($0, $1, $2); float2($0, $1)"},
	{"Dot", "Dot", "Math", "How much two directions agree", kVectorPair, kOut1, "dot($0, $1)"},
	{"Cross", "Cross", "Math", "The direction at right angles to both", kVectorPair, kOut3, "cross($0, $1)"},
	{"Normalize", "Normalize", "Math", "Length 1", kVectorOne, kOut3, "MG_SafeNormalize($0)"},
	{"Length", "Length", "Math", "", kVectorOne, kOut1, "length($0)"},
	{"Distance", "Distance", "Math", "Between two points", kVectorPair, kOut1, "distance($0, $1)"},

	{"ColorAdjust", "Color Adjust", "Color", "Hue (degrees), saturation, contrast, brightness", kAdjustIn, kOut3, "MG_ColorAdjust($0, $1, $2, $3, $4)"},
	{"Blend", "Blend Colors", "Color", "Lays Top over Base", kBlendIn, kOut3, "lerp($0, MG_Blend($0, $1, $m), $2)",
		"Normal\0Multiply\0Add\0Screen\0Overlay\0Darken\0Lighten\0Difference\0"},
	{"Gradient", "Color Ramp", "Color", "0 to 1 becomes three colours", kGradientIn, kOut3, "MG_Gradient($0, $1, $2, $3, $4)"},
	{"Gray", "Brightness", "Color", "How bright a colour is", kVectorOne, kOut1, "dot($0, float3(0.299f, 0.587f, 0.114f))"},

	{"Noise", "Noise", "Pattern", "Soft clouds, 0 to 1", kNoiseIn, kOut1, "MG_Noise2($0 * $1, $2)"},
	{"Noise3D", "Noise 3D", "Pattern", "Clouds in space, so no UV is needed and objects join up", kNoise3In, kOut1, "MG_Noise3($0 * $1, $2)"},
	{"Voronoi", "Cells", "Pattern", "Cells: distance to the centre, to the border, and a random number per cell", kVoronoiIn, kVoronoiOut, "@MG_Voronoi"},
	{"Checker", "Checker", "Pattern", "Squares of 0 and 1", kCheckerIn, kOut1, "MG_Checker($0 * $1)"},
	{"Bricks", "Bricks", "Pattern", "1 on the brick, 0 in the gap, and a random number per brick", kBrickIn, kBrickOut, "@MG_Bricks"},
	{"Stripes", "Stripes", "Pattern", "", kStripesIn, kOut1, "MG_Stripes($0, $1, $2, $3)"},
	{"Dots", "Dots", "Pattern", "", kDotsIn, kOut1, "MG_Dots($0, $1, $2, $3)"},

	{"Fresnel", "Fresnel", "Surface", "1 at the edges of the shape, 0 facing the camera", kFresnelIn, kOut1, "MG_Fresnel(g, $0, $1)"},
	{"Slope", "Facing Up", "Surface", "1 where the surface faces up. Snow, sand, moss", kSlopeIn, kOut1, "smoothstep($1 - $2, $1 + $2, $0.y)"},
	{"NormalBlend", "Combine Normals", "Surface", "Adds small bumps to large ones", kNormalPair, kOutNormal, "MG_NormalBlend($0, $1)"},
	{"NormalStrength", "Normal Strength", "Surface", "Makes bumps weaker or stronger", kNormalStrength, kOutNormal, "MG_NormalStrength($0, $1)"},
	{"HeightToNormal", "Height to Normal", "Surface", "Bumps from a black and white pattern", kHeightNormal, kOutNormal, "MG_HeightToNormal(g, $0, $1)"},
	{"NormalToWorld", "Normal to World", "Surface", "The direction a bumpy surface faces in the scene", kToWorld, kOut3, "MG_TangentToWorld(g, $0)"},
	{"Dissolve", "Dissolve", "Surface", "Eats the shape away along a pattern. Connect to Opacity, and Edge to Emissive", kDissolveIn, kDissolveOut, "@MG_Dissolve"},

	{"Code", "HLSL Code", "Custom", "Your own HLSL. A, B, C, D and g are ready to use; end with return float4(...)", kCustomIn, kOut4, "", nullptr, false, false, true},
};

inline constexpr const char* kCategories[] = {"Value", "Input", "Texture", "UV", "Math", "Color", "Pattern", "Surface", "Custom"};

} // namespace types

inline const NodeType* FindType(std::string_view name){
	for(const NodeType& type : types::kAll) if(name == type.name) return &type;
	return nullptr;
}

inline int FindPin(std::span<const Pin> pins, std::string_view name){
	for(std::size_t index = 0; index < pins.size(); ++index) if(name == pins[index].name) return static_cast<int>(index);
	return -1;
}

} // namespace matgraph
