// Shardfall と AssemblyArena。ゲームのスクリプトは部品を名前で探すので、"Cell 000" や "AA.Cube.0" のような名前と個数は変えない。
#include "ui_writer.h"

namespace scenes {
namespace {

// ================================================================ Shardfall
// 暗いガラスの背景の前に立つ 10x20 の井戸。盤面・落下中・ゴースト・破片は使い回しで、最初は画面外に置く。

const Vec3 kGem[7] = {{0.35, 0.85, 1.0}, {1.0, 0.78, 0.25}, {0.78, 0.36, 1.0}, {0.35, 1.0, 0.55}, {1.0, 0.32, 0.42},
	{0.32, 0.45, 1.0}, {1.0, 0.52, 0.2}};

struct ShardfallOptions {
	const char* menu = nullptr;   // ポーズ画面を置く。空でなければ、始まって 1 秒後にその画面を開く
	bool autopilot = false, cpuDebris = false;
	int goal = 150;
};

Scene Shardfall(const ShardfallOptions& options){
	Scene scene;
	std::mt19937 random(2049);
	auto uniform = [&](double low, double high){ return low + (high - low) * (random() / 4294967296.0); };

	scene.Add("Camera", {{0, 12, -26.5}}, {Camera({0, 10, 0}, {.fov = 0.85, .farClip = 400,
		.look = {{"Exposure", "0.2"}, {"BloomIntensity", "0.55"}, {"BloomThreshold", "0.9"}, {"Vignette", "0.32"}}})});
	Sun(scene, "Key Light (CSM)", {0.35, -0.55, 0.75}, {1.1, 1.2, 1.6}, {0.06, 0.06, 0.1}, 2, 200);
	Sky(scene, {{"Intensity", "0.05"}, {"Tint", Xyz({0.55, 0.45, 1.0})}, {"AmbientIntensity", "1.6"}, {"CloudAmount", "0.35"},
		{"SunDisc", "false"}, {"Fog", "true"}, {"FogDensity", "0.012"}, {"FogStart", "30"}, {"FogUseSkyColor", "false"},
		{"FogColor", Xyz({0.015, 0.012, 0.035})}});

	Box(scene, "Stage", {0, -1.0, 2}, {80, 1, 50}, {.color = {0.1, 0.1, 0.16}, .metallic = 0.55, .roughness = 0.45, .surface = "Tiles", .tile = 5},
		{}, {Collider({.staticFriction = 0.6, .dynamicFriction = 0.5, .restitution = 0.2})});
	StaticBox(scene, "Backdrop", {0, 10, 1.2}, {10.6, 20.6, 0.4}, {.color = {0.025, 0.03, 0.055}, .metallic = 0.4, .roughness = 0.3});
	const Paint grid{.color = {0.1, 0.14, 0.25}, .metallic = 0.35, .roughness = 0.25, .emissive = {0.25, 0.4, 0.8}, .emissivePower = 0.35};
	for(int i = 0; i <= 10; ++i) StaticBox(scene, "Grid V", {-5.0 + i, 10, 0.98}, {0.035, 20, 0.03}, grid);
	for(int i = 0; i <= 20; ++i) StaticBox(scene, "Grid H", {0, double(i), 0.98}, {10, 0.035, 0.03}, grid);
	const Paint frame{.color = {0.32, 0.34, 0.42}, .metallic = 0.8, .roughness = 0.6, .surface = "MetalPanel", .tile = 2.5};
	const Vec3 cyan{0.3, 0.8, 1.0};
	const Paint tube{.color = cyan, .metallic = 0, .roughness = 0.4, .emissive = cyan, .emissivePower = 3};
	for(int side : {-1, 1}){
		StaticBox(scene, "Frame Pillar", {side * 5.45, 10.1, 0.2}, {0.5, 20.8, 1.6}, frame);
		StaticBox(scene, "Frame Cap", {side * 5.45, 20.6, 0.2}, {0.9, 0.35, 1.9}, frame);
		Box(scene, side < 0 ? "Frame Glow L" : "Frame Glow R", {side * 5.18, 10.1, -0.62}, {0.07, 20.6, 0.07}, tube);
	}
	StaticBox(scene, "Frame Base", {0, -0.3, 0.2}, {11.4, 0.6, 1.6}, frame);
	Box(scene, "Frame Glow B", {0, -0.02, -0.62}, {10.4, 0.07, 0.07}, tube);

	// 井戸から放射状に延びる床の光
	for(int k = 0; k < 48; ++k){
		const double angle = k / 48.0 * 2 * kPi, radius = 16 + (k % 3) * 5;
		const double x = std::cos(angle) * radius, z = 6 + std::sin(angle) * radius * 0.7;
		if(z < -6) continue;
		StaticBox(scene, "Floor Rune", {x, -0.48, z}, {2.6, 0.03, 0.18},
			{.color = {0.05, 0.05, 0.08}, .roughness = 0.4, .emissive = kGem[k % 7], .emissivePower = 1.6}, Yaw(-angle));
	}

	auto hidden = [](int i){ return Vec3{(i % 20) * 1.2 - 12, -80, 40}; };
	const Vec3 cellSize{0.92, 0.92, 0.92}, grey{0.6, 0.6, 0.65}, white{1, 1, 1};
	for(int i = 0; i < 200; ++i){
		Box(scene, "Cell " + Pad(i, 3), hidden(i), cellSize, {.color = grey, .metallic = 0.35, .roughness = 0.25, .emissive = grey, .emissivePower = 0.3});
	}
	for(int k = 0; k < 4; ++k){
		Box(scene, "Active " + Num(k), hidden(200 + k), cellSize, {.color = white, .metallic = 0.35, .roughness = 0.25, .emissive = white, .emissivePower = 0.6});
		Box(scene, "Ghost " + Num(k), hidden(210 + k), {0.9, 0.9, 0.12}, {.color = {0.2, 0.2, 0.2}, .roughness = 0.6, .emissive = white, .emissivePower = 0.5});
	}

	// 破片。剛体は隠れた棚の上で待つ。CPU 版は Collider なしで ShardfallGame が動かす。
	if(!options.cpuDebris) Box(scene, "Shelf", {0, -81, 60}, {110, 1, 4}, {.color = {0.1, 0.1, 0.1}}, {}, {Collider()});
	for(int k = 0; k < 48; ++k){
		std::vector<std::string> body;
		if(!options.cpuDebris) body = {Collider({.dynamic = true, .staticFriction = 0.5, .dynamicFriction = 0.4, .restitution = 0.25})};
		Box(scene, "Debris " + Pad(k, 2), {-47.0 + k * 2, -80.05, 60}, {0.88, 0.88, 0.88},
			{.color = kGem[k % 7], .metallic = 0.35, .roughness = 0.25, .emissive = kGem[k % 7], .emissivePower = 0.5}, {}, body);
	}

	// 井戸の後ろに浮かぶ結晶と色付きの点光源
	for(int k = 0; k < 40; ++k){
		double x = 0, z = 0;
		do { x = uniform(-42, 42); z = uniform(3, 42); } while(std::abs(x) <= 15 && z <= 9);
		const double y = uniform(-1, 26), width = uniform(0.6, 1.5), height = uniform(2.5, 6.5), depth = width * uniform(0.6, 1.0);
		const double glow = uniform(0.6, 1.4), yaw = uniform(0, 2 * kPi);
		Box(scene, "Shard " + Pad(k, 2), {x, y, z}, {width, height, depth},
			{.color = kGem[k % 7] * 0.4, .metallic = 0.7, .roughness = 0.15, .emissive = kGem[k % 7], .emissivePower = glow}, Yaw(yaw));
	}
	const Vec3 lamps[10] = {{-9, 3, -2}, {9, 3, -2}, {-10, 14, 2}, {10, 14, 2}, {0, 23, -1}, {-18, 6, 8}, {18, 6, 8}, {-6, 1, -6}, {6, 1, -6}, {0, 8, 10}};
	for(int k = 0; k < 10; ++k) PointLight(scene, "Glow Light " + Pad(k, 2), lamps[k], kGem[k % 7] * 3, k < 8 ? 14 : 20);

	auto effects = [&](const char* name, const char* file, int count, double scale){
		for(int k = 0; k < count; ++k) scene.Add(name + Pad(k, 2), {{0, -200, 0}, {scale, scale, scale}}, {Effect(file, {})});
	};
	effects("Fx Clear ", "Basic/Sparkle.efkefc", 6, 0.6);
	effects("Fx Burst ", "Basic/Firework.efkefc", 3, 1.2);
	effects("Fx Drop ", "Basic/Ring.efkefc", 3, 0.5);
	for(int k = 0; k < 8; ++k) scene.Add("Sfx " + Pad(k, 2), {}, {Audio()});
	scene.Add("Music", {}, {Sound("Asset/Audio/Synth/Focus.wav", 1, "BGM")});
	scene.Add("Shardfall", {}, {Component("ShardfallGame", {{"Autopilot", Bool(options.autopilot)}, {"GoalLines", Num(options.goal)},
		{"StartLevel", "1"}, {"Seed", "20491"}, {"DebrisMode", options.cpuDebris ? "cpu" : "auto"}})});
	if(options.menu) PauseScreens(scene, {}, false, options.menu);
	return scene;
}

// ================================================================ AssemblyArena
// z がコースの向き: 0 ガレージ / 12-40 スラローム / 50-85 射撃場 (標的は z=70) / 98 レーザー / 109-111 床カッター / 125 ゴール。
// 実行中に出るもの (車体・部品・弾・効果) は "AA.<種類>.<番号>" として床下に用意しておく。

const Vec3 kCyan{0.15, 0.85, 1.0}, kMagenta{1.0, 0.18, 0.75}, kAmber{1.0, 0.55, 0.12}, kViolet{0.55, 0.3, 1.0},
	kRed{1.0, 0.1, 0.18}, kWhite{0.9, 0.95, 1.0};
const Vec3 kDark{0.035, 0.04, 0.05};
constexpr double kHalfWidth = 8, kStart = -8, kEnd = 132;
const Paint kSteel{.color = {0.42, 0.44, 0.5}, .metallic = 0.75, .roughness = 0.6, .surface = "MetalPanel", .tile = 2};

Paint Neon(Vec3 color, double power){ return {.color = kDark, .roughness = 0.6, .emissive = color, .emissivePower = power}; }
std::string Tag(int side){ return side < 0 ? "L" : "R"; }

void Gate(Scene& scene, const std::string& name, double z, Vec3 color){
	for(int side : {-1, 1}){
		StaticBox(scene, name + " Post " + Num(side), {side * 7.2, 2.4, z}, {0.45, 4.8, 0.45}, kSteel);
		StaticBox(scene, name + " Post Neon " + Num(side), {side * 6.95, 2.4, z}, {0.04, 4.4, 0.06}, Neon(color, 5));
	}
	StaticBox(scene, name + " Arch", {0, 4.95, z}, {14.9, 0.3, 0.45}, kSteel);
	StaticBox(scene, name + " Arch Neon", {0, 4.77, z}, {14.2, 0.06, 0.06}, Neon(color, 6));
	PointLight(scene, name + " Light", {0, 4.2, z}, color * 6, 11);
}

void ArenaCourse(Scene& scene){
	SolidBox(scene, "Floor", {0, -0.5, 60}, {80, 1, 200}, {.color = {0.4, 0.42, 0.48}, .metallic = 0.1, .roughness = 0.75, .surface = "Asphalt", .tile = 4});
	for(int z = -4; z < 132; z += 8){
		for(int side : {-1, 1}) StaticBox(scene, "Lane Tick " + Num(z) + " " + Tag(side), {side * (kHalfWidth - 0.6), 0.006, double(z)}, {0.8, 0.012, 0.08}, Neon(kCyan, 1.5));
	}
	const double length = kEnd - kStart, middle = (kStart + kEnd) / 2;
	for(int side : {-1, 1}){
		const Vec3 color = side < 0 ? kMagenta : kCyan;
		const double x = side * (kHalfWidth + 0.3);
		SolidBox(scene, "Barrier " + Tag(side), {x, 0.6, middle}, {0.6, 1.2, length}, kSteel);
		StaticBox(scene, "Barrier Neon " + Tag(side), {x - side * 0.31, 0.9, middle}, {0.04, 0.08, length}, Neon(color, 5));
		StaticBox(scene, "Barrier Cap " + Tag(side), {x, 1.23, middle}, {0.7, 0.06, length}, Neon(color, 1.4));
	}
	SolidBox(scene, "Garage Wall", {0, 2.5, kStart - 0.5}, {2 * kHalfWidth + 1.2, 5, 1}, kSteel);
	SolidBox(scene, "End Wall", {0, 2.5, kEnd + 0.5}, {2 * kHalfWidth + 1.2, 5, 1}, kSteel);
}

void ArenaGarage(Scene& scene){
	StaticBox(scene, "Garage Lift", {0, 0.004, 0}, {6.5, 0.008, 6.5}, {.color = {0.16, 0.17, 0.2}, .metallic = 0.2, .roughness = 0.9, .surface = "MetalPanel", .tile = 1.6});
	const Vec3 edges[4] = {{0, 0, 3.3}, {0, 0, -3.3}, {3.3, 0, 0}, {-3.3, 0, 0}};
	for(int i = 0; i < 4; ++i){
		StaticBox(scene, "Garage Lift Edge " + Num(i), {edges[i].x, 0.012, edges[i].z}, i < 2 ? Vec3{6.6, 0.02, 0.08} : Vec3{0.08, 0.02, 6.6}, Neon(kCyan, 4));
	}
	for(int i = -6; i <= 6; ++i){  // 0.5 m のマス目
		StaticBox(scene, "Garage Grid X " + Num(i), {i * 0.5, 0.009, 0}, {0.015, 0.006, 6.4}, Neon(kCyan, 0.4));
		StaticBox(scene, "Garage Grid Z " + Num(i), {0, 0.009, i * 0.5}, {6.4, 0.006, 0.015}, Neon(kCyan, 0.4));
	}
	for(int side : {-1, 1}){
		StaticBox(scene, "Garage Pillar " + Num(side), {side * 4.2, 2.6, -3.6}, {0.5, 5.2, 0.5}, kSteel);
		StaticBox(scene, "Garage Pillar Neon " + Num(side), {side * 3.93, 2.6, -3.6}, {0.04, 4.8, 0.08}, Neon(kCyan, 5));
		PointLight(scene, "Garage Light " + Num(side), {side * 3.0, 4.2, -1.5}, Vec3{0.55, 0.85, 1.0} * 5, 10);
	}
	StaticBox(scene, "Garage Beam", {0, 5.3, -3.6}, {8.9, 0.4, 0.5}, kSteel);
	StaticBox(scene, "Garage Beam Neon", {0, 5.06, -3.6}, {8.2, 0.06, 0.08}, Neon(kCyan, 5));
	PointLight(scene, "Garage Light Top", {0, 5.0, 2.0}, kWhite * 6, 11);
	PointLight(scene, "Garage Light Front", {0, 2.2, 5.0}, Vec3{0.6, 0.8, 1.0} * 3, 8);
}

void ArenaObstacles(Scene& scene){
	Gate(scene, "Checkpoint 1", 20, kCyan);
	Gate(scene, "Checkpoint 2", 40, kCyan);
	// 自動操縦は z=20 で x=3、z=30 で x=-3 を通る。
	const double bollards[5][2] = {{-1.2, 20}, {1.2, 30}, {-5.5, 25}, {5.5, 35}, {-3.4, 13}};
	for(int i = 0; i < 5; ++i){
		const double x = bollards[i][0], z = bollards[i][1];
		SolidBox(scene, "Bollard " + Num(i), {x, 0.5, z}, {0.6, 1, 0.6}, kSteel);
		StaticBox(scene, "Bollard Cap " + Num(i), {x, 1.04, z}, {0.62, 0.08, 0.62}, Neon(kAmber, 5));
		PointLight(scene, "Bollard Light " + Num(i), {x, 1.6, z}, kAmber * 4, 5);
	}

	// 射撃場
	StaticBox(scene, "Range Pad", {0, 0.005, 70}, {6, 0.01, 4}, {.color = {0.3, 0.3, 0.34}, .metallic = 0.6, .roughness = 0.5, .surface = "MetalPanel", .tile = 2});
	const Vec3 pad[4] = {{0, 0, 72}, {0, 0, 68}, {3.03, 0, 70}, {-3.03, 0, 70}};
	for(int i = 0; i < 4; ++i){
		StaticBox(scene, "Range Pad Edge " + Num(i), {pad[i].x, 0.012, pad[i].z}, i < 2 ? Vec3{6.1, 0.02, 0.06} : Vec3{0.06, 0.02, 4}, Neon(kRed, 3.5));
	}
	StaticBox(scene, "Firing Line", {0, 0.008, 54}, {10, 0.012, 0.1}, Neon(kAmber, 2));
	SolidBox(scene, "Target Board", {0, 4.25, 86}, {7, 3.5, 0.6}, kSteel);   // 下を車が通る
	for(int side : {-1, 1}) SolidBox(scene, "Target Post " + Num(side), {side * 3.7, 3, 86}, {0.4, 6, 0.4}, kSteel);
	const double rings[4] = {3.0, 2.2, 1.4, 0.55};
	for(int i = 0; i < 4; ++i){
		StaticBox(scene, "Target Ring " + Num(i), {0, 4.25, 85.68 - i * 0.02}, {rings[i], rings[i], 0.04}, Neon(i % 2 ? kWhite : kRed, 0.8 + i * 0.3));
	}
	for(int x : {-6, -3, 3, 6}) PointLight(scene, "Range Light " + Num(x), {double(x), 3.8, 66}, Vec3{1.0, 0.8, 0.7} * 4, 10);

	// レーザーゲート。AA.Gate.* はゲームが明るさを変える。
	for(int side : {-1, 1}){
		StaticBox(scene, "Laser Emitter " + Num(side), {side * 6.45, 1.2, 98}, {0.5, 2.4, 0.5}, kSteel);
		StaticBox(scene, "Laser Lens " + Num(side), {side * 6.18, 1.0, 98}, {0.06, 0.22, 0.22}, Neon(kRed, 8));
		Box(scene, side < 0 ? "AA.Gate.BeamLeft" : "AA.Gate.BeamRight", {side * 3.1, 1.0, 98}, {6.2, 0.035, 0.035},
			{.color = {0.4, 0.02, 0.05}, .roughness = 0.2, .emissive = kRed, .emissivePower = 8});
		PointLight(scene, "Laser Light " + Num(side), {side * 5.6, 1.4, 98}, kRed * 6, 6);
	}
	StaticBox(scene, "Laser Warning L", {0, 0.008, 96.5}, {12, 0.012, 0.12}, Neon(kRed, 2.5));
	StaticBox(scene, "Laser Warning R", {0, 0.008, 99.5}, {12, 0.012, 0.12}, Neon(kRed, 2.5));

	// 左レーンの床カッター
	Box(scene, "AA.Cutter.Strip", {-3, 0.012, 110}, {2, 0.02, 2}, {.color = {0.3, 0.12, 0.02}, .roughness = 0.3, .emissive = kAmber, .emissivePower = 5});
	for(int i = 0; i < 5; ++i) StaticBox(scene, "Cutter Chevron " + Num(i), {-3, 0.01, 107.6 - i * 0.5}, {1.6, 0.01, 0.12}, Neon(kAmber, 2));
	PointLight(scene, "Cutter Light", {-3, 1.2, 110}, kAmber * 6, 6);

	// ゴール
	for(int side : {-1, 1}) StaticBox(scene, "Finish Post " + Num(side), {side * 7.2, 2.6, 125}, {0.5, 5.2, 0.5}, kSteel);
	for(int i = 0; i < 16; ++i) StaticBox(scene, "Finish Check " + Num(i), {-7.0 + i * 0.94, 5.2, 125}, {0.9, 0.45, 0.3}, Neon(i % 2 ? kMagenta : kWhite, 1.5));
	StaticBox(scene, "Finish Line", {0, 0.008, 125}, {16, 0.012, 0.3}, Neon(kWhite, 1.5));
	PointLight(scene, "Finish Light", {0, 4.4, 124}, Vec3{1.0, 0.85, 1.0} * 6, 12);
}

// 両側の観客席。座席は 6 m ごとの区画 (Entity 数を抑える)。
void ArenaStands(Scene& scene){
	for(int side : {-1, 1}){
		const std::string tag = Tag(side);
		const Vec3 accent = side < 0 ? kMagenta : kCyan;
		for(int tier = 0; tier < 5; ++tier){
			const double x = side * (11 + tier * 1.5), y = 0.35 + tier * 0.75;
			StaticBox(scene, "Stand " + tag + " Tier " + Num(tier), {x, y / 2, 62}, {1.5, y, 150}, {.color = {0.3, 0.31, 0.36}, .roughness = 0.9, .surface = "Concrete", .tile = 3});
			for(int block = 0; block < 22; ++block){
				const double shade = 0.12 + 0.05 * ((block + tier) % 3);
				StaticBox(scene, "Seats " + tag + " " + Num(tier) + " " + Num(block), {x, y + 0.16, 1.0 + block * 6}, {1.1, 0.32, 5.4},
					{.color = {shade, shade * 1.05, shade * 1.25}, .metallic = 0.1, .roughness = 0.55});
			}
			StaticBox(scene, "Stand Neon " + tag + " " + Num(tier), {x - side * 0.76, y - 0.02, 62}, {0.03, 0.05, 150}, Neon(accent, 2));
		}
		for(int i = 0; i < 17; ++i){
			const double z = -4 + i * 8, mast = side * 9.6;
			StaticBox(scene, "Mast " + tag + " " + Num(i), {mast, 3.5, z}, {0.22, 7, 0.22}, kSteel);
			StaticBox(scene, "Mast Lamp " + tag + " " + Num(i), {mast - side * 0.35, 6.9, z}, {0.8, 0.12, 0.35}, Neon(kWhite, 5));
			PointLight(scene, "Mast Light " + tag + " " + Num(i), {mast - side * 1.2, 6.2, z}, Vec3{0.75, 0.85, 1.0} * 5, 13);
		}
		for(int i = 0; i < 18; ++i) PointLight(scene, "Stand Light " + tag + " " + Num(i), {side * 10.4, 0.6, -6.0 + i * 8}, accent * 4, 4.5);
		for(int i = 0; i < 23; ++i) PointLight(scene, "Crowd Light " + tag + " " + Num(i), {side * 17.2, 4.4, -4.0 + i * 6}, (i % 2 ? kViolet : accent) * 3, 4);
		for(int i = 0; i < 14; ++i) PointLight(scene, "Lane Light " + tag + " " + Num(i), {side * 7.2, 0.25, -2.0 + i * 10}, accent * 2, 3.5);
	}
	const Vec3 palette[4] = {kCyan, kMagenta, kAmber, kViolet};
	for(int side : {-1, 1}){
		for(int i = 0; i < 7; ++i){
			const double y = 9 + (i % 3) * 1.6, z = 5 + i * 19;
			const std::string id = Num(side) + " " + Num(i);
			StaticBox(scene, "Board " + id, {side * 24.5, y, z}, {0.4, 4.2, 9}, Neon(palette[(i + (side < 0 ? 0 : 2)) % 4], 1.6));
			StaticBox(scene, "Board Frame " + id, {side * 24.8, y, z}, {0.3, 4.8, 9.6}, kSteel);
		}
	}
}

void ArenaPools(Scene& scene){
	// 形の無い Collider: ゲームが複合形状を組む。
	for(int i = 0; i < 14; ++i) scene.Add("AA.Body." + Num(i), {{i * 2.0, -420, 0}}, {Component("ColliderComponent", {{"isDynamic", "false"}, {"autoMass", "true"}, {"Mass", "1"}})});
	auto parked = [](int i, double z){ return Vec3{(i % 32) * 2.0, -400, z + (i / 32) * 2.0}; };
	for(int i = 0; i < 240; ++i) Box(scene, "AA.Cube." + Num(i), parked(i, 128), {0.5, 0.5, 0.5}, {.color = {0.3, 0.32, 0.36}, .metallic = 0.6, .roughness = 0.7, .surface = "MetalPanel", .tile = 0.5});
	for(int i = 0; i < 40; ++i) scene.Add("AA.Ball." + Num(i), {parked(i, 896)}, BallParts({.color = {0.05, 0.05, 0.06}}));
	const double shot = 0.12 / kBallRadius;
	for(int i = 0; i < 28; ++i) scene.Add("AA.Shot." + Num(i), {parked(i, 1024), {shot, shot, shot * 3.2}},
		BallParts({.color = {1.0, 0.3, 0.35}, .roughness = 0.3, .emissive = {1.0, 0.25, 0.35}, .emissivePower = 9}));
	auto effects = [&](const char* prefix, const char* file, int count){
		for(int i = 0; i < count; ++i) scene.Add(prefix + Num(i), {{0, -400, 0}}, {Effect(file, {.pauseOffscreen = true, .maxTime = 2.5, .cullRadius = 4})});
	};
	effects("AA.FxMuzzle.", "Basic/Muzzle.efkefc", 6);
	effects("AA.FxHit.", "Basic/Spark.efkefc", 8);
	effects("AA.FxBoom.", "Basic/Burst.efkefc", 6);
	for(int i = 0; i < 12; ++i) scene.Add("AA.Flash." + Num(i), {{0, -400, 0}}, {Light(LightType::Point, {.color = {}, .position = {0, -400, 0}, .range = 0.1, .shadow = false, .enabled = false})});
	const Vec3 green{0.2, 1.0, 0.45};
	for(int i = 0; i < 2; ++i){
		Box(scene, "AA.Ghost." + Num(i), {0, -400, 0}, {0.53, 0.53, 0.53}, {.color = {0.05, 0.2, 0.08}, .roughness = 0.5, .emissive = green, .emissivePower = 1.4});
		Box(scene, "AA.GhostArrow." + Num(i), {0, -400, 0}, {0.14, 0.14, 0.2}, {.color = green, .roughness = 0.5, .emissive = green, .emissivePower = 3});
	}
	scene.Add("AA.ComMarker", {{0, -400, 0}, {0.55, 0.55, 0.55}}, BallParts({.color = {1.0, 0.85, 0.2}, .roughness = 0.4, .emissive = {1.0, 0.8, 0.15}, .emissivePower = 6}));
}

// 検証用の自動操作
const std::vector<const char*> kDrive = {
	"{Op: wait, Seconds: 0.5}", "{Op: play}", "{Op: wait, Seconds: 0.6}",
	"{Op: drive, X: 0, Z: 12, Speed: 10}", "{Op: drive, X: 3, Z: 20, Speed: 9}", "{Op: drive, X: -3, Z: 30, Speed: 9}",
	"{Op: drive, X: 0, Z: 40, Speed: 10}", "{Op: stop, X: 0, Z: 56, Speed: 8}",
	"{Op: camera, X: 5.0, Y: 3.6, Z: 49.5, TX: -1.0, TY: 1.0, TZ: 64.0}",
	"{Op: attack, Target: Bulwark, Cells: [[0, 2, 0], [-1, 2, 0], [1, 2, 0]], Timeout: 12}",
	"{Op: wait, Seconds: 1.0}", "{Op: chase}", "{Op: drive, X: 5, Z: 62, Speed: 6}", "{Op: drive, X: 5, Z: 76, Speed: 9}",
	"{Op: drive, X: 0, Z: 86, Speed: 8}", "{Op: drive, X: 0, Z: 101, Speed: 9}", "{Op: drive, X: -2.5, Z: 107, Speed: 9}",
	"{Op: drive, X: -2.5, Z: 118, Speed: 9}", "{Op: stop, X: -1, Z: 127, Speed: 8}",
	"{Op: camera, X: -5.6, Y: 2.0, Z: 130.4, TX: -1.2, TY: 0.7, TZ: 126.0}", "{Op: fire, Seconds: 0.6}", "{Op: done}"};
const std::vector<const char*> kBuild = {
	"{Op: wait, Seconds: 0.5}", "{Op: symmetry, On: true}", "{Op: select, Part: armor}", "{Op: cursor, X: 2, Y: 1, Z: 3}", "{Op: place}",
	"{Op: select, Part: frame}", "{Op: cursor, X: 0, Y: 5, Z: 0}", "{Op: place}",
	"{Op: select, Part: wheel}", "{Op: cursor, X: 0, Y: 2, Z: -1}", "{Op: rotate, Rot: 0}", "{Op: place}",
	"{Op: select, Part: frame}", "{Op: cursor, X: -1, Y: 2, Z: 2}", "{Op: place}",
	"{Op: select, Part: cannon}", "{Op: cursor, X: 0, Y: 2, Z: -1}", "{Op: place}", "{Op: undo}", "{Op: redo}",
	"{Op: cursor, X: 2, Y: 1, Z: 3}", "{Op: remove}", "{Op: undo}", "{Op: cursor, X: 0, Y: 1, Z: 0}", "{Op: remove}",
	"{Op: save, Path: Asset/Blueprint/Custom.blueprint.yaml}", "{Op: load, Path: Asset/Blueprint/Custom.blueprint.yaml}",
	"{Op: play}", "{Op: wait, Seconds: 1.5}", "{Op: build}", "{Op: select, Part: wheel}", "{Op: rotate, Rot: 3}",
	"{Op: cursor, X: -2, Y: 1, Z: 0}", "{Op: wait, Seconds: 1.0}", "{Op: done}"};

Scene AssemblyArena(const std::vector<const char*>& autopilot, const char* menu = nullptr){
	Scene scene;
	scene.Add("AA.Camera", {{6.0, 4.3, 5.4}}, {Camera({0, 0.7, 0}, {.farClip = 600,
		.look = {{"Exposure", "0.3"}, {"BloomIntensity", "0.5"}, {"Vignette", "0.3"}}, .postEffects = PostEffectGraph({"SSR"})})});
	Sun(scene, "Moon (CSM)", {0.35, -0.75, 0.55}, {0.5, 0.6, 0.9}, {0.035, 0.04, 0.06}, 4);
	Sky(scene, {{"Intensity", "0.05"}, {"Tint", Xyz({0.5, 0.6, 1.0})}, {"AmbientIntensity", "1.5"}, {"CloudAmount", "0.4"}, {"SunDisc", "false"},
		{"Fog", "true"}, {"FogDensity", "0.008"}, {"FogStart", "35"}, {"FogUseSkyColor", "false"}, {"FogColor", Xyz({0.012, 0.016, 0.03})}});
	ArenaCourse(scene);
	ArenaGarage(scene);
	ArenaObstacles(scene);
	ArenaStands(scene);
	ArenaPools(scene);
	std::string script;
	if(!autopilot.empty()) script = "        Autopilot:\n";
	for(const char* op : autopilot) script += std::string("          - ") + op + "\n";
	scene.Add("AA.Game", {}, {Component("AssemblyArenaGame", {
		{"playerBlueprint", "Asset/Blueprint/Scout.blueprint.yaml"}, {"dummyBlueprint", "Asset/Blueprint/Bulwark.blueprint.yaml"},
		{"customBlueprint", "Asset/Blueprint/Custom.blueprint.yaml"}, {"garagePosition", Xyz({})}, {"dummyPosition", Xyz({0, 0, 70})},
		{"dummyYawDegrees", "180"}, {"startInBuildMode", "true"}, {"debrisLifetime", "20"}}, script)});
	if(menu) PauseScreens(scene, {.controls = 30}, false, menu);
	return scene;
}

} // namespace

std::vector<Output> GameScenes(){
	return {
		{"Shardfall/Asset/Scene/Main.scene", []{ return Shardfall({.menu = ""}); }},
		{"Shardfall/Asset/Scene/CheckPause.scene", []{ return Shardfall({.menu = "pause", .autopilot = true, .goal = 40}); }},
		{"Shardfall/Asset/Scene/Autopilot.scene", []{ return Shardfall({.autopilot = true, .goal = 40}); }},
		{"Shardfall/Asset/Scene/AutopilotCpu.scene", []{ return Shardfall({.autopilot = true, .cpuDebris = true, .goal = 40}); }},
		{"AssemblyArena/Asset/Scene/Main.scene", []{ return AssemblyArena({}, ""); }},
		{"AssemblyArena/Asset/Scene/CheckControls.scene", []{ return AssemblyArena({}, "controls"); }},
		{"AssemblyArena/Asset/Scene/Drive.scene", []{ return AssemblyArena(kDrive); }},
		{"AssemblyArena/Asset/Scene/Build.scene", []{ return AssemblyArena(kBuild); }},
	};
}

} // namespace scenes
