// Scene YAML を組み立てる小さな部品。generate_template_scenes.cpp の説明を参照。
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace scenes {

inline constexpr double kPi = 3.14159265358979323846;

struct Vec3 {
	double x = 0, y = 0, z = 0;
};
inline Vec3 operator*(Vec3 v, double s){ return {v.x * s, v.y * s, v.z * s}; }

struct Quat {
	double x = 0, y = 0, z = 0, w = 1;
};

inline std::string Num(double value){
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.6f", value);
	std::string text = buffer;
	text.erase(text.find_last_not_of('0') + 1);
	if(text.back() == '.') text.pop_back();
	return text == "-0" ? "0" : text;
}
inline std::string Num(int value){ return std::to_string(value); }
inline const char* Bool(bool value){ return value ? "true" : "false"; }
// 0 埋めの番号 ("Cell 007" など、スクリプトが名前で探すもの)。
inline std::string Pad(int value, int digits){
	std::string text = std::to_string(value);
	return std::string((std::max)(0, digits - static_cast<int>(text.size())), '0') + text;
}
inline std::string Xyz(Vec3 v){ return "{x: " + Num(v.x) + ", y: " + Num(v.y) + ", z: " + Num(v.z) + "}"; }
inline std::string Xyzw(Vec3 v, double w){
	return "{x: " + Num(v.x) + ", y: " + Num(v.y) + ", z: " + Num(v.z) + ", w: " + Num(w) + "}";
}
inline std::string List(Vec3 v){ return "[" + Num(v.x) + ", " + Num(v.y) + ", " + Num(v.z) + "]"; }

inline Quat Yaw(double radians){ return {0, std::sin(radians / 2), 0, std::cos(radians / 2)}; }
inline Quat Pitch(double radians){ return {std::sin(radians / 2), 0, 0, std::cos(radians / 2)}; }
inline Quat Roll(double radians){ return {0, 0, std::sin(radians / 2), std::cos(radians / 2)}; }
// +z (TransformComponent::front) を direction へ向ける。
inline Quat LookAlong(Vec3 d){
	const double length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
	const double yaw = std::atan2(d.x, d.z), pitch = -std::asin(std::clamp(d.y / length, -1.0, 1.0));
	const double sy = std::sin(yaw / 2), cy = std::cos(yaw / 2), sp = std::sin(pitch / 2), cp = std::cos(pitch / 2);
	return {cy * sp, sy * cp, -sy * sp, cy * cp};
}

// 1 Component = "      - Component: X\n        Key: value\n..."
using Fields = std::vector<std::pair<std::string, std::string>>;
inline std::string Component(const std::string& name, const Fields& fields = {}, const std::string& raw = {}){
	std::string text = "      - Component: " + name + "\n";
	for(const auto& [key, value] : fields) text += "        " + key + ": " + value + "\n";
	return text + raw;
}

struct Place {
	Vec3 position;
	Vec3 scale{1, 1, 1};
	Quat rotation;
	int parent = 0;
};

class Scene {
public:
	explicit Scene(int firstId = 1) : m_NextId(firstId) {}
	int Add(const std::string& name, const Place& place, const std::vector<std::string>& components){
		const int id = m_NextId++;
		m_Body += "  - Entity: " + std::to_string(id) + "\n    Components:\n";
		m_Body += Component("NameComponent", {{"Name", name}});
		const Quat& q = place.rotation;
		m_Body += Component("TransformComponent", {
			{"Position", Xyz(place.position)},
			{"Rotation", "[" + Num(q.x) + ", " + Num(q.y) + ", " + Num(q.z) + ", " + Num(q.w) + "]"},
			{"Scale", Xyz(place.scale)}, {"Parent", std::to_string(place.parent)}});
		for(const std::string& component : components) m_Body += component;
		return id;
	}
	// 1 つの Entity だけの Prefab。
	static std::string Prefab(const std::string& name, const Place& place, const std::vector<std::string>& components){
		Scene scene(0);
		scene.Add(name, place, components);
		std::string body = scene.m_Body;
		return "FormatVersion: 2\nEntities:\n" + body.replace(body.find("- Entity:"), 9, "- LocalID:");
	}
	int NextId() const { return m_NextId; }
	const std::string& Body() const { return m_Body; }

	std::string Text() const {
		const std::string capacity = std::to_string(m_NextId + 256);
		std::string text = "SceneSettings:\n  Storage:\n";
		for(const char* key : {"ExpectedEntities", "ExpectedTransforms", "ExpectedRenderables",
			"ExpectedCullingComponents", "ExpectedStaticEntities", "RenderPacketReserve", "VisibleEntityReserve",
			"StaticBatchReserve"}) text += std::string("    ") + key + ": " + capacity + "\n";
		text += "    PreallocatedTransformPages: 0\n    PreallocatedTagPages: 0\n"
			"    AllowRuntimeGrowth: true\n    LogCapacityGrowth: false\nEntities:\n";
		return text + m_Body;
	}

private:
	std::string m_Body;
	int m_NextId;
};

// ---- camera / look ----

struct Lens {
	double fov = 1.0, nearClip = 0.1, farClip = 1024;
	bool locked = true;
	double orthographic = 0;  // 0 でなければ平行投影。画面の中央から上端までの高さ (m)
	Fields look;             // CameraLook の上書き (無ければ既定値)
	std::string postEffects; // PostEffectGraph()
};
inline std::string Camera(Vec3 target, const Lens& lens = {}){
	std::string raw;
	if(lens.orthographic > 0) raw = "        Orthographic: true\n        OrthographicSize: " + Num(lens.orthographic) + "\n";
	if(!lens.look.empty()){
		raw += "        Look:\n";
		for(const auto& [key, value] : lens.look) raw += "          " + key + ": " + value + "\n";
	}
	return Component("CameraComponent", {{"isLock", Bool(lens.locked)}, {"Target", Xyz(target)},
		{"NearClip", Num(lens.nearClip)}, {"FarClip", Num(lens.farClip)}, {"FOV", Num(lens.fov)}}, raw + lens.postEffects);
}

// ---- lights ----

enum class LightType { Point = 2, Spot = 3, Sun = 4 };
struct LightParams {
	Vec3 color{1, 1, 1}, ambient, position, direction{0, 0, 1};
	double range = 0, inner = 0, outer = 0, bias = 0.002;
	bool shadow = true, enabled = true;
	Fields csm;
};
inline std::string Light(LightType type, const LightParams& light){
	std::string raw;
	if(!light.csm.empty()){
		raw = "        CSM:\n";
		for(const auto& [key, value] : light.csm) raw += "          " + key + ": " + value + "\n";
	}
	return Component("LightComponent", {{"Enable", light.enabled ? "1" : "0"},
		{"LightType", std::to_string(static_cast<int>(type))}, {"CastShadow", light.shadow ? "1" : "0"},
		{"Position", Xyzw(light.position, 0)}, {"Direction", Xyzw(light.direction, 0)},
		{"Diffuse", Xyzw(light.color, 1)}, {"Ambient", Xyzw(light.ambient, 1)},
		{"Param", "{x: " + Num(light.range) + ", y: " + Num(light.inner) + ", z: " + Num(light.outer) + ", w: " + Num(light.bias) + "}"}}, raw);
}
inline void PointLight(Scene& scene, const std::string& name, Vec3 position, Vec3 color, double range){
	scene.Add(name, {position}, {Light(LightType::Point, {.color = color, .position = position, .range = range, .shadow = false})});
}
inline void Sun(Scene& scene, const std::string& name, Vec3 direction, Vec3 color, Vec3 ambient, int cascades, double range = 500, Fields csm = {}){
	csm.insert(csm.begin(), {"CascadeCount", std::to_string(cascades)});
	scene.Add(name, {.position = {0, 30, 0}, .rotation = LookAlong(direction)},
		{Light(LightType::Sun, {.color = color, .ambient = ambient, .direction = direction, .range = range, .csm = csm})});
}

// ---- sky: 太陽の向きから計算する空。環境光と反射も兼ねる ----

inline void Sky(Scene& scene, const Fields& overrides = {}){
	Fields fields = {{"enabled", "true"}, {"Sky", "Procedural"}};
	fields.insert(fields.end(), overrides.begin(), overrides.end());
	scene.Add("Sky", {}, {Component("EnvironmentMapComponent", fields)});
}
inline const Vec3 kDaySun{3.4, 3.1, 2.65}, kDayAmbient{0.2, 0.22, 0.26};

// ---- material / model ----

enum class Shader { Unlit = 0, PBR = 1, PBRToon = 2, Toon = 3, RimToon = 4, MToon = 5 };
struct Paint {
	Vec3 color{0.8, 0.8, 0.8};
	double alpha = 1;         // 1 未満は半透明
	double metallic = 0, roughness = 0.8;
	Vec3 emissive;
	double emissivePower = 0;
	std::string surface;     // Asset/Texture/Surface/<surface>.png (法線・ORM も自動で付く)。空なら単色
	double tile = 2;         // surface 1 枚の大きさ (m)
	Shader shader = Shader::PBR;
};
inline std::string Material(const Paint& paint){
	return Component("MaterialComponent", {{"ShaderID", std::to_string(static_cast<int>(paint.shader))}},
		"        Material:\n"
		"          BaseColor: " + Xyzw(paint.color, paint.alpha) + "\n          Metallic: " + Num(paint.metallic) +
		"\n          Roughness: " + Num(paint.roughness) + "\n          AO: 0\n          EmissiveColor: " + Xyz(paint.emissive) +
		"\n          EmissiveIntensity: " + Num(paint.emissivePower) +
		"\n          UseDiffuseTexture: " + Bool(!paint.surface.empty()) +
		"\n          UseNormalTexture: false\n          UseEnvironmentMap: true\n");
}
inline std::string Texture(const std::string& path = "Asset/Texture/white.tga", double u = 1, double v = 1){
	return Component("TextureComponent", {{"FilePath", path}, {"UV_Slice_X", Num(u)}, {"UV_Slice_Y", Num(v)}, {"AnimationNum", "0"}});
}
inline std::string Model(const std::string& path){
	return Component("ModelRendererComponent", {{"FilePath", path}, {"isBlender", "false"}, {"AnimationTime", "0"}});
}
// Asset/Model/Characters 用。色・粗さ・金属はモデルの中の絵にあり、ここの値はそれに掛かる。
inline std::string CharacterMaterial(Vec3 color = {1, 1, 1}, Vec3 glow = {}){
	std::string material = Material({.color = color, .metallic = 1, .roughness = 1, .emissive = glow, .emissivePower = 1});
	return material.replace(material.find("UseDiffuseTexture: false"), 24, "UseDiffuseTexture: true");
}
// 2 色のトゥーンで描く人物。shade は影の色の濃さ、soft は境目のぼかし (VRM の MToon の標準は 0.36 と 0.1)。
inline std::string ToonCharacterMaterial(double shade = 0.36, double soft = 0.1, Vec3 color = {1, 1, 1}){
	std::string material = Material({.color = color, .metallic = shade, .roughness = soft, .shader = Shader::MToon});
	return material.replace(material.find("UseDiffuseTexture: false"), 24, "UseDiffuseTexture: true");
}
inline constexpr const char* kBlock = "Asset/Model/Basic/block.obj";  // 1 m の立方体
inline constexpr const char* kBall = "Asset/Model/Basic/ball.obj";
inline constexpr double kBallRadius = 0.2;                             // ball.obj の Scale 1 での半径

// 立方体 1 個分の Material / Texture / Model。surface は実寸で繰り返す。
inline std::vector<std::string> BlockParts(Vec3 size, const Paint& paint){
	std::string texture = Texture();
	if(!paint.surface.empty()){
		const bool flat = size.y <= size.x && size.y <= size.z;
		texture = Texture("Asset/Texture/Surface/" + paint.surface + ".png",
			paint.tile / (flat ? size.x : (std::max)(size.x, size.z)), paint.tile / (flat ? size.z : size.y));
	}
	return {Material(paint), texture, Model(kBlock)};
}
inline std::vector<std::string> BallParts(const Paint& paint){ return {Material(paint), Texture(), Model(kBall)}; }
// 揺れる骨 (髪、服、マント)。body は骨に付く当たり。
struct Swing { std::string bone; double frequency = 3, damping = 0.35, gravity = 0, drag = 0.5, maxAngle = 60, radius = 0.02; };
struct BodyPart { std::string from, to; double radius = 0.1; Vec3 offset; };
inline std::string SpringBones(const std::vector<Swing>& chains, const std::vector<BodyPart>& body){
	std::string raw = "        Chains:\n";
	for(const Swing& c : chains) raw += "          - {Bone: \"" + c.bone + "\", Frequency: " + Num(c.frequency) + ", Damping: " + Num(c.damping) + ", Gravity: " + Num(c.gravity) +
		", Drag: " + Num(c.drag) + ", MaxAngle: " + Num(c.maxAngle) + ", Radius: " + Num(c.radius) + "}\n";
	raw += "        Colliders:\n";
	for(const BodyPart& b : body) raw += "          - {From: \"" + b.from + "\", To: \"" + b.to + "\", Offset: " + Xyz(b.offset) + ", Radius: " + Num(b.radius) + "}\n";
	return Component("SpringBoneComponent", {}, raw);
}
// Asset/Model/Characters の、背中へ流れるマフラー (Keeper) とマント (Guard)。
inline std::string CapeSprings(){
	return SpringBones({{.bone = "Cape1", .frequency = 1.8, .damping = 0.45, .gravity = 1, .drag = 1.6, .maxAngle = 55, .radius = 0.03}},
		{{.from = "Hips", .to = "Chest", .radius = 0.13}, {.from = "LeftUpLeg", .to = "LeftLeg", .radius = 0.085}, {.from = "RightUpLeg", .to = "RightLeg", .radius = 0.085}});
}
// GPU カリングされる静的バッチに入れる印。
inline std::string Static(){ return Component("StaticEntityComponent") + Component("CullingComponent"); }

// 床 (y) に貼る絵。width × depth m。replace は下の面の凹凸と粗さを置き換える強さ。
inline void FloorDecal(Scene& scene, const std::string& name, const std::string& picture, Vec3 position, double width, double depth, double yaw,
	double replace, double roughness, Vec3 tint = {1, 1, 1}, double opacity = 1, int order = 0){
	const std::string path = "Asset/Texture/Decal/" + picture;
	scene.Add(name, {position, {width, 0.12, depth}, Yaw(yaw)}, {Component("DecalComponent", {{"Enabled", "true"}, {"Texture", path + ".png"},
		{"NormalMap", path + "_normal.png"}, {"Color", "[" + Num(tint.x) + ", " + Num(tint.y) + ", " + Num(tint.z) + ", " + Num(opacity) + "]"},
		{"NormalStrength", "1"}, {"Roughness", Num(roughness)}, {"Metallic", "0"}, {"SurfaceStrength", Num(replace)}, {"MaxAngle", "50"},
		{"TilingX", "1"}, {"TilingY", "1"}, {"Order", Num(order)}})});
}

inline std::vector<std::string> Join(std::vector<std::string> first, const std::vector<std::string>& second){
	first.insert(first.end(), second.begin(), second.end());
	return first;
}

inline int Box(Scene& scene, const std::string& name, Vec3 position, Vec3 size, const Paint& paint, Quat rotation = {},
	const std::vector<std::string>& extra = {}){
	return scene.Add(name, {position, size, rotation}, Join(BlockParts(size, paint), extra));
}
inline int StaticBox(Scene& scene, const std::string& name, Vec3 position, Vec3 size, const Paint& paint, Quat rotation = {}){
	return scene.Add(name, {position, size, rotation}, Join({Static()}, BlockParts(size, paint)));
}
inline int Sphere(Scene& scene, const std::string& name, Vec3 position, double radius, const Paint& paint){
	const double s = radius / kBallRadius;
	return scene.Add(name, {position, {s, s, s}}, BallParts(paint));
}

// ---- physics ----

enum class Shape { Box = 0, Sphere = 1, Capsule = 2, Mesh = 3 };
struct Body {
	bool dynamic = false;
	bool kinematic = false;   // dynamic と一緒に使う: Transform の動きに従い、物を載せて運ぶ
	Shape shape = Shape::Box;
	Vec3 offset, rotationOffset;
	double radius = 0.5, height = 1, staticFriction = 0.8, dynamicFriction = 0.6, restitution = 0;
	int layer = 0;
	bool trigger = false, lockRotation = false;
	double mass = 0;         // 0 = 自動
	std::string bone;        // 空でなければ、その骨に付いて動く (offset は骨の向き)
	Vec3 size{1, 1, 1};      // Box の大きさ
};
// 大きさは Entity のローカル (Scale が掛かる)。
inline std::string Collider(const Body& body = {}){
	const char* lock = Bool(body.lockRotation);
	return Component("ColliderComponent", {{"isDynamic", Bool(body.dynamic)}, {"isKinematic", Bool(body.kinematic)}, {"autoMass", Bool(body.mass <= 0)},
		{"Mass", Num(body.mass > 0 ? body.mass : 1.0)}},
		"        colliders:\n          - type: " + std::to_string(static_cast<int>(body.shape)) +
		"\n            size: " + List(body.size) + "\n            offset: " + List(body.offset) + "\n            rotationOffset: " + List(body.rotationOffset) +
		"\n            radius: " + Num(body.radius) + "\n            height: " + Num(body.height) +
		"\n            staticFriction: " + Num(body.staticFriction) + "\n            dynamicFriction: " + Num(body.dynamicFriction) +
		"\n            restitution: " + Num(body.restitution) + "\n            collisionLayer: " + std::to_string(body.layer) +
		"\n            lockRotX: " + lock + "\n            lockRotY: " + lock + "\n            lockRotZ: " + lock +
		"\n            isTrigger: " + Bool(body.trigger) + "\n            boneName: \"" + body.bone + "\"\n");
}
// 見た目と同じ大きさの静的 Collider を持つ箱。
inline int SolidBox(Scene& scene, const std::string& name, Vec3 position, Vec3 size, const Paint& paint, Quat rotation = {},
	const std::vector<std::string>& extra = {}){
	return scene.Add(name, {position, size, rotation}, Join(Join({Collider()}, BlockParts(size, paint)), extra));
}

// ---- timeline ----

struct SequenceKey { double time; std::vector<double> value; const char* ease = "EaseInOut"; };
struct SequenceTrack { std::string property; std::vector<SequenceKey> keys; std::string target; bool relative = true; };
struct SequenceEvent { double time; std::string action, name; };
struct SequenceParams {
	std::vector<SequenceTrack> tracks;
	std::vector<SequenceEvent> events;
	std::string wrap = "Once", nearEntity;
	double nearDistance = 2.5;
	bool playOnStart = true;
};
inline std::string Sequence(const SequenceParams& sequence){
	std::string raw = sequence.tracks.empty() ? "" : "        Tracks:\n";
	for(const SequenceTrack& track : sequence.tracks){
		raw += "          - Target: \"" + track.target + "\"\n            Property: " + track.property + "\n            Relative: " + Bool(track.relative) + "\n            Keys:\n";
		for(const SequenceKey& key : track.keys){
			std::string value;
			for(const double v : key.value) value += (value.empty() ? "" : ", ") + Num(v);
			raw += "              - {Time: " + Num(key.time) + ", Value: [" + value + "], Ease: " + key.ease + "}\n";
		}
	}
	if(!sequence.events.empty()) raw += "        Events:\n";
	for(const SequenceEvent& event : sequence.events) raw += "          - {Time: " + Num(event.time) + ", Action: " + event.action + ", Name: " + event.name + "}\n";
	return Component("SequenceComponent", {{"PlayOnStart", Bool(sequence.playOnStart)}, {"Wrap", sequence.wrap}, {"NearEntity", "\"" + sequence.nearEntity + "\""},
		{"NearDistance", Num(sequence.nearDistance)}}, raw);
}

// ---- effects / audio ----

struct EffectParams {
	bool loop = false, play = false, pauseOffscreen = false;
	double maxTime = 0, cullRadius = 30;
};
inline std::string Effect(const std::string& file, const EffectParams& effect){
	return Component("EffectComponent", {{"FilePath", "Asset/Effect/" + file}, {"Loop", Bool(effect.loop)}, {"Volume", "1"},
		{"PlayOnStart", Bool(effect.play)}, {"TimeScale", "1"}, {"MaxPlayTime", Num(effect.maxTime)},
		{"CullRadius", Num(effect.cullRadius)}, {"PauseWhenOffscreen", Bool(effect.pauseOffscreen)}});
}
inline std::string Audio(const std::string& file = "\"\""){
	return Component("AudioComponent", {{"FilePath", file}, {"Loop", "false"}, {"Volume", "1"}, {"Pitch", "1"}, {"PlayOnStart", "false"}});
}

// ---- camera post-effect graph ----
// 名前の並びを一列につないだグラフ。SSAO と Bloom は中で枝分かれする。
std::string PostEffectGraph(const std::vector<std::string>& groups);

struct Output {
	std::string path;                          // Templates からの相対パス
	std::function<Scene()> build;
	std::function<std::string()> prefab = {};  // Scene ではなく Prefab を書く時
};
std::vector<Output> GameScenes();
std::vector<Output> TestScenes();
std::vector<Output> GardenScenes();
std::vector<Output> PixelScenes();
std::vector<Output> ThirdPersonScenes();
std::vector<Output> VoxelScenes();
std::vector<Output> ParkourScenes();
std::vector<Output> MultiplayerScenes();
std::vector<Output> RacingScenes(const std::filesystem::path& templates);   // 車や画面を NightApex の Main.scene から写す

} // namespace scenes
