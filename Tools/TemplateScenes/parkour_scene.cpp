// Parkour: 屋上を走り抜けるコース。乗り越え・滑り・壁走り・鉄棒・ぶら下がり・レール・ワイヤー・登り棒を、この順に 1 度ずつ使う。
// 赤 = 使える物 (壁・棒・レール)。白 = 足場。
#include <array>

#include "ui_writer.h"

namespace scenes {

namespace {

const Paint kWhite{.color = {0.9, 0.91, 0.93}, .roughness = 0.6};
const Paint kTiles{.color = {1.2, 1.24, 1.3}, .roughness = 1, .surface = "Tiles", .tile = 2.4};
const Paint kPanel{.color = {0.62, 0.68, 0.74}, .metallic = 0.15, .roughness = 0.42};
const Paint kDark{.color = {0.2, 0.22, 0.26}, .roughness = 1, .surface = "Concrete", .tile = 3};
const Paint kRed{.color = {0.86, 0.07, 0.035}, .roughness = 0.42};
const Paint kRedMetal{.color = {0.9, 0.08, 0.04}, .metallic = 0.35, .roughness = 0.3};
const Paint kOrange{.color = {1.0, 0.36, 0.05}, .roughness = 0.5};
const Paint kGlass{.color = {0.42, 0.56, 0.68}, .metallic = 0.9, .roughness = 0.12};

constexpr double kStreet = -46;

// 屋上 1 枚: 床・縁取り・下へ続くビル。top は床の高さ、z は手前と奥。
void Roof(Scene& scene, const std::string& name, double x, double width, double nearZ, double farZ, double top, const Paint& floor = kTiles, const char* windows = "WindowsOffice"){
	const double length = farZ - nearZ, z = (nearZ + farZ) / 2;
	SolidBox(scene, name, {x, top - 0.25, z}, {width, 0.5, length}, floor);
	StaticBox(scene, name + " Cornice", {x, top - 0.7, z}, {width + 0.5, 0.4, length + 0.5}, kWhite);
	const double height = top - 0.5 - kStreet;
	scene.Add(name + " Building", {{x, kStreet + height / 2, z}, {width - 0.3, height, length - 0.3}}, Join({Static(), Collider()},
		BlockParts({width, height, length}, {.color = {1.5, 1.6, 1.75}, .roughness = 1, .surface = windows, .tile = 14})));
	// 白い縦の帯。のっぺりした壁を分ける
	for(int i = 0; i < 4; ++i) StaticBox(scene, name + " Fin " + Num(i + 1), {x + (i - 1.5) * width / 3.0, kStreet + height / 2, nearZ + 0.02}, {0.5, height, 0.5}, kWhite);
}
void Spot(Scene& scene, const std::string& name, const std::string& kind, Vec3 position, double length, Quat rotation = {}, const std::vector<Vec3>& points = {}){
	std::string script = "        ParkourSpot:\n          kind: " + kind + "\n          length: " + Num(length) + "\n          points:";
	if(points.empty()) script += " []\n";
	else{ script += "\n"; for(const Vec3& point : points) script += "            - " + List(point) + "\n"; }
	scene.Add(name, {position, {1, 1, 1}, rotation}, {Component("ScriptComponent", {}, script)});
}
// a から b へ渡す、太さ r の棒 (見た目だけ)。
void Bar(Scene& scene, const std::string& name, Vec3 a, Vec3 b, double r, const Paint& paint){
	const Vec3 d{b.x - a.x, b.y - a.y, b.z - a.z};
	const double length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
	const double yaw = std::atan2(d.x, d.z), pitch = -std::asin(d.y / length), cy = std::cos(yaw / 2), sy = std::sin(yaw / 2), cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
	StaticBox(scene, name, {(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2}, {r * 2, r * 2, length}, paint, {cy * sp, sy * cp, -sy * sp, cy * cp});
}
void Rail(Scene& scene, const std::string& name, const std::vector<Vec3>& points, double ground){
	Spot(scene, name, "rail", {0, 0, 0}, 1, {}, points);
	for(size_t i = 0; i + 1 < points.size(); ++i){
		const Vec3 a = points[i], b = points[i + 1];
		Bar(scene, name + " Bar " + Num(static_cast<int>(i + 1)), {a.x, a.y - 0.05, a.z}, {b.x, b.y - 0.05, b.z}, 0.05, kRedMetal);
		Bar(scene, name + " Beam " + Num(static_cast<int>(i + 1)), {a.x, a.y - 0.3, a.z}, {b.x, b.y - 0.3, b.z}, 0.035, kPanel);
		const double low = (std::max)(a.y - 14, ground);
		if(i) StaticBox(scene, name + " Post " + Num(static_cast<int>(i)), {a.x, (a.y - 0.1 + low) / 2, a.z}, {0.09, a.y - 0.1 - low, 0.09}, kPanel);
	}
}
// 屋上の設備。飾りと、走る線の目印。
void Unit(Scene& scene, const std::string& name, Vec3 at, Vec3 size, double yaw = 0){
	SolidBox(scene, name, {at.x, at.y + size.y / 2, at.z}, size, kPanel, Yaw(yaw));
	StaticBox(scene, name + " Cap", {at.x, at.y + size.y + 0.04, at.z}, {size.x + 0.12, 0.08, size.z + 0.12}, kWhite, Yaw(yaw));
}
void Parapet(Scene& scene, const std::string& name, double x, double nearZ, double farZ, double top){
	SolidBox(scene, name, {x, top + 0.45, (nearZ + farZ) / 2}, {0.3, 0.9, farZ - nearZ}, kWhite);
	StaticBox(scene, name + " Cap", {x, top + 0.93, (nearZ + farZ) / 2}, {0.42, 0.08, farZ - nearZ + 0.1}, kPanel);
}

// 髪・胸元と腰の飾り。値と当たりの大きさは元の VRM に合わせてある。
std::string MirageSprings(){
	std::vector<BodyPart> body = {{.from = "head", .radius = 0.085, .offset = {0, 0.068, 0}}, {.from = "neck", .radius = 0.05}, {.from = "chest", .to = "neck", .radius = 0.105},
		{.from = "hips", .radius = 0.12, .offset = {0, -0.055, 0}}};
	for(const std::string side : {".L", ".R"}){
		body.push_back({.from = "upper_leg" + side, .to = "lower_leg" + side, .radius = 0.067});
		body.push_back({.from = "upper_arm" + side, .to = "lower_arm" + side, .radius = 0.037});
	}
	return SpringBones({{.bone = "MIRAGE_Hair_*", .frequency = 2.2, .damping = 0.3, .gravity = 0.6, .drag = 0.35, .maxAngle = 30, .radius = 0.004},
		{.bone = "MIRAGE_Spring_*", .frequency = 2.6, .damping = 0.3, .gravity = 0.8, .drag = 0.25, .maxAngle = 35, .radius = 0.004}}, body);
}

// 走る人。legs があれば、その区間をひとりで走る。
void Runner(Scene& scene, Vec3 at, double fallHeight, const std::vector<std::string>& legs){
	// 糸。普段は大きさ 0
	scene.Add("Wire", {{0, -60, 0}, {0.025, 0.025, 1}}, BlockParts({1, 1, 1}, {.color = {1, 0.5, 0.2}, .roughness = 0.5, .emissive = {1, 0.35, 0.08}, .emissivePower = 2}));
	std::string script = "        ParkourCharacter:\n          fallHeight: " + Num(fallHeight) + "\n          autopilot:";
	if(legs.empty()) script += " []\n";
	else for(const std::string& leg : legs) script += "\n            - \"" + leg + "\"";
	if(!legs.empty()) script += "\n";
	scene.Add("Player", {at}, {
		Component("CharacterControllerComponent", {{"Radius", "0.25"}, {"Height", "1.7"}, {"Center", Xyz({0, 0.85, 0})}, {"StepOffset", "0.375"},
			{"SlopeLimit", "45"}, {"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "1"},
			{"PushRigidbodies", "true"}, {"PushForce", "60"}, {"UseGravity", "false"}}),
		ToonCharacterMaterial(0.5, 0.06), Model("Asset/Model/MIRAGE/MIRAGE.glb"),
		Component("AnimatorComponent", {{"controller", "Asset/Animator/Mirage.animator"}}),
		Component("PoseAdjustComponent"), Component("FootIKComponent", {{"LockFeet", "true"}}), MirageSprings(),
		Component("ScriptComponent", {}, script)});
}

void City(Scene& scene){
	std::mt19937 random(20261225);
	const auto pick = [&](double low, double high){ return low + (high - low) * (random() / 4294967296.0); };
	const Vec3 tints[] = {{1.7, 1.75, 1.85}, {1.4, 1.6, 1.8}, {1.9, 1.75, 1.55}, {1.5, 1.6, 1.7}};
	int number = 0;
	for(int row = -4; row < 20; ++row) for(int column = -8; column <= 8; ++column){
		const double x = column * 26 + pick(-3, 3), z = row * 26 + pick(-3, 3), width = pick(13, 20), depth = pick(13, 20);
		if(std::fabs(x) - width / 2 < 13 && z > -34 && z < 330) continue;                          // コースの通り道
		const double away = std::hypot(x, (std::max)(0.0, (std::max)(-z, z - 260)));
		const double height = pick(22, 42) + (away > 70 ? pick(0, 62) : pick(-4, 14));
		const std::string id = "Tower " + Num(++number);
		const Vec3 size{width, height, depth};
		const int kind = static_cast<int>(random() % 5);                       // ガラス・白い壁・窓
		Paint paint = kind == 0 ? kGlass : kind == 1 ? kWhite : Paint{.color = tints[random() % 4], .roughness = 1, .surface = kind == 2 ? "WindowsHome" : "WindowsOffice", .tile = 14};
		scene.Add(id, {{x, kStreet + height / 2, z}, size}, Join({Static()}, BlockParts(size, paint)));
		if(kind < 2){                                                          // 階の線
			for(int floor = 1; floor * 7 < height; ++floor) StaticBox(scene, id + " Line " + Num(floor), {x, kStreet + height - floor * 7, z}, {width + 0.25, kind ? 1.6 : 0.35, depth + 0.25}, kind ? kGlass : kWhite);
		}
		StaticBox(scene, id + " Top", {x, kStreet + height + 0.3, z}, {width + 0.4, 0.6, depth + 0.4}, kWhite);
		if(random() % 2) StaticBox(scene, id + " Box", {x + pick(-3, 3), kStreet + height + 1.8, z + pick(-3, 3)}, {pick(3, 6), 3, pick(3, 6)}, kPanel);
	}
	SolidBox(scene, "Street", {0, kStreet - 0.5, 110}, {700, 1, 800}, {.color = {0.75, 0.77, 0.8}, .roughness = 1, .surface = "Asphalt", .tile = 6});
}

// pilot = ひとりで走り抜ける (検証用)。街を置かないので軽い。
Scene Course(bool pilot){
	Scene scene;
	scene.Add("Camera", {{0, 2.7, -10.5}}, {Camera({0, 1.55, -5}, {.fov = 1.13, .nearClip = 0.12, .farClip = 1500})});
	Sun(scene, "Sun (CSM)", {-0.62, -0.55, 0.42}, {3.9, 3.25, 2.5}, {0.2, 0.24, 0.31}, 4, 220);
	Sky(scene, {{"Intensity", "1"}, {"Haze", "0.42"}, {"CloudAmount", "0.35"}, {"Fog", "true"}, {"FogDensity", "0.0022"}, {"FogHeightFalloff", "0.012"}, {"FogStart", "40"}});
	if(!pilot) City(scene);

	// 1. 走り出し: 柵を越え、管の下を滑り、台に乗る
	Roof(scene, "Roof 1", 0, 14, -12, 34, 0);
	Parapet(scene, "Parapet 1 Left", -6.8, -12, 34, 0);
	Parapet(scene, "Parapet 1 Back", 0, -12, -11.7, 0);
	SolidBox(scene, "Fence", {0, 0.45, 9}, {9, 0.9, 0.3}, kRed);
	for(const double x : {-3.6, 3.6}) SolidBox(scene, x < 0 ? "Duct Leg Left" : "Duct Leg Right", {x, 0.5, 17.4}, {0.4, 1, 1.2}, kDark);
	SolidBox(scene, "Duct", {0, 1.55, 17.4}, {8.4, 1.1, 1.6}, kPanel);
	StaticBox(scene, "Duct Band", {0, 1.55, 17.4}, {1.2, 1.14, 1.64}, kRed);
	SolidBox(scene, "Block", {0, 0.6, 25.5}, {5, 1.2, 4}, kWhite);
	StaticBox(scene, "Block Edge", {0, 1.14, 23.48}, {5.02, 0.12, 0.06}, kRed);
	StaticBox(scene, "Take Off 1", {0, 0.012, 33.3}, {3, 0.03, 1}, kRed);
	Unit(scene, "Machine 1", {4.9, 0, 3}, {2.2, 1.7, 3.2});
	Unit(scene, "Machine 2", {-4.9, 0, 13.5}, {1.8, 1.4, 1.8});
	Unit(scene, "Machine 3", {5, 0, 28}, {1.8, 2.3, 4});

	// 2. 壁走り: 看板の裏を走って、次の屋上へ蹴る
	SolidBox(scene, "Run Wall", {-3.0, 1.2, 48}, {0.5, 7.4, 21}, kRed);
	StaticBox(scene, "Run Wall Frame", {-3.3, 1.2, 48}, {0.3, 7.8, 21.4}, kDark);
	for(const double z : {40.0, 56.0}) StaticBox(scene, "Run Wall Post " + Num(z), {-3.6, -24, z}, {0.5, 44, 0.5}, kPanel);
	Roof(scene, "Roof 2", 1.5, 14, 62, 88, 0);
	Parapet(scene, "Parapet 2 Right", 8.3, 62, 88, 0);
	Unit(scene, "Machine 4", {6.2, 0, 70}, {2, 1.5, 4});
	Unit(scene, "Machine 5", {-3.6, 0, 80}, {2, 1.9, 2});
	StaticBox(scene, "Take Off 2", {1.5, 0.012, 87.3}, {3, 0.03, 1}, kRed);

	// 3. 鉄棒: 振って、次の屋上へ
	Spot(scene, "Swing Bar", "pole", {1.5, 4.1, 95.5}, 5);
	Bar(scene, "Swing Bar Shape", {-1.2, 4.1, 95.5}, {4.2, 4.1, 95.5}, 0.045, kRedMetal);
	for(const double x : {-1.2, 4.2}) StaticBox(scene, x < 0 ? "Swing Post Left" : "Swing Post Right", {x, -10, 95.5}, {0.18, 28.6, 0.18}, kPanel);
	Roof(scene, "Roof 3", 1.5, 14, 104, 124, 0);
	Parapet(scene, "Parapet 3 Left", -5.3, 104, 124, 0);
	Unit(scene, "Machine 6", {6.4, 0, 112}, {2, 2, 3});

	// 4. 高い壁: 跳んで縁に掴まり、登る
	const double top = 4.6;
	SolidBox(scene, "Upper Block", {1.5, top / 2 - 0.03, 134}, {14, top - 0.06, 20}, kWhite);
	StaticBox(scene, "Upper Edge", {1.5, top - 0.14, 123.98}, {6, 0.16, 0.06}, kRed);
	SolidBox(scene, "Roof 4", {1.5, top - 0.03, 134}, {14, 0.06, 20}, kTiles);
	Roof(scene, "Roof 4 Base", 1.5, 14, 124, 144, 0);
	Unit(scene, "Machine 7", {-3.5, top, 134}, {2, 1.3, 2});
	Unit(scene, "Machine 8", {6.8, top, 137}, {2, 1.8, 5});

	// 5. レール: 2 本。左右に倒すと跳び移れる
	const std::vector<Vec3> path{{0, top + 0.35, 142}, {0, top + 0.3, 148}, {-1, 1.6, 162}, {-4, -1.0, 176}, {-6, -2.2, 188}, {-6, -2.4, 194}};
	Rail(scene, "Rail 1", path, kStreet);
	std::vector<Vec3> beside = path;
	for(Vec3& point : beside) point.x += 3;
	Rail(scene, "Rail 2", beside, kStreet);
	Roof(scene, "Roof 5", -5, 14, 193, 216, -4);
	Unit(scene, "Machine 9", {-9.6, -4, 200}, {2, 1.6, 3});
	StaticBox(scene, "Take Off 5", {-5, -3.988, 215.3}, {3, 0.03, 1}, kRed);

	// 6. ワイヤー: 吊り橋の柱のような門に掛けて、振られて渡る
	Spot(scene, "Wire Point", "anchor", {-5, 13, 232}, 1);
	Sphere(scene, "Wire Ball", {-5, 13, 232}, 0.45, {.color = {1, 0.35, 0.08}, .roughness = 0.4, .emissive = {1, 0.3, 0.05}, .emissivePower = 3});
	Bar(scene, "Gate Beam", {-15, 13.9, 232}, {5, 13.9, 232}, 0.4, kPanel);
	StaticBox(scene, "Gate Hook", {-5, 13.5, 232}, {0.12, 0.6, 0.12}, kDark);
	for(const double x : {-15.0, 5.0}) StaticBox(scene, x < -5 ? "Gate Left" : "Gate Right", {x, -15.7, 232}, {0.9, 60, 0.9}, kPanel);
	Roof(scene, "Roof 6", -5, 16, 246, 282, -9);
	Parapet(scene, "Parapet 6 Right", 2.8, 246, 282, -9);
	Unit(scene, "Machine 10", {-10.4, -9, 256}, {2, 1.6, 4});

	// 7. 登り棒で上がって、最後の塔の上へ跳ぶ
	SolidBox(scene, "Goal Tower", {-5, -4.8, 277}, {9, 8.4, 9}, kWhite);
	StaticBox(scene, "Goal Tower Glass", {-5, -4.8, 272.46}, {5, 7.4, 0.06}, kGlass);
	Spot(scene, "Climb Pole", "verticalPole", {-5, -3.8, 270.6}, 10);
	Bar(scene, "Climb Pole Shape", {-5, -9, 270.6}, {-5, 1.3, 270.6}, 0.05, kRedMetal);
	Bar(scene, "Climb Pole Arm", {-5, 1.25, 270.6}, {-5, 1.25, 273}, 0.05, kPanel);
	SolidBox(scene, "Goal Deck", {-5, -0.57, 277}, {9.2, 0.06, 9.2}, kTiles);
	for(const double x : {-1.0, 1.0}) StaticBox(scene, x < 0 ? "Goal Gate Left" : "Goal Gate Right", {-5 + x * 2, 1, 278}, {0.25, 3.1, 0.25}, kOrange);
	StaticBox(scene, "Goal Gate Top", {-5, 2.55, 278}, {4.4, 0.3, 0.3}, kOrange);

	Runner(scene, {0, 0.05, -6}, -30, pilot ? std::vector<std::string>{"0 4", "0 12.5", "0 14 slide", "0 19.6 slide", "0 26", "-0.6 33.4", "-2.7 53.5 jump", "1.5 68 kick", "1.5 87.4", "1.5 100 jump kick", "1.5 108",
		"1.5 121.5", "1.5 126.5 jump", "0 140", "-6 192", "-5 200", "-5 215.4", "-5 247 jump wire", "-5 258", "-5 268", "-5 270 jump", "-5 276 kick", "-5 278 stop"} : std::vector<std::string>{});

	const int hud = Canvas(scene, "HUD", true, 0);
	Words(scene, hud, "Help", {.anchorY = 1, .y = -22, .width = 1200, .height = 30}, "", 18, kPaper);
	PauseScreens(scene, {.camera = true, .language = true}, !pilot);

	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Drive.wav", 0.35, "BGM", true)});
	const std::array<std::array<const char*, 2>, 7> sounds{{{"Jump Sound", "Jump"}, {"Landing Sound", "Landing"}, {"Step Left Sound", "StepLeft"}, {"Step Right Sound", "StepRight"},
		{"Roll Sound", "Focus"}, {"Grab Sound", "Impact"}, {"Wire Sound", "Shot"}}};
	for(const auto& [name, file] : sounds) scene.Add(name, {}, {Sound(std::string("Asset/Audio/Synth/") + file + ".wav", 0.35, "SE")});
	return scene;
}

// 平らな床だけの試走: 歩き、走り、曲がり、空中スピン、踏み付け、ロール、急停止。カメラは付いて行く。
Scene Runway(){
	Scene scene;
	Sun(scene, "Key Light (CSM)", {0.35, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	scene.Add("Camera", {{0, 2.4, -10}}, {Camera({0, 1.2, 0}, {.fov = 0.8})});
	SolidBox(scene, "Floor", {0, -0.5, 40}, {60, 1, 140}, kTiles);
	SolidBox(scene, "Block", {0, 1.6, 74}, {5, 3.2, 6}, kWhite);
	Runner(scene, {0, 0.05, 0}, -20, {"0 3 walk", "0 9 jog", "0 22", "9 30", "0 38", "0 46 jump spin", "0 54", "0 62 jump stomp", "0 66 stop", "6 66 walk", "6 80", "0 96 jump roll", "0 104 stop"});
	return scene;
}

// 掴まり方の試走: 鉄棒での向き直り、壁の駆け上がりと滑り降り、縁を横へ伝う、立った棒の登り降り。
Scene Grips(){
	Scene scene;
	Sun(scene, "Key Light (CSM)", {0.35, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	scene.Add("Camera", {{0, 2.4, -10}}, {Camera({0, 1.2, 0}, {.fov = 0.8})});
	SolidBox(scene, "Floor", {0, -0.5, 30}, {60, 1, 100}, kTiles);
	Spot(scene, "Bar", "pole", {0, 3.6, 12}, 4);
	Bar(scene, "Bar Shape", {-2.2, 3.6, 12}, {2.2, 3.6, 12}, 0.045, kRedMetal);
	for(const double x : {-2.2, 2.2}) StaticBox(scene, x < 0 ? "Bar Post Left" : "Bar Post Right", {x, 1.8, 12}, {0.12, 3.6, 0.12}, kPanel);
	SolidBox(scene, "Wall", {0, 4, 30}, {8, 8, 1}, kWhite);
	SolidBox(scene, "Ledge", {12, 2.6, 32}, {12, 5.2, 5}, kWhite);
	Spot(scene, "Climb Pole", "verticalPole", {12, 3.5, 44}, 7);
	Bar(scene, "Climb Pole Shape", {12, 0, 44}, {12, 7, 44}, 0.05, kRedMetal);
	Runner(scene, {0, 0.05, 0}, -20, {"0 8", "0 20 jump back kick", "0 27", "0 29.3 jump land", "9 24", "9 29.4 jump land", "13 29.4", "13 33 land", "12 38 land", "12 42.6 land", "12 50 jump kick"});
	return scene;
}

// 台へ登る試走: 1 m は跳び乗り、1.6 m から上は縁に掴まって引き上げる。
Scene Vaults(){
	Scene scene;
	Sun(scene, "Key Light (CSM)", {0.35, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	scene.Add("Camera", {{0, 2.4, -10}}, {Camera({0, 1.2, 0}, {.fov = 0.8})});
	SolidBox(scene, "Floor", {0, -0.5, 30}, {60, 1, 100}, kTiles);
	const double heights[] = {1.0, 1.6, 2.0, 2.4};
	for(int i = 0; i < 4; ++i) SolidBox(scene, "Block " + Num(i + 1), {0, heights[i] / 2, 10.0 + 13.0 * i}, {5, heights[i], 4}, kWhite);
	Runner(scene, {0, 0.05, 0}, -20, {"0 16", "0 29", "0 42", "0 56"});
	return scene;
}

// 滑りと縁の試走: 低い通路をくぐる (滑り、しゃがみ)、下り坂と階段を滑る、跳んで向こうの縁に掴まる、柵を越えてロール。
Scene Slides(){
	Scene scene;
	Sun(scene, "Key Light (CSM)", {0.35, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	scene.Add("Camera", {{0, 2.4, -10}}, {Camera({0, 1.2, 0}, {.fov = 0.8})});
	SolidBox(scene, "Floor", {0, -0.5, 24}, {12, 1, 72}, kTiles);
	SolidBox(scene, "Low Roof", {0, 1.6, 15}, {5, 1.2, 4}, kWhite);             // 下は 1 m
	SolidBox(scene, "Long Roof", {0, 1.6, 34}, {5, 1.2, 9}, kWhite);
	// 坂の上は 0、下は -4
	SolidBox(scene, "Slope", {0, -2.0 - 0.5 * std::cos(0.38), 65 - 0.5 * std::sin(0.38)}, {12, 1, 4.0 / std::sin(0.38)}, kWhite, Pitch(0.38));
	SolidBox(scene, "Lower Floor", {0, -4.5, 85}, {12, 1, 30}, kTiles);
	for(int i = 0; i < 12; ++i) SolidBox(scene, "Step " + Num(i + 1), {0, -4.75 - 0.18 * i, 100.16 + 0.32 * i}, {12, 1.5, 0.32}, kWhite);
	SolidBox(scene, "Bottom Floor", {0, -6.68, 112.72}, {12, 1, 17.85}, kTiles);
	// 7.5 m 先の、少し高い縁へ跳び、落ちながら掴まる
	SolidBox(scene, "Far Ledge", {0, -8.4, 157}, {12, 7, 40}, kWhite);
	SolidBox(scene, "Fence 1", {0, -4.4, 148}, {12, 1, 0.3}, kRed);
	SolidBox(scene, "Fence 2", {0, -4.4, 158}, {12, 1, 0.3}, kRed);
	SolidBox(scene, "Block", {0, -4.4, 171}, {12, 1, 6}, kWhite);
	Runner(scene, {0, 0.05, 0}, -20, {"0 6", "0 20 slide", "0 26 stop", "0 31.8 walk slide", "0 40 slide", "0 50", "0 57", "0 76 slide", "0 92", "0 108 slide", "0 121.05", "0 137.2 jump land", "3 137.2 land", "3 139.5 land", "3 143", "3 151.5 slide", "3 162 cancel", "3 173 cancel stop"});
	return scene;
}

// 動きの見本帳: Animator の Move の値ごとに 1 人ずつ。奥の列は横向き。
Scene Motions(){
	Scene scene;
	scene.Add("Camera", {{0, 4.4, -13.5}}, {Camera({0, 1.2, 1.2}, {.fov = 0.6})});
	Sun(scene, "Key Light (CSM)", {0.35, -0.65, 0.65}, kDaySun, kDayAmbient, 3);
	Sky(scene);
	SolidBox(scene, "Stage", {0, -0.5, 2}, {24, 1, 14}, {.color = {0.62, 0.64, 0.67}, .roughness = 0.9});
	const char* names[] = {"Locomotion", "Rise", "Fall", "Slide", "Roll", "Hard Landing", "Wall Run Left", "Wall Run Right", "Wall Slide", "Vault", "Hang", "Climb", "Swing", "Pole Climb", "Rail", "Crouch", "Wire Shoot", "Wall Cling", "Stomp", "Idle"};
	const double phases[] = {0, 0.6, 0, 0, 0.4, 0.3, 0.25, 0.25, 0, 0.5, 0, 0.5, 0.06, 0.3, 0, 0, 1, 0.45, 1, 0};
	for(int i = 0; i < 20; ++i){
		const int row = i / 10;
		std::string keys = "        Timeline:\n          - {Time: 0.1, Op: SetInt, Parameter: Move, Value: " + Num(i) + "}\n          - {Time: 0.1, Op: SetFloat, Parameter: Speed, Value: 10}\n"
			"          - {Time: 0.1, Op: SetFloat, Parameter: Phase, Value: " + Num(phases[i]) + "}\n          - {Time: 0.1, Op: SetFloat, Parameter: Style, Value: " + Num(i == 13 || i == 15 ? 1 : 0) + "}\n";
		scene.Add(names[i], {{-6.3 + 1.4 * (i % 10), row ? 2.6 : 0.0, row ? 3.5 : 0.0}, {1, 1, 1}, Yaw(kPi * 0.72)}, {ToonCharacterMaterial(0.5, 0.06), Model("Asset/Model/MIRAGE/MIRAGE.glb"),
			Component("AnimatorComponent", {{"controller", "Asset/Animator/Mirage.animator"}}), Component("AnimatorTimelineDriver", {}, keys)});
	}
	return scene;
}

} // namespace

std::vector<Output> ParkourScenes(){
	return {
		{"Parkour/Asset/Scene/Main.scene", []{ return Course(false); }},
		{"Parkour/Asset/Scene/Autopilot.scene", []{ return Course(true); }},
		{"Parkour/Asset/Scene/Grips.scene", Grips},
		{"Parkour/Asset/Scene/Vaults.scene", Vaults},
		{"Parkour/Asset/Scene/Motions.scene", []{ return Motions(); }},
		{"Parkour/Asset/Scene/Runway.scene", []{ return Runway(); }},
		{"Parkour/Asset/Scene/Slides.scene", Slides},
	};
}

} // namespace scenes
