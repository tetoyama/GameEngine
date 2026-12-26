#include "VoxelMenu.h"

#include "ThirdPersonCharacter.h"
#include "VoxelBuilder.h"
#include "VoxelSurvival.h"

#include "Scene/Component/scriptComponent.h"
#include "Scene/System/Voxel/VoxelScriptAPI.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iterator>
#include <random>

namespace {
constexpr int kRows = 5;
constexpr size_t kLongest = 24;                // シード値の文字数
constexpr float kAutosave = 30.0f, kSettle = 2.0f;
constexpr const char* kMark = "VXWORLD\n";
constexpr const char* kEnd = "\n...\n";       // YAML の終わり。この後ろは VoxelAPI::Save のデータ

template<typename T>
T* ScriptOf(const ScriptComponent* component, const char* name){
	if(!component) return nullptr;
	const auto found = component->scripts.find(name);
	return found == component->scripts.end() ? nullptr : static_cast<T*>(found->second);
}

YAML::Node Write(const Vector3& v){ YAML::Node node; node.push_back(v.x); node.push_back(v.y); node.push_back(v.z); return node; }
Vector3 ReadVector(const YAML::Node& node){ return Vector3(node[0].as<float>(), node[1].as<float>(), node[2].as<float>()); }
}

ThirdPersonCharacter* VoxelMenu::Player() const { return ScriptOf<ThirdPersonCharacter>(GetComponent<ScriptComponent>(FindEntity(playerName.c_str())), "ThirdPersonCharacter"); }
VoxelBuilder* VoxelMenu::Builder() const { return ScriptOf<VoxelBuilder>(GetComponent<ScriptComponent>(FindEntity(playerName.c_str())), "VoxelBuilder"); }
VoxelSurvival* VoxelMenu::Survival() const { return ScriptOf<VoxelSurvival>(GetComponent<ScriptComponent>(FindEntity(playerName.c_str())), "VoxelSurvival"); }
bool VoxelMenu::PausesOnKey() const { const VoxelSurvival* survival = Survival(); return !survival || !survival->ScreenOpen(); }

// ---------------------------------------------------------------- 画面

void VoxelMenu::OnStart(){
	GameMenu::OnStart();
	const auto click = [this](const std::string& widget, std::function<void()> action){
		SubscribeUI(widget.c_str(), ScriptUIEventKind::Click, [this, action](const ScriptUIEvent&){
			if(m_work) return;                 // 作っている間は押せない
			AudioPlay("UI Sound");
			action();
		});
	};
	for(int row = 0; row < kRows; ++row){
		const std::string name = "World " + std::to_string(row + 1);
		click(name, [this, row]{
			const size_t at = static_cast<size_t>(m_page * kRows + row);
			if(at >= m_worlds.size()) return;
			if(m_open && m_open->slot == m_worlds[at].slot){ StartGame(); return; }      // 後ろに見えている世界
			Later("@worlds.opening", [this, world = m_worlds[at]]{ if(Open(world)) StartGame(); else Message("@worlds.broken"); });
		});
		click(name + " Delete", [this, row]{ Remove(row); });
	}
	click("Worlds Previous", [this]{ --m_page; ShowWorlds(); });
	click("Worlds Next", [this]{ ++m_page; ShowWorlds(); });
	click("Title New", [this]{ ShowNew(true); });
	click("New World Random", [this]{ m_seed = RandomSeed(); ShowSeed(); });
	click("New World Mode", [this]{ m_newSurvival = !m_newSurvival; ShowSeed(); });
	click("New World Back", [this]{ ShowNew(false); });
	click("New World Create", [this]{
		Later("@worlds.making", [this]{
			if(Create(m_seed.empty() ? RandomSeed() : m_seed)){ ShowNew(false); StartGame(); }
			else Message("@worlds.broken");
		});
	});
	SubscribeUI("", ScriptUIEventKind::Cancel, [this](const ScriptUIEvent&){ if(m_new && !m_work) ShowNew(false); });

	ShowNew(false);
	ListWorlds();
	// 最後に遊んだ世界を後ろに見せておく。無ければシーンの世界のまま。
	if(!m_worlds.empty()) Open(m_worlds.front());
	ShowWorlds();
}

