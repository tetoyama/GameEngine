// ThirdPerson: 三人称視点で歩き回る庭。階段・坂・足場・押せる木箱を一通り置いた、3D のゲームの出発点。
#include "ui_writer.h"

namespace scenes {

namespace {

const Paint kGrass{.color = {0.9, 0.92, 0.86}, .roughness = 1, .surface = "Grass", .tile = 3};
const Paint kCobble{.color = {0.95, 0.93, 0.9}, .roughness = 1, .surface = "Cobblestone", .tile = 2.4};
const Paint kDirt{.color = {0.95, 0.9, 0.85}, .roughness = 1, .surface = "Dirt", .tile = 2.5};
const Paint kBricks{.color = {0.95, 0.9, 0.88}, .roughness = 1, .surface = "Bricks", .tile = 2};
const Paint kConcrete{.color = {0.88, 0.87, 0.84}, .roughness = 1, .surface = "Concrete", .tile = 2};
const Paint kPlanks{.color = {1, 0.95, 0.88}, .roughness = 1, .surface = "WoodPlanks", .tile = 1.6};
const Paint kRockPaint{.color = {0.85, 0.85, 0.82}, .roughness = 1, .surface = "Rock", .tile = 2};

// モデルをそのまま置く (絵と色はモデルの中にある)。
void Prop(Scene& scene, const std::string& name, const std::string& model, Vec3 position, double scale, double yaw, const std::string& collider = {}){
	std::vector<std::string> parts = {Static(), Model("Asset/Model/Basic/" + model + ".obj")};
	if(!collider.empty()) parts.push_back(collider);
	scene.Add(name, {position, {scale, scale, scale}, Yaw(yaw)}, parts);
}
// 木の幹。葉はすり抜ける。
std::string Trunk(){ return Collider({.shape = Shape::Capsule, .offset = {0, 1.5, 0}, .radius = 0.32, .height = 2.4}); }

void Player(Scene& scene, Vec3 position, const std::vector<Vec3>& route){
	std::string points = route.empty() ? "          autopilot: []\n" : "          autopilot:\n";
	for(const Vec3& point : route) points += "            - " + List(point) + "\n";
	scene.Add("Player", {position}, {
		Component("CharacterControllerComponent", {{"Radius", "0.3"}, {"Height", "1.8"}, {"Center", Xyz({0, 0.92, 0})}, {"StepOffset", "0.35"},
			{"SlopeLimit", "50"}, {"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "1"},
			{"PushRigidbodies", "true"}, {"PushForce", "60"}, {"UseGravity", "false"}}),
		CharacterMaterial(), Model("Asset/Model/Characters/Explorer.glb"),
		Component("AnimatorComponent", {{"controller", "Asset/Animator/Character.animator"}}),
		Component("FootIKComponent"),
		Component("ScriptComponent", {}, "        ThirdPersonCharacter:\n" + points)});
}

Scene ThirdPerson(bool pilot, const std::string& open = {}){
	Scene scene;
	scene.Add("Camera", {{0, 2.7, -11.8}}, {Camera({0, 1.5, -7}, {.fov = 0.95, .farClip = 600})});
	Sun(scene, "Sun (CSM)", {0.55, -0.62, 0.56}, kDaySun, kDayAmbient, 4, 300);
	Sky(scene, {{"Intensity", "1"}, {"Haze", "0.3"}, {"CloudAmount", "0.5"}, {"Fog", "true"}, {"FogDensity", "0.006"}, {"FogHeightFalloff", "0.02"}, {"FogStart", "20"}});

	// 地面と広場
	SolidBox(scene, "Ground", {0, -0.5, 0}, {400, 1, 400}, kGrass, {}, {Component("GrassComponent")});
	SolidBox(scene, "Plaza", {0, 0.02, 0}, {17, 0.08, 14}, kCobble);
	SolidBox(scene, "Path", {0, 0.01, -15}, {3.4, 0.06, 16}, kDirt);

	// 高台と、上がる道 2 つ (左は階段、右は坂)
	SolidBox(scene, "Terrace", {0, 0.95, 10}, {17, 1.9, 6}, kBricks);
	SolidBox(scene, "Terrace Top", {0, 1.95, 10}, {17.4, 0.1, 6.4}, kConcrete);
	for(int i = 0; i < 9; ++i){
		const double top = 0.2 * (i + 1) + 0.02;
		SolidBox(scene, "Stair " + Num(i + 1), {-4.5, top / 2, 3.4 + 0.4 * i}, {3, top, 0.4}, kConcrete);
	}
	const double rise = 2.0 - 0.06, run = 5.0, slope = std::atan2(rise, run);
	SolidBox(scene, "Ramp", {4.5, 0.06 + rise / 2 - 0.1 * std::cos(slope), 6.8 - run / 2 + 0.1 * std::sin(slope)}, {3, 0.2, std::hypot(rise, run)}, kPlanks, Pitch(-slope));

	// 高台から飛び移る足場
	const Vec3 steps[] = {{11.0, 2.5, 10}, {14.0, 3.2, 8.6}, {16.6, 3.9, 6.2}, {17.2, 4.6, 2.6}};
	for(int i = 0; i < 4; ++i){
		const Vec3 p = steps[i];
		SolidBox(scene, "Step Platform " + Num(i + 1), {p.x, p.y - 0.15, p.z}, {2, 0.3, 2}, kPlanks);
		SolidBox(scene, "Step Post " + Num(i + 1), {p.x, (p.y - 0.3) / 2, p.z}, {0.4, p.y - 0.3, 0.4}, kConcrete);
	}
	SolidBox(scene, "Lookout", {16.5, 2.5, -2.4}, {4, 5, 4}, kBricks);
	SolidBox(scene, "Lookout Top", {16.5, 5.05, -2.4}, {4.4, 0.1, 4.4}, kConcrete);
	Sphere(scene, "Chrome Ball", {16.5, 5.8, -2.6}, 0.7, {.color = {0.95, 0.95, 0.97}, .metallic = 1, .roughness = 0.06});

	// 囲いと柱
	SolidBox(scene, "Wall Left", {-8.7, 0.7, 0}, {0.4, 1.4, 13.2}, kBricks);
	SolidBox(scene, "Wall Left Cap", {-8.7, 1.45, 0}, {0.6, 0.1, 13.4}, kConcrete);
	int number = 0;
	for(const double x : {-8.7, 8.7}) for(const double z : {-6.8, 6.6}){
		const std::string id = Num(++number);
		SolidBox(scene, "Pillar " + id, {x, 1.25, z}, {0.8, 2.5, 0.8}, kConcrete);
		SolidBox(scene, "Pillar Top " + id, {x, 2.58, z}, {1.05, 0.16, 1.05}, kConcrete);
	}

	// 押せる木箱と、転がる球
	const Body crate{.dynamic = true, .dynamicFriction = 0.5, .mass = 12};
	const Vec3 crates[] = {{-5.6, 0.56, -2.6}, {-5.5, 0.56, -1.5}, {-5.6, 1.56, -2.1}, {5.4, 0.56, -3.4}, {6.0, 0.56, -1.0}};
	for(int i = 0; i < 5; ++i) Box(scene, "Crate " + Num(i + 1), crates[i], {1, 1, 1}, kPlanks, Yaw(0.12 * i - 0.2), {Collider(crate)});
	const Body ball{.dynamic = true, .shape = Shape::Sphere, .radius = kBallRadius, .restitution = 0.5, .mass = 4};
	const Vec3 colors[] = {{0.85, 0.09, 0.07}, {0.95, 0.6, 0.06}, {0.1, 0.35, 0.8}};
	for(int i = 0; i < 3; ++i){
		const double s = 0.4 / kBallRadius;
		scene.Add("Ball " + Num(i + 1), {{2.2 + 0.95 * i, 0.47, 1.4 - 0.5 * i}, {s, s, s}}, Join(BallParts({.color = colors[i], .roughness = 0.28}), {Collider(ball)}));
	}

	// 木・茂み・岩
	std::mt19937 random(20261224);
	auto roll = [&](double low, double high){ return low + (high - low) * (random() / 4294967296.0); };
	const char* trees[] = {"tree_pine", "tree_oak", "tree_birch", "tree_pine"};
	for(int i = 0, placed = 0; placed < 130 && i < 4000; ++i){
		const double angle = roll(-kPi, kPi), radius = 19 + 60 * std::sqrt(roll(0, 1)), x = std::sin(angle) * radius, z = std::cos(angle) * radius;
		if(std::fabs(x) < 4 && z < 0) continue;                       // 道の先は空ける
		if(std::hypot(x - 16, z - 3) < 11) continue;                  // 足場のまわり
		Prop(scene, "Tree " + Num(++placed), trees[random() % 4], {x, -0.05, z}, roll(0.8, 1.2), roll(-kPi, kPi), Trunk());
	}
	const Vec3 bushes[] = {{-10.2, -0.05, -4}, {-10.4, -0.05, 2.5}, {-9.9, -0.05, 9}, {9.9, -0.05, -8}, {-3.2, -0.05, -9}, {3.3, -0.05, -11}, {10.6, -0.05, 4.4}, {-3, -0.05, -17}};
	number = 0;
	for(const Vec3& position : bushes) Prop(scene, "Bush " + Num(++number), "bush", position, roll(0.9, 1.25), roll(-kPi, kPi));
	const Vec3 rocks[] = {{-12, 0, -8}, {-13.4, 0, -6.6}, {4.6, 0, -13}, {11.8, 0, -9.5}, {-5, 0, -15}, {9.8, 0, 14.6}, {-11.5, 0, 13}};
	number = 0;
	for(const Vec3& position : rocks){
		const double s = roll(0.7, 1.5);
		scene.Add("Rock " + Num(++number), {position, {s, s, s}, Yaw(roll(-kPi, kPi))}, {Material(kRockPaint), Texture("Asset/Texture/Surface/Rock.png", 1, 1),
			Model(number % 2 ? "Asset/Model/Basic/rock_a.obj" : "Asset/Model/Basic/rock_b.obj"), Collider({.shape = Shape::Sphere, .offset = {0, 0.2, 0}, .radius = 0.55})});
	}

	// 自動の確認: 階段で高台へ、坂で降りて、もう一度登り、足場を跳んで見晴らし台まで行く。
	std::vector<Vec3> route;
	if(pilot) route = {{0, 0, -2}, {-4.5, 0, 1.5}, {-4.5, 0, 9}, {4.5, 0, 9}, {4.5, 0, 0.6}, {4.5, 0, 9.6}, {8.2, 0, 10}, {11, 1, 10}, {11.7, 0, 9.7}, {14, 1, 8.6}, {14.7, 0, 8},
		{16.6, 1, 6.2}, {16.8, 0, 5.5}, {17.2, 1, 2.6}, {17.1, 0, 1.9}, {16.6, 1, -1.2}};
	Player(scene, {0, 0.1, -7}, route);

	const int help = Canvas(scene, "Help UI", true, 0);
	Words(scene, help, "Help", {.anchorY = 1, .y = -22, .width = 1100, .height = 30}, "", 19, kPaper);

	PauseScreens(scene, {.camera = true, .language = true}, !pilot, open);

	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Meadow.wav", 0.35, "BGM", true)});
	scene.Add("Jump Sound", {}, {Sound("Asset/Audio/Synth/Jump.wav", 0.35, "SE")});
	scene.Add("Landing Sound", {}, {Sound("Asset/Audio/Synth/Landing.wav", 0.6, "SE")});
	scene.Add("Step Left Sound", {}, {Sound("Asset/Audio/Synth/StepLeft.wav", 0.5, "SE")});
	scene.Add("Step Right Sound", {}, {Sound("Asset/Audio/Synth/StepRight.wav", 0.5, "SE")});
	return scene;
}

} // namespace

std::vector<Output> ThirdPersonScenes(){
	return {
		{"ThirdPerson/Asset/Scene/Main.scene", []{ return ThirdPerson(false); }},
		{"ThirdPerson/Asset/Scene/Autopilot.scene", []{ return ThirdPerson(true); }},
		{"ThirdPerson/Asset/Scene/CheckSettings.scene", []{ return ThirdPerson(true, "settings"); }},
		{"ThirdPerson/Asset/Scene/CheckControls.scene", []{ return ThirdPerson(true, "controls"); }},
	};
}

} // namespace scenes
