// PixelPlatformer。タイル番号は Tools/SurfaceTextures/generate_pixels.cpp の並び。
// 動かすのは Script/Script/PixelPlatformer.cpp (Entity を名前で探すので、名前は変えない)。
#include "ui_writer.h"

namespace scenes {
namespace {

enum Tile { Empty = -1, Planks = 6, Bricks = 7, Coin = 8, Spikes = 9, FlagTop = 10, FlagPole = 11, Tuft = 12, Flower = 13, Crate = 14, Sign = 15, ShortTuft = 20 };
constexpr int kColumns = 100, kRows = 14;
const std::string kArt = "Asset/Texture/";

// 左下が (0, 0)。
class Level {
public:
	Level() : m_tiles(kColumns * kRows, Empty), m_soil(kColumns * kRows, false) {}
	void Put(int x, int y, int tile){ m_tiles.at(Index(x, y)) = tile; }
	void Line(int from, int to, int y, int tile){ for(int x = from; x <= to; ++x) Put(x, y, tile); }
	void Ground(int from, int to, int height){ for(int x = from; x <= to; ++x) for(int y = 0; y < height; ++y) m_soil.at(Index(x, y)) = true; }
	// 土は、まわりを見て縁の付いたタイルを選ぶ。
	std::string Rows() const {
		std::string text;
		for(int y = kRows - 1; y >= 0; --y){
			text += "          - \"";
			for(int x = 0; x < kColumns; ++x){
				int tile = m_tiles[Index(x, y)];
				if(m_soil[Index(x, y)]){
					const bool top = !Soil(x, y + 1), left = !Soil(x - 1, y), right = !Soil(x + 1, y);
					if(left && right) tile = top ? 16 : 17;
					else if(left) tile = top ? 0 : 3;
					else if(right) tile = top ? 2 : 5;
					else tile = top ? (x % 3 ? 1 : 18) : ((x * 7 + y * 3) % 4 ? 4 : 19);
				}
				text += (x ? " " : "") + (tile < 0 ? std::string(".") : Num(tile));
			}
			text += "\"\n";
		}
		return text;
	}
private:
	static size_t Index(int x, int y){ return static_cast<size_t>(y * kColumns + x); }
	bool Soil(int x, int y) const { return x < 0 || x >= kColumns || y < 0 || (y < kRows && m_soil[Index(x, y)]); }
	std::vector<int> m_tiles;
	std::vector<bool> m_soil;
};

Level Meadow(){
	Level level;
	level.Ground(0, 13, 3);
	level.Ground(14, 19, 4);
	level.Ground(20, 24, 5);
	level.Ground(28, 40, 3);
	level.Ground(44, 60, 2);
	level.Ground(65, 72, 4);
	level.Ground(73, 76, 6);
	level.Ground(80, 99, 3);

	level.Line(16, 18, 7, Planks);
	level.Line(41, 42, 5, Planks);
	level.Line(47, 51, 5, Bricks);
	level.Line(62, 63, 2, Planks);
	level.Line(88, 91, 6, Bricks);
	level.Put(55, 2, Crate);
	level.Put(56, 2, Crate);
	level.Put(56, 3, Crate);
	for(const int x : {34, 35, 85, 86}) level.Put(x, 3, Spikes);

	level.Line(8, 10, 3, Coin);
	level.Line(16, 18, 8, Coin);
	level.Line(25, 27, 8, Coin);
	level.Line(33, 36, 6, Coin);
	level.Line(41, 42, 7, Coin);
	level.Line(47, 51, 6, Coin);
	level.Line(52, 53, 2, Coin);
	level.Line(61, 64, 5, Coin);
	level.Line(77, 79, 9, Coin);
	level.Line(88, 91, 7, Coin);

	level.Put(4, 3, Sign);
	for(const auto& [x, y] : {std::pair{2, 3}, {12, 3}, {21, 5}, {30, 3}, {46, 2}, {67, 4}, {82, 3}, {97, 3}}) level.Put(x, y, Tuft);
	for(const auto& [x, y] : {std::pair{6, 3}, {15, 4}, {38, 3}, {58, 2}, {71, 4}, {92, 3}}) level.Put(x, y, Flower);
	for(const auto& [x, y] : {std::pair{1, 3}, {23, 5}, {31, 3}, {49, 2}, {74, 6}, {81, 3}, {96, 3}}) level.Put(x, y, ShortTuft);
	level.Put(95, 4, FlagTop);
	level.Put(95, 3, FlagPole);
	return level;
}

const Paint kPlain{.color = {1, 1, 1}, .shader = Shader::Unlit};
std::string Pixels(const std::string& file, int columns = 1, int rows = 1){
	return Component("TextureComponent", {{"FilePath", kArt + file}, {"UV_Slice_X", Num(columns)}, {"UV_Slice_Y", Num(rows)}, {"AnimationNum", "0"},
		{"FlipX", "false"}, {"PointFilter", "true"}});
}
// 世界に置く絵 (カメラの方を向かない)。
std::string Sprite(){ return Component("BillBoardRendererComponent", {{"RotateX", "false"}, {"RotateY", "false"}, {"RotateZ", "false"}}); }
std::string Clip(const std::string& name, int first, int count, double fps){
	return "          - {Name: " + name + ", First: " + Num(first) + ", Count: " + Num(count) + ", FramesPerSecond: " + Num(fps) + ", Loop: true}\n";
}

Scene Pixel(bool autopilot){
	// 縦 11.25 m を 720 ドットに映すと、絵の 1 ドットがちょうど 4 ドットになる。
	constexpr double kHalfHeight = 5.625;
	Scene scene;
	scene.Add("Camera", {{10, kHalfHeight, -10}}, {Camera({10, kHalfHeight, 0}, {.farClip = 100, .locked = false, .orthographic = kHalfHeight, .look = {{"Enabled", "false"}}})});

	int layer = 0;
	const auto backdrop = [&](const std::string& file, double z, int copies){
		for(int i = 0; i < copies; ++i) scene.Add("Backdrop " + Num(layer++), {{i * 20.0, kHalfHeight, z}, {20, kHalfHeight * 2, 1}}, {Sprite(), Material(kPlain), Pixels(file)});
	};
	backdrop("sky.png", 25, 1);
	backdrop("mountains.png", 18, 3);
	backdrop("hills.png", 10, 4);

	scene.Add("Map", {}, {Component("TilemapComponent", {{"Columns", Num(kColumns)}, {"Rows", Num(kRows)}, {"TileSize", "1"}, {"AtlasColumns", "8"}, {"AtlasRows", "4"},
		{"ColliderDepth", "2"}, {"PassThrough", "[8, 9, 10, 11, 12, 13, 15, 20]"}}, "        Tiles:\n" + Meadow().Rows()),
		Material(kPlain), Pixels("tiles.png", 8, 4), Collider({.shape = Shape::Mesh})});

	scene.Add("Player", {{2.5, 3.8, -0.5}, {1.5, 1.5, 1}}, {Sprite(), Material(kPlain), Pixels("hero.png", 8, 4),
		Component("SpriteAnimatorComponent", {{"Clip", "Idle"}, {"Speed", "1"}},
			"        Clips:\n" + Clip("Idle", 0, 4, 5) + Clip("Run", 8, 8, 14) + Clip("Jump", 16, 1, 1) + Clip("Fall", 17, 1, 1)),
		Component("CharacterControllerComponent", {{"Radius", "0.34"}, {"Height", "1.2"}, {"Center", Xyz({0, -0.13, 0})}, {"StepOffset", "0.1"}, {"SlopeLimit", "50"},
			{"SkinWidth", "0.02"}, {"MinMoveDistance", "0"}, {"SlideOnSteepSlopes", "false"}, {"CollisionLayer", "0"},
			{"PushRigidbodies", "true"}, {"PushForce", "40"}, {"UseGravity", "false"}}),
		Component("ScriptComponent", {}, "        PixelPlatformer:\n          autopilot: " + std::string(Bool(autopilot)) + "\n")});

	const std::string sounds = "Asset/Audio/Synth/";
	scene.Add("BGM", {}, {Sound("Asset/Audio/Synth/Meadow.wav", 0.6, "BGM", true)});
	scene.Add("Jump Sound", {}, {Sound(sounds + "Jump.wav", 0.4, "SE")});
	scene.Add("Coin Sound", {}, {Sound(sounds + "Coin.wav", 0.5, "SE")});
	scene.Add("Hurt Sound", {}, {Sound(sounds + "Impact.wav", 0.5, "SE")});
	scene.Add("Clear Sound", {}, {Sound(sounds + "Clear.wav", 0.7, "SE")});

	const int hud = Canvas(scene, "HUD", true, 0);
	Words(scene, hud, "Coins", {.anchorX = 0, .anchorY = 0, .x = 28, .y = 18, .width = 500, .height = 40}, "", 30, kPaper, 0);
	Words(scene, hud, "Help", {.anchorX = 0.5, .anchorY = 1, .y = -14, .width = 900, .height = 32}, "", 20, kPaper);
	const int clear = Canvas(scene, "Clear", false, 0.45);
	Words(scene, clear, "Clear Heading", {.y = -30, .width = 900, .height = 80}, "@hud.goal", 64, kGold);
	Words(scene, clear, "Clear Hint", {.y = 40, .width = 900, .height = 40}, "@hud.again", 26, kPaper);
	PauseScreens(scene, {.language = true});
	return scene;
}

} // namespace

std::vector<Output> PixelScenes(){
	return {
		{"PixelPlatformer/Asset/Scene/Main.scene", []{ return Pixel(false); }},
		{"PixelPlatformer/Asset/Scene/Autopilot.scene", []{ return Pixel(true); }},
	};
}

} // namespace scenes