void VoxelMenu::OnUpdate(float dt){
	GameMenu::OnUpdate(dt);
	if(const Screen screen = CurrentScreen(); screen != m_last){
		if(m_last == Screen::Playing) Save();
		m_help.clear();                            // 割り当てを変えたかもしれない
		if(screen == Screen::Title){ ShowNew(false); ListWorlds(); ShowWorlds(); }
		m_last = screen;
	}
	const bool still = CurrentScreen() != Screen::Playing;                 // 一覧の間は、後ろで立っている
	if(ThirdPersonCharacter* player = Player()) player->Hold(still || !PausesOnKey());
	const VoxelSurvival* mode = Survival();
	if(VoxelBuilder* builder = Builder()) builder->Hold(still || (mode && mode->Survives()));
	if(VoxelSurvival* survival = Survival()) survival->Pause(still);
	if(m_work && --m_workIn <= 0) std::exchange(m_work, nullptr)();
	if(!check.empty()) Check(Game().UnscaledDeltaTime());
}

void VoxelMenu::OnMenuUpdate(float dt){
	if(LocksCursor() && Game().IsCursorLocked()) Game().SetCursorLocked(false);     // キャラクターは、始まりにカーソルを隠す
	if(m_new && !m_work) Type(dt);
}

void VoxelMenu::Later(const char* message, std::function<void()> work){
	Message(message);
	m_work = std::move(work);
	m_workIn = 3;
}

void VoxelMenu::Message(const char* key){
	UISetText("Worlds Message", key);
	UISetText("New World Message", key);
}

void VoxelMenu::ListWorlds(){
	m_worlds.clear();
	const ScriptGameAPI* table = Game().Table();
	if(!table) return;
	char slot[80];
	int64_t modified = 0;
	uint64_t size = 0;
	for(uint32_t i = 0; table->saveSlotAt(i, slot, sizeof(slot), &modified, &size); ++i){
		if(std::string_view(slot).rfind("world-", 0) != 0) continue;
		const auto data = Game().Load(slot);
		const size_t end = data ? data->find(kEnd) : std::string::npos;
		if(end == std::string::npos || !data->starts_with(kMark)){ Log(std::string("not a world: ") + slot); continue; }
		try {
			const std::string text = data->substr(std::string_view(kMark).size(), end - std::string_view(kMark).size());
			const YAML::Node node = YAML::Load(text);
			World world;
			world.slot = slot;
			world.modified = modified;
			world.name = node["Name"].as<std::string>();
			world.seed = node["Seed"].as<int32_t>();
			world.origin = ReadVector(node["Origin"]);
			world.position = ReadVector(node["Position"]);
			world.yaw = node["Yaw"].as<float>(0.0f);
			world.pitch = node["Pitch"].as<float>(0.0f);
			world.flying = node["Flying"].as<bool>(false);
			world.block = node["Block"].as<std::string>("");
			world.shape = node["Shape"].as<int>(0);
			world.played = node["Played"].as<float>(0.0f);
			world.survival = node["Survival"].as<bool>(false);
			if(node["State"]) world.state = YAML::Dump(node["State"]);
			m_worlds.push_back(std::move(world));
		}
		catch(const std::exception& error){ Log(std::string("cannot read ") + slot + ": " + error.what()); }
	}
}

void VoxelMenu::ShowWorlds(){
	const int count = static_cast<int>(m_worlds.size()), pages = (std::max)((count + kRows - 1) / kRows, 1);
	m_page = std::clamp(m_page, 0, pages - 1);
	m_removing = -1;
	for(int row = 0; row < kRows; ++row){
		const std::string name = "World " + std::to_string(row + 1);
		const int at = m_page * kRows + row;
		UISetVisible(name.c_str(), at < count);
		UISetVisible((name + " Delete").c_str(), at < count);
		if(at >= count) continue;
		const World& world = m_worlds[static_cast<size_t>(at)];
		char date[32] = "";
		const std::time_t time = static_cast<std::time_t>(world.modified);
		std::tm local{};
		if(localtime_s(&local, &time) == 0) std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
		const int minutes = static_cast<int>(world.played / 60.0f);
		UISetText((name + " Name").c_str(), (world.name + "   " + Text(world.survival ? "worlds.survival" : "worlds.creative")).c_str());
		UISetText((name + " Detail").c_str(), Text("worlds.detail", { date, std::to_string(minutes / 60), (minutes % 60 < 10 ? "0" : "") + std::to_string(minutes % 60) }).c_str());
		UISetText((name + " Delete Label").c_str(), "@worlds.delete");
	}
	UISetVisible("Worlds Previous", m_page > 0);
	UISetVisible("Worlds Next", m_page + 1 < pages);
	Message(count ? "" : "@worlds.none");
	if(CurrentScreen() == Screen::Title && !m_new) UISelect(count ? "World 1" : "Title New");
}

