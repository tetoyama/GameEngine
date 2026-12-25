// VoxelWorld: ブロックでできた、どこまでも続く世界を歩く。決まりは Asset/Voxel/Default (書き方は Docs/Voxel_World.md)。
#include <array>
#include <optional>

#include "ui_writer.h"

namespace scenes {

namespace {

// 世界の x, z が Scene の 0 に来るように置く (16 m 単位)。y は海面が 0。
std::string World(const Fields& overrides = {}){
	Fields fields = {{"Enabled", "true"}, {"World", "Asset/Voxel/Default/World.yaml"}, {"Seed", "0"}};
	fields.insert(fields.end(), overrides.begin(), overrides.end());
	return Component("VoxelWorldComponent", fields);
}

void Weather(Scene& scene, Vec3 sun, Vec3 color){
	Sun(scene, "Sun (CSM)", sun, color, kDayAmbient, 4, 300, {{"ShadowDistance", "220"}});
	Sky(scene, {{"Intensity", "1"}, {"Haze", "0.35"}, {"CloudAmount", "0.45"}, {"Fog", "true"}, {"FogDensity", "0.0006"}, {"FogHeightFalloff", "0.004"}, {"FogStart", "60"}});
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
	Words(scene, fresh, "New World Hint", {.y = -22, .width = 700, .height = 30}, "@worlds.seed_hint", 17, kPaper);
	Push(scene, fresh, "New World Create", {.y = 52, .width = 696, .height = 58}, "@worlds.create", 26);
	Words(scene, fresh, "New World Message", {.y = 110, .width = 700, .height = 30}, "", 20, kGold);
	Push(scene, fresh, "New World Back", {.y = 166, .width = 300, .height = 46}, "@menu.back", 22);

	const int pause = Canvas(scene, "Pause UI", false, 0.6);
	scene.Add("Pause Panel", {.parent = pause}, {UIRect({.y = 0, .width = 420, .height = 370}), Image(kInk, 0.94)});
	Words(scene, pause, "Pause Heading", {.y = -130, .width = 800, .height = 60}, "@menu.paused", 48, kGold);
	Button(scene, pause, "Pause Resume", -46, "@menu.resume");
	Button(scene, pause, "Pause Settings", 14, "@menu.settings");
	Button(scene, pause, "Pause Title", 74, "@menu.title");
	Button(scene, pause, "Pause Quit", 134, "@menu.quit");
	SettingsScreens(scene, {.camera = true, .language = true, .controls = 18});
	scene.Add("Menu", {}, {Component("ScriptComponent", {}, "        VoxelMenu:\n          playerName: Player\n          seaLevel: 112\n          check: \"" + check + "\"\n")});
	scene.Add("UI Sound", {}, {Sound("Asset/Audio/Synth/Click.wav", 0.4, "UI")});
}

// 歩き回って、掘ったり積んだりする。check = ひとりで歩いて、穴と塔を作る (検証用)。worlds = 世界の一覧から始め、中の文字は VoxelMenu の check。
Scene Walk(bool check, const std::optional<std::string>& worlds = std::nullopt){
	Scene scene;
	scene.Add("Camera", {{13.5, 13, 2}}, {Camera({9, 12, 2}, {.fov = 1.05, .nearClip = 0.15, .farClip = 8000})});
	Weather(scene, {0.55, -0.62, 0.56}, kDaySun);
	scene.Add("World", {{2160, -112, -1344}}, {World()});

	std::string script = "        ThirdPersonCharacter:\n          cameraDistance: 4.5\n          cameraHeight: 2.05\n          fallHeight: -400\n          flySpeed: 11\n          autopilot:";
	script += check ? "\n            - [13, 0, 2.5]\n            - [13.5, 0, 6.5]\n            - [15.5, 0, 8.5]\n            - [17.5, 0, 12.5]\n            - [11.5, 0, 11.5]\n            - [7.6, 0, 11.5]\n            - [7.6, 34, 11.5]\n            - [-20, 34, 16]\n            - [-20, 0, 26]\n" : " []\n";
	script += std::string("        VoxelBuilder:\n          blocks: [brick, framed_brick, cobble, planks, stone, grass, oak_log, oak_leaves, sandstone, snow, crystal, lamp]\n          checkAt: ") + (check ? "1\n          checkPit: [2, 0, 3]\n          checkTower: [5, 0, 11]" : "0") + "\n";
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
	if(worlds) WorldScreens(scene, *worlds);
	else PauseScreens(scene, {.camera = true, .language = true, .controls = 18}, !check);

	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Meadow.wav", 0.35, "BGM", true)});
	const std::array<std::array<const char*, 2>, 6> sounds{{{"Jump Sound", "Jump"}, {"Landing Sound", "Landing"}, {"Step Left Sound", "StepLeft"}, {"Step Right Sound", "StepRight"}, {"Dig Sound", "Break"}, {"Place Sound", "Landing"}}};
	for(const auto& [name, file] : sounds) scene.Add(name, {}, {Sound(std::string("Asset/Audio/Synth/") + file + ".wav", 0.45, "SE")});
	return scene;
}

} // namespace

std::vector<Output> VoxelScenes(){
	return {
		{"VoxelWorld/Asset/Scene/Main.scene", []{ return Walk(false, ""); }},
		{"VoxelWorld/Asset/Scene/Worlds.scene", []{ return Walk(false, "worlds"); }},
		{"VoxelWorld/Asset/Scene/Autopilot.scene", []{ return Walk(true); }},
		{"VoxelWorld/Asset/Scene/View.scene", []{ return View(-2160, 1344, {4, 22, 0}, {-60, 18, 0}); }},
		{"VoxelWorld/Asset/Scene/FarView.scene", []{ return View(-2160, 1344, {4, 22, 0}, {-60, 18, 0}, {0.55, -0.62, 0.56}, 3200); }},
	};
}

} // namespace scenes
