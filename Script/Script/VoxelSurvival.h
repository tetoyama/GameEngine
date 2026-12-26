#pragma once

// ブロックの世界で暮らす遊び。採る・作る・置く・食べる・眠る。雛形「Voxel World」のプレイヤーに付けてある。
//
//   ・決まり (アイテム、掘る速さ、落とす物、レシピ) は itemsPath の YAML。読み書きは Script/VoxelGame の、Engine に依存しない部品。
//   ・VoxelMenu が Begin で始め、State をセーブに入れる。クリエイティブの世界では動かず、VoxelBuilder が代わりに働く。
//   ・画面は名前で探す (配置は Tools/TemplateScenes/voxel_scene.cpp): Slot 0 〜 83、Hot 1 〜 9、Recipe 1 〜 24、Look Name など。
//
// 実装は 6 つに分けてある: VoxelSurvival.cpp (操作と時間)、VoxelSurvivalWorld.cpp (ブロックと生き物)、VoxelSurvivalScreen.cpp (画面)、VoxelSurvivalStation.cpp (台の上の作業と、手)、VoxelSurvivalBodies.cpp (倒れた木)、VoxelSurvivalEffects.cpp (粒)。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include "VoxelGame/Creatures.h"
#include "VoxelGame/Effects.h"
#include "VoxelGame/Screen.h"
#include "VoxelGame/Sky.h"

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "Scene/System/Voxel/VoxelScriptAPI.h"

class ThirdPersonCharacter;

class VoxelSurvival : public IScriptComponent {

	const char* GetScriptName() const override { return "VoxelSurvival"; }