void VoxelMenu::Remove(int row){
	const int at = m_page * kRows + row;
	if(at >= static_cast<int>(m_worlds.size())) return;
	if(m_removing != row){                     // 1 度目は、確かめるだけ
		ShowWorlds();
		m_removing = row;
		const std::string name = "World " + std::to_string(row + 1) + " Delete";
		UISetText((name + " Label").c_str(), "@worlds.sure");
		Message("@worlds.sure_message");
		UISelect(name.c_str());
		return;
	}
	const std::string slot = m_worlds[static_cast<size_t>(at)].slot;
	Log(Game().DeleteSave(slot.c_str()) ? "deleted " + slot : "could not delete " + slot);
	if(m_open && m_open->slot == slot) m_open.reset();
	ListWorlds();
	ShowWorlds();
}

// ---------------------------------------------------------------- 新しい世界

void VoxelMenu::ShowNew(bool show){
	m_new = show;
	EnableActionMap("Type", show);
	UISetVisible("New World UI", show);
	UISetVisible("Title UI", !show && CurrentScreen() == Screen::Title);
	if(!show){ if(CurrentScreen() == Screen::Title) ShowWorlds(); return; }
	m_seed.clear();
	Message("");
	ShowSeed();
}

void VoxelMenu::ShowSeed(){
	UISetText("New World Seed", m_seed.empty() ? "@worlds.seed_empty" : (m_seed + "_").c_str());
	UISetText("New World Mode Label", m_newSurvival ? "@worlds.mode_survival" : "@worlds.mode_creative");
	UISelect("New World Create");              // WASD を打っても、選んでいるボタンが動かないように
}

// 文字は Player.inputactions の Map "Type" で読む (A 〜 Z、0 〜 9、-、空白)。
void VoxelMenu::Type(float dt){
	const std::string before = m_seed;
	const auto add = [&](const std::string& action, char c){ if(m_seed.size() < kLongest && WasPressed(("Type/" + action).c_str())) m_seed += c; };
	const bool shift = IsHeld("Type/Shift");
	for(char c = 'a'; c <= 'z'; ++c) add(std::string(1, static_cast<char>(c - 'a' + 'A')), shift ? static_cast<char>(c - 'a' + 'A') : c);
	for(char c = '0'; c <= '9'; ++c) add(std::string("Digit") + c, c);
	add("Minus", '-');
	if(!m_seed.empty()) add("Space", ' ');
	// 押し続けると、続けて消える。
	bool erase = WasPressed("Type/Backspace");
	if(erase) m_erase = 0.4f;
	else if(IsHeld("Type/Backspace") && (m_erase -= dt) <= 0.0f){ erase = true; m_erase = 0.05f; }
	if(erase && !m_seed.empty()) m_seed.pop_back();
	if(m_seed != before) ShowSeed();
}

std::string VoxelMenu::RandomSeed() const {
	std::random_device device;
	return std::to_string(std::uniform_int_distribution<int>(1, 2000000000)(device));
}

bool VoxelMenu::Create(const std::string& name){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	if(!voxel) return false;
	const auto began = std::chrono::steady_clock::now();
	World world;
	world.survival = m_newSurvival && check != "worlds" && Survival();
	world.name = name;
	while(!world.name.empty() && world.name.back() == ' ') world.name.pop_back();
	world.seed = voxel.SeedOf(world.name);
	for(int n = 1; world.slot.empty(); ++n) if(const std::string slot = "world-" + std::to_string(n); !Game().HasSave(slot.c_str())) world.slot = slot;

	// 始める場所を探し、そこが Scene の原点に近くなるように世界を置く。
	world.origin = Vector3(0.0f, -seaLevel, 0.0f);
	if(!voxel.Open(world.seed, world.origin)) return false;
	const auto start = voxel.FindStart(0.0f, 0.0f);
	if(!start) Log("no land near the start of seed " + std::to_string(world.seed));
	const Vector3 feet = start.value_or(Vector3(0.5f, 1.0f, 0.5f));
	const float x = std::floor(feet.x / 16.0f) * 16.0f, z = std::floor(feet.z / 16.0f) * 16.0f;
	world.origin = Vector3(-x, -seaLevel, -z);
	world.position = Vector3(feet.x - x, feet.y + 0.05f, feet.z - z);
	world.flying = !start;
	if(!voxel.Open(world.seed, world.origin)) return false;
	// 眺めの開けた方を向く。
	float lowest = 1.0e9f;
	for(int n = 0; n < 8; ++n){
		const float yaw = static_cast<float>(n) * 0.7853982f;
		float height = 0.0f;
		for(const float far_ : {16.0f, 48.0f, 96.0f}) height = (std::max)(height, voxel.SurfaceHeight(world.position.x + std::sin(yaw) * far_, world.position.z + std::cos(yaw) * far_));
		if(height < lowest){ lowest = height; world.yaw = yaw; }
	}
	world.pitch = 0.2f;
	if(!Open(world)) return false;
	Log("created " + world.slot + " with seed " + std::to_string(world.seed) + " in " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()) + " ms");
	Save();
	return true;
}

