// VoxelWorld: ブロックでできた、どこまでも続く世界を歩く。決まりは Asset/Voxel/Default (書き方は Docs/Voxel_World.md)。
#include <array>
#include <optional>

#include "ui_writer.h"

namespace scenes {

namespace {

// 世界の x, z が Scene の 0 に来るように置く (16 m 単位)。y は海面が 0。
std::string World(const Fields& overrides = {}){
	Fields fields = {{"Enabled", "true"}, {"World", "Asset/Voxel/Default/World.yaml"}, {"Seed", "0"}, {"Clouds", "0.5"}};
	fields.insert(fields.end(), overrides.begin(), overrides.end());
	return Component("VoxelWorldComponent", fields);
}

void Weather(Scene& scene, Vec3 sun, Vec3 color){
	Sun(scene, "Sun (CSM)", sun, color, kDayAmbient, 4, 300, {{"ShadowDistance", "220"}});
	Sky(scene, {{"Intensity", "1"}, {"Haze", "0.35"}, {"CloudAmount", "0.14"}, {"Fog", "true"}, {"FogDensity", "0.0006"}, {"FogHeightFalloff", "0.004"}, {"FogStart", "60"}});
}

// 眺めるだけのシーン (検証用)。shift = Scene の原点からどれだけ離して置くか。絵は同じになるはず。
Scene View(int x, int z, Vec3 eye, Vec3 target, Vec3 sun = {0.55, -0.62, 0.56}, int shift = 0){
	Scene scene;
	x -= shift;
	z -= shift;
	eye.x += shift, eye.z += shift, target.x += shift, target.z += shift;
	scene.Add("Camera", {eye}, {Camera(target, {.fov = 1.05, .nearClip = 0.15, .farClip = 8000})});
	Weather(scene, sun, kDaySun);
	scene.Add("World", {{-static_cast<double>(x), -112, -static_cast<double>(z)}}, {World()});
	return scene;
}

void Push(Scene& scene, int parent, const std::string& name, const Rect& rect, const std::string& text, double size = 24, bool first = false){
	Rect place = rect;
	place.target = true;
	const int id = scene.Add(name, {.parent = parent}, {UIRect(place), Image(kButton, 0.92), Component("UIButtonComponent", Selectable(first))});
	Words(scene, id, name + " Label", {.stretch = true}, text, size, kPaper);
}

// VoxelMenu (Script/Script/VoxelMenu.h) が名前で探す画面。後ろに世界が見えるように、薄く暗くする。
void WorldScreens(Scene& scene, const std::string& check){
	const int title = Canvas(scene, "Title UI", false, 0.35);
	Words(scene, title, "Title Heading", {.y = -270, .width = 900, .height = 70}, "@worlds.heading", 48, kGold);
	for(int row = 0; row < 5; ++row){
		const std::string name = "World " + Num(row + 1);
		const double y = -180 + 64.0 * row;
		const int id = scene.Add(name, {.parent = title}, {UIRect({.x = -58, .y = y, .width = 604, .height = 56, .target = true}), Image(kButton, 0.92), Component("UIButtonComponent", Selectable(false))});
		Words(scene, id, name + " Name", {.anchorX = 0, .x = 20, .y = 0, .width = 290, .height = 50}, "", 24, kPaper, 0);
		Words(scene, id, name + " Detail", {.anchorX = 1, .x = -18, .y = 0, .width = 290, .height = 50}, "", 16, kPaper, 2);
		Push(scene, title, name + " Delete", {.x = 306, .y = y, .width = 108, .height = 56}, "@worlds.delete", 17);
	}
	Words(scene, title, "Worlds Message", {.y = 134, .width = 1000, .height = 32}, "", 20, kPaper);
	Push(scene, title, "Worlds Previous", {.x = -260, .y = 180, .width = 200, .height = 40}, "@worlds.previous", 20);
	Push(scene, title, "Worlds Next", {.x = 260, .y = 180, .width = 200, .height = 40}, "@worlds.next", 20);
	Push(scene, title, "Title New", {.y = 240, .width = 720, .height = 54}, "@worlds.new", 26, true);
	Push(scene, title, "Title Settings", {.x = -183, .y = 304, .width = 354, .height = 46}, "@menu.settings", 22);
	Push(scene, title, "Title Quit", {.x = 183, .y = 304, .width = 354, .height = 46}, "@menu.quit", 22);

	const int fresh = Canvas(scene, "New World UI", false, 0.35);
	scene.Add("New World Panel", {.parent = fresh}, {UIRect({.y = -10, .width = 760, .height = 470}), Image(kInk, 0.9)});
	Words(scene, fresh, "New World Heading", {.y = -196, .width = 700, .height = 60}, "@worlds.new", 42, kGold);
	Words(scene, fresh, "New World Label", {.x = -200, .y = -124, .width = 300, .height = 32}, "@worlds.seed", 22, kPaper, 0);
	scene.Add("New World Box", {.parent = fresh}, {UIRect({.x = -85, .y = -76, .width = 530, .height = 54}), Image(Vec3{0.2, 0.23, 0.32}, 1)});
	Words(scene, fresh, "New World Seed", {.x = -85, .y = -76, .width = 496, .height = 50}, "", 24, kPaper, 0);
	Push(scene, fresh, "New World Random", {.x = 268, .y = -76, .width = 160, .height = 54}, "@worlds.random", 20);
	Push(scene, fresh, "New World Mode", {.y = 8, .width = 696, .height = 44}, "", 20);
	Words(scene, fresh, "New World Hint", {.y = -32, .width = 700, .height = 30}, "@worlds.seed_hint", 17, kPaper);
	Push(scene, fresh, "New World Create", {.y = 68, .width = 696, .height = 58}, "@worlds.create", 26);
	Words(scene, fresh, "New World Message", {.y = 118, .width = 700, .height = 30}, "", 20, kGold);
	Push(scene, fresh, "New World Back", {.y = 166, .width = 300, .height = 46}, "@menu.back", 22);

	const int pause = Canvas(scene, "Pause UI", false, 0.6);
	scene.Add("Pause Panel", {.parent = pause}, {UIRect({.y = 0, .width = 420, .height = 370}), Image(kInk, 0.94)});
	Words(scene, pause, "Pause Heading", {.y = -130, .width = 800, .height = 60}, "@menu.paused", 48, kGold);
	Button(scene, pause, "Pause Resume", -46, "@menu.resume");
	Button(scene, pause, "Pause Settings", 14, "@menu.settings");
	Button(scene, pause, "Pause Title", 74, "@menu.title");
	Button(scene, pause, "Pause Quit", 134, "@menu.quit");
	SettingsScreens(scene, {.camera = true, .language = true, .controls = 45});
	scene.Add("Menu", {}, {Component("ScriptComponent", {}, "        VoxelMenu:\n          playerName: Player\n          seaLevel: 112\n          check: \"" + check + "\"\n")});
	scene.Add("UI Sound", {}, {Sound("Asset/Audio/Synth/Click.wav", 0.4, "UI")});
}

std::string Picture(const std::string& path, double alpha = 1){ return Component("UIImageComponent", {{"Color", Rgba(Vec3{1, 1, 1}, alpha)}, {"Image", path}}); }

// 持ち物の 1 マス: 絵、数、道具の減り。VoxelSurvival が名前で探す。
void Pocket(Scene& scene, int parent, const std::string& name, double x, double y, double size, bool button, bool marks, double anchorY = 0.5){
	Fields fields = Selectable(false);
	fields.push_back({"ShowHighlight", "false"});
	std::vector<std::string> parts{UIRect({.anchorY = anchorY, .x = x, .y = y, .width = size, .height = size, .target = button}), Image(button ? Vec3{0.2, 0.22, 0.28} : kInk, button ? 0.95 : 0.55)};
	if(button) parts.push_back(Component("UIButtonComponent", fields));
	const int id = scene.Add(name, {.parent = parent}, parts);
	scene.Add(name + " Icon", {.parent = id}, {UIRect({.width = size - 10, .height = size - 10, .visible = false}), Picture("")});
	Words(scene, id, name + " Count", {.anchorX = 1, .anchorY = 1, .x = -4, .y = 0, .width = size, .height = 20}, "", 16, kPaper, 2);
	scene.Add(name + " Wear", {.parent = id}, {UIRect({.anchorX = 0, .anchorY = 1, .x = (size - 36) / 2, .y = -3, .width = 36, .height = 3, .visible = false}), Image(Vec3{0.2, 0.85, 0.15}, 1)});
	if(!marks) return;
	scene.Add(name + " New", {.parent = id}, {UIRect({.anchorX = 0, .anchorY = 0, .x = 3, .y = 3, .width = 7, .height = 7, .visible = false}), Image(kGold, 1)});
	scene.Add(name + " Lock", {.parent = id}, {UIRect({.anchorY = 0, .width = size, .height = 3, .visible = false}), Image(Vec3{0.45, 0.75, 1}, 1)});
}

// 暮らす遊びの表示と、持ち物の画面。部品の入れ物はどれも画面いっぱいなので、マスの座標はすべて画面の真ん中から。
void SurvivalScreens(Scene& scene, int hud){
	const auto part = [&](int parent, const std::string& name, bool visible){ return scene.Add(name, {.parent = parent}, {UIRect({.stretch = true, .visible = visible})}); };
	const int living = part(hud, "Survival HUD", false);
	for(int n = 0; n < 9; ++n){
		const std::string name = "Hot " + Num(n + 1);
		const double x = (n - 4) * 48.0;
		scene.Add(name + " Mark", {.parent = living}, {UIRect({.anchorY = 1, .x = x, .y = -42, .width = 52, .height = 52, .visible = false}), Image(kGold, 1)});
		Pocket(scene, living, name, x, -44, 46, false, false, 1);
	}
	for(int n = 0; n < 10; ++n){
		const auto small = [&](const std::string& name, double x, double y){ scene.Add(name + " " + Num(n + 1), {.parent = living}, {UIRect({.anchorY = 1, .x = x, .y = y, .width = 19, .height = 19}), Picture("Asset/Voxel/Icon/Ui" + (name == "Air" ? "Bubble" : name) + ".png")}); };
		small("Heart", -206 + n * 19.0, -98);
		small("Food", 206 - n * 19.0, -98);
		small("Air", 206 - n * 19.0, -119);
	}
	Words(scene, living, "Held Name", {.anchorY = 1, .y = -124, .width = 400, .height = 26}, "", 18, kPaper);
	Words(scene, living, "Message", {.anchorY = 1, .y = -156, .width = 900, .height = 30}, "", 20, kGold);
	const int look = scene.Add("Look", {.parent = living}, {UIRect({.anchorY = 0, .y = 68, .width = 372, .height = 56, .visible = false}), Image(kInk, 0.72)});
	scene.Add("Look Icon", {.parent = look}, {UIRect({.anchorX = 0, .anchorY = 0, .x = 8, .y = 6, .width = 40, .height = 40}), Picture("")});
	Words(scene, look, "Look Name", {.anchorX = 0, .anchorY = 0, .x = 58, .y = 3, .width = 256, .height = 24}, "", 18, kPaper, 0);
	Words(scene, look, "Look Detail", {.anchorX = 0, .anchorY = 0, .x = 58, .y = 28, .width = 306, .height = 20}, "", 14, kGold, 0);
	scene.Add("Look Tool", {.parent = look}, {UIRect({.anchorX = 1, .anchorY = 0, .x = -24, .y = 4, .width = 24, .height = 24, .visible = false}), Picture("")});
	Words(scene, look, "Look Tool Mark", {.anchorX = 1, .anchorY = 0, .x = -6, .y = 6, .width = 18, .height = 20}, "", 15, kPaper);
	scene.Add("Look Bar", {.parent = look}, {UIRect({.anchorX = 0, .anchorY = 0, .x = 6, .y = 51, .width = 10, .height = 3, .visible = false}), Image(kGold, 1)});
	for(int n = 0; n < 9; ++n) Pocket(scene, look, "Look Item " + Num(n + 1), (n - 4) * 40.0, 58, 38, false, false, 0);
	const int compass = scene.Add("Compass", {.parent = living}, {UIRect({.anchorY = 0, .y = 14, .width = 420, .height = 50}), Image(kInk, 0.5)});
	for(const char* side : {"N", "E", "S", "W"}) Words(scene, compass, std::string("Compass ") + side, {.y = -10, .width = 40, .height = 30}, side, 20, side[0] == 'N' ? kGold : kPaper);
	Words(scene, compass, "Compass Home", {.y = 13, .width = 90, .height = 24, .visible = false}, "@survival.home", 15, Vec3{0.55, 0.85, 1});
	Words(scene, compass, "Compass Pack", {.y = 13, .width = 150, .height = 24, .visible = false}, "", 15, Vec3{1, 0.55, 0.4});
	Words(scene, living, "Clock", {.anchorX = 0, .anchorY = 0, .x = 20, .y = 16, .width = 260, .height = 28}, "", 18, kPaper, 0);
	Words(scene, living, "Place Text", {.anchorX = 0, .anchorY = 0, .x = 20, .y = 42, .width = 260, .height = 24}, "", 15, kPaper, 0);
	Words(scene, living, "Air Text", {.anchorX = 0, .anchorY = 0, .x = 20, .y = 64, .width = 320, .height = 24}, "", 15, kPaper, 0);
	Words(scene, living, "Biome Title", {.y = -150, .width = 900, .height = 70, .visible = false}, "", 46, kPaper);
	Words(scene, living, "Hurt Mark", {.width = 30, .height = 30, .visible = false}, "\\u25CF", 22, Vec3{1, 0.2, 0.12});
	Words(scene, living, "Hit Mark", {.width = 40, .height = 40, .visible = false}, "\\u00D7", 30, kPaper);
	for(int n = 0; n < 5; ++n){
		const std::string name = "Log " + Num(n + 1);
		scene.Add(name + " Icon", {.parent = living}, {UIRect({.anchorX = 1, .anchorY = 1, .x = -230, .y = -60 - 28.0 * n, .width = 24, .height = 24, .visible = false}), Picture("")});
		Words(scene, living, name, {.anchorX = 1, .anchorY = 1, .x = -16, .y = -60 - 28.0 * n, .width = 206, .height = 24}, "", 16, kPaper, 0);
	}
	scene.Add("Hurt", {.parent = living}, {UIRect({.stretch = true, .visible = false}), Image(Vec3{0.8, 0.05, 0.02}, 0.2)});
	scene.Add("Sleep", {.parent = living}, {UIRect({.stretch = true, .visible = false}), Image(Vec3{0, 0, 0}, 1)});
	Words(scene, living, "Dead Heading", {.y = -40, .width = 900, .height = 90, .visible = false}, "@survival.died", 54, Vec3{1, 0.35, 0.25});

	const int bag = Canvas(scene, "Bag UI", false, 0.45);
	scene.Add("Bag Panel", {.parent = bag}, {UIRect({.x = 130, .y = 0, .width = 520, .height = 560}), Image(kInk, 0.93)});
	Words(scene, bag, "Bag Heading", {.x = 130, .y = -254, .width = 460, .height = 36}, "", 24, kGold);
	const double cell = 52, left = 130 - cell * 4;
	for(int slot = 0; slot < 36; ++slot) Pocket(scene, bag, "Slot " + Num(slot), left + cell * (slot % 9), slot < 9 ? 172 : 0 + cell * (slot / 9 - 1), 48, true, true);
	const int craft = part(bag, "Craft Part", false);
	for(int n = 0; n < 9; ++n) Pocket(scene, craft, "Slot " + Num(36 + n), 40 + cell * (n % 3), -190 + cell * (n / 3), 48, true, false);
	scene.Add("Craft Arrow", {.parent = craft}, {UIRect({.x = 208, .y = -138, .width = 44, .height = 44}), Picture("Asset/Voxel/Icon/UiArrow.png", 0.7)});
	Pocket(scene, craft, "Slot 45", 272, -138, 56, true, false);
	const int furnace = part(bag, "Furnace Part", false);
	Pocket(scene, furnace, "Slot 46", 60, -190, 48, true, false);
	Pocket(scene, furnace, "Slot 47", 60, -86, 48, true, false);
	scene.Add("Furnace Flame", {.parent = furnace}, {UIRect({.x = 60, .y = -138, .width = 40, .height = 40}), Picture("Asset/Voxel/Icon/UiFlame.png")});
	const int arrow = scene.Add("Furnace Arrow", {.parent = furnace}, {UIRect({.x = 140, .y = -138, .width = 60, .height = 14}), Image(kButton, 1)});
	scene.Add("Furnace Arrow Fill", {.parent = arrow}, {UIRect({.anchorX = 0, .width = 1, .height = 14}), Image(kGold, 1)});
	Pocket(scene, furnace, "Slot 48", 220, -138, 56, true, false);
	const int chest = part(bag, "Chest Part", false);
	for(int n = 0; n < 27; ++n) Pocket(scene, chest, "Slot " + Num(49 + n), left + cell * (n % 9), -200 + cell * (n / 9), 48, true, false);
	Push(scene, chest, "Chest Sort", {.x = 340, .y = -254, .width = 90, .height = 30}, "@survival.sort", 15);
	Push(scene, chest, "Bag In", {.x = 60, .y = -42, .width = 90, .height = 26}, "@survival.all_in", 14);
	Push(scene, chest, "Bag Out", {.x = -40, .y = -42, .width = 90, .height = 26}, "@survival.all_out", 14);
	// 身に着ける物。空いた所には、着ける所の名前が薄く出る。
	const int back = part(bag, "Back Part", false);
	for(int n = 0; n < 8; ++n){
		Pocket(scene, back, "Slot " + Num(76 + n), -78 + cell * (n % 2), -206 + 50.0 * (n / 2), 48, true, false);
		Words(scene, back, "Place " + Num(n + 1), {.x = -78 + cell * (n % 2), .y = -206 + 50.0 * (n / 2), .width = 48, .height = 20}, "", 14, Vec3{0.5, 0.53, 0.6});
	}
	Push(scene, bag, "Bag View", {.x = 215, .y = -42, .width = 150, .height = 26, .visible = false}, "", 14);
	Push(scene, bag, "Bag Search", {.x = -50, .y = -254, .width = 150, .height = 28}, "@survival.search", 14);
	Push(scene, bag, "Bag Sort", {.x = 340, .y = -42, .width = 90, .height = 26}, "@survival.sort", 14);
	Push(scene, chest, "Bag Stow", {.x = 200, .y = -42, .width = 170, .height = 26}, "@survival.stow", 14);
	Words(scene, bag, "Bag Tip", {.x = 130, .y = 218, .width = 490, .height = 26}, "", 19, kPaper);
	Words(scene, bag, "Bag Tip Detail", {.x = 130, .y = 244, .width = 500, .height = 40}, "", 14, kGold);
	Words(scene, bag, "Bag Help", {.x = 0, .y = 312, .width = 1200, .height = 26}, "@survival.bag_help", 15, kPaper);

	const int recipes = part(bag, "Recipe Part", false);
	scene.Add("Recipe Panel", {.parent = recipes}, {UIRect({.x = -270, .y = 0, .width = 260, .height = 560}), Image(kInk, 0.93)});
	Words(scene, recipes, "Recipe Heading", {.x = -270, .y = -254, .width = 240, .height = 34}, "@survival.recipes", 20, kGold);
	Push(scene, recipes, "Recipe Only", {.x = -270, .y = -216, .width = 220, .height = 30}, "", 15);
	for(int n = 0; n < 24; ++n) Pocket(scene, recipes, "Recipe " + Num(n + 1), -270 + 56.0 * (n % 4 - 1.5), -166 + 56.0 * (n / 4), 52, true, false);
	Push(scene, recipes, "Recipe Previous", {.x = -350, .y = 180, .width = 70, .height = 34}, "\\u25C0", 16);
	Words(scene, recipes, "Recipe Page", {.x = -270, .y = 180, .width = 80, .height = 30}, "", 16, kPaper);
	Push(scene, recipes, "Recipe Next", {.x = -190, .y = 180, .width = 70, .height = 34}, "\\u25B6", 16);

	const int cursor = scene.Add("Cursor", {.parent = bag}, {UIRect({.width = 48, .height = 48, .visible = false})});
	scene.Add("Cursor Icon", {.parent = cursor}, {UIRect({.width = 42, .height = 42}), Picture("")});
	Words(scene, cursor, "Cursor Count", {.anchorX = 1, .anchorY = 1, .x = -2, .y = 0, .width = 48, .height = 20}, "", 16, kPaper, 2);
	scene.Add("Cursor Wear", {.parent = cursor}, {UIRect({.anchorX = 0, .anchorY = 1, .x = 6, .y = -3, .width = 36, .height = 3, .visible = false}), Image(Vec3{0.2, 0.85, 0.15}, 1)});
}

// 歩き回って、掘ったり積んだりする。check = ひとりで歩いて、穴と塔を作る (検証用)。worlds = 世界の一覧から始め、中の文字は VoxelMenu の check。
Scene Walk(bool check, const std::optional<std::string>& worlds = std::nullopt){
	Scene scene;
	scene.Add("Camera", {{13.5, 13, 2}}, {Camera({9, 12, 2}, {.fov = 1.05, .nearClip = 0.15, .farClip = 8000})});
	Weather(scene, {0.55, -0.62, 0.56}, kDaySun);
	scene.Add("World", {{2160, -112, -1344}}, {World()});

	std::string script = "        ThirdPersonCharacter:\n          cameraDistance: 4.5\n          cameraHeight: 2.05\n          eyeHeight: 1.62\n          fallHeight: -400\n          flySpeed: 11\n          autopilot:";
	script += check ? "\n            - [13, 0, 2.5]\n            - [13.5, 0, 6.5]\n            - [15.5, 0, 8.5]\n            - [17.5, 0, 12.5]\n            - [11.5, 0, 11.5]\n            - [7.6, 0, 11.5]\n            - [7.6, 34, 11.5]\n            - [-20, 34, 16]\n            - [-20, 0, 26]\n" : " []\n";
	script += std::string("        VoxelBuilder:\n          blocks: [brick, framed_brick, cobble, planks, stone, grass, oak_log, oak_leaves, sandstone, snow, crystal, lamp]\n          checkAt: ") + (check ? "1\n          checkPit: [2, 0, 3]\n          checkTower: [5, 0, 11]" : "0") + "\n";
	script += std::string("        VoxelBlueprint:\n          check: \"") + (check ? "all" : "") + "\"\n";
	if(worlds) script += "        VoxelSurvival:\n          check: \"" + (*worlds == "worlds" ? std::string() : *worlds) + "\"\n";
	scene.Add("Player", {{9, 10.1, 2}, {1, 1, 1}, Yaw(-kPi / 2)}, {
		Component("CharacterControllerComponent", {{"Radius", "0.3"}, {"Height", "1.8"}, {"Center", Xyz({0, 0.92, 0})}, {"StepOffset", "1.05"},      // 1 ブロックの段は、跳ばずに上がれる
			{"SlopeLimit", "50"}, {"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "1"},
			{"PushRigidbodies", "true"}, {"PushForce", "60"}, {"UseGravity", "false"}}),
		CharacterMaterial(), Model("Asset/Model/Characters/Explorer.glb"),
		Component("AnimatorComponent", {{"controller", "Asset/Animator/Character.animator"}}),
		Component("FootIKComponent"),
		Component("ScriptComponent", {}, script)});

	const int hud = Canvas(scene, "HUD UI", !worlds, 0);
	Words(scene, hud, "Crosshair", {.width = 40, .height = 40}, "+", 26, kPaper);
	Words(scene, hud, "Shape", {.anchorY = 1, .y = -86, .width = 600, .height = 28}, "", 18, kPaper);
	Words(scene, hud, "Block", {.anchorY = 1, .y = -58, .width = 600, .height = 34}, "", 24, kGold);
	Words(scene, hud, "Biome", {.anchorY = 0, .y = 34, .width = 600, .height = 34}, "", 22, kPaper);
	Words(scene, hud, "Help", {.anchorY = 1, .y = -22, .width = 1200, .height = 30}, "", 18, kPaper);
	if(worlds){ SurvivalScreens(scene, hud); WorldScreens(scene, *worlds); }
	else PauseScreens(scene, {.camera = true, .language = true, .controls = 19}, !check);

	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Meadow.wav", 0.35, "BGM", true)});
	const std::array<std::array<const char*, 2>, 14> sounds{{{"Jump Sound", "Jump"}, {"Landing Sound", "Landing"}, {"Step Left Sound", "StepLeft"}, {"Step Right Sound", "StepRight"}, {"Dig Sound", "Break"}, {"Place Sound", "Landing"}, {"Pick Sound", "Click"}, {"Tap Sound", "StepLeft"}, {"Hit Sound", "Break"}, {"Hurt Sound", "Landing"}, {"Thud Sound", "Impact"}, {"Crack Sound", "Break"}, {"Splash Sound", "Landing"}, {"Hiss Sound", "Hiss"}}};
	for(const auto& [name, file] : sounds) scene.Add(name, {}, {Sound(std::string("Asset/Audio/Synth/") + file + ".wav", 0.45, "SE")});
	return scene;
}

} // namespace

std::vector<Output> VoxelScenes(){
	return {
		{"VoxelWorld/Asset/Scene/Main.scene", []{ return Walk(false, ""); }},
		{"VoxelWorld/Asset/Scene/Worlds.scene", []{ return Walk(false, "worlds"); }},
		{"VoxelWorld/Asset/Scene/Survival.scene", []{ return Walk(false, "survival"); }},
		{"VoxelWorld/Asset/Scene/Autopilot.scene", []{ return Walk(true); }},
		{"VoxelWorld/Asset/Scene/View.scene", []{ return View(-2160, 1344, {4, 22, 0}, {-60, 18, 0}); }},
		{"VoxelWorld/Asset/Scene/FarView.scene", []{ return View(-2160, 1344, {4, 22, 0}, {-60, 18, 0}, {0.55, -0.62, 0.56}, 3200); }},
	};
}

} // namespace scenes