	BEGIN_SCRIPT_REFLECT(VoxelSurvival)
		SCRIPT_REFLECT_FIELD(std::string, itemsPath, "Asset/Voxel/Default/Items.yaml")
		SCRIPT_REFLECT_FIELD(std::string, cameraName, "Camera")
		SCRIPT_REFLECT_FIELD(std::string, sunName, "Sun (CSM)", ScriptTooltip("The light that follows the time of day. Empty = the light stays as it is"))
		SCRIPT_REFLECT_FIELD(std::string, skyName, "Sky")
		SCRIPT_REFLECT_FIELD(std::string, worldName, "World")
		SCRIPT_REFLECT_FIELD(float, reach, 5.0f, ScriptRange(1.0f, 20.0f), ScriptTooltip("How far from the character blocks can be reached (m)"))
		SCRIPT_REFLECT_FIELD(float, dayLength, 1200.0f, ScriptRange(30.0f, 36000.0f), ScriptTooltip("Seconds in one day"))
		SCRIPT_REFLECT_FIELD(float, yearLength, 32.0f, ScriptRange(1.0f, 1000.0f), ScriptTooltip("Days in one year (four seasons)"))
		SCRIPT_REFLECT_FIELD(bool, monsters, true)
		SCRIPT_REFLECT_FIELD(bool, keepItems, false, ScriptTooltip("Keep everything after dying. Off = the things stay in a pack where you fell"))
		SCRIPT_REFLECT_FIELD(bool, stationView, true, ScriptTooltip("Workbenches and furnaces are used in place: the camera moves close and the things lie in the world. The player can turn it off on the screen"))
		SCRIPT_REFLECT_FIELD(float, particles, 1.0f, ScriptRange(0.0f, 2.0f), ScriptTooltip("How many chips, drops, sparks and fireflies fly around. 0 = none"))
		SCRIPT_REFLECT_FIELD(float, handSway, 1.0f, ScriptRange(0.0f, 2.0f), ScriptTooltip("How far the held item lags behind the view in first person. 0 = it is fixed to the view"))
		SCRIPT_REFLECT_FIELD(int, veinLimit, 64, ScriptRange(1, 512), ScriptTooltip("How many joined blocks are dug at once while Player/Vein is held"))
		SCRIPT_REFLECT_FIELD(int, layerLimit, 32, ScriptRange(1, 256), ScriptTooltip("How many blocks are placed at once in the layer mode"))
		SCRIPT_REFLECT_FIELD(std::string, check, "", ScriptHeader("Check"), ScriptTooltip("survival: plays by itself and checks the result. noon, evening, night, rain, storm, bag, craft, pack, chest, look, first, hand, table, stove, wear, fell, flow, chips, spring, summer, autumn, winter: only shows it"))

public:
	VoxelSurvival(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	// 世界を開いた時。state が空なら、手ぶらの初日から。survival が false なら、時刻と天気だけが動く。
	void Begin(const YAML::Node& state, bool survival, const Vector3& home);
	YAML::Node State() const;
	bool Survives() const { return m_survival; }
	bool ScreenOpen() const { return m_screen && m_screen->Open() != craft::Screen::Kind::Closed; }
	void CloseScreen();
	void Pause(bool paused){ m_paused = paused; }     // 一覧やポーズの間
	uint32_t Edits() const { return m_edits; }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;

private:
	using Place = craft::Place;
	struct Dropped { craft::Stack stack; craft::Point at{}, speed{}; float age = 0.0f, wait = 0.5f; bool still = false; };
	struct Falling { std::string block; craft::Point at{}; float speed = 0.0f; };
	struct Later { Place at; float wait = 0.0f; std::string block; int what = 0; };     // what: 0 = まとめて掘る、1 = 葉が散る
	struct Grave { Place at; craft::Slots slots; };
	struct Undo { std::vector<Place> placed; craft::ItemId item = 0; std::string block; };
	struct Carried { std::string block; craft::Slots slots; craft::Furnace furnace; };
	struct Target { Place at; ScriptVoxelHit hit; std::string block; bool found = false, plant = false; ScriptVoxelBodyHit body; };       // body: 倒れた木など、動く物のマス。その時の at は、世界のどのマスとも重ならない番号
	// 見ている物の、画面の上に出す説明。
	struct Seen { std::string name, icon, detail; craft::ItemId tool = 0; bool right = false; float bar = -1.0f; std::array<float, 3> color{}; std::vector<craft::Stack> items; };
	struct Note { std::string text; craft::ItemId item = 0; int count = 0; float left = 0.0f; };

	// ---- VoxelSurvivalWorld.cpp
	Vector3 Centre(const Place& at) const;                // 世界の番号 ↔ Scene の位置
	Place PlaceOf(const Vector3& position) const;
	std::string BlockAt(const Place& at) const;
	bool Solid(const Place& at) const;                    // 体の通れないブロック。読み込み前の所も固い
	bool Open(const Place& at) const;                     // 置けるマス (空気・水・草)
	bool Put(const Place& at, const std::string& block);
	bool Dig(const Place& at, craft::Stack* tool, bool drops, bool hold = false);      // hold: 支えを失う木があっても、まだ倒さない
	void Spoils(const std::string& block, const Vector3& position, craft::Stack* tool);     // 掘った物を落とし、道具を減らす
	void Changed(const Place& at);                        // となりの、支えの要る物と落ちる物を調べる
	bool Supported(const Place& at, const std::string& block) const;
	void Drop(const craft::Stack& stack, const Vector3& position, bool thrown = false);
	void ScatterLeaves(const Place& at);
	void Grow(float dt);
	bool GrowTree(const Place& at);
	void MoveThings(float dt);                            // 落ちている物、落ちる砂、順番待ち
	void MoveCreatures(float dt);
	void Spawn();
	void Strike(size_t creature, float damage);
	void Slay(size_t creature);                           // 落とし物を残して消える
	// ---- VoxelSurvivalBodies.cpp
	Vector3 Ahead() const;
	bool DigBody(const ScriptVoxelBodyHit& hit, craft::Stack* tool);
	int ChopBody(const ScriptVoxelBodyHit& hit);
	void MoveBodies(float dt);
	void Draw();
	// ---- VoxelSurvivalEffects.cpp
	void Effects(float dt);
	void Chips(const Vector3& at, const std::string& block, int count, const Vector3& away = {}, float force = 2.2f, float spread = 0.7f);     // ブロックのかけら
	void Specks(const Vector3& at, int count, const std::array<float, 3>& color, float force, float size, float gravity, float glow, float spread);
	void DrawParticles(std::vector<ScriptVoxelProp>& props) const;
	void Swing(){ m_swing = 1.0f; m_hand.Begin(); }
	craft::Feel HandFeel() const { return craft::FeelOf(m_rules.Of(Held().item).tool, Held().Empty()); }
	int LightAt(const Place& at);
	void BuildLight();
	uint32_t Picture(const std::string& name) const;      // Item... の画像の番号
	uint32_t BlockId(const std::string& name) const;

	// ---- VoxelSurvival.cpp
	Target Aim(float back) const;
	void Hands(float dt);
	void Mine(float dt, const Target& target);
	bool Use(const Target& target);                       // 作業台・チェスト・収穫など。何かしたら true
	void PlaceBlock(const Target& target);
	std::vector<Place> LayerFor(const Target& target) const;
	void UndoPlace();
	void Eat(float dt);
	void Body(float dt);
	void Die();
	void Sleep(const Place& bed);
	void OpenPack();
	// ---- 台の上でじかに作業する見せ方 (VoxelSurvivalStation.cpp)
	bool StageAt(const Place& at, craft::Screen::Kind kind);      // カメラを寄せる。さえぎられていたら false
	bool InStation() const { return m_station; }
	Vector3 StationSpot(int slot) const;                  // そのマスの物が、世界のどこにあるか
	void ShowStation();                                   // マスを、世界の物の上に重ねる
	void LeaveStation();
	void Touch(const Vector3& at);                        // 手を伸ばす
	void DrawStation(float dt);
	float Reach() const { return reach + m_gifts["reach"]; }
	float DigSeconds(const std::string& block) const { const float seconds = m_rules.MiningSeconds(block, Held()); return seconds > 0.0f ? seconds / (1.0f + m_gifts["dig"]) : seconds; }
	void Weather(float dt);
	void Air(float dt);                                   // 風・季節・場所ごとの天気
	float Year() const { const double year = m_clock.days / (std::max)(yearLength, 1.0f) + 0.1; return static_cast<float>(year - std::floor(year)); }     // 春の初めから 0..1
	void OpenScreen(craft::Screen::Kind kind, const Place& at);
	std::vector<Place> ChestsNear(const Vector3& position) const;
	craft::Stack& Held() const { return m_screen->bag[static_cast<size_t>(m_hot)]; }
	void AfterUse(const craft::Stack& used);              // 使い切ったら補う
	craft::Point Eye() const;
	void Say(const std::string& message) const;
	void Tell(const std::string& key, craft::ItemId item = 0, int count = 0);
	float Random(){ return m_chance(m_random); }
	ThirdPersonCharacter* Player() const;
	std::string Text(const std::string& key) const;
	void Check(float dt);

	// ---- VoxelSurvivalScreen.cpp
	void ScreenInput(float dt);
	void ShowScreen();
	void ShowHud(float dt);
	void ShowRecipes();
	void ShowTip();
	Seen See() const;
	bool Matches(craft::ItemId item) const;               // 探している言葉に合うか
	void Search(bool on);
	void ShowCompass();
	void SetText(const std::string& name, const std::string& text);
	void SetPicture(const std::string& name, const std::string& path);
	void SetVisible(const std::string& name, bool visible);
	void ShowStack(const std::string& name, const craft::Stack& stack, bool picture = true);
	std::string Icon(craft::ItemId item) const;
	std::string NameOf(craft::ItemId item) const;
	std::string SourceOf(craft::ItemId item) const;       // どこで採れるか
	Entity Find(const std::string& name);

	craft::ItemRules m_rules;
	std::unique_ptr<craft::Screen> m_screen;
	std::unique_ptr<VoxelAPI> m_voxel;
	std::map<std::string, uint32_t> m_blockIds;
	std::vector<std::string> m_blockNames;                // 番号 → 名前
	std::vector<bool> m_solidId;
	Place m_origin{};

	bool m_survival = false, m_begun = false, m_paused = true;
	uint32_t m_edits = 0;
	int m_hot = 0, m_form = 0;
	craft::Life m_life;
	craft::Clock m_clock;
	craft::Rain m_rain;
	Vector3 m_home, m_feet, m_last;
	std::optional<Place> m_bed;
	std::map<Place, craft::Slots> m_chests;
	std::map<Place, craft::Slots> m_tables;               // 作業台の上に置いたままの物
	std::map<Place, craft::Furnace> m_furnaces;
	std::map<Place, float> m_growing;                     // 植えた物 → 次に育つまでの秒
	std::vector<Dropped> m_drops;
	std::vector<Falling> m_falling;
	std::deque<Later> m_later;
	std::vector<Grave> m_graves;
	std::vector<Undo> m_undo;
	std::vector<craft::Creature> m_beasts;
	std::optional<Carried> m_carried;
	craft::LightField m_light;

	std::optional<Place> m_mining;
	float m_progress = 0.0f, m_needed = 0.0f, m_wait = 0.0f, m_swing = 0.0f, m_eating = 0.0f, m_strike = 0.0f;
	float m_peak = 0.0f, m_walked = 0.0f, m_ran = 0.0f, m_walkedFor = 0.0f, m_time = 0.0f, m_spawn = 0.0f, m_second = 0.0f, m_lightAge = 0.0f, m_skyAge = 1.0f, m_dead = 0.0f, m_hurtShown = 0.0f, m_hitShown = 0.0f, m_hurtFrom = 0.0f;
	int m_jumps = 0;
	craft::Particles m_particles;
	craft::HandMotion m_hand;
	struct Spot { Place at{}; enum Kind { Torch, Furnace, Lava, Fall } kind = Torch; };
	std::vector<Spot> m_spots;                            // 粒の出る所
	int m_scan = 0;
	Vector3 m_stepFrom;
	float m_stepped = 0.0f, m_dropping = 0.0f, m_drift = 0.0f;
	bool m_stood = true, m_soaked = false, m_wentHot = false;
	float m_burning = 0.0f, m_hiss = 0.0f;                // 燃えている残り (秒)、次の音まで
	bool Hot(const Vector3& at) const { const uint32_t liquid = m_voxel->LiquidAt(at); return liquid && m_voxel->GlowOf(liquid) > 0.0f; }     // 溶岩の中か
	void Steam(const Vector3& at, int count);
	float m_blow = 0.0f, m_thud = 0.0f;                   // 動く物に、次に当たれるまで / 次の音まで
	uint32_t m_checkBody = 0;
	float m_checkHeight = 0.0f;
	bool m_air = false, m_layer = false, m_overlay = false, m_hideHud = false, m_onlyPossible = true, m_dimmed = false, m_autoTool = false, m_searching = false, m_warned = false;
	int m_toolBack = -1;                                  // 道具を自動で選ぶ前の番号
	std::string m_query;
	float m_erase = 0.0f;
	craft::ItemId m_lastItem = 0;
	Seen m_seen;
	craft::Gifts m_gifts;
	bool m_station = false;                               // 台の上で作業している
	Place m_stationAt{};
	Vector3 m_stationAhead{0.0f, 0.0f, 1.0f}, m_stageEye, m_stageLook, m_touch;
	float m_touched = 1.0f, m_lid = 0.0f;                 // m_touched: 手を伸ばし始めてから 0..1
	Place m_lidAt{};
	Vector3 m_lidAhead{0.0f, 0.0f, 1.0f};
	std::vector<craft::Stack> m_stationBefore;
	std::map<std::string, std::array<float, 4>> m_places; // 重ねる前の、マスの位置と大きさ
	std::vector<ScriptVoxelProp> m_props;
	float m_seenAge = 1.0f;
	Target m_target;
	std::vector<Place> m_preview;

	std::vector<int> m_drag;
	int m_hover = -1, m_recipe = -1, m_page = 0, m_lastClick = -1;
	float m_sinceClick = 1.0f;
	std::vector<const craft::Recipe*> m_listed;
	std::array<bool, craft::kBag> m_fresh{};
	craft::Slots m_before;
	std::vector<Note> m_notes;
	std::string m_message, m_biome;
	std::deque<std::string> m_biomes;
	float m_messageLeft = 0.0f, m_title = 0.0f, m_biomeWait = 0.0f;
	Place m_openAt{};
	std::map<std::string, std::string> m_shown;
	std::map<std::string, bool> m_visible;
	std::map<std::string, Entity> m_entities;

	std::array<float, 3> m_daySun{3.4f, 3.1f, 2.65f}, m_dayAmbient{0.2f, 0.22f, 0.26f};
	float m_dayFog = 0.0006f, m_dayFogStart = 60.0f, m_fov = 0.0f, m_windBase = 0.5f, m_warmth = 0.3f;

	std::mt19937 m_random{std::random_device{}()};
	std::uniform_real_distribution<float> m_chance{0.0f, 1.0f};
	int m_step = 0, m_right = 0, m_wrong = 0;
	float m_checkTime = 0.0f;
	Place m_checkAt{};
};
REGISTER_SCRIPT("VoxelSurvival", VoxelSurvival)