// ---------------------------------------------------------------- セーブ

bool VoxelMenu::Open(const World& world){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	m_open.reset();
	if(!voxel.Open(world.seed, world.origin)) return false;
	if(const auto data = Game().Load(world.slot.c_str())){
		const size_t end = data->find(kEnd);
		// 読めない変更の上から保存して、消してしまわないように、開かない。
		if(end == std::string::npos || !voxel.Load(std::string_view(*data).substr(end + std::string_view(kEnd).size()))){ Log("could not load " + world.slot); return false; }
	}
	if(ThirdPersonCharacter* player = Player()) player->SetPose({world.position, world.yaw, world.pitch, world.flying});
	if(VoxelBuilder* builder = Builder()){
		builder->Choose(world.block, world.shape);
		m_edits = builder->Edits();
	}
	if(VoxelSurvival* survival = Survival()){
		YAML::Node state;
		try{ if(!world.state.empty()) state = YAML::Load(world.state); } catch(const std::exception& error){ Log(std::string("cannot read the state: ") + error.what()); }
		survival->Begin(state, world.survival, world.position);
		m_edits += survival->Edits();
	}
	m_open = world;
	m_unsaved = -1.0f;
	m_sinceSave = 0.0f;
	Log("opened " + world.slot);
	return true;
}

void VoxelMenu::Save(){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	const auto current = voxel.Current();
	if(!m_open || !current) return;
	World& world = *m_open;
	world.origin = current->origin;
	if(const ThirdPersonCharacter* player = Player()){
		const ThirdPersonCharacter::Pose pose = player->GetPose();
		world.position = pose.position;
		world.yaw = pose.yaw;
		world.pitch = pose.pitch;
		world.flying = pose.flying;
	}
	if(const VoxelBuilder* builder = Builder()){
		world.block = builder->Block();
		world.shape = builder->Shape();
	}
	YAML::Node node;
	node["Name"] = world.name;
	node["Seed"] = world.seed;
	node["Origin"] = Write(world.origin);
	node["Position"] = Write(world.position);
	node["Yaw"] = world.yaw;
	node["Pitch"] = world.pitch;
	node["Flying"] = world.flying;
	node["Block"] = world.block;
	node["Shape"] = world.shape;
	node["Played"] = world.played;
	node["Survival"] = world.survival;
	if(const VoxelSurvival* survival = Survival()){ const YAML::Node state = survival->State(); world.state = YAML::Dump(state); node["State"] = state; }
	YAML::Emitter out;
	out << node;
	const bool saved = Game().Save(world.slot.c_str(), kMark + std::string(out.c_str()) + kEnd + voxel.Save());
	Log((saved ? "saved " : "could not save ") + world.slot);
	m_unsaved = -1.0f;
	m_sinceSave = 0.0f;
}

void VoxelMenu::OnGameUpdate(float dt){
	UpdateHelp();
	if(!m_open) return;
	m_open->played += dt;
	m_sinceSave += dt;
	const VoxelBuilder* builder = Builder();
	const VoxelSurvival* survival = Survival();
	if(const uint32_t edits = (builder ? builder->Edits() : 0) + (survival ? survival->Edits() : 0); edits != m_edits){
		m_edits = edits;
		m_unsaved = 0.0f;
	}
	else if(m_unsaved >= 0.0f) m_unsaved += dt;
	if(m_unsaved >= kSettle || m_sinceSave >= kAutosave) Save();
}

void VoxelMenu::UpdateHelp(){
	const ScriptGameAPI* table = Game().Table();
	const ThirdPersonCharacter* player = Player();
	const std::string key = std::string(player && player->IsFlying() ? "hud.fly" : Survival() && Survival()->Survives() ? "hud.survival" : "hud.help") + (table && table->usingGamepad() ? "_pad" : "");
	if(key == m_help) return;                      // 割り当ての一覧を作るのは重いので、変わる時だけ
	m_help = key;
	UISetText("Help", ControlsText(key.c_str()).c_str());
}

// ---------------------------------------------------------------- 自動の確認

