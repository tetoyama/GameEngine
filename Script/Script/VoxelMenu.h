#pragma once

// ブロックの世界の入口。セーブした世界の一覧から選ぶか、シード値を打って新しい世界を作る。雛形「Voxel World」の "Menu" に付けてある。
//
//   ・1 つの世界 = 1 つのセーブ (world-1, world-2 ...)。種、変えたブロック、居場所と向き、飛んでいるか、選んだブロックと形、遊んだ時間が入る。
//   ・ポーズした時、一覧へ戻る時、ブロックを変えて手が止まった時、歩いているだけでも 30 秒ごとに保存する。
//   ・playerName の Entity の ThirdPersonCharacter と VoxelBuilder を使う。
//
// 画面は名前で探す (配置は Tools/TemplateScenes/voxel_scene.cpp)。GameMenu の物のほかに:
//   Title UI    : World 1 〜 (Button) / World 1 Name 〜 / World 1 Detail 〜 (Text) / World 1 Delete 〜 (Button)、
//                 Worlds Previous / Worlds Next / Title New (Button)、Worlds Message (Text)
//   New World UI: New World Seed (Text) / New World Random / New World Create / New World Back (Button)

#include "GameMenu.h"
#include "ScriptRegistry.h"

#include "Backends/myVector3.h"

#include <chrono>
#include <functional>
#include <optional>

class ThirdPersonCharacter;
class VoxelBuilder;
class VoxelSurvival;

class VoxelMenu : public GameMenu {

	const char* GetScriptName() const override { return "VoxelMenu"; }

	BEGIN_SCRIPT_REFLECT(VoxelMenu)
		SCRIPT_REFLECT_FIELD(std::string, playerName, "Player")
		SCRIPT_REFLECT_FIELD(float, seaLevel, 112.0f, ScriptTooltip("terrain.seaLevel of the rules. New worlds are placed so that the sea is at height 0"))
		SCRIPT_REFLECT_FIELD(std::string, check, "", ScriptHeader("Check"), ScriptTooltip("survival, evening, night, bag ...: opens a sample world for the check of VoxelSurvival. worlds: creates, saves and reopens worlds by itself. list, new: only shows that screen with sample worlds"))

public:
	VoxelMenu(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnGameStart() override {}
	void OnGameUpdate(float dt) override;
	void OnMenuUpdate(float dt) override;
	bool LocksCursor() const override { return check.empty(); }
	bool PausesOnKey() const override;         // 持ち物の画面が開いている間は、Esc はそれを閉じる
	const char* LogName() const override { return "voxel-worlds"; }

private:
	struct World {
		std::string slot, name, block;
		int32_t seed = 1;
		int shape = 0;
		Vector3 origin, position;
		float yaw = 0.0f, pitch = 0.0f, played = 0.0f;
		bool flying = false;
		bool survival = false;             // false = クリエイティブ。前の版で作った世界も
		std::string state;                 // VoxelSurvival::State (YAML)
		int64_t modified = 0;
	};

	void ListWorlds();
	void ShowWorlds();
	void ShowNew(bool show);
	void Type(float dt);
	void ShowSeed();
	std::string RandomSeed() const;
	// 重い仕事の前に「作っています」を 1 度見せる。
	void Later(const char* message, std::function<void()> work);
	void Message(const char* key);

	bool Create(const std::string& name);
	bool Open(const World& world);             // 世界を開いて、その場に立たせる。まだ遊び始めない
	void Remove(int row);
	void Save();
	void UpdateHelp();
	void Check(float dt);

	ThirdPersonCharacter* Player() const;
	VoxelBuilder* Builder() const;
	VoxelSurvival* Survival() const;

	std::vector<World> m_worlds;               // 新しい順
	std::optional<World> m_open;               // 今開いている世界
	int m_page = 0, m_removing = -1;           // m_removing: もう 1 度押すと消える行
	bool m_new = false, m_newSurvival = true;
	std::string m_seed, m_help;
	float m_erase = 0.0f, m_unsaved = -1.0f, m_sinceSave = 0.0f;
	uint32_t m_edits = 0;
	Screen m_last = Screen::Loading;

	std::function<void()> m_work;
	int m_workIn = 0;

	int m_step = 0, m_right = 0, m_wrong = 0;
	float m_checkTime = 0.0f;
	Vector3 m_checkBlock;
	float m_checkHeight = 0.0f;
	std::chrono::steady_clock::time_point m_lastUpdate;
};
REGISTER_SCRIPT("VoxelMenu", VoxelMenu)
