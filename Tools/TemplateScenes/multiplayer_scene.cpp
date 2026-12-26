// Multiplayer: 部屋に集まってコインを拾い合う庭。部屋の画面、Player とコインの Prefab、みんなで押せる木箱と球。
#include "ui_writer.h"

namespace scenes {

namespace {

const Paint kGrass{.color = {0.9, 0.92, 0.86}, .roughness = 1, .surface = "Grass", .tile = 3};
const Paint kCobble{.color = {0.95, 0.93, 0.9}, .roughness = 1, .surface = "Cobblestone", .tile = 2.4};
const Paint kBricks{.color = {0.95, 0.9, 0.88}, .roughness = 1, .surface = "Bricks", .tile = 2};
const Paint kConcrete{.color = {0.88, 0.87, 0.84}, .roughness = 1, .surface = "Concrete", .tile = 2};
const Paint kPlanks{.color = {1, 0.95, 0.88}, .roughness = 1, .surface = "WoodPlanks", .tile = 1.6};

std::string Network(double rate = 20, bool move = true, bool animator = false){
	return Component("NetworkComponent", {{"Rate", Num(rate)}, {"SyncTransform", Bool(move)}, {"SyncAnimator", Bool(animator)}, {"SnapDistance", "4"}});
}

std::string Player(const std::vector<Vec3>& route){
	std::string points = route.empty() ? "          autopilot: []\n" : "          autopilot:\n";
	for(const Vec3& point : route) points += "            - " + List(point) + "\n";
	return Scene::Prefab("Player", {}, {
		Component("CharacterControllerComponent", {{"Radius", "0.3"}, {"Height", "1.8"}, {"Center", Xyz({0, 0.92, 0})}, {"StepOffset", "0.35"},
			{"SlopeLimit", "50"}, {"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "1"},
			{"PushRigidbodies", "true"}, {"PushForce", "60"}, {"UseGravity", "false"}}),
		CharacterMaterial(), Model("Asset/Model/Characters/Explorer.glb"),
		Component("AnimatorComponent", {{"controller", "Asset/Animator/Character.animator"}}),
		Component("FootIKComponent"), Network(20, true, true),
		Component("ScriptComponent", {}, "        ThirdPersonCharacter:\n" + points)});
}

std::string Coin(){
	const double s = 0.32 / kBallRadius;
	std::vector<std::string> parts = BallParts({.color = {1, 0.62, 0.06}, .metallic = 0.15, .roughness = 0.35});
	parts.push_back(Network(1, false));
	parts.push_back(Component("ScriptComponent", {}, "        Spinner:\n          turns: 0.5\n          bob: 0.08\n"));
	return Scene::Prefab("Coin", {{0, 0, 0}, {s, s, s * 0.22}}, parts);
}

void SmallButton(Scene& scene, int parent, const std::string& name, double x, double y, double width, const std::string& text, bool first = false){
	const int id = scene.Add(name, {.parent = parent}, {UIRect({.x = x, .y = y, .width = width, .height = 46, .target = true}), Image(kButton, 0.95), Component("UIButtonComponent", Selectable(first))});
	Words(scene, id, name + " Label", {.stretch = true}, text, 22, kPaper);
}

Scene Multiplayer(bool check){
	Scene scene;
	scene.Add("Camera", {{0, 9, -21}}, {Camera({0, 1.5, 0}, {.fov = 0.95, .farClip = 600})});
	Sun(scene, "Sun (CSM)", {0.55, -0.62, 0.56}, kDaySun, kDayAmbient, 4, 300);
	Sky(scene, {{"Intensity", "1"}, {"Haze", "0.3"}, {"CloudAmount", "0.5"}, {"Fog", "true"}, {"FogDensity", "0.006"}, {"FogHeightFalloff", "0.02"}, {"FogStart", "20"}});
	scene.Add("Room", {}, {Component("NetworkRoomComponent", {{"PlayerPrefab", check ? "Asset/Prefab/PilotPlayer.prefab" : "Asset/Prefab/Player.prefab"},
		{"SpawnPoint", "Spawn"}, {"MaxPlayers", "8"}, {"Port", check ? "27971" : "27960"}, {"PlayAlone", "false"}})});

	SolidBox(scene, "Ground", {0, -0.5, 0}, {400, 1, 400}, kGrass, {}, {Component("GrassComponent")});
	SolidBox(scene, "Plaza", {0, 0.02, 0}, {26, 0.08, 26}, kCobble);
	// 中央の壇。四方の坂から上がれる。
	SolidBox(scene, "Stage", {0, 0.7, 0}, {6, 1.4, 6}, kBricks);
	SolidBox(scene, "Stage Top", {0, 1.45, 0}, {6.4, 0.1, 6.4}, kConcrete);
	const double rise = 1.44, run = 3.6, slope = std::atan2(rise, run);
	SolidBox(scene, "Ramp South", {0, 0.06 + rise / 2 - 0.1 * std::cos(slope), -3.2 - run / 2 + 0.1 * std::sin(slope)}, {2.6, 0.2, std::hypot(rise, run)}, kPlanks, Pitch(-slope));
	SolidBox(scene, "Ramp North", {0, 0.06 + rise / 2 - 0.1 * std::cos(slope), 3.2 + run / 2 - 0.1 * std::sin(slope)}, {2.6, 0.2, std::hypot(rise, run)}, kPlanks, Pitch(slope));
	int number = 0;
	for(const double x : {-13.0, 13.0}) for(const double z : {-13.0, 13.0}){
		const std::string id = Num(++number);
		SolidBox(scene, "Pillar " + id, {x, 1.25, z}, {0.8, 2.5, 0.8}, kConcrete);
		SolidBox(scene, "Pillar Top " + id, {x, 2.58, z}, {1.05, 0.16, 1.05}, kConcrete);
	}
	number = 0;
	for(const Vec3 p : {Vec3{-14.5, 0.5, 5}, Vec3{14.5, 0.5, -5}}) SolidBox(scene, "Low Wall " + Num(++number), p, {4.5, 1, 0.5}, kBricks, Yaw(kPi / 2));

	// みんなで押せる物。動かすのは Host で、他の人には同じ動きが見える。
	const Body crate{.dynamic = true, .dynamicFriction = 0.5, .mass = 12};
	number = 0;
	for(const Vec3 p : {Vec3{-6, 0.56, -7}, Vec3{-5, 0.56, -7.2}, Vec3{-5.6, 1.56, -7.1}, Vec3{7, 0.56, 6}, Vec3{6, 0.56, 7}})
		Box(scene, "Crate " + Num(++number), p, {1, 1, 1}, kPlanks, Yaw(0.12 * number), {Collider(crate), Network()});
	const Body ball{.dynamic = true, .shape = Shape::Sphere, .radius = kBallRadius, .restitution = 0.5, .mass = 4};
	const Vec3 colors[] = {{0.85, 0.09, 0.07}, {0.95, 0.6, 0.06}, {0.1, 0.35, 0.8}};
	for(int i = 0; i < 3; ++i){
		const double s = 0.45 / kBallRadius;
		scene.Add("Ball " + Num(i + 1), {{-1.5 + 1.5 * i, 0.52, -9}, {s, s, s}}, Join(BallParts({.color = colors[i], .roughness = 0.28}), {Collider(ball), Network()}));
	}

	std::mt19937 random(20261226);
	auto roll = [&](double low, double high){ return low + (high - low) * (random() / 4294967296.0); };
	const char* trees[] = {"tree_pine", "tree_oak", "tree_birch", "tree_pine"};
	for(int i = 1; i <= 110; ++i){
		const double angle = roll(-kPi, kPi), radius = 22 + 55 * std::sqrt(roll(0, 1)), s = roll(0.8, 1.2);
		scene.Add("Tree " + Num(i), {{std::sin(angle) * radius, -0.05, std::cos(angle) * radius}, {s, s, s}, Yaw(roll(-kPi, kPi))},
			{Static(), Model(std::string("Asset/Model/Basic/") + trees[random() % 4] + ".obj"), Collider({.shape = Shape::Capsule, .offset = {0, 1.5, 0}, .radius = 0.32, .height = 2.4})});
	}

	for(int i = 0; i < 8; ++i){
		const double angle = kPi / 4 * i + kPi;
		scene.Add("Spawn " + Num(i + 1), {{std::sin(angle) * 10.5, 0.1, std::cos(angle) * 10.5}, {1, 1, 1}, Yaw(angle + kPi)}, {});
	}

	std::string spots = "          spots:\n";
	const auto spot = [&](double x, double y, double z){ spots += "            - " + List({x, y, z}) + "\n"; };
	for(int i = 0; i < 12; ++i) spot(std::sin(kPi / 6 * i) * 8.6, 0.95, std::cos(kPi / 6 * i) * 8.6);
	for(int i = 0; i < 12; ++i) spot(std::sin(kPi / 6 * i + 0.26) * 11.8, 0.95, std::cos(kPi / 6 * i + 0.26) * 11.8);
	for(const double x : {-2.2, 0.0, 2.2}) for(const double z : {-2.2, 2.2}) spot(x, 2.4, z);
	scene.Add("Rules", {}, {Component("ScriptComponent", {}, std::string("        CoinRush:\n          coinPrefab: Asset/Prefab/Coin.prefab\n          coins: 10\n          roundTime: ") +
		(check ? "20" : "90") + "\n          logPositions: " + Bool(check) + "\n" + spots)});

	// ---- 画面 ----
	const int hud = Canvas(scene, "HUD UI", false, 0);
	Words(scene, hud, "Time", {.anchorY = 0, .y = 38, .width = 300, .height = 50}, "", 40, kPaper);
	Words(scene, hud, "Winner", {.y = -140, .width = 1000, .height = 70}, "", 52, kGold);
	Words(scene, hud, "Feed", {.anchorY = 0, .y = 84, .width = 900, .height = 34}, "", 22, kGold);
	for(int i = 0; i < 8; ++i) Words(scene, hud, "Score " + Num(i + 1), {.anchorX = 0, .anchorY = 0, .x = 190, .y = 34 + 28.0 * i, .width = 340, .height = 28}, "", 21, kPaper, 0);
	for(int i = 0; i < 8; ++i) Words(scene, hud, "Tag " + Num(i + 1), {.width = 260, .height = 28}, "", 20, kPaper);
	Words(scene, hud, "Help", {.anchorY = 1, .y = -22, .width = 1100, .height = 30}, "", 19, kPaper);

	const int title = Canvas(scene, "Title UI", true, 0.45);
	Words(scene, title, "Title Heading", {.y = -270, .width = 1000, .height = 80}, "@net.title", 58, kGold);
	Words(scene, title, "Net Name Caption", {.x = -330, .y = -190, .width = 300, .height = 30}, "@net.name", 20, kPaper);
	SmallButton(scene, title, "Net Name", -330, -154, 340, "");
	SmallButton(scene, title, "Net Host", -330, -84, 340, "@net.host", true);
	Words(scene, title, "Net Address Caption", {.x = -330, .y = -14, .width = 340, .height = 30}, "@net.address_caption", 20, kPaper);
	SmallButton(scene, title, "Net Address", -330, 22, 340, "");
	SmallButton(scene, title, "Net Join", -330, 80, 340, "@net.join");
	Words(scene, title, "Net Rooms Caption", {.x = 240, .y = -190, .width = 520, .height = 30}, "@net.rooms", 20, kPaper);
	Words(scene, title, "Net Searching", {.x = 240, .y = -150, .width = 520, .height = 30}, "@net.searching", 20, kPaper);
	for(int i = 0; i < 4; ++i) SmallButton(scene, title, "Net Room " + Num(i + 1), 240, -154 + 58.0 * i, 520, "");
	Words(scene, title, "Net Message", {.y = 150, .width = 1100, .height = 34}, "", 22, kGold);
	SmallButton(scene, title, "Title Settings", -120, 220, 220, "@menu.settings");
	SmallButton(scene, title, "Title Quit", 120, 220, 220, "@menu.quit");

	const int pause = Canvas(scene, "Pause UI", false, 0.6);
	Words(scene, pause, "Pause Heading", {.y = -160, .width = 800, .height = 60}, "@menu.menu", 48, kGold);
	Words(scene, pause, "Pause Address", {.y = -104, .width = 1100, .height = 34}, "", 22, kPaper);
	Button(scene, pause, "Pause Resume", -40, "@menu.resume");
	Button(scene, pause, "Pause Settings", 20, "@menu.settings");
	Button(scene, pause, "Pause Title", 80, "@net.leave");
	Button(scene, pause, "Pause Quit", 140, "@menu.quit");
	SettingsScreens(scene, {.camera = true, .language = true});
	scene.Add("Menu", {}, {Component("ScriptComponent", {}, "        NetMenu:\n          roomRows: 4\n")});

	scene.Add("UI Sound", {}, {Sound("Asset/Audio/Synth/Click.wav", 0.4, "UI")});
	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Meadow.wav", 0.3, "BGM", true)});
	for(const auto& [name, file, volume] : std::vector<std::tuple<std::string, std::string, double>>{{"Coin Sound", "Coin", 0.5}, {"Jump Sound", "Jump", 0.35}, {"Landing Sound", "Landing", 0.6},
		{"Step Left Sound", "StepLeft", 0.5}, {"Step Right Sound", "StepRight", 0.5}}) scene.Add(name, {}, {Sound("Asset/Audio/Synth/" + file + ".wav", volume, "SE")});
	return scene;
}

} // namespace

std::vector<Output> MultiplayerScenes(){
	// 確認用: 外側をひと回りして、途中で跳び、壇へ上がる。
	std::vector<Vec3> route;
	for(int lap = 0; lap < 6; ++lap){
		for(int i = 0; i < 12; ++i) route.push_back({std::sin(kPi / 6 * i) * 8.6, i % 3 == 0 ? 1.0 : 0.0, std::cos(kPi / 6 * i) * 8.6});
		for(const Vec3 p : {Vec3{0, 0, 8.6}, Vec3{0, 0, 2.2}, Vec3{0, 0, -2.2}, Vec3{0, 0, -8.6}}) route.push_back(p);
	}
	return {
		{"Multiplayer/Asset/Scene/Main.scene", []{ return Multiplayer(false); }},
		{"Multiplayer/Asset/Scene/Check.scene", []{ return Multiplayer(true); }},
		{"Multiplayer/Asset/Prefab/Player.prefab", {}, []{ return Player({}); }},
		{"Multiplayer/Asset/Prefab/PilotPlayer.prefab", {}, [route]{ return Player(route); }},
		{"Multiplayer/Asset/Prefab/Coin.prefab", {}, []{ return Coin(); }},
	};
}

} // namespace scenes