void VoxelMenu::Check(float dt){
	const auto now = std::chrono::steady_clock::now();
	if(const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastUpdate).count(); m_lastUpdate.time_since_epoch().count() && took > 500) Log("a frame took " + std::to_string(took) + " ms");
	m_lastUpdate = now;
	m_checkTime += (std::min)(dt, 0.1f);       // 世界を作って止まった間は数えない
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	const auto count = [&](bool ok, const char* what){ ++(ok ? m_right : m_wrong); if(!ok) Log(std::string("check: wrong: ") + what); };
	const auto next = [&]{ ++m_step; m_checkTime = 0.0f; };
	ThirdPersonCharacter* player = Player();
	if(!player || m_work || m_checkTime < 0.5f) return;
	if(check != "worlds" && check != "list" && check != "new"){       // 暮らしの確認: 世界を 1 つ作って始めるだけ
		if(m_step == 0){ count(Create("hello"), "a world to live in"); StartGame(); next(); }
		return;
	}
	if(check != "worlds"){                     // 画面の写し用
		if(m_step == 0){
			for(const char* name : {"hello", "20261225", "sky islands"}) Create(name);
			ListWorlds();
			ShowWorlds();
			next();
		}
		else if(m_step == 1 && check == "new"){ ShowNew(true); m_seed = "hello"; ShowSeed(); next(); }
		return;
	}
	switch(m_step){
	case 0:                                    // 1 つ目は、人と同じようにボタンで作る
		if(m_checkTime < 1.0f && !m_new){ UIClick("Title New"); return; }
		count(m_new, "the button opens the seed screen");
		m_seed = "hello";
		ShowSeed();
		count(UIClick("New World Create"), "the button makes a world");
		next();
		break;
	case 1: {                                  // 立っている。ブロックを置いて、その上空に浮かぶ
		if(m_checkTime < 1.5f) return;
		count(m_open && m_open->name == "hello" && CurrentScreen() == Screen::Playing, "a world from a word");
		const auto pose = player->GetPose();
		m_checkHeight = pose.position.y;
		count(std::abs(voxel.SurfaceHeight(pose.position.x, pose.position.z) - pose.position.y) < 0.6f, "the character stands on the ground");
		m_checkBlock = Vector3(pose.position.x + 3.0f, std::floor(pose.position.y) + 12.5f, pose.position.z);
		count(voxel.SetBlock(m_checkBlock, voxel.Find("lamp")), "a lamp in the sky");
		player->SetPose({Vector3(pose.position.x, pose.position.y + 10.0f, pose.position.z), 1.0f, 0.3f, true});
		next();
		break;
	}
	case 2: {
		if(m_checkTime < 1.5f) return;
		const auto pose = player->GetPose();
		count(pose.flying && std::abs(pose.position.y - m_checkHeight - 10.0f) < 0.1f, "the character hovers");
		Show(Screen::Title);
		next();
		break;
	}
	case 3:                                    // 別の世界には、その変更が無い
		count(m_worlds.size() == 1, "one world in the list");
		count(Create("-42") && voxel.Current()->seed == static_cast<uint32_t>(-42), "a world from a number");
		count(voxel.GetBlock(m_checkBlock) != voxel.Find("lamp"), "a new world is untouched");
		StartGame();
		next();
		break;
	case 4:
		if(m_checkTime < 1.0f) return;
		Show(Screen::Title);
		next();
		break;
	case 5: {
		count(m_worlds.size() == 2 && m_worlds[0].name == "-42" && m_worlds[1].name == "hello", "the newest world comes first");
		if(m_worlds.size() == 2) count(Open(m_worlds[1]), "the first world opens again");
		StartGame();
		next();
		break;
	}
	case 6: {
		if(m_checkTime < 1.0f) return;
		const auto pose = player->GetPose();
		count(voxel.GetBlock(m_checkBlock) == voxel.Find("lamp"), "the lamp is back");
		count(pose.flying && std::abs(pose.position.y - m_checkHeight - 10.0f) < 0.1f && std::abs(pose.yaw - 1.0f) < 0.01f, "the place, the view and the flight are back");
		player->SetPose({pose.position, 1.0f, 0.3f, false});
		next();
		break;
	}
	case 7: {                                  // 飛ぶのをやめると、地面まで落ちる
		if(m_checkTime < 2.5f) return;
		const auto pose = player->GetPose();
		count(std::abs(pose.position.y - m_checkHeight) < 0.3f, "without flight the character falls to the ground");
		Show(Screen::Title);
		next();
		break;
	}
	case 8:
		Remove(1);
		count(m_worlds.size() == 2, "one press does not delete a world");
		Remove(1);
		count(m_worlds.size() == 1 && m_worlds[0].name == "hello", "the second press deletes it");
		Log("check: worlds " + std::to_string(m_right) + " right " + std::to_string(m_wrong) + " wrong");
		Open(m_worlds[0]);
		StartGame();
		next();
		break;
	default: break;
	}
}
