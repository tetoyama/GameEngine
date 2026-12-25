// LanternGarden。スクリプト (Script/Script/LanternGarden.cpp と GameMenu.cpp) が名前で探す物は名前を変えない。
#include "ui_writer.h"

#include <algorithm>

namespace scenes {
namespace {

void Menus(Scene& scene){
	const int hud = Canvas(scene, "HUD UI", false, 0);
	Words(scene, hud, "HUD Lanterns", {.anchorX = 0, .anchorY = 0, .x = 32, .y = 22, .width = 420, .height = 40}, "", 30, kGold, 0);
	Words(scene, hud, "HUD Time", {.anchorX = 1, .anchorY = 0, .x = -32, .y = 22, .width = 420, .height = 40}, "", 26, kPaper, 2);
	Words(scene, hud, "HUD Hint", {.anchorX = 0.5, .anchorY = 1, .y = -26, .width = 1000, .height = 40}, "", 24, kPaper);

	const int title = Canvas(scene, "Title UI", true, 0.2);
	Words(scene, title, "Title Name", {.y = -190, .width = 1100, .height = 90}, "@title.name", 72, kGold);
	Words(scene, title, "Title Tagline", {.y = -122, .width = 1100, .height = 36}, "@title.tagline", 24, kPaper);
	Button(scene, title, "Title Play", -20, "@menu.play", true);
	Button(scene, title, "Title Stage", 40, "");
	Words(scene, title, "Title Best", {.y = 84, .width = 600, .height = 30}, "", 20, kGold);
	Button(scene, title, "Title Settings", 130, "@menu.settings");
	Button(scene, title, "Title Quit", 190, "@menu.quit");

	const int pause = Canvas(scene, "Pause UI", false, 0.6);
	Words(scene, pause, "Pause Heading", {.y = -130, .width = 800, .height = 60}, "@menu.paused", 48, kGold);
	Button(scene, pause, "Pause Resume", -30, "@menu.resume");
	Button(scene, pause, "Pause Settings", 30, "@menu.settings");
	Button(scene, pause, "Pause Title", 90, "@menu.title");

	SettingsScreens(scene, {.language = true});

	const int result = Canvas(scene, "Result UI", false, 0.6);
	Words(scene, result, "Result Heading", {.y = -130, .width = 1000, .height = 70}, "", 54, kGold);
	Words(scene, result, "Result Detail", {.y = -66, .width = 800, .height = 40}, "", 28, kPaper);
	Button(scene, result, "Result Next", 20, "@menu.next");
	Button(scene, result, "Result Retry", 80, "@menu.retry");
	Button(scene, result, "Result Title", 140, "@menu.title");

	const int loading = Canvas(scene, "Loading UI", false, 0.6);
	Words(scene, loading, "Loading Text", {.y = -20, .width = 600, .height = 40}, "@menu.loading", 28, kPaper);
	const int bar = scene.Add("Loading Bar", {.parent = loading}, {UIRect({.y = 24, .width = 420, .height = 6}), Image(kButton, 0.95),
		Component("UISliderComponent", {{"Interactable", "false"}, {"MinValue", "0"}, {"MaxValue", "1"}, {"Value", "0"}, {"Fill", "Loading Bar Fill"}})});
	scene.Add("Loading Bar Fill", {.parent = bar}, {UIRect({.stretch = true}), Image(kGold, 1)});
}

// ---- 庭 ----
// 広さは共通 (x -14..14、z -10..10)。門のある仕切りの奥に、最後の灯籠がある。
struct Block { double x, z, width, depth; };
struct Watch { Vec3 home; std::vector<Vec3> route; };
struct Layout {
	Vec3 start;
	double gateX = 0, wallZ = 5;       // 仕切りと門
	std::vector<Block> blocks;
	std::vector<Vec3> lanterns;        // 最後の 2 つが門の奥
	std::vector<Watch> guards;         // route の数は全員同じにする
	double patrolSpeed = 2, sight = 5.5;
	Vec3 moon{1.3, 1.6, 2.5}, ambient{0.12, 0.15, 0.24}, fog{0.012, 0.018, 0.035};
	Paint ground{.color = {0.55, 0.62, 0.5}, .roughness = 1, .surface = "Grass", .tile = 3};
	Paint hedge{.color = {0.3, 0.55, 0.26}, .roughness = 1, .surface = "Grass", .tile = 1.2};
	bool leafy = false;                 // 箱ではなく、葉の茂った生け垣 (hedge.color は葉の色に掛ける)
	Paint capstone{.color = {0.55, 0.58, 0.54}, .roughness = 0.9, .surface = "Concrete", .tile = 2};   // 石壁の上に載せる物
	double capHeight = 0.12;
	Vec3 trees{1, 1, 1};
	const char* species[3] = {"tree_pine", "tree_oak", "tree_birch"};
	int seed = 77;
	// 地面の汚れ: 絵の名前、数、大きさ (m)、色、粗さ、下の面を置き換える強さ
	struct Litter { const char* picture; int count; double size; Vec3 tint{1, 1, 1}; double roughness = 0.9, replace = 0.3, opacity = 1; };
	std::vector<Litter> litter;
};

Layout Garden1(){
	return {.start = {0, 0, -8.3},
		.blocks = {{-8, 0, 1, 6}, {-3.4, -2.5, 5, 1}, {4, 1, 1, 4.6}, {9, -2, 5, 1}, {-0.6, 2, 3.6, 1}, {-9, -7.2, 5, 1}, {7, -7.4, 1, 3}, {-6, 8, 1, 2}, {6, 8, 1, 2}},
		.lanterns = {{-12, 0, -8.5}, {-11, 0, 3}, {-4.5, 0, 0.5}, {3, 0, -4}, {11.5, 0, -5}, {8, 0, 2.5}, {-9, 0, 8}, {9, 0, 8}},
		.guards = {{{-11, 0, 0}, {{-11, 0, 0}, {-6, 0, 3.6}, {-5.5, 0, -1}, {-10, 0, -4.8}}}, {{12, 0, 0}, {{12, 0, 0}, {6, 0, 3.6}, {5.8, 0, -4.6}, {12, 0, -4}}}},
		.hedge = {.color = {0.75, 0.95, 0.75}, .roughness = 0.85}, .leafy = true,
		.litter = {{"Moss", 9, 3.2, {0.55, 0.66, 0.5}, 0.95, 0.5}, {"Puddle", 6, 2.6, {1, 1, 1}, 0.05, 1}, {"Leaves", 12, 2.4, {0.75, 0.85, 0.55}}}};
}
// 秋の果樹園: 四角い植え込みが並び、隠れやすいが見通しも変わりやすい。
Layout Garden2(){
	return {.start = {0, 0, -8.6}, .gateX = -9, .wallZ = 4,
		.blocks = {{-9, -5, 2.6, 2}, {-3, -5, 2.6, 2}, {3, -5, 2.6, 2}, {9, -5, 2.6, 2}, {-9, 0, 2.6, 2}, {-3, 0, 2.6, 2}, {3, 0, 2.6, 2}, {9, 0, 2.6, 2}, {-4, 7, 1, 3}, {4, 8, 1, 3}},
		.lanterns = {{-12.5, 0, -2.5}, {-6, 0, 1.8}, {0, 0, -2.5}, {6, 0, -7.8}, {12.5, 0, -2.5}, {6, 0, 1.8}, {0, 0, 7.5}, {11, 0, 7.5}},
		.guards = {{{-12, 0, 2.2}, {{-12, 0, 2.2}, {-12, 0, -7.8}, {-6, 0, -7.4}, {-6, 0, 2.4}}}, {{12, 0, 2.2}, {{12, 0, 2.2}, {12, 0, -5}, {6, 0, -2.5}, {0, 0, 2.2}}}},
		.patrolSpeed = 2.1, .sight = 5.7, .moon = {2.1, 1.6, 1.5}, .ambient = {0.2, 0.15, 0.17}, .fog = {0.03, 0.018, 0.02},
		.ground = {.color = {0.78, 0.6, 0.4}, .roughness = 1, .surface = "Dirt", .tile = 3},
		.hedge = {.color = {2.5, 0.85, 0.55}, .roughness = 0.85}, .leafy = true,
		.trees = {1.5, 0.75, 0.35}, .species = {"tree_oak", "tree_birch", "tree_oak"}, .seed = 12,
		.litter = {{"Leaves", 34, 2.8}, {"Stain", 8, 4}, {"Puddle", 3, 2.4, {1, 1, 1}, 0.05, 1}}};
}
// 石の庭: 長い石壁の回廊。逃げ道が少ない。
Layout Garden3(){
	return {.start = {-12, 0, -8.6}, .gateX = 8, .wallZ = 3,
		.blocks = {{-7, -6, 1, 8}, {-1, -1.7, 1, 8.4}, {5, -6.5, 1, 7}, {10, -2, 5, 1}, {-7, 6.5, 1, 3}, {3, 8.5, 1, 3}},
		.lanterns = {{-12, 0, 1.4}, {-4, 0, -8.4}, {1.6, 0, 1.4}, {2.2, 0, -8.5}, {9.5, 0, -8.4}, {12.6, 0, 1.4}, {-10.5, 0, 7}, {-2, 0, 7}},
		.guards = {{{-4, 0, 0.8}, {{-4, 0, 0.8}, {-10, 0, 0.6}, {-10, 0, -4}, {-9, 0, 0.8}}}, {{2, 0, -4}, {{2, 0, -4}, {2, 0, 1}, {6.4, 0, 0.6}, {2, 0, 0.4}}},
			{{12.9, 0, -4.4}, {{12.9, 0, -4.4}, {13.1, 0, 0.4}, {7, 0, 0.4}, {6.6, 0, -4.4}}}},
		.patrolSpeed = 2.1, .sight = 5.8, .moon = {1.2, 1.9, 1.9}, .ambient = {0.1, 0.17, 0.18}, .fog = {0.012, 0.028, 0.026},
		.ground = {.color = {0.5, 0.58, 0.48}, .roughness = 1, .surface = "Rock", .tile = 4},
		.hedge = {.color = {0.62, 0.66, 0.6}, .roughness = 0.95, .surface = "Bricks", .tile = 1.6},
		.trees = {0.7, 1.0, 0.75}, .species = {"tree_pine", "tree_pine", "tree_oak"}, .seed = 31,
		.litter = {{"Moss", 16, 3.4, {0.55, 0.62, 0.55}, 0.95, 0.5}, {"Cracks", 10, 3.2, {1, 1, 1}, 0.9, 0}, {"Puddle", 5, 2.8, {1, 1, 1}, 0.05, 1}}};
}
// 雪の庭: 見通しのよい十字路。
Layout Garden4(){
	return {.start = {0, 0, -8.6},
		.blocks = {{0, -4, 8, 1}, {0, 0.4, 1, 4.4}, {-10, -5, 1, 6}, {10, -5, 1, 6}, {-6, 1, 6, 1}, {6, 1, 6, 1}, {-3, 7.6, 1, 3}, {3, 7.6, 1, 3}},
		.lanterns = {{-12.5, 0, -8}, {12.5, 0, -8}, {-6, 0, -1.6}, {6, 0, -1.6}, {-12, 0, 3}, {12, 0, 3}, {-8, 0, 8}, {8, 0, 8}},
		.guards = {{{-7, 0, 3}, {{-7, 0, 3}, {-11, 0, 0}, {-7, 0, -2.2}, {-2, 0, -1}}}, {{7, 0, 3}, {{7, 0, 3}, {11, 0, 0}, {7, 0, -2.2}, {2, 0, -1}}},
			{{12.5, 0, -1.6}, {{12.5, 0, -1.6}, {12.2, 0, -6}, {12.4, 0, -9}, {7.5, 0, -6.6}}}},
		.patrolSpeed = 2.2, .sight = 6.0, .moon = {1.5, 1.8, 2.4}, .ambient = {0.17, 0.2, 0.28}, .fog = {0.03, 0.038, 0.055},
		.ground = {.color = {1.0, 1.0, 1.0}, .roughness = 0.9, .surface = "Concrete", .tile = 5},
		.hedge = {.color = {0.62, 0.66, 0.74}, .roughness = 0.95, .surface = "Bricks", .tile = 1.6},
		.capstone = {.color = {1.7, 1.85, 2.1}, .roughness = 1, .surface = "Concrete", .tile = 3}, .capHeight = 0.2,
		.trees = {1.5, 1.7, 1.8}, .species = {"tree_pine", "tree_pine", "tree_pine"}, .seed = 5,
		.litter = {{"Puddle", 10, 3, {4.5, 4.8, 5.0}, 0.08, 1, 0.55}, {"Cracks", 6, 2.6, {1, 1, 1}, 0.9, 0, 0.5}}};
}
// 紅い月の庭: 最後の庭。見回りは 4 人。
Layout Garden5(){
	return {.start = {0, 0, -9}, .wallZ = 3,
		.blocks = {{0, -6, 10, 1}, {-9, -3.5, 1, 8}, {9, -3.5, 1, 8}, {-4.5, -2, 4, 1}, {4.5, -2, 4, 1}, {0, 0.2, 3, 1}, {-5, 6.8, 1, 3}, {5, 6.8, 1, 3}},
		.lanterns = {{-12.4, 0, -8.6}, {12.4, 0, -8.6}, {0, 0, -4.2}, {-6, 0, 0.6}, {6, 0, 0.6}, {12.6, 0, 1.4}, {-11, 0, 7}, {11, 0, 7}},
		.guards = {{{-12, 0, 1.4}, {{-12, 0, 1.4}, {-12, 0, -3}, {-11.4, 0, -7}, {-11, 0, -2}}}, {{12, 0, -1}, {{12, 0, -1}, {12, 0, -3}, {11.4, 0, -7}, {11, 0, -2}}},
			{{-7, 0, -3.8}, {{-7, 0, -3.8}, {-6.6, 0, 1.6}, {6.6, 0, 1.6}, {7, 0, -3.8}}}, {{-8, 0, 9}, {{-8, 0, 9}, {0, 0, 9}, {8, 0, 9}, {0, 0, 9}}}},
		.patrolSpeed = 2.3, .sight = 6.2, .moon = {2.6, 1.0, 1.1}, .ambient = {0.2, 0.11, 0.17}, .fog = {0.04, 0.012, 0.02},
		.ground = {.color = {0.6, 0.55, 0.56}, .roughness = 0.9, .surface = "Tiles", .tile = 3},
		.hedge = {.color = {0.9, 0.62, 0.7}, .roughness = 0.85}, .leafy = true,
		.trees = {1.2, 0.5, 0.55}, .species = {"tree_oak", "tree_pine", "tree_oak"}, .seed = 99,
		.litter = {{"Cracks", 14, 3.4, {1, 1, 1}, 0.9, 0}, {"Stain", 10, 4.2}, {"Leaves", 12, 2.4, {1, 0.55, 0.45}}, {"Puddle", 6, 2.8, {1, 1, 1}, 0.05, 1}}};
}

// glow は暗がりで見分けるための自発光。
void Walker(Scene& scene, const std::string& name, const std::string& model, Vec3 position, double yaw, Vec3 color, Vec3 glow){
	scene.Add(name, {position, {1, 1, 1}, Yaw(yaw)}, {CharacterMaterial(color, glow), Model("Asset/Model/Characters/" + model + ".glb"),
		Component("AnimatorComponent", {{"controller", "Asset/Animator/Character.animator"}, {"playbackSpeed", "1"}, {"logActivity", "false"}}), CapeSprings(),
		Component("ScriptComponent", {}, "        WalkAnimator:\n          runSpeed: 4.6\n          turnRate: 12\n")});
}

Scene Garden(int stage, const Layout& garden, bool autopilot = false){
	Scene scene;
	const Vec3 start = garden.start;
	const double startX = std::clamp(start.x, -6.0, 6.0);   // カメラが追う範囲は LanternGarden.cpp の CameraFocus と同じ
	scene.Add("Camera", {.position = {startX, 11.5, -13.6}, .rotation = LookAlong({0, -11, 10.5})}, {Camera({startX, 0.5, -6.8}, {.fov = 0.8, .farClip = 200, .locked = false,
		.look = {{"BloomIntensity", "0.5"}, {"BloomThreshold", "1"}, {"Vignette", "0.35"}}})});
	Sun(scene, "Moon (CSM)", {0.4, -0.75, 0.5}, garden.moon, garden.ambient, 3, 120);
	Sky(scene, {{"Intensity", "0.06"}, {"Tint", Xyz({0.5, 0.6, 1.0})}, {"AmbientIntensity", "3.5"}, {"CloudAmount", "0.4"}, {"SunDisc", "false"},
		{"Fog", "true"}, {"FogDensity", "0.012"}, {"FogStart", "22"}, {"FogUseSkyColor", "false"}, {"FogColor", Xyz(garden.fog)}});

	SolidBox(scene, "Ground", {0, -0.5, 0}, {80, 1, 60}, garden.ground, {}, garden.ground.surface == "Grass" ? std::vector<std::string>{Component("GrassComponent",
		{{"Height", "0.17"}, {"RootColor", "[0.09, 0.14, 0.05]"}, {"TipColor", "[0.24, 0.34, 0.13]"}, {"ViewDistance", "40"}})} : std::vector<std::string>{});
	const Paint path{.color = {0.75, 0.74, 0.7}, .roughness = 0.9, .surface = "Cobblestone", .tile = 2.5};
	StaticBox(scene, "Path Long", {0, 0.005, -0.5}, {2.2, 0.03, 18}, path);
	StaticBox(scene, "Path Cross", {0, 0.004, -5}, {26, 0.03, 1.8}, path);
	StaticBox(scene, "Path Inner", {0, 0.004, 7.6}, {24, 0.03, 1.8}, path);
	const Paint brick{.color = {0.7, 0.66, 0.64}, .roughness = 0.95, .surface = "Bricks", .tile = 2};
	const Paint cap{.color = {0.5, 0.5, 0.52}, .roughness = 0.9, .surface = "Concrete", .tile = 2};
	for(int side : {-1, 1}){
		SolidBox(scene, side < 0 ? "Wall W" : "Wall E", {side * 14.25, 0.75, 0}, {0.5, 1.5, 21}, brick);
		StaticBox(scene, side < 0 ? "Wall Cap W" : "Wall Cap E", {side * 14.25, 1.55, 0}, {0.7, 0.12, 21.2}, cap);
		SolidBox(scene, side < 0 ? "Wall S" : "Wall N", {0, 0.75, side * 10.25}, {28, 1.5, 0.5}, brick);
		StaticBox(scene, side < 0 ? "Wall Cap S" : "Wall Cap N", {0, 1.55, side * 10.25}, {28.2, 0.12, 0.7}, cap);
		SolidBox(scene, side < 0 ? "Gate Post L" : "Gate Post R", {garden.gateX + side * 1.4, 1.1, garden.wallZ}, {0.4, 2.2, 0.6}, brick);
	}
	std::vector<Block> hedges = garden.blocks;
	for(int side : {-1, 1}){ // 門の左右の仕切り
		const double inner = garden.gateX + side * 1.6, outer = side * 14.0;
		hedges.push_back({(inner + outer) / 2, garden.wallZ, std::abs(outer - inner), 0.9});
	}
	int section = 0;
	for(int i = 0; i < static_cast<int>(hedges.size()); ++i){
		const Block& block = hedges[i];
		if(!garden.leafy){
			// 箱 1 つに 1 組の繰り返ししか持てない。模様 1 枚分ずつに区切ると、上面でも伸びない。
			scene.Add("Hedge " + Num(i), {{block.x, 0.65, block.z}, {block.width, 1.3, block.depth}}, {Collider()});
			const bool alongX = block.width >= block.depth;
			const double run = alongX ? block.width : block.depth;
			const int parts = (std::max)(1, static_cast<int>(std::ceil(run / garden.hedge.tile)));
			for(int part = 0; part < parts; ++part, ++section){
				const double length = run / parts, at = (part + 0.5) * length - run / 2;
				const Vec3 center{block.x + (alongX ? at : 0), 0.65, block.z + (alongX ? 0 : at)};
				StaticBox(scene, "Wall Part " + Num(section), center, alongX ? Vec3{length, 1.3, block.depth} : Vec3{block.width, 1.3, length}, garden.hedge);
				StaticBox(scene, "Wall Top " + Num(section), {center.x, 1.3 + garden.capHeight / 2, center.z},
					alongX ? Vec3{length, garden.capHeight, block.depth + 0.14} : Vec3{block.width + 0.14, garden.capHeight, length}, garden.capstone);
			}
			continue;
		}
		// 当たり判定は箱のまま。見た目は 1 m ほどの区画を少し重ねて並べ、向きを変えて繰り返しを目立たなくする。
		scene.Add("Hedge " + Num(i), {{block.x, 0.65, block.z}, {block.width, 1.3, block.depth}}, {Collider()});
		const int columns = (std::max)(1, static_cast<int>(std::lround(block.width))), rows = (std::max)(1, static_cast<int>(std::lround(block.depth)));
		const double width = block.width / columns, depth = block.depth / rows;
		for(int row = 0; row < rows; ++row) for(int column = 0; column < columns; ++column, ++section){
			scene.Add("Hedge Leaves " + Num(section), {{block.x + (column + 0.5) * width - block.width / 2, 0, block.z + (row + 0.5) * depth - block.depth / 2}, {columns > 1 ? width * 1.12 : width, 1, rows > 1 ? depth * 1.12 : depth},
				Yaw(section * 7 % 3 == 0 ? kPi : 0)}, {Static(), Material(garden.hedge), Model(section * 5 % 7 < 4 ? "Asset/Model/Basic/hedge_a.obj" : "Asset/Model/Basic/hedge_b.obj")});
		}
	}
	// 門は経路探索の Blocker で塞ぐ。Collider は付けない。
	Box(scene, "Gate", {garden.gateX, 0.9, garden.wallZ}, {2.4, 1.8, 0.16}, {.color = {0.42, 0.26, 0.14}, .roughness = 0.8, .surface = "WoodPlanks", .tile = 1.4});

	for(int i = 0; i < static_cast<int>(garden.lanterns.size()); ++i){
		const Vec3 p = garden.lanterns[i];
		const Paint stone{.color = {0.55, 0.55, 0.53}, .roughness = 0.95, .surface = "Rock", .tile = 1};
		StaticBox(scene, "Lantern Base " + Num(i), {p.x, 0.12, p.z}, {0.7, 0.24, 0.7}, stone);
		StaticBox(scene, "Lantern Post " + Num(i), {p.x, 0.55, p.z}, {0.24, 0.7, 0.24}, stone);
		Box(scene, "Lantern " + Num(i), {p.x, 1.12, p.z}, {0.42, 0.42, 0.42}, {.color = {1, 0.72, 0.4}, .roughness = 0.5, .emissive = {1, 0.55, 0.2}, .emissivePower = 0.15});
		StaticBox(scene, "Lantern Roof " + Num(i), {p.x, 1.4, p.z}, {0.8, 0.12, 0.8}, stone, Yaw(kPi / 4));
		const Vec3 light{p.x, 1.9, p.z};
		scene.Add("Lantern Light " + Num(i), {light}, {Light(LightType::Point, {.color = {5, 2.7, 1.0}, .position = light, .range = 6.5, .shadow = false, .enabled = false})});
	}

	std::mt19937 random(garden.seed);
	auto uniform = [&](double low, double high){ return low + (high - low) * (random() / 4294967296.0); };
	for(int i = 0; i < 34; ++i){
		const double angle = i / 34.0 * 2 * kPi, s = uniform(0.7, 1.15);
		const double x = std::cos(angle) * uniform(18, 25), z = std::sin(angle) * uniform(13.5, 20);
		if(z < -12 && std::abs(x) < 15) continue;   // カメラの前は空ける
		scene.Add("Tree " + Num(i), {{x, -0.05, z}, {s, s, s}, Yaw(uniform(0, 2 * kPi))}, {Static(), Material({.color = garden.trees, .roughness = 1}), Model("Asset/Model/Basic/" + std::string(garden.species[i % 3]) + ".obj")});
	}

	// 地面の落ち葉・苔・水たまり・ひび。木と同じ乱数を使うと木の配置が変わるので、別に持つ。
	std::mt19937 scatter(garden.seed + 1000);
	const auto spread = [&](double low, double high){ return low + (high - low) * (scatter() / 4294967296.0); };
	int decal = 0;
	for(const Layout::Litter& litter : garden.litter) for(int i = 0; i < litter.count; ++i, ++decal){
		const double size = litter.size * spread(0.7, 1.25);
		const double x = spread(-12.5, 12.5), z = spread(-9, 9);
		FloorDecal(scene, "Decal " + Num(decal), litter.picture, {x, 0, z}, size, size, spread(0, 2 * kPi), litter.replace, litter.roughness, litter.tint, litter.opacity, decal);
	}

	Walker(scene, "Player", "Keeper", start, 0, {1.5, 1.6, 1.75}, {0.01, 0.018, 0.035});
	std::string patrol;
	for(int i = 0; i < static_cast<int>(garden.guards.size()); ++i){
		const Watch& guard = garden.guards[i];
		Walker(scene, "Guard " + Num(i), "Guard", guard.home, 0, {1.7, 1.45, 1.4}, {0.05, 0.008, 0.006});
		// 視界と同じ形の光。向きと色はスクリプトが毎 Frame 決める。影を落とすので、生け垣の裏には届かない。
		scene.Add("Guard Lamp " + Num(i), {{guard.home.x, 1.25, guard.home.z}}, {Light(LightType::Spot,
			{.color = {5, 3.9, 2.2}, .range = garden.sight * 1.7, .inner = 38, .outer = 48, .shadow = true})});
		for(const Vec3 p : guard.route) patrol += "            - " + List(p) + "\n";
	}

	const std::string sounds = "Asset/Audio/Synth/";
	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Night.wav", 0.75, "BGM", true)});
	scene.Add("UI Sound", {}, {Sound(sounds + "Click.wav", 0.4, "UI")});
	scene.Add("Light Sound", {}, {Sound(sounds + "Light.wav", 0.6, "SE")});
	scene.Add("Gate Sound", {}, {Sound(sounds + "Checkpoint.wav", 0.7, "SE")});
	scene.Add("Alert Sound", {}, {Sound(sounds + "Charge.wav", 0.5, "SE")});
	scene.Add("Caught Sound", {}, {Sound(sounds + "Impact.wav", 0.8, "SE")});
	scene.Add("Win Sound", {}, {Sound(sounds + "Clear.wav", 0.8, "SE")});
	Menus(scene);

	scene.Add("Garden Game", {}, {Component("ScriptComponent", {}, "        LanternGarden:\n          stage: " + Num(stage) + "\n          autopilot: " + Bool(autopilot) +
		"\n          patrolSpeed: " + Num(garden.patrolSpeed) + "\n          sight: " + Num(garden.sight) + "\n          patrol:\n" + patrol)});
	return scene;
}

} // namespace

std::vector<Output> GardenScenes(){
	return {
		{"LanternGarden/Asset/Scene/Main.scene", []{ return Garden(1, Garden1()); }},
		{"LanternGarden/Asset/Scene/Stage2.scene", []{ return Garden(2, Garden2()); }},
		{"LanternGarden/Asset/Scene/Stage3.scene", []{ return Garden(3, Garden3()); }},
		{"LanternGarden/Asset/Scene/Stage4.scene", []{ return Garden(4, Garden4()); }},
		{"LanternGarden/Asset/Scene/Stage5.scene", []{ return Garden(5, Garden5()); }},
		{"LanternGarden/Asset/Scene/Autopilot.scene", []{ return Garden(1, Garden1(), true); }},
	};
}

} // namespace scenes
