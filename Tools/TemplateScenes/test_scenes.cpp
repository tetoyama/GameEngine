// 描画・物理・アニメーションの検証用テンプレート。固定カメラと固定配置で、Tools/Verify/Invoke-RenderRegression.ps1 が撮影して比べる。
#include "scene_writer.h"

namespace scenes {
namespace {

const Paint kWallPaint{.color = {0.82, 0.8, 0.76}, .roughness = 0.9};
Paint Checker(double tile = 4){ return {.color = {0.9, 0.9, 0.9}, .roughness = 1, .surface = "Grid", .tile = tile}; }
Paint Plain(Vec3 color, double roughness = 0.8, double metallic = 0){ return {.color = color, .metallic = metallic, .roughness = roughness}; }

// ---- ShadowCascades: 220 m の道に柱を並べ、CSM・点光源・スポットの影を 1 枚に収める ----
Scene ShadowCascades(){
	constexpr double kLength = 220;
	Scene scene;
	scene.Add("Camera", {{0, 3.2, -7}}, {Camera({0, 1, 30}, {.fov = 0.95})});
	Sun(scene, "Sun (CSM)", {0.75, -0.55, 0.3}, kDaySun, kDayAmbient, 4, 500, {{"ShadowDistance", "160"}, {"SplitMode", "0"}, {"SplitLambda", "0.85"}});
	Sky(scene);
	Box(scene, "Ground Strip", {0, -0.5, kLength / 2 - 10}, {14, 1, kLength}, Checker());
	Box(scene, "Outer Ground", {0, -1.2, kLength / 2 - 10}, {200, 1, kLength + 40}, {.color = {0.9, 0.92, 0.86}, .roughness = 1, .surface = "Grass", .tile = 3});
	int index = 0;
	for(double z = 6; z < kLength - 20; z += 8, ++index){
		for(int side : {-1, 1}) Box(scene, "Pillar " + Num(index) + (side < 0 ? " L" : " R"), {side * 5.5, 2, z}, {0.6, 4, 0.6}, Plain({0.85, 0.82, 0.78}, 0.7));
		if(index % 4 == 0) Box(scene, "Beam " + Num(z), {0, 4.15, z}, {11.6, 0.3, 0.3}, Plain({0.6, 0.45, 0.3}, 0.6));  // 遠いカスケードの細い影
	}
	// カメラの近く: アクネ・光漏れ
	Box(scene, "Grazing Ramp", {-1.5, 0.35, 4.5}, {3, 0.1, 5}, Plain({0.9, 0.9, 0.9}), Pitch(12 * kPi / 180));
	Box(scene, "Thin Wall", {1.8, 1, 5.5}, {0.08, 2, 3}, Plain({0.9, 0.9, 0.9}));
	Sphere(scene, "Contact Sphere", {2.6, 0.6, 3.2}, 0.6, Plain({0.8, 0.8, 0.85}, 0.4));

	const double bx = -9.5, bz = 9;
	const Paint room = Plain({0.8, 0.8, 0.8}, 0.9);
	Box(scene, "PointBox Floor", {bx, 0.05, bz}, {6, 0.1, 6}, room);
	Box(scene, "PointBox Back", {bx, 1.5, bz + 3}, {6, 3, 0.2}, room);
	Box(scene, "PointBox Left", {bx - 3, 1.5, bz}, {0.2, 3, 6}, room);
	Box(scene, "PointBox Cube", {bx - 0.8, 0.5, bz + 0.6}, {1, 1, 1}, Plain({0.3, 0.6, 0.9}, 0.5));
	Sphere(scene, "PointBox Sphere", {bx + 1.2, 0.5, bz - 0.4}, 0.5, Plain({0.9, 0.5, 0.3}, 0.4));
	const Vec3 point{bx, 2.6, bz - 0.5};
	scene.Add("Point Light (shadow)", {point}, {Light(LightType::Point, {.color = {8, 6.8, 4.8}, .position = point, .range = 9, .bias = 0.005})});

	const double sx = 8.5, sz = 8;
	Box(scene, "Spot Pad", {sx, 0.05, sz}, {6, 0.1, 6}, Plain({0.85, 0.85, 0.85}, 0.9));
	Box(scene, "Spot Pedestal", {sx, 0.6, sz}, {0.8, 1.2, 0.8}, Plain({0.5, 0.5, 0.55}, 0.6));
	Sphere(scene, "Spot Sphere", {sx, 1.7, sz}, 0.5, Plain({0.4, 0.8, 0.4}, 0.4));
	const Vec3 spot{sx - 1.5, 6, sz - 2}, aim{1.5, -5, 2};
	scene.Add("Spot Light (shadow)", {.position = spot, .rotation = LookAlong(aim)},
		{Light(LightType::Spot, {.color = {6, 7, 9}, .position = spot, .direction = aim, .range = 14, .inner = 18, .outer = 30, .bias = 0.003})});
	return scene;
}

// ---- 動く床とキャラクター (Platformer のスクリプト) ----
std::string YamlScript(const std::string& name, const Fields& fields, const std::string& raw = {}){ return Component(name, fields, raw); }

void MovingPlatform(Scene& scene, const std::string& name, Vec3 position, Vec3 size, Vec3 offset, double cycle, double phase, Vec3 color){
	SolidBox(scene, name, position, size, Plain(color, 0.5), {}, {YamlScript("PlatformerMovingPlatform", {
		{"localOffset", Xyz(offset)}, {"cycleSeconds", Num(cycle)}, {"phaseOffset", Num(phase)}, {"carryPlayer", "true"},
		{"interactionFeedbackEnabled", "false"}, {"pathTelegraphEnabled", "false"}, {"motionTrailEnabled", "false"}, {"platformGlowEnabled", "false"}})});
}

using Timeline = std::vector<std::vector<double>>;   // {秒, 移動 x, 移動 z, ジャンプ}
struct Actor {
	double yaw = 0;
	Vec3 color{0.94, 0.96, 1.0};
	Timeline autopilot;
	std::string idle = "Asset/Model/Akai_Idle.fbx";
	double maxSpeed = 7;
	bool characterController = false;
	bool footIK = false;
	bool explorer = false;   // 同梱の Explorer (1 = 1 m)。それ以外は Y Bot
};
const Body kCapsule{.dynamic = true, .shape = Shape::Capsule, .offset = {0, 75, 0}, .rotationOffset = {0, 0, -90}, .radius = 25,
	.height = 100, .staticFriction = 0, .dynamicFriction = 0, .layer = 1, .lockRotation = true};

// Y Bot (Scale 0.01)。足元が原点、半径 0.25 m・全高 1.5 m のカプセル。
void Character(Scene& scene, const std::string& name, Vec3 position, const Actor& actor){
	std::string keys;
	if(!actor.autopilot.empty()) keys = "        Autopilot:\n";
	for(const std::vector<double>& key : actor.autopilot){
		keys += "          - [";
		for(size_t i = 0; i < key.size(); ++i) keys += (i ? ", " : "") + Num(key[i]);
		keys += "]\n";
	}
	Body capsule = kCapsule;
	if(actor.explorer){ capsule.offset = {0, 0.75, 0}; capsule.radius = 0.25; capsule.height = 1.0; }
	const std::string body = !actor.characterController ? Collider(capsule) : Component("CharacterControllerComponent", {
		{"Radius", "0.25"}, {"Height", "1.5"}, {"Center", Xyz({0, 0.77, 0})}, {"StepOffset", "0.35"}, {"SlopeLimit", "50"},
		{"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "1"},
		{"PushRigidbodies", "true"}, {"PushForce", "60"}, {"UseGravity", "true"}});
	const std::string motion = "Asset/Model/Characters/Motion/";
	const double scale = actor.explorer ? 1 : 0.01;
	scene.Add(name, {position, {scale, scale, scale}, Yaw(actor.yaw)}, {body,
		actor.explorer ? CharacterMaterial() : Material({.color = actor.color, .metallic = 0.05, .roughness = 0.62, .shader = Shader::RimToon}),
		actor.explorer ? std::string() : Texture(), Model(actor.explorer ? "Asset/Model/Characters/Explorer.glb" : "Asset/Model/Y Bot.fbx"),
		YamlScript("PlatformerCharacterController", {{"maxGroundSpeed", Num(actor.maxSpeed)}, {"killY", "-14"}, {"maxHealth", "3"},
			{"SelfLayerBit", "10"}, {"Checkpoint", Xyz(position)}}, keys),
		YamlScript("PlatformerAnimationController", {{"idleAnimation", actor.explorer ? motion + "Idle.glb" : actor.idle},
			{"runAnimation", actor.explorer ? motion + "Run.glb" : "Asset/Model/Akai_Run.fbx"}, {"jumpUpAnimation", actor.explorer ? motion + "JumpUp.glb" : "Asset/Model/Jumping Up.fbx"},
			{"fallAnimation", actor.explorer ? motion + "Fall.glb" : "Asset/Model/Jumping Down.fbx"},
			{"blendSpeed", "8"}, {"runPlaybackScale", "1"}, {"squashAmount", "0"}}), actor.footIK ? Component("FootIKComponent", {{"LogActivity", "true"}}) : std::string()});
}

// ---- TemporalMotion: 細い形状と動く物体 (TAA と速度) ----
Scene TemporalMotion(){
	Scene scene;
	scene.Add("Camera", {{0, 2, -8}}, {Camera({4.5, 1.4, 4}, {.fov = 0.9})});
	Sun(scene, "Sun (CSM)", {0.45, -0.6, 0.66}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Checker Ground", {0, -0.5, 10}, {60, 1, 60}, Checker(2));
	for(int i = 0; i < 49; ++i) Box(scene, "Slat " + Num(i), {-6 + 0.25 * i, 0.6, 3}, {0.05, 1.2, 0.05}, Plain({0.95, 0.95, 0.92}, 0.6));
	for(double y : {0.3, 1.0}) Box(scene, "Rail " + Num(y), {0, y, 3.05}, {12.2, 0.06, 0.04}, Plain({0.9, 0.9, 0.88}, 0.6));
	for(int side : {-1, 1}) Box(scene, side < 0 ? "Pole L" : "Pole R", {side * 7.0, 2.5, 8}, {0.15, 5, 0.15}, Plain({0.35, 0.3, 0.25}, 0.7));
	for(int k = 0; k < 3; ++k) Box(scene, "Wire " + Num(k), {0, 3.6 + 0.4 * k, 8}, {14, 0.02, 0.02}, Plain({0.1, 0.1, 0.1}, 0.5));
	const Paint steel = Plain({0.6, 0.6, 0.65}, 0.5, 0.6);
	int leg = 0;
	for(double dz : {-0.6, 0.6}) for(double dx : {-0.6, 0.6}) Box(scene, "Tower Leg " + Num(leg++), {4.5 + dx, 3, 12 + dz}, {0.06, 6, 0.06}, steel);
	for(int level = 0; level < 6; ++level) Box(scene, "Tower Brace " + Num(level), {4.5, 1.0 + level, 11.4}, {1.6, 0.04, 0.04}, steel, Roll((level % 2 ? -45 : 45) * kPi / 180));

	MovingPlatform(scene, "Sweeper Near", {-3, 0.6, -2}, {1.2, 1.2, 1.2}, {6, 0, 0}, 2.4, 0, {0.25, 0.55, 0.9});
	MovingPlatform(scene, "Sweeper Mid", {3, 1.2, 1}, {0.8, 2.4, 0.3}, {-6, 0, 0}, 3, 0.3, {0.95, 0.75, 0.2});
	MovingPlatform(scene, "Lift", {-4, 0.3, 6}, {2, 0.25, 2}, {0, 3, 0}, 2, 0, {0.4, 0.8, 0.45});
	auto blade = [&](const char* name, Vec3 position, Vec3 size, double speed, Vec3 color){
		Box(scene, name, position, size, Plain(color, 0.45), {}, {YamlScript("PlatformerCoin", {{"rotationSpeed", Num(speed)}, {"bobAmplitude", "0"},
			{"bobFrequency", "0"}, {"collectDuration", "0.55"}, {"idleSparkInterval", "1.5"}})});
	};
	blade("Blade A", {-1.5, 1.6, 0.5}, {2.2, 0.06, 0.25}, 3, {0.9, 0.3, 0.25});
	blade("Blade B", {1.8, 2.3, 4}, {0.08, 1.8, 0.4}, -2.2, {0.85, 0.85, 0.9});
	blade("Blade C", {0, 0.9, -1}, {1.6, 0.04, 1.6}, 1.5, {0.3, 0.75, 0.75});
	return scene;
}

// ---- PostEffects: 同じ中庭にグラフだけを変えて掛ける ----
// 効果を 1 つずつ見比べるので、カメラ標準の Bloom / AO は切っておく。
Scene PostEffects(const std::vector<std::string>& groups){
	Scene scene;
	scene.Add("Camera", {{0, 2.2, -9}}, {Camera({0, 1.3, 8}, {.fov = 0.95,
		.look = {{"BloomIntensity", "0"}, {"AOIntensity", "0"}, {"Vignette", "0"}}, .postEffects = PostEffectGraph(groups)})});
	Sun(scene, "Sun (CSM)", {-0.5, -0.6, 0.62}, kDaySun, kDayAmbient, 4);
	Sky(scene);
	Box(scene, "Ground", {0, -0.5, 50}, {80, 1, 140}, {.color = {0.9, 0.9, 0.88}, .roughness = 1, .surface = "Cobblestone", .tile = 3});
	Box(scene, "Mirror Strip", {0, 0.01, 6}, {4.5, 0.04, 22}, Plain({0.75, 0.78, 0.82}, 0.08, 0.9));  // SSR が映す
	const Paint stone{.color = {0.95, 0.92, 0.86}, .roughness = 1, .surface = "Concrete", .tile = 2.5};
	for(int i = 0; i < 14; ++i){
		const double z = 2 + i * 7.5;
		for(int side : {-1, 1}){
			const std::string id = Num(i) + (side < 0 ? " L" : " R");
			Box(scene, "Column " + id, {side * 5.0, 2.5, z}, {0.9, 5, 0.9}, stone);
			if(i % 2 == 0) Box(scene, "Column Base " + id, {side * 5.0, 0.2, z}, {1.4, 0.4, 1.4}, stone);
		}
	}
	// SSAO が効く隅
	Box(scene, "Back Wall L", {-3.2, 1.5, 4}, {0.3, 3, 5}, {.color = {1, 1, 1}, .roughness = 1, .surface = "Bricks", .tile = 2});
	const Paint crate{.color = {1, 0.95, 0.9}, .roughness = 1, .surface = "WoodPlanks", .tile = 1.2};
	Box(scene, "Crate A", {-2.5, 0.5, 3}, {1, 1, 1}, crate);
	Box(scene, "Crate B", {-2.5, 0.5, 4.1}, {1, 1, 1}, crate);
	Box(scene, "Crate C", {-2.55, 1.5, 3.55}, {1, 1, 1}, crate);
	Box(scene, "Step 1", {3, 0.15, 2}, {1.6, 0.3, 3}, stone);
	Box(scene, "Step 2", {3.3, 0.45, 2}, {1, 0.3, 3}, stone);
	Box(scene, "Bench", {2.6, 0.45, 6.5}, {1.8, 0.15, 0.6}, crate);
	Box(scene, "Bench Leg A", {1.9, 0.2, 6.5}, {0.15, 0.4, 0.5}, Plain({0.3, 0.3, 0.3}, 0.7));
	Box(scene, "Bench Leg B", {3.3, 0.2, 6.5}, {0.15, 0.4, 0.5}, Plain({0.3, 0.3, 0.3}, 0.7));
	Sphere(scene, "Focus Sphere", {0, 1.3, 8}, 0.9, Plain({0.85, 0.2, 0.15}, 0.35));   // DOF の焦点
	Sphere(scene, "Near Sphere", {-1.1, 0.5, -4.5}, 0.45, Plain({0.2, 0.5, 0.85}, 0.4));
	Sphere(scene, "Far Sphere", {1.6, 1.2, 40}, 1.2, Plain({0.3, 0.7, 0.3}, 0.4));
	const Vec3 glow[4] = {{1.0, 0.55, 0.2}, {0.3, 0.7, 1.0}, {1.0, 0.25, 0.6}, {0.5, 1.0, 0.4}};
	for(int i = 0; i < 4; ++i) Sphere(scene, "Glow " + Num(i), {-1.5 + i, 0.35, 2 + i * 3.5}, 0.3, {.color = glow[i], .roughness = 0.5, .emissive = glow[i], .emissivePower = 4});
	return scene;
}

// ---- PostEffects/IndirectLight: 赤と緑の壁の部屋。日が床と壁に当たり、その色が白い箱と天井へ跳ね返る ----
Scene IndirectLight(){
	Scene scene;
	scene.Add("Camera", {{0, 2.0, -7.5}}, {Camera({0, 1.7, 0}, {.fov = 0.8, .look = {{"BloomIntensity", "0"}, {"Vignette", "0"}}})});
	Sun(scene, "Sun (CSM)", {-0.42, -0.62, 0.66}, kDaySun, kDayAmbient, 4, 60);
	Sky(scene);
	const Paint white = Plain({0.85, 0.85, 0.85}, 0.9);
	Box(scene, "Floor", {0, -0.1, 0}, {6, 0.2, 6}, white);
	Box(scene, "Ceiling", {0, 4.1, 1}, {6, 0.2, 4}, white);
	Box(scene, "Back Wall", {0, 2, 3.1}, {6.4, 4.4, 0.2}, white);
	Box(scene, "Red Wall", {-3.1, 2, 0}, {0.2, 4.4, 6}, Plain({0.85, 0.06, 0.04}, 0.9));
	Box(scene, "Green Wall", {3.1, 2, 0.8}, {0.2, 4.4, 4.4}, Plain({0.08, 0.7, 0.1}, 0.9));
	Box(scene, "Tall Block", {-1.1, 1.2, 1.2}, {1.3, 2.4, 1.3}, white, Yaw(0.3));
	Box(scene, "Short Block", {1.2, 0.6, -0.4}, {1.2, 1.2, 1.2}, white, Yaw(-0.3));
	Sphere(scene, "Ball", {-1.9, 0.45, -1.2}, 0.45, white);
	Sphere(scene, "Lamp", {2.4, 0.35, 2.3}, 0.35, {.color = {1, 0.5, 0.15}, .roughness = 0.5, .emissive = {1, 0.5, 0.15}, .emissivePower = 6});
	return scene;
}

// ---- PostEffects/WorldLight: 閉じた部屋。日は背中側の窓から入り、画面に映らない赤い壁に当たる。前の白い壁はその赤みを受け、奥の戸棚の中は暗い ----
Scene WorldLight(){
	Scene scene;
	scene.Add("Camera", {{0, 1.6, -0.8}}, {Camera({0, 1.45, 4}, {.fov = 1.1, .look = {{"Exposure", "2.5"}, {"BloomIntensity", "0"}, {"Vignette", "0"}}})});
	Sun(scene, "Sun (CSM)", {-0.62, -0.5, -0.6}, kDaySun, kDayAmbient, 4, 60);
	Sky(scene);
	const Paint white = Plain({0.85, 0.85, 0.85}, 0.9);
	Box(scene, "Ground", {0, -0.7, 0}, {60, 1, 60}, Plain({0.5, 0.5, 0.45}, 1));
	Box(scene, "Floor", {0, -0.1, 0}, {8.4, 0.2, 8.4}, white);
	Box(scene, "Ceiling", {0, 3.3, 0}, {8.4, 0.2, 8.4}, white);
	Box(scene, "Front Wall", {0, 1.6, 4.1}, {8.4, 3.2, 0.2}, white);
	Box(scene, "Red Wall", {0, 1.6, -4.1}, {8.4, 3.2, 0.2}, Plain({0.85, 0.05, 0.03}, 0.9));
	Box(scene, "Left Wall", {-4.1, 1.6, 0}, {0.2, 3.2, 8}, white);
	Box(scene, "Right Wall", {4.1, 1.6, 1.4}, {0.2, 3.2, 5.2}, white);
	Box(scene, "Right Wall End", {4.1, 1.6, -3.9}, {0.2, 3.2, 0.2}, white);
	Box(scene, "Window Sill", {4.1, 0.3, -2.5}, {0.2, 0.6, 2.6}, white);
	// 前の開いた戸棚
	Box(scene, "Closet Left", {1.2, 1.1, 3.1}, {0.2, 2.2, 1.8}, white);
	Box(scene, "Closet Right", {3.2, 1.1, 3.1}, {0.2, 2.2, 1.8}, white);
	Box(scene, "Closet Top", {2.2, 2.3, 3.1}, {2.2, 0.2, 1.8}, white);
	Box(scene, "Block", {-1.6, 0.6, 2.2}, {1.2, 1.2, 1.2}, white, Yaw(0.4));
	Sphere(scene, "Mirror Ball", {0, 0.5, 1.6}, 0.5, {.color = {0.95, 0.95, 0.95}, .metallic = 1, .roughness = 0.15});
	Sphere(scene, "Lamp", {-3.4, 0.3, 3.4}, 0.3, {.color = {0.2, 0.5, 1}, .roughness = 0.5, .emissive = {0.2, 0.5, 1}, .emissivePower = 6});
	return scene;
}

// ---- PostEffects/Decals: 床・壁・斜面・球・重なり・入れ子の親・カメラを含む箱 ----
Scene Decals(){
	Scene scene;
	scene.Add("Camera", {{0, 2.6, -7}}, {Camera({0, 1.0, 1}, {.fov = 0.95,
		.look = {{"BloomIntensity", "0"}, {"AOIntensity", "0"}, {"Vignette", "0"}}})});
	Sun(scene, "Sun (CSM)", {-0.5, -0.6, 0.62}, kDaySun, kDayAmbient, 4);
	Sky(scene);
	Box(scene, "Ground", {0, -0.5, 0}, {30, 1, 30}, {.color = {0.9, 0.9, 0.88}, .roughness = 1, .surface = "Cobblestone", .tile = 3});
	Box(scene, "Back Wall", {0, 2, 4}, {14, 4, 0.4}, {.color = {1, 1, 1}, .roughness = 1, .surface = "Bricks", .tile = 2});
	const Paint concrete{.color = {0.95, 0.92, 0.86}, .roughness = 1, .surface = "Concrete", .tile = 2.5};
	Box(scene, "Slope", {4.2, 0.4, 0.5}, {3, 0.3, 3}, concrete, Pitch(-0.45));
	Box(scene, "Crate", {-3.6, 0.6, 1.2}, {1.2, 1.2, 1.2}, concrete, Yaw(0.4));
	Sphere(scene, "Ball", {1.6, 0.6, 1.6}, 0.6, Plain({0.8, 0.8, 0.8}, 0.5));

	struct Sticker { const char* name; const char* picture; Place place; double replace, roughness; int order; };
	const auto stick = [&](const Sticker& s){
		const std::string path = std::string("Asset/Texture/Decal/") + s.picture;
		return scene.Add(s.name, s.place, {Component("DecalComponent", {{"Enabled", "true"}, {"Texture", path + ".png"}, {"NormalMap", path + "_normal.png"},
			{"NormalStrength", "1"}, {"Roughness", Num(s.roughness)}, {"SurfaceStrength", Num(s.replace)}, {"MaxAngle", "60"}, {"Order", Num(s.order)}})});
	};
	const Quat toWall = Pitch(-kPi / 2);   // 局所の -Y を +Z (壁) へ、画像の上を +Y へ
	stick({"Puddle", "Puddle", {{-0.4, 0, -1.2}, {3, 0.3, 3}}, 1, 0.05, 0});
	stick({"Leaves Over Puddle", "Leaves", {{0.4, 0, -0.8}, {1.8, 0.3, 1.8}}, 0.3, 0.9, 1});
	stick({"Wall Cracks", "Cracks", {{-2.4, 2.4, 3.8}, {2.6, 0.4, 2.6}, toWall}, 0, 0.9, 0});
	stick({"Wall Stripes", "HazardStripes", {{2.2, 2.6, 3.8}, {2, 0.4, 1}, toWall}, 1, 0.6, 0});
	stick({"Slope Moss", "Moss", {{4.2, 0.55, 0.45}, {2.4, 0.6, 2.4}, Pitch(-0.45)}, 0.5, 0.95, 0});
	stick({"Ball Stripes", "HazardStripes", {{1.6, 1.2, 1.6}, {1, 0.8, 1}}, 1, 0.5, 0});
	// 箱の床と側面をまたぐ: 上面と床だけに付き、側面には伸びない。
	stick({"Crate Stain", "Stain", {{-3.6, 0.6, 1.2}, {3.4, 2, 3.4}}, 0.3, 0.9, 0});
	const int parent = scene.Add("Mirrored Parent", {{-3.4, 0, -2.2}, {-1, 1, 1}, Yaw(0.6)}, {});
	stick({"Child Leaves", "Leaves", {.position = {0, 0, 0}, .scale = {1.6, 0.3, 1.6}, .parent = parent}, 0.3, 0.9, 0});
	// カメラもこの箱の中にある。
	stick({"Around Camera", "Leaves", {{2.6, 0, -5}, {9, 8, 6}}, 0, 0.9, -1});
	return scene;
}

// ---- ClusteredLightsStress: 影なしの点光源 512 個 ----
Vec3 Hue(double hue, double saturation){
	auto channel = [&](double shift){
		const double k = std::fmod(shift + hue * 6, 6.0);
		return 1 - saturation * (std::max)(0.0, (std::min)({k, 4 - k, 1.0}));
	};
	return {channel(5), channel(3), channel(1)};
}

Scene ClusteredLights(){
	constexpr int kColumns = 32, kRows = 16;
	Scene scene;
	scene.Add("Camera", {{0, 5, -15}}, {Camera({}, {.nearClip = 0.01, .locked = false})});
	Sun(scene, "Directional Light (CSM)", {0.62, -0.68, 0.395}, {0.25, 0.27, 0.35}, {0.03, 0.03, 0.04}, 4);
	scene.Add("Shadowed Point Light", {{0, 21.8, 0}}, {Light(LightType::Point, {.color = {4, 4, 4}, .position = {0, 21.8, 0}, .range = 34.5, .bias = 0.005})});
	Sky(scene, {{"Intensity", "0.05"}, {"SunDisc", "false"}});
	const Paint wall{.color = {0.9, 0.9, 0.9}, .roughness = 1, .surface = "Concrete", .tile = 5};
	Box(scene, "Floor", {0, -0.5, 0}, {100, 1, 100}, {.color = {1, 1, 1}, .roughness = 0.8, .surface = "Tiles", .tile = 4});
	Box(scene, "Wall +X", {24, 12, 0}, {1, 26, 96}, wall);
	Box(scene, "Wall -X", {-24, 12, 0}, {1, 26, 96}, wall);
	Box(scene, "Wall +Z", {0, 12, 38}, {50, 26, 1}, wall);
	Box(scene, "Shadow Caster Cube", {-5.6, 15, 6.6}, {1, 1, 1}, Plain({1, 1, 1}, 0.4));
	// 光が当たる物があると、範囲と色が見分けやすい。
	for(int row = 0; row < 5; ++row) for(int column = 0; column < 7; ++column){
		Box(scene, "Block " + Num(row) + "-" + Num(column), {-18.0 + column * 6, 0.9, -4.0 + row * 9}, {1.2, 1.8, 1.2}, wall);
	}
	int index = 0;
	for(int row = 0; row < kRows; ++row) for(int column = 0; column < kColumns; ++column, ++index){
		const Vec3 position{-23.25 + 46.5 * column / (kColumns - 1), 0.75 + 1.5 * ((row * 7 + column * 3) % 5) / 4, -8 + 45.0 * row / (kRows - 1)};
		PointLight(scene, "StressLight_" + Num(index), position, Hue(std::fmod(column * 0.61803398875 + row * 0.1, 1.0), 0.75) * 4, 4);
	}
	return scene;
}

// ---- RenderTest: 64x64 の静的な格子を壁の陰に置く (GPU / CPU カリング) ----
Scene DenseCulling(){
	constexpr int kGrid = 64;
	Scene scene;
	scene.Add("Main Camera", {{0, 5, -20}}, {Camera({0, 5, 0}, {.farClip = 400})});
	Sun(scene, "Directional Light", {0.249, -0.955, 0.16}, kDaySun, kDayAmbient, 4);
	Sky(scene);
	StaticBox(scene, "Ground", {0, -0.5, kGrid}, {400, 1, 400}, Checker());
	const Paint wall{.color = {1, 1, 1}, .roughness = 1, .surface = "Bricks", .tile = 3};
	StaticBox(scene, "Occluder 0", {0, 6, -4}, {14, 12, 1}, wall);
	StaticBox(scene, "Occluder 1", {-22, 5, 10}, {16, 10, 1}, wall);
	StaticBox(scene, "Occluder 2", {22, 5, 10}, {16, 10, 1}, wall);
	for(int row = 0; row < kGrid; ++row) for(int column = 0; column < kGrid; ++column){
		const double height = 0.6 + 0.4 * (0.5 + 0.5 * std::sin(column * 0.7 + row * 0.3));
		const bool odd = (row + column) % 2 != 0;     // 2 つのバッチに分ける
		scene.Add("Grid " + Num(row) + "_" + Num(column), {{-kGrid + column * 2.0 + 1, height / 2, row * 2.0 + 1}, {0.8, height, 0.8}},
			{Static(), Material({.color = odd ? Vec3{0.3, 0.6, 0.9} : Vec3{0.9, 0.4, 0.3}, .roughness = 1, .surface = "Grid"}),
			Texture(odd ? "Asset/Texture/Surface/Concrete.png" : "Asset/Texture/Surface/WoodPlanks.png"), Model(kBlock)});
	}
	return scene;
}

// ---- EffectsShowcase ----
void EffectStage(Scene& scene){
	Sun(scene, "Sun (CSM)", {0.35, -0.8, 0.5}, {0.6, 0.65, 0.8}, {0.05, 0.05, 0.07}, 2);
	Sky(scene, {{"Intensity", "0.08"}, {"SunDisc", "false"}});
	Box(scene, "Floor", {0, -0.5, 6}, {60, 1, 60}, {.color = {0.3, 0.3, 0.34}, .roughness = 1, .surface = "Tiles", .tile = 3});  // 加算の効果は暗い床で見る
}
void ShowEffect(Scene& scene, const std::string& name, const std::string& file, Vec3 position, double scale = 0.35, double yaw = 0){
	scene.Add(name, {position, {scale, scale, scale}, Yaw(yaw)}, {Component("EffectComponent", {{"FilePath", "Asset/Effect/" + file},
		{"Loop", "true"}, {"Volume", "1"}, {"PlayOnStart", "true"}, {"TimeScale", "1"}, {"MaxPlayTime", "0"}})});
}
Scene EffectsShowcase(){
	Scene scene;
	scene.Add("Camera", {{0, 4.5, -13}}, {Camera({0, 1.2, 4}, {.fov = 0.9})});
	EffectStage(scene);
	Box(scene, "Backdrop Red", {-1.2, 1, -1}, {1, 2, 0.2}, Plain({0.9, 0.2, 0.15}));     // 歪みの後ろに色の境目を置く
	Box(scene, "Backdrop Green", {0, 1, -1}, {1, 2, 0.2}, Plain({0.2, 0.85, 0.3}));
	Box(scene, "Backdrop Blue", {1.2, 1, -1}, {1, 2, 0.2}, Plain({0.2, 0.35, 0.95}));
	ShowEffect(scene, "Model UV", "Simple_Model_UV.efkefc", {-5, 0.5, -3});
	ShowEffect(scene, "Distortion", "Simple_Distortion.efkefc", {0, 1, -2});
	ShowEffect(scene, "Turbulence Material", "Simple_Turbulence_Particles.efkefc", {5, 0.5, -3});
	ShowEffect(scene, "Laser 01", "Laser01.efkefc", {-7, 0.8, 1}, 0.35, kPi / 2);
	ShowEffect(scene, "Laser 02", "Laser02.efkefc", {-7, 0.8, 3}, 0.35, kPi / 2);
	ShowEffect(scene, "Laser 03", "Laser03.efkefc", {-7, 0.8, 5}, 0.35, kPi / 2);
	ShowEffect(scene, "Track", "Simple_Track1.efkefc", {5, 0.5, 2});
	ShowEffect(scene, "Sprite Billboard", "Simple_Sprite_BillBoard.efkefc", {-6, 0.5, 8});
	ShowEffect(scene, "Sprite Fixed", "Simple_Sprite_Fixed.efkefc", {-3, 0.5, 8});
	ShowEffect(scene, "Sprite Fixed Y", "Simple_Sprite_FixedYAxis.efkefc", {0, 0.5, 8});
	ShowEffect(scene, "Spawn Method", "Simple_SpawnMethod1.efkefc", {3, 0.5, 8});
	ShowEffect(scene, "Fireworks", "Simple_Turbulence_Fireworks.efkefc", {6, 0.5, 8});
	ShowEffect(scene, "Ribbon Parent", "Simple_Ribbon_Parent.efkefc", {-6, 1, 13});
	ShowEffect(scene, "Ribbon Sword", "Simple_Ribbon_Sword.efkefc", {-2, 1, 13});
	ShowEffect(scene, "Ring 1", "Simple_Ring_Shape1.efkefc", {2, 1, 13});
	ShowEffect(scene, "Ring 2", "Simple_Ring_Shape2.efkefc", {6, 1, 13});
	return scene;
}
Scene EffectsBasic(){  // 自作のエフェクト (Tools/Effects)。暗い床の上に 10 種類
	Scene scene;
	scene.Add("Camera", {{0, 5, -11}}, {Camera({0, 1.2, 3}, {.fov = 0.85})});
	EffectStage(scene);
	const char* names[10] = {"Fire", "Smoke", "Trail", "Spark", "Burst", "Sparkle", "Dust", "Muzzle", "Ring", "Firework"};
	for(int i = 0; i < 10; ++i) ShowEffect(scene, names[i], std::string("Basic/") + names[i] + ".efkefc", i == 9 ? Vec3{0, 7, 20} : Vec3{(i % 3 - 1) * 5.0, i < 3 ? 0.3 : 1.2, 9.0 - i / 3 * 5.0}, 1);
	return scene;
}
Scene EffectsPerf(){  // 画面内と画面外に 48 個ずつ
	const char* files[4] = {"Simple_Sprite_BillBoard.efkefc", "Simple_Ring_Shape1.efkefc", "Simple_Track1.efkefc", "Simple_Sprite_FixedYAxis.efkefc"};
	Scene scene;
	scene.Add("Camera", {{0, 9, -6}}, {Camera({0, 0.5, 12}, {.fov = 1})});
	EffectStage(scene);
	for(bool front : {true, false}) for(int row = 0; row < 6; ++row) for(int column = 0; column < 8; ++column){
		ShowEffect(scene, (front ? "Front " : "Behind ") + Num(row) + "-" + Num(column), files[(row * 8 + column) % 4],
			{(column - 3.5) * 2.5, 0.5, front ? 4 + row * 2.5 : -14 - row * 2.5}, 0.4);
	}
	return scene;
}

// ---- LodProbes ----
Scene LodField(bool isStatic){
	constexpr double kRadius = 0.5;                  // OBJ の球は半径 1
	const char* models[3] = {"Asset/Model/lod_sphere_48x24.obj", "Asset/Model/lod_sphere_16x8.obj", "Asset/Model/lod_sphere_8x4.obj"};
	const Vec3 tints[3] = {{0.92, 0.92, 0.9}, {0.45, 0.85, 0.45}, {0.4, 0.55, 0.95}};
	const double thresholds[3] = {0.12, 0.05, 0.015};
	Scene scene;
	scene.Add("Camera", {{0, 2.2, -2}}, {Camera({0, 0.6, 30})});
	Sun(scene, "Sun (CSM)", {0.4, -0.75, 0.5}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	Box(scene, "Floor", {0, -0.25, 34}, {40, 0.5, 80}, Checker());
	for(int row = 0; row < 16; ++row) for(int column = 0; column < 8; ++column){
		const int parent = scene.NextId();             // 子の ID = 親 + 1 .. 親 + 3
		const std::string name = "LOD " + Pad(row, 2) + "-" + Num(column);
		std::string levels = "        Levels:\n";
		for(int level = 0; level < 3; ++level) levels += "          - ScreenRelativeHeight: " + Num(thresholds[level]) + "\n            Renderers: [" + Num(parent + 1 + level) + "]\n";
		scene.Add(name, {{(column - 3.5) * 2.5, kRadius, 4.0 + row * 4}}, {Component("LODGroupComponent", {{"LocalCenter", Xyz({})}, {"Size", Num(2 * kRadius)},
			{"FadeWidth", "0.1"}, {"CrossFade", "true"}, {"CullBelowLastLevel", "true"}}, levels)});
		for(int level = 0; level < 3; ++level){
			std::vector<std::string> parts = {Material(Plain(tints[level], 0.45)), Texture(), Model(models[level])};
			if(isStatic) parts.push_back(Static());
			scene.Add(name + "_LOD" + Num(level), {.scale = {kRadius, kRadius, kRadius}, .parent = parent}, parts);
		}
	}
	return scene;
}
Scene ProbeRoom(){  // 赤と緑の壁の色が、球と床へ回り込むか
	constexpr double kRoom = 8, kHeight = 4, kWall = 0.2, kHalf = kRoom / 2;
	Scene scene;
	scene.Add("Camera", {{0, 2, -3.3}}, {Camera({0, 1, 1.5}, {.fov = 1.15, .farClip = 100})});
	scene.Add("Room Light", {{0, 3.4, 0.5}}, {Light(LightType::Point, {.color = {5, 4.7, 4.2}, .ambient = {0.04, 0.04, 0.045}, .position = {0, 3.4, 0.5}, .range = 12, .shadow = false})});
	Sky(scene);
	const Paint white = Plain({0.8, 0.8, 0.8}, 0.9);
	Box(scene, "Floor", {0, -kWall / 2, 0}, {kRoom, kWall, kRoom}, white);
	Box(scene, "Ceiling", {0, kHeight + kWall / 2, 0}, {kRoom, kWall, kRoom}, white);
	Box(scene, "Wall Red", {-kHalf - kWall / 2, kHeight / 2, 0}, {kWall, kHeight, kRoom}, Plain({0.85, 0.12, 0.1}, 0.9));
	Box(scene, "Wall Green", {kHalf + kWall / 2, kHeight / 2, 0}, {kWall, kHeight, kRoom}, Plain({0.12, 0.75, 0.15}, 0.9));
	Box(scene, "Wall Back", {0, kHeight / 2, kHalf + kWall / 2}, {kRoom, kHeight, kWall}, white);
	Box(scene, "Wall Front", {0, kHeight / 2, -kHalf - kWall / 2}, {kRoom, kHeight, kWall}, white);
	Sphere(scene, "Matte Sphere", {-1.6, 0.8, 1.2}, 0.8, Plain({0.85, 0.85, 0.85}, 0.9));
	Sphere(scene, "Chrome Sphere", {1.5, 0.8, 1}, 0.8, Plain({0.95, 0.95, 0.95}, 0.12, 1));
	Sphere(scene, "Rough Metal Sphere", {0, 0.5, 2.6}, 0.5, Plain({0.95, 0.75, 0.45}, 0.45, 1));
	Box(scene, "Pillar", {-0.2, 1, 3.2}, {0.6, 2, 0.6}, Plain({0.8, 0.8, 0.8}));
	scene.Add("Light Probes", {{0, kHeight / 2, 0}}, {Component("LightProbeGroupComponent", {{"Enabled", "true"}, {"Size", Xyz({kRoom - 0.4, kHeight - 0.4, kRoom - 0.4})},
		{"DimsX", "4"}, {"DimsY", "3"}, {"DimsZ", "4"}, {"Intensity", "1"}, {"BlendDistance", "0.5"}, {"BakedData", "Asset/Baked/Probes/LightProbes.lprobe"}})});
	scene.Add("Reflection Probe", {{0, 1.5, 0.5}}, {Component("ReflectionProbeComponent", {{"Enabled", "true"}, {"BoxSize", Xyz({kRoom, kHeight, kRoom})},
		{"BoxProjection", "true"}, {"BlendDistance", "0.5"}, {"Intensity", "1"}, {"Resolution", "64"}, {"BakedData", "Asset/Baked/Probes/ReflectionProbe.rprobe"}})});
	return scene;
}

// ---- CharacterPhysics ----
std::string Probe(const std::string& label, Vec3 reference, double duration = 6){
	return YamlScript("PhysicsProbe", {{"label", label}, {"reference", Xyz(reference)}, {"logInterval", "1"}, {"duration", Num(duration)}});
}

// 坂 → 台 → 階段 → 走り抜け。cct は PhysX キャラクターコントローラで往復し、木箱を押す。
Scene CharacterCourse(bool cct){
	const Timeline run = {{0, 0, 0, 0}, {0.8, 1, 0, 0}, {4.4, 1, 0, 1}, {4.7, 1, 0, 0}, {5.2, 0, 0, 0}, {7, 0, 0, 0}};
	const Timeline runBack = {{0, 0, 0, 0}, {0.8, 1, 0, 0}, {5.8, 0, 0, 0}, {6.6, -1, 0, 0}, {11.6, 0, 0, 0}, {13, 0, 0, 0}};
	constexpr double kSlopeStart = 6, kSlopeEnd = 11, kTop = 1.8;
	Scene scene;
	const double cameraX = cct ? 9 : 14.5;
	scene.Add("Camera", {{cameraX, 3.6, -15.5}}, {Camera({cameraX, 1, 0}, {.fov = 0.9})});
	Sun(scene, "Sun (CSM)", {0.35, -0.7, 0.62}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	const Paint lane = Checker(2);
	SolidBox(scene, "Start Ground", {1, -0.5, 0}, {10, 1, 4}, lane);
	const double angle = std::atan2(kTop, kSlopeEnd - kSlopeStart);
	SolidBox(scene, "Slope 20deg", {(kSlopeStart + kSlopeEnd) / 2 + 0.2 * std::sin(angle), kTop / 2 - 0.2 * std::cos(angle), 0},
		{std::hypot(kTop, kSlopeEnd - kSlopeStart) + 0.3, 0.4, 4}, {.color = {0.6, 0.9, 0.6}, .roughness = 1, .surface = "Concrete", .tile = 2}, Roll(angle));
	SolidBox(scene, "Plateau", {13.5, kTop / 2 - 0.25, 0}, {5, kTop + 0.5, 4}, lane);
	for(int i = 0; i < (cct ? 5 : 3); ++i){            // cct は 0.9 m の段差を階段で埋め、ジャンプなしで戻れるようにする
		const double top = kTop - 0.3 * (i + 1);
		SolidBox(scene, "Step " + Num(i + 1), {16.6 + 1.2 * i, top / 2 - 0.25, 0}, {1.2, top + 0.5, 4}, {.color = {0.7, 0.74, 0.95}, .roughness = 1, .surface = "Concrete", .tile = 2});
	}
	SolidBox(scene, "Run-out Ground", {29.6, -0.5, 0}, {20, 1, 4}, lane);
	Box(scene, "Field", {15, -1.6, 0}, {200, 1, 200}, {.color = {0.9, 0.92, 0.86}, .roughness = 1, .surface = "Grass", .tile = 3});
	SolidBox(scene, "Back Wall", {15, 2, 3.5}, {44, 5, 0.5}, {.color = {1, 1, 1}, .roughness = 1, .surface = "Bricks", .tile = 2.5});
	SolidBox(scene, "End Wall", {38.5, 1.5, 0}, {0.5, 3, 4}, kWallPaint);
	scene.Add("Goal Trigger", {{27, 1.25, 0}, {2, 2.5, 4}}, {Collider({.layer = 8, .trigger = true})});
	Box(scene, "Goal Marker", {27, 0.01, 0}, {2, 0.02, 4}, Plain({0.95, 0.75, 0.2}, 0.6));
	MovingPlatform(scene, "Moving Platform", {22, 0.6, 2.2}, {2.5, 0.3, 1.6}, {0, 2, 0}, 2, 0, {0.9, 0.7, 0.3});
	if(cct){
		Box(scene, "Crate", {28.5, 0.3, 0}, {0.6, 0.6, 0.6}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 0.8}, {},
			{Collider({.dynamic = true, .staticFriction = 0.4, .dynamicFriction = 0.3, .mass = 2}), Probe("Crate", {28.5, 0.3, 0}, runBack.back()[0])});
	}
	Character(scene, "Player", {0, 0.05, 0}, {.yaw = kPi / 2, .autopilot = cct ? runBack : run, .characterController = cct, .explorer = true});
	return scene;
}

struct Joint {
	std::string type;
	int connected = 0;                                 // 0 = ワールド (connectedAnchor はワールド座標)
	Vec3 anchor, axis{1, 0, 0}, connectedAnchor;
	double breakForce = 0, breakTorque = 0;
	std::vector<std::pair<std::string, Fields>> blocks;  // Limits / Motor / Spring / D6
};
std::string JointComponent(const Joint& joint){
	std::string raw;
	for(const auto& [name, fields] : joint.blocks){
		raw += "        " + name + ":\n";
		for(const auto& [key, value] : fields) raw += "          " + key + ": " + value + "\n";
	}
	return Component("PhysicsJointComponent", {{"Type", joint.type}, {"ConnectedEntity", Num(joint.connected)}, {"Anchor", Xyz(joint.anchor)},
		{"Axis", Xyz(joint.axis)}, {"AutoConfigureConnectedAnchor", "true"}, {"ConnectedAnchor", Xyz(joint.connectedAnchor)},
		{"EnableCollision", "false"}, {"BreakForce", Num(joint.breakForce)}, {"BreakTorque", Num(joint.breakTorque)}}, raw);
}

// ---- CharacterPhysics/Sequence: タイムラインと、物を載せて運ぶ足場 ----
Scene SequenceCourse(){
	Scene scene;
	scene.Add("Camera", {{0, 4.5, -13}, {1, 1, 1}, LookAlong({0, -2.6, 13})}, {Camera({0, 1.5, 0}, {.fov = 0.9, .locked = false}),
		Sequence({.tracks = {{"Position", {{0, {0, 0, 0}, "Smooth"}, {2, {1, 0.4, 0.6}, "Smooth"}, {4, {0, 0, 1}, "Smooth"}}}, {"CameraFov", {{0, {0.1}}, {4, {0}}}}}})});
	Sun(scene, "Sun (CSM)", {0.35, -0.7, 0.62}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Ground", {0, -0.5, 0}, {30, 1, 12}, Checker(2));
	SolidBox(scene, "Back Wall", {0, 2.5, 5}, {30, 6, 0.5}, kWallPaint);
	const Paint metal = Plain({0.85, 0.65, 0.25}, 0.5);
	const auto platform = [&](const char* name, Vec3 position, Vec3 travel){
		Box(scene, name, position, {2.4, 0.3, 2.4}, metal, {}, {Collider({.dynamic = true, .kinematic = true, .staticFriction = 0.9, .dynamicFriction = 0.9}),
			Sequence({.tracks = {{"Position", {{0.5, {0, 0, 0}}, {3.5, {travel.x, travel.y, travel.z}}}}}, .events = {{3.5, "PlaySequence", "Lamp"}}})});
	};
	// 横へ 4 m、上へ 2 m。箱とキャラクターは、載っているだけで一緒に動く。
	platform("Slider", {-6, 0.5, 0}, {4, 0, 0});
	Box(scene, "Crate", {-6, 0.96, 0}, {0.6, 0.6, 0.6}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 0.8}, {},
		{Collider({.dynamic = true, .staticFriction = 0.9, .dynamicFriction = 0.9, .mass = 2}), Probe("Crate", {-6, 0.96, 0}, 6)});
	platform("Lift", {3, 0.3, 0}, {1.5, 2, 0});
	Character(scene, "Player", {3, 0.5, 0}, {.yaw = kPi / 2, .autopilot = {{0, 0, 0, 0}, {4.4, 0, 0, 1}, {4.7, 0, 0, 0}, {6, 0, 0, 0}}, .characterController = true, .explorer = true});
	// 近づいた箱で開く扉と、足場が着くと点く灯り。
	Box(scene, "Door", {-1, 1, 2.4}, {1.6, 2, 0.2}, Plain({0.4, 0.55, 0.8}, 0.5), {}, {Collider({.dynamic = true, .kinematic = true}),
		Sequence({.tracks = {{"Position", {{0, {0, 0, 0}, "Bounce"}, {1, {0, 2.1, 0}}}}}, .nearEntity = "Crate", .nearDistance = 3.2}), Probe("Door", {-1, 1, 2.4}, 6)});
	Sphere(scene, "Bulb", {-1, 3.6, 0}, 0.25, {.color = {1, 0.8, 0.5}, .roughness = 0.5, .emissive = {1, 0.6, 0.2}, .emissivePower = 0.05});
	scene.Add("Lamp", {{-1, 3.2, 0}}, {Light(LightType::Point, {.color = {8, 5, 2.4}, .position = {-1, 3.2, 0}, .range = 9, .shadow = false}),
		Sequence({.tracks = {{"LightColor", {{0, {0, 0, 0}, "Overshoot"}, {0.6, {1, 1, 1}}}}, {"Emissive", {{0, {1}}, {0.6, {60}}}, "Bulb"}}, .playOnStart = false})});
	// 題字: 現れて、消える。
	const int canvas = scene.Add("Title Canvas", {}, {Component("UIRectComponent", {{"AnchorMin", "[0, 0]"}, {"AnchorMax", "[1, 1]"}}),
		Component("UICanvasScalerComponent", {{"ScaleMode", "1"}, {"ReferenceResolution", "[1280, 720]"}})});
	scene.Add("Title", {.parent = canvas}, {Component("UIRectComponent", {{"AnchorMin", "[0.5, 0]"}, {"AnchorMax", "[0.5, 0]"}, {"Pivot", "[0.5, 0]"}, {"AnchoredPosition", "[0, 40]"}, {"SizeDelta", "[800, 80]"}}),
		Component("UITextComponent", {{"Text", "\"SEQUENCE\""}, {"FontSize", "48"}, {"Color", "[1, 1, 1, 1]"}, {"AlignH", "1"}, {"AlignV", "1"}, {"Shadow", "true"}}),
		Sequence({.tracks = {{"UIColor", {{0, {1, 1, 1, 0}}, {1, {1, 1, 1, 1}, "Hold"}, {6, {1, 1, 1, 1}}, {8, {1, 1, 1, 0}}}}, {"UIPosition", {{0, {0, -30}, "EaseOut"}, {1, {0, 0}}}}}})});
	return scene;
}

// 関節の見本。すべて z=0 の面にあり、6 秒間 1 秒ごとに位置を記録する。
Scene Joints(){
	Scene scene;
	scene.Add("Camera", {{1.5, 4.2, -15}}, {Camera({1.5, 3.8, 0}, {.fov = 0.9})});
	Sun(scene, "Sun (CSM)", {0.35, -0.7, 0.62}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Ground", {1.5, -0.5, 0}, {30, 1, 8}, Checker(2));
	SolidBox(scene, "Back Wall", {1.5, 4, 3.5}, {30, 9, 0.5}, kWallPaint);
	const Paint pivotPaint = Plain({0.35, 0.35, 0.4}, 0.6);
	const Body box{.dynamic = true, .staticFriction = 0.5, .dynamicFriction = 0.5};
	Body ball = box;
	ball.shape = Shape::Sphere;
	ball.radius = kBallRadius;
	const double s = 0.3 / kBallRadius;

	const Vec3 pivot{-6, 6, 0};                          // 水平から放す振り子
	Box(scene, "Pendulum Pivot", pivot, {0.2, 0.2, 0.2}, pivotPaint);
	scene.Add("Pendulum", {{-4, 6, 0}, {s, s, s}}, Join({Collider(ball)}, Join(BallParts(Plain({0.3, 0.6, 0.95}, 0.4, 0.2)),
		{JointComponent({.type = "Hinge", .anchor = {-2 / s, 0, 0}, .axis = {0, 0, 1}}), Probe("Pendulum", pivot)})));

	const Vec3 hook{-2, 6, 0};                           // 長さ 1.5 m のロープ
	Box(scene, "Rope Hook", hook, {0.2, 0.2, 0.2}, pivotPaint);
	scene.Add("Rope Bob", {{-0.5, 6, 0}, {s, s, s}}, Join({Collider(ball)}, Join(BallParts(Plain({0.95, 0.55, 0.3}, 0.4, 0.2)),
		{JointComponent({.type = "Distance", .connectedAnchor = hook, .blocks = {{"Limits", {{"Enabled", "true"}, {"MinDistance", "0"}, {"MaxDistance", "1.5"}}}}}), Probe("Rope", hook)})));

	const Vec3 chain{1, 7, 0};                           // 5 個つないだ鎖
	int previous = SolidBox(scene, "Chain Anchor", chain, {0.3, 0.3, 0.3}, pivotPaint);
	for(int i = 0; i < 5; ++i){
		std::vector<std::string> extra = {Collider(box), JointComponent({.type = "Spherical", .connected = previous, .anchor = {-0.5, 0, 0}})};
		if(i == 4) extra.push_back(Probe("ChainTip", chain));
		previous = Box(scene, "Chain Link " + Num(i + 1), {chain.x + 0.15 + 0.5 * (i + 0.5), chain.y, 0}, {0.5, 0.12, 0.12}, Plain({0.8, 0.8, 0.35}, 0.35, 0.6), {}, extra);
	}

	const Vec3 wheel{5, 6.5, 0};                         // 90 度/秒のモーター
	Box(scene, "Wheel Pivot", wheel, {0.2, 0.2, 0.2}, pivotPaint);
	Box(scene, "Wheel", {5.75, 6.5, 0}, {1.5, 0.2, 0.2}, Plain({0.4, 0.85, 0.5}, 0.4, 0.3), {}, {Collider(box),
		JointComponent({.type = "Hinge", .anchor = {-0.5, 0, 0}, .axis = {0, 0, 1}, .blocks = {{"Motor", {{"Enabled", "true"}, {"Velocity", "90"}, {"ForceLimit", "0"}, {"FreeSpin", "false"}}}}}),
		Probe("Wheel", wheel)});

	Box(scene, "Slider Rail", {-5.6, 1.5, 0.3}, {2.6, 0.05, 0.05}, pivotPaint);   // X だけ動く D6
	Box(scene, "Slider", {-6, 1.5, 0}, {0.4, 0.4, 0.4}, Plain({0.85, 0.4, 0.85}, 0.4, 0.3), {}, {Collider(box),
		JointComponent({.type = "D6", .blocks = {{"Limits", {{"Enabled", "true"}, {"Linear", "1"}}},
			{"D6", {{"Motion", "[Limited, Locked, Locked, Locked, Locked, Locked]"}, {"LinearStiffness", "60"}, {"LinearDamping", "12"}, {"AngularStiffness", "0"},
				{"AngularDamping", "0"}, {"ForceLimit", "0"}, {"TargetPosition", Xyz({0.8, 0, 0})}, {"TargetVelocity", Xyz({})}}}}}),
		Probe("Slider", {-5.2, 1.5, 0})});

	// 1 kg の箱を 60 N で壊れる関節で吊り、20 kg の球を落とす
	const int bracket = SolidBox(scene, "Bracket", {9.45, 5, 0}, {0.3, 0.3, 0.6}, pivotPaint);
	Body light = box, heavy = ball;
	light.mass = 1;
	heavy.mass = 20;
	Box(scene, "Breakable", {9, 5, 0}, {0.6, 0.6, 0.6}, Plain({0.95, 0.35, 0.3}, 0.5), {}, {Collider(light),
		JointComponent({.type = "Fixed", .connected = bracket, .anchor = {0.5, 0, 0}, .breakForce = 60, .breakTorque = 60}), Probe("Breakable", {9, 5, 0})});
	scene.Add("Heavy Ball", {{8.9, 8, 0}, {s, s, s}}, Join({Collider(heavy)}, BallParts(Plain({0.2, 0.2, 0.22}, 0.3, 0.8))));
	return scene;
}

// ---- SkinnedAnimation ----
void AnimationStage(Scene& scene){
	scene.Add("Camera", {{0, 1.5, -6.2}}, {Camera({0, 1, 0.6}, {.fov = 0.85})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Stage", {0, -0.5, 1}, {12, 1, 8}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 2});
	Box(scene, "Backdrop", {0, 2.5, 5.2}, {14, 6, 0.3}, {.color = {0.95, 0.92, 0.88}, .roughness = 1, .surface = "Concrete", .tile = 3});
}
Scene Skinned(){
	Scene scene;
	AnimationStage(scene);
	auto akai = [&](const char* name, Vec3 position, const char* clip){
		scene.Add(name, {position, {0.01, 0.01, 0.01}, Yaw(kPi)}, {Collider(kCapsule), Material(Plain({0.86, 0.8, 0.74}, 0.6)), Texture(), Model("Asset/Model/Akai.fbx"),
			YamlScript("PlatformerCharacterController", {{"SelfLayerBit", "10"}, {"Checkpoint", Xyz(position)}}),
			YamlScript("PlatformerAnimationController", {{"idleAnimation", clip}, {"runAnimation", "Asset/Model/Akai_Run.fbx"}, {"squashAmount", "0"}})});
	};
	akai("Akai Idle", {-2.7, 0.05, 0}, "Asset/Model/Akai_Idle.fbx");
	akai("Akai Run (in place)", {-0.9, 0.05, 0}, "Asset/Model/Akai_Run.fbx");
	Character(scene, "YBot Idle (Akai clip)", {0.9, 0.05, 0}, {.yaw = kPi});
	Character(scene, "YBot Jumping Up", {2.7, 0.05, 0}, {.yaw = kPi, .idle = "Asset/Model/Jumping Up.fbx"});
	Timeline square = {{0, 0, 0, 0}};                    // 四角く歩き続ける
	const double way[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
	for(int i = 0; i < 24; ++i) square.push_back({0.4 + 0.6 * i, way[i % 4][0], way[i % 4][1], 0});
	Character(scene, "YBot Blend (autopilot square)", {1.8, 0.05, 2}, {.yaw = kPi, .color = {1, 0.85, 0.55}, .autopilot = square, .maxSpeed = 1.8});
	return scene;
}
Scene Animators(){  // Collider も操作も無し。.animator だけが姿勢を決める
	Scene scene;
	AnimationStage(scene);
	auto actor = [&](const std::string& name, double x, const std::string& controller, Vec3 color, const std::vector<const char*>& timeline){
		std::string keys = "        Timeline:\n";
		for(const char* key : timeline) keys += std::string("          - ") + key + "\n";
		scene.Add(name, {{x, 0, 0}, {0.01, 0.01, 0.01}, Yaw(kPi)}, {Material({.color = color, .metallic = 0.05, .roughness = 0.62, .shader = Shader::RimToon}),
			Texture(), Model("Asset/Model/Y Bot.fbx"),
			YamlScript("AnimatorComponent", {{"controller", "Asset/Animator/" + controller + ".animator"}, {"playbackSpeed", "1"}, {"logActivity", "true"}}),
			YamlScript("AnimatorTimelineDriver", {{"LogEvents", "true"}}, keys)});
	};
	actor("Locomotion", -2.7, "Locomotion", {0.94, 0.96, 1.0}, {
		"{Time: 0.5, Op: SetFloat, Parameter: Speed, Value: 0.5}", "{Time: 1.0, Op: SetFloat, Parameter: Speed, Value: 1}",
		"{Time: 1.5, Op: SetTrigger, Parameter: Jump, Value: 0}", "{Time: 1.6, Op: Snapshot}",
		"{Time: 2.0, Op: SetFloat, Parameter: Speed, Value: 0.3}", "{Time: 2.5, Op: Snapshot}"});
	actor("Directional", -0.9, "Directional", {0.7, 0.9, 1.0}, {
		"{Time: 0.5, Op: SetFloat, Parameter: MoveY, Value: 0.5}", "{Time: 1.5, Op: SetFloat, Parameter: MoveX, Value: 0.7}",
		"{Time: 1.5, Op: SetFloat, Parameter: MoveY, Value: 0.7}", "{Time: 2.0, Op: Snapshot}"});
	actor("Layers", 0.9, "Layered", {1.0, 0.85, 0.55}, {
		"{Time: 0.5, Op: SetLayerWeight, Layer: 1, Value: 1}", "{Time: 0.5, Op: SetBool, Parameter: Wave, Value: 1}", "{Time: 1.0, Op: Snapshot}"});
	actor("RootMotion", 2.7, "RootMotion", {0.8, 1.0, 0.75}, {"{Time: 2.0, Op: Snapshot}"});
	return scene;
}

// 同梱のキャラクター 4 体と動き。上段は立ち、下段は歩き・走り・落下・手振り。
Scene Characters(){
	Scene scene;
	scene.Add("Camera", {{0, 1.5, -4.6}}, {Camera({0, 0.95, 0.4}, {.fov = 0.72})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Stage", {0, -0.5, 1}, {12, 1, 8}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 2});
	Box(scene, "Backdrop", {0, 2.5, 5.2}, {14, 6, 0.3}, {.color = {0.95, 0.92, 0.88}, .roughness = 1, .surface = "Concrete", .tile = 3});
	const auto actor = [&](const std::string& name, const std::string& model, Vec3 position, double yaw, const std::vector<const char*>& timeline){
		std::string keys = "        Timeline:\n";
		for(const char* key : timeline) keys += std::string("          - ") + key + "\n";
		scene.Add(name, {position, {1, 1, 1}, Yaw(yaw)}, {CharacterMaterial(), Model("Asset/Model/Characters/" + model + ".glb"),
			YamlScript("AnimatorComponent", {{"controller", "Asset/Animator/Character.animator"}, {"playbackSpeed", "1"}, {"logActivity", "true"}}),
			YamlScript("AnimatorTimelineDriver", {{"LogEvents", "true"}}, keys)});
	};
	const char* models[] = {"Keeper", "Guard", "Explorer", "Robot"};
	for(int i = 0; i < 4; ++i) actor(std::string(models[i]) + " Idle", models[i], {-2.1 + 0.95 * i, 0, 0}, kPi + 0.25 - 0.12 * i, {"{Time: 1.0, Op: Snapshot}"});
	actor("Keeper Run", "Keeper", {-2.6, 0, 2.2}, kPi / 2 + 0.5, {"{Time: 0.1, Op: SetFloat, Parameter: Speed, Value: 1}"});
	actor("Guard Walk", "Guard", {-0.75, 0, 2.2}, kPi / 2 + 0.5, {"{Time: 0.1, Op: SetFloat, Parameter: Speed, Value: 0.35}"});
	actor("Explorer Fall", "Explorer", {1.1, 0.4, 2.2}, kPi + 0.5, {"{Time: 0.5, Op: SetTrigger, Parameter: Jump, Value: 0}", "{Time: 0.5, Op: SetBool, Parameter: Grounded, Value: 0}"});
	actor("Robot Wave", "Robot", {2.35, 0, 1.2}, kPi, {"{Time: 0.5, Op: SetTrigger, Parameter: Wave, Value: 0}"});
	return scene;
}

// 頂点カラーを持つ箱。左から: 動く物、静的な物 (まとめて描く)、緑を掛けた物、Toon。右端は頂点カラーの無い箱 (白)。
Scene VertexColors(){
	Scene scene;
	scene.Add("Camera", {{0, 1.9, -6.4}}, {Camera({0, 0.55, 0}, {.fov = 0.72})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Stage", {0, -0.5, 1}, {12, 1, 8}, {.color = {0.6, 0.6, 0.6}, .roughness = 1});
	const auto box = [&](const std::string& name, double x, const Paint& paint, const std::string& extra, const std::string& model = "Asset/Model/ColorBox.obj"){
		scene.Add(name, {{x, 0.6, 0}, {1, 1, 1}, Yaw(kPi * 0.2)}, Join({extra}, {Material(paint), Texture(), Model(model)}));
	};
	const Vec3 white{1, 1, 1};
	box("Moving", -3, {.color = white}, "");
	box("Static", -1.5, {.color = white}, Static());
	box("Tinted", 0, {.color = {0.2, 1, 0.2}}, "");
	box("Toon", 1.5, {.color = white, .shader = Shader::Toon}, "");
	box("Plain", 3, {.color = white}, "", "Asset/Model/cube.obj");
	return scene;
}

// テクスチャの各マップと重ね貼り。奥の列は静的 (まとめて描く)、手前の列は動く物で、同じ絵になる。
// 左から: 発光マップ、法線の強さ 0 / 2.5、粗さマップ、上向きの面に雪、マスクで 3 種類、Overlay と Multiply。
Scene SurfaceMaps(){
	Scene scene;
	scene.Add("Camera", {{0, 4.6, -9.6}, {1, 1, 1}, LookAlong({0, -3.7, 9.6})}, {Camera({0, 0.9, 0.6}, {.fov = 0.62})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Stage", {0, -0.5, 1}, {14, 1, 9}, {.color = {0.55, 0.55, 0.55}, .roughness = 1});
	const auto image = [](const std::string& name){ return "Asset/Texture/Surface/" + name + ".png"; };
	const auto layer = [&](const std::string& path, double tiling, const std::string& more){
		return "          - FilePath: " + path + "\n            Tiling: [" + Num(tiling) + ", " + Num(tiling) + "]\n" + more;
	};
	const auto line = [](const std::string& text){ return "            " + text + "\n"; };
	for(const bool fixed : {false, true}){
		const double z = fixed ? 2.4 : 0;
		const std::string row = fixed ? "Static " : "Moving ";
		const auto item = [&](const std::string& name, double x, const std::string& base, const std::string& extra, const std::string& model = kBlock, double size = 1.25){
			scene.Add(row + name, {{x, model == kBlock ? size * 0.5 : size * 0.3, z}, {size, size, size}, Yaw(kPi * 0.18)}, Join({fixed ? Static() : std::string()},
				{Material({.color = {1, 1, 1}, .metallic = 1, .roughness = 1, .surface = "-"}),
				Component("TextureComponent", {{"FilePath", image(base)}, {"UV_Slice_X", "1"}, {"UV_Slice_Y", "1"}, {"AnimationNum", "0"}}, extra), Model(model)}));
		};
		item("Emissive", -5.1, "MetalPanel", "        EmissiveMap: " + image("WindowsHome_emissive") + "\n        EmissiveStrength: 2.5\n");
		item("Flat", -3.4, "Bricks", "        NormalStrength: 0\n");
		item("Strong", -1.7, "Bricks", "        NormalStrength: 2.5\n        UV_Offset: [0.25, 0.125]\n");
		item("Roughness", 0, "MetalPanel", "        RoughnessMap: " + image("SplatMask") + "\n        MetallicMap: Asset/Texture/white.tga\n");
		item("Snow", 1.7, "Rock", "        Layers:\n" + layer(image("Snow"), 1, line("Mask: UpFacing") + line("UpFacing: 0.55") + line("Breakup: 0.6")), "Asset/Model/Basic/rock_a.obj", 1.35);
		item("Mask", 3.4, "Grass", "        LayerMask: " + image("SplatMask") + "\n        Layers:\n" +
			layer(image("Dirt"), 1, line("Mask: MaskTexture") + line("Breakup: 0.5")) + layer(image("Cobblestone"), 1, line("Mask: MaskTexture")) +
			layer(image("Sand"), 1, line("Mask: MaskTexture")));
		item("Detail", 5.1, "WoodPlanks", "        Layers:\n" + layer(image("Concrete"), 4, line("Blend: Overlay") + line("Opacity: 0.6")) +
			layer("Asset/Texture/Decal/HazardStripes.png", 1, line("Blend: Mix") + line("Opacity: 0.9")) + layer(image("Dirt"), 1, line("Blend: Multiply") + line("Opacity: 0.6")));
	}
	return scene;
}

// 材質グラフ (Asset/MaterialGraph)。奥の列は静的 (まとめて描く)、手前の列は動く物。
// Tiles は同じグラフを、材質ごとに色を変えて 2 つ。
Scene MaterialGraphs(){
	Scene scene;
	scene.Add("Camera", {{0, 4.6, -9.6}, {1, 1, 1}, LookAlong({0, -3.7, 9.6})}, {Camera({0, 0.9, 0.6}, {.fov = 0.62})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	const auto painted = [](const std::string& graph, const std::string& more = {}, double alpha = 1){
		std::string text = Material({.color = {1, 1, 1}, .alpha = alpha, .roughness = 0.5, .surface = "-"});
		if(text.back() != '\n') text += '\n';
		return text + "        Graph: Asset/MaterialGraph/" + graph + ".matgraph\n" + more;
	};
	SolidBox(scene, "Stage", {0, -0.5, 1}, {14, 1, 9}, {.color = {0.55, 0.55, 0.55}, .roughness = 1});
	scene.Add("Wet Ground", {{0, 0.02, 1}, {14, 0.04, 9}}, {Static(), painted("WetGround"), Texture(), Model(kBlock)});
	for(const bool fixed : {false, true}){
		const auto item = [&](const std::string& name, double x, const std::string& material, const std::string& model = kBlock, double size = 1.25){
			scene.Add((fixed ? "Static " : "Moving ") + name, {{x, model == kBlock ? size * 0.5 : size * 0.3, fixed ? 2.4 : 0}, {size, size, size}, Yaw(kPi * 0.18)},
				Join({fixed ? Static() : std::string()}, {material, Texture(), Model(model)}));
		};
		item("Lava", -5.1, painted("Lava"), "Asset/Model/Basic/rock_a.obj", 1.35);
		item("Moss", -3.4, painted("MossRock"), "Asset/Model/Basic/rock_a.obj", 1.35);
		item("Red Tiles", -1.7, painted("Tiles"));
		item("Blue Tiles", 0, painted("Tiles", "        GraphValues:\n          Tile: [0.08, 0.25, 0.6, 1]\n          Gloss: [0.05, 0, 0, 0]\n"));
		item("Dissolve", 1.7, painted("Dissolve"));
		item("Energy", 3.4, painted("Energy"), "Asset/Model/Basic/ball.obj", 1.25);
		item("Plasma", 5.1, painted("Plasma"));
	}
	// 半透明 (Forward)。グラフ付きと、ただの色ガラス。
	scene.Add("Ghost Tiles", {{-1.2, 0.45, -2.1}, {0.8, 0.8, 0.8}, Yaw(0.5)}, {painted("Tiles", {}, 0.5), Texture(), Model(kBlock)});
	Box(scene, "Glass", {1.2, 0.45, -2.1}, {0.8, 0.8, 0.8}, {.color = {0.3, 0.8, 0.6}, .alpha = 0.35, .roughness = 0.1});
	// 同じ物が並ぶと、グラフの Shader のまま 1 回の描画にまとまる。
	for(int i = 0; i < 8; ++i){
		scene.Add("Pillar " + Num(i), {{-5.6 + 1.6 * i, 1, 4.6}, {0.5, 2, 0.5}}, {Static(), painted(i < 4 ? "Tiles" : "Energy"), Texture(), Model(kBlock)});
	}
	return scene;
}

// 坂と段の上に、足の IK 無し (赤) と有り (青) を並べる。奥の 1 人は階段を登り下りする。
// bundled: Y Bot ではなく同梱のキャラクターで。
Scene FootIK(bool bundled){
	Scene scene;
	scene.Add("Camera", {{-1.2, 1.7, -5.6}, {1, 1, 1}, LookAlong({1.2, -0.8, 5.6})}, {Camera({0, 0.9, 0}, {.fov = 0.8})});
	Sun(scene, "Key Light (CSM)", {0.4, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	const Paint stone{.color = {1, 1, 1}, .roughness = 1, .surface = "Concrete", .tile = 2};
	SolidBox(scene, "Stage", {0, -0.5, 1}, {14, 1, 10}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 2});
	const Vec3 plain{3.0, 0.7, 0.5}, fitted{0.6, 0.8, 1.0};
	const auto actor = [&](const std::string& name, Vec3 position, double yaw, bool ik){
		std::vector<std::string> parts = {bundled ? CharacterMaterial() : Material({.color = ik ? fitted : plain, .roughness = 0.6}), bundled ? std::string() : Texture(),
			Model(!bundled ? "Asset/Model/Y Bot.fbx" : ik ? "Asset/Model/Characters/Explorer.glb" : "Asset/Model/Characters/Keeper.glb"),
			YamlScript("AnimatorComponent", {{"controller", bundled ? "Asset/Animator/Character.animator" : "Asset/Animator/Locomotion.animator"}, {"playbackSpeed", "1"}, {"logActivity", "false"}})};
		if(ik) parts.push_back(Component("FootIKComponent", {{"LogActivity", "true"}}));
		const double scale = bundled ? 1 : 0.01;
		scene.Add(name, {position, {scale, scale, scale}, Yaw(yaw)}, parts);
	};
	// 25 度の坂に横向きで立つ。上面の中心が (x, 0.5, 0) を通る。
	const double tilt = 25 * kPi / 180;
	const auto ramp = [&](const char* name, double x){
		SolidBox(scene, name, {x + 0.1 * std::sin(tilt), 0.5 - 0.1 * std::cos(tilt), 0}, {1.5, 0.2, 1.6}, stone, Roll(tilt));
	};
	ramp("Ramp Off", -3.4);
	ramp("Ramp On", -1.7);
	actor("Ramp Plain", {-3.4, 0.5, 0}, kPi, false);
	actor("Ramp Fitted", {-1.7, 0.5, 0}, kPi, true);
	// 片足だけ 0.2 m の段に載せる。
	SolidBox(scene, "Block Off", {0.55, 0.1, 0}, {0.6, 0.2, 1.2}, stone);
	SolidBox(scene, "Block On", {2.15, 0.1, 0}, {0.6, 0.2, 1.2}, stone);
	actor("Block Plain", {0.25, 0, 0}, kPi, false);
	actor("Block Fitted", {1.85, 0, 0}, kPi, true);
	actor("Flat Fitted", {3.4, 0, 0}, kPi, true);
	for(int i = 0; i < 6; ++i) SolidBox(scene, "Step " + Num(i), {-0.75 + 0.4 * i, 0.09 * (i + 1), 3.4}, {0.4, 0.18 * (i + 1), 1.6}, stone);
	SolidBox(scene, "Landing", {2.65, 0.54, 3.4}, {2, 1.08, 1.6}, stone);
	Character(scene, "Climber", {-2.4, 0.05, 3.4}, {.yaw = kPi / 2, .color = fitted, .autopilot = {{0, 0, 0, 0}, {0.4, 1, 0, 0}, {2.6, 0, 0, 0}, {3.2, -1, 0, 0}, {4.4, 0, 0, 0}, {4.6, 0, 0, 1}, {4.9, 0, 0, 0}},
		.maxSpeed = 1.6, .characterController = true, .footIK = true, .explorer = bundled});
	return scene;
}

// 骨に付ける: 走る人物の手に剣 (FollowComponent)、頭に当たり判定 (ColliderComponent の boneName)。
Scene Attach(){
	Scene scene;
	AnimationStage(scene);
	const auto actor = [&](const std::string& name, double x, const char* clip, const std::vector<std::string>& extra = {}){
		return scene.Add(name, {{x, 0, 0}, {0.01, 0.01, 0.01}, Yaw(kPi * 0.75)}, Join({Material(Plain({0.86, 0.8, 0.74}, 0.6)), Texture(), Model("Asset/Model/Y Bot.fbx"),
			YamlScript("AnimatorComponent", {{"controller", std::string("Asset/Animator/") + clip + ".animator"}, {"playbackSpeed", "1"}, {"logActivity", "false"}})}, extra));
	};
	const auto sword = [&](const std::string& name, int owner, const std::vector<std::string>& extra = {}){
		Box(scene, name, {0, 0, 0}, {0.05, 0.95, 0.02}, {.color = {0.8, 0.85, 0.95}, .metallic = 0.9, .roughness = 0.25}, {}, Join({Component("FollowComponent", {
			{"TargetEntity", Num(owner)}, {"BoneName", "\"mixamorig:RightHand\""}, {"PositionOffset", Xyz({0, 0.09, 0.4})}, {"RotationOffset", Xyz({90, 0, 0})},
			{"LocalOffset", "true"}, {"FollowPosition", "true"}, {"FollowRotation", "true"}})}, extra));
	};
	sword("Sword Idle", actor("Guard", -1.6, "Locomotion"));
	sword("Sword Run", actor("Runner", 0.2, "Running"), {Probe("Sword", {0.2, 1, 0}, 3)});
	// 頭の上に板の形の当たり判定。落とした箱が載る (無ければ床まで落ちる)。
	actor("Porter", 2.2, "Locomotion", {Collider({.offset = {0, 24, 0}, .staticFriction = 1, .dynamicFriction = 1, .bone = "mixamorig:Head", .size = {60, 6, 60}})});
	Box(scene, "Crate", {2.2, 2.6, 0}, {0.35, 0.35, 0.35}, {.color = {1, 1, 1}, .roughness = 1, .surface = "WoodPlanks", .tile = 0.8}, {},
		{Collider({.dynamic = true, .staticFriction = 1, .dynamicFriction = 1}), Probe("Crate", {2.2, 0, 0}, 3)});
	return scene;
}

// スクリプトの物理 API (Script/Script/PhysicsApiCheck.cpp が名前で探す)。
Scene PhysicsApi(){
	Scene scene;
	scene.Add("Camera", {{0, 3.5, -8}, {1, 1, 1}, LookAlong({0, -2.5, 8})}, {Camera({0, 1, 0})});
	Sun(scene, "Sun", {0.4, -0.8, 0.45}, {2.2, 2.1, 1.9}, {0.35, 0.38, 0.45}, 3, 80);
	SolidBox(scene, "Floor", {0, -0.5, 0}, {20, 1, 20}, {.color = {0.55, 0.58, 0.62}});
	SolidBox(scene, "Wall", {4, 1.5, 0}, {1, 3, 4}, {.color = {0.7, 0.4, 0.35}});
	Box(scene, "Ball", {-2, 0.5, 0}, {1, 1, 1}, {.color = {0.3, 0.55, 0.85}}, {}, {Collider({.dynamic = true, .mass = 2})});
	scene.Add("Zone", {{0, 1, 2}, {1, 1, 1}}, {Collider({.trigger = true})});
	scene.Add("Walker", {{2.4, 0.05, 1.2}}, {Component("CharacterControllerComponent", {{"Radius", "0.3"}, {"Height", "1.8"}, {"Center", Xyz({0, 0.92, 0})}, {"StepOffset", "0.35"},
		{"SlopeLimit", "50"}, {"SkinWidth", "0.02"}, {"UseGravity", "false"}}), CharacterMaterial(), Model("Asset/Model/Characters/Robot.glb")});
	Box(scene, "Checker", {0, 1.5, 0}, {1, 1, 1}, {.color = {0.95, 0.75, 0.3}}, {}, {Collider({.dynamic = true}), Component("ScriptComponent", {}, "        PhysicsApiCheck: {}\n")});
	return scene;
}

} // namespace

std::vector<Output> TestScenes(){
	std::vector<Output> outputs = {
		{"ShadowCascades/Asset/Scene/Main.scene", ShadowCascades},
		{"TemporalMotion/Asset/Scene/Main.scene", TemporalMotion},
		{"ClusteredLightsStress/Asset/Scene/Main.scene", ClusteredLights},
		{"RenderTest/Asset/Scene/Main.scene", DenseCulling},
		{"EffectsShowcase/Asset/Scene/Main.scene", EffectsShowcase},
		{"EffectsShowcase/Asset/Scene/Perf.scene", EffectsPerf},
		{"EffectsShowcase/Asset/Scene/Basic.scene", EffectsBasic},
		{"LodProbes/Asset/Scene/Lod.scene", []{ return LodField(false); }},
		{"LodProbes/Asset/Scene/LodStatic.scene", []{ return LodField(true); }},
		{"LodProbes/Asset/Scene/Probes.scene", ProbeRoom},
		{"CharacterPhysics/Asset/Scene/Main.scene", []{ return CharacterCourse(false); }},
		{"CharacterPhysics/Asset/Scene/Cct.scene", []{ return CharacterCourse(true); }},
		{"CharacterPhysics/Asset/Scene/Joints.scene", Joints},
		{"CharacterPhysics/Asset/Scene/Sequence.scene", SequenceCourse},
		{"SkinnedAnimation/Asset/Scene/Main.scene", Skinned},
		{"SkinnedAnimation/Asset/Scene/Animator.scene", Animators},
		{"SkinnedAnimation/Asset/Scene/Characters.scene", Characters},
		{"MaterialGallery/Asset/Scene/VertexColors.scene", VertexColors},
		{"MaterialGallery/Asset/Scene/SurfaceMaps.scene", SurfaceMaps},
		{"MaterialGallery/Asset/Scene/MaterialGraphs.scene", MaterialGraphs},
		{"SkinnedAnimation/Asset/Scene/FootIK.scene", []{ return FootIK(false); }},
		{"SkinnedAnimation/Asset/Scene/FootIKBundled.scene", []{ return FootIK(true); }},
		{"SkinnedAnimation/Asset/Scene/Attach.scene", Attach},
		{"CharacterPhysics/Asset/Scene/ScriptApi.scene", PhysicsApi},
		{"PostEffects/Asset/Scene/Main.scene", []{ return PostEffects({"SSAO", "SSR", "Bloom", "Fog", "DOF"}); }},
		{"PostEffects/Asset/Scene/NoPost.scene", []{ return PostEffects({}); }},
		{"PostEffects/Asset/Scene/Decals.scene", Decals},
		{"PostEffects/Asset/Scene/IndirectLight.scene", IndirectLight},
		{"PostEffects/Asset/Scene/WorldLight.scene", WorldLight},
	};
	for(const std::string name : {"SSAO", "SSR", "Bloom", "Fog", "DOF"}){
		outputs.push_back({"PostEffects/Asset/Scene/" + name + ".scene", [name]{ return PostEffects({name}); }});
	}
	return outputs;
}

} // namespace scenes
