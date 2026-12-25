#include "LanternGarden.h"

#include "Scene/Component/transformComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/LightComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr const char* kSaveSlot = "garden";
constexpr uint64_t kGateBlocker = 1;
constexpr float kReach = 1.3f;       // 灯籠に火が移る距離
constexpr float kCatch = 0.8f;       // 捕まる距離
constexpr float kFeel = 1.7f;        // 背中を向けていても気づく距離
constexpr int kStages = 5;

// Scene をまたいで残す値。Script は Scene と一緒に作り直される。
bool s_startNow = false;    // 次の Scene ではタイトルを出さずに始める
bool s_piloted = false;     // Autopilot.scene から始めた

std::string StagePath(int number){
	return number == 1 ? "Asset/Scene/Main.scene" : "Asset/Scene/Stage" + std::to_string(number) + ".scene";
}

float Distance(const Vector3& a, const Vector3& b){ return std::hypot(a.x - b.x, a.z - b.z); }

// 庭の外が大きく映らないよう、端では追わない。
Vector3 CameraFocus(const Vector3& player){
	return Vector3(std::clamp(player.x, -6.0f, 6.0f), 0.0f, std::clamp(player.z, -4.5f, 4.5f));
}

std::string Seconds(float seconds){
	char text[32];
	std::snprintf(text, sizeof(text), "%.1f", seconds);
	return text;
}

} // namespace

Entity LanternGarden::Find(const std::string& name) const {
	const Entity entity = FindEntity(name.c_str());
	if(!entity) Log("missing entity: " + name);
	return entity;
}

TransformComponent* LanternGarden::Transform(Entity entity) const {
	return GetComponent<TransformComponent>(entity);
}

void LanternGarden::OnStart(){
	const auto place = [this](Entity entity){
		const TransformComponent* transform = Transform(entity);
		return transform ? transform->position : Vector3(0.0f, 0.0f, 0.0f);
	};
	m_player = Find("Player");
	m_gate = Find("Gate");
	m_camera = Find("Camera");
	m_playerHome = place(m_player);
	m_gateHome = place(m_gate);
	m_cameraOffset = place(m_camera) - CameraFocus(m_playerHome);
	m_guards.clear();
	m_lanterns.clear();
	// 数は Scene で決まる。番号が途切れた所まで。
	for(int i = 0; const Entity entity = FindEntity(("Guard " + std::to_string(i)).c_str()); ++i){
		Guard guard;
		guard.entity = entity;
		guard.lamp = Find("Guard Lamp " + std::to_string(i));
		guard.home = place(entity);
		m_guards.push_back(guard);
	}
	const size_t points = m_guards.empty() ? 0 : patrol.size() / m_guards.size();
	for(size_t i = 0; i < m_guards.size(); ++i) m_guards[i].route.assign(patrol.begin() + i * points, patrol.begin() + (i + 1) * points);
	for(int i = 0; const Entity entity = FindEntity(("Lantern " + std::to_string(i)).c_str()); ++i){
		Lantern lantern;
		lantern.entity = entity;
		lantern.light = Find("Lantern Light " + std::to_string(i));
		lantern.position = place(lantern.entity);
		m_lanterns.push_back(lantern);
		SetLit(m_lanterns.back(), false);
	}
	LoadRecord();
	m_selected = stage;
	m_startNow = s_startNow;
	s_startNow = false;
	// 検証の続き: メニューの操作は最初の庭で済んでいる。
	if(m_startNow) m_pilotStep = 1000;
	else s_piloted = autopilot;
	if(stage == 1 && !m_startNow && !Piloted()) m_selected = m_unlocked; // 起動した時は、続きの庭から
	AudioPlay("BGM");
	Log("start stage=" + std::to_string(stage) + " autopilot=" + std::to_string(Piloted()) + " guards=" + std::to_string(m_guards.size()) + " lanterns=" + std::to_string(m_lanterns.size()));
	GameMenu::OnStart();
	for(Guard& guard : m_guards){
		guard.forward = Vector3(0.0f, 0.0f, 1.0f);
		AimLamp(guard);
	}
}

void LanternGarden::OnUpdate(float dt){
	// 当たり判定は最初の Fixed Step の後にそろう。できるまで毎 Frame 試す。
	if(!m_navReady){
		if(const auto* navigation = GetModuleTable<ScriptNavigationAPI>()){
			ScriptNavBuildDesc desc;
			desc.SetBounds(-14.0f, -1.0f, -10.0f, 14.0f, 3.0f, 10.0f);
			desc.cellSize = 0.25f;
			desc.agentRadius = 0.35f;
			const uint32_t cells = navigation->build(&desc);
			m_navReady = cells > 0;
			if(m_navReady){
				Log("navigation cells=" + std::to_string(cells));
				SetGate(false);
			}
		}
	}
	if(m_startNow && m_navReady){
		m_startNow = false;
		StartGame();
	}
	if(Piloted()) Autopilot(Game().UnscaledDeltaTime());     // ポーズ中も進める
	GameMenu::OnUpdate(dt);
}

void LanternGarden::OnGameStart(){
	m_time = 0.0f;
	m_safe = 1.5f;
	m_lives = Piloted() ? 30 : lives;
	m_lit = 0;
	for(Lantern& lantern : m_lanterns) SetLit(lantern, false);
	SetGate(false);
	if(TransformComponent* player = Transform(m_player)) player->position = m_playerHome;
	for(Guard& guard : m_guards){
		if(TransformComponent* transform = Transform(guard.entity)) transform->position = guard.home;
		guard.agent = NavAgent{};
		guard.next = 0;
		guard.alert = 0.0f;
		guard.forward = Vector3(0.0f, 0.0f, 1.0f);
	}
	m_pilot = NavAgent{};
	m_hud.clear();
}

void LanternGarden::OnGameUpdate(float dt){
	TransformComponent* player = Transform(m_player);
	if(!player || !m_navReady) return;
	m_time += dt;
	m_safe -= dt;
	MovePlayer(dt);

	for(size_t i = 0; i < m_lanterns.size(); ++i){
		Lantern& lantern = m_lanterns[i];
		if(lantern.lit || Distance(lantern.position, player->position) > kReach) continue;
		SetLit(lantern, true);
		++m_lit;
		AudioPlay("Light Sound");
		Log("lit " + std::to_string(i) + " total=" + std::to_string(m_lit));
		if(m_lit == gateLanterns){
			SetGate(true);
			AudioPlay("Gate Sound");
		}
	}
	if(m_lit == static_cast<int>(m_lanterns.size())){
		Win();
		return;
	}

	m_alert = false;
	bool caught = false;
	for(Guard& guard : m_guards){
		MoveGuard(guard, dt);
		m_alert = m_alert || guard.alert > 0.0f;
		const TransformComponent* transform = Transform(guard.entity);
		if(transform && m_safe <= 0.0f && Distance(transform->position, player->position) < kCatch) caught = true;
	}
	if(caught){
		--m_lives;
		m_safe = 2.0f;
		AudioPlay("Caught Sound");
		Game().Rumble(0.6f, 0.3f, 0.3f);
		Log("caught lives=" + std::to_string(m_lives));
		player->position = m_playerHome;
		m_pilot = NavAgent{};
		for(Guard& guard : m_guards) guard.alert = 0.0f;
		if(m_lives <= 0){
			FinishGame(false, Text("result.lanterns", { std::to_string(m_lit), std::to_string(m_lanterns.size()) }));
			return;
		}
	}
	// カメラは遅れて付いていく。
	if(TransformComponent* camera = Transform(m_camera)){
		const float follow = 1.0f - std::exp(-4.0f * dt);
		const Vector3 focus = CameraFocus(player->position);
		camera->position.x += (focus.x + m_cameraOffset.x - camera->position.x) * follow;
		camera->position.z += (focus.z + m_cameraOffset.z - camera->position.z) * follow;
	}
	UpdateHud();
}

void LanternGarden::MovePlayer(float dt){
	const auto* navigation = GetModuleTable<ScriptNavigationAPI>();
	TransformComponent* player = Transform(m_player);
	if(!navigation) return;
	Vector3& position = player->position;
	Vector2 stick = ReadVector2("Garden/Move");
	m_sneaking = IsHeld("Garden/Sneak");
	const float speed = m_sneaking ? sneakSpeed : walkSpeed;
	if(Piloted()){
		const Lantern* target = nullptr;
		for(size_t i = 0; i < m_lanterns.size(); ++i){
			if(m_lanterns[i].lit || (static_cast<int>(i) >= gateLanterns && m_lit < gateLanterns)) continue;
			if(!target || Distance(m_lanterns[i].position, position) < Distance(target->position, position)) target = &m_lanterns[i];
		}
		if(target){
			m_pilot.SetTarget(target->position.x, 0.0f, target->position.z);
			const NavAgent::Move move = m_pilot.Update(navigation, position.x, position.y, position.z, walkSpeed, dt);
			stick = Vector2(move.x / walkSpeed, move.z / walkSpeed);
		}
	}
	const float length = std::hypot(stick.x, stick.y);
	if(length < 0.05f) return;
	const float step = speed * dt / (std::max)(1.0f, length);
	// 歩ける所だけを進む。ぶつかったら壁に沿って滑る。
	const float from[3] = { position.x, position.y, position.z };
	const float tries[3][2] = { { stick.x, stick.y }, { stick.x, 0.0f }, { 0.0f, stick.y } };
	for(const auto& direction : tries){
		const float to[3] = { from[0] + direction[0] * step, from[1], from[2] + direction[1] * step };
		float hit[3];
		if((direction[0] == 0.0f && direction[1] == 0.0f) || !navigation->walkStraight(from, to, hit)) continue;
		position.x = to[0];
		position.z = to[2];
		return;
	}
}

void LanternGarden::MoveGuard(Guard& guard, float dt){
	const auto* navigation = GetModuleTable<ScriptNavigationAPI>();
	TransformComponent* transform = Transform(guard.entity);
	const TransformComponent* player = Transform(m_player);
	if(!navigation || !transform) return;
	Vector3& position = transform->position;

	const float eye[3] = { position.x, position.y, position.z };
	const float seen[3] = { player->position.x, player->position.y, player->position.z };
	float hit[3];
	// 前の扇形 (ランプの光) と、すぐ近くだけに気づく。追っている間は向きを問わない。
	const float distance = Distance(position, player->position);
	const float quiet = m_sneaking && guard.alert <= 0.0f ? 0.5f : 1.0f;
	const float ahead = (player->position.x - position.x) * guard.forward.x + (player->position.z - position.z) * guard.forward.z;
	const bool inView = guard.alert > 0.0f || distance < kFeel * quiet || ahead > distance * std::cos(viewAngle * 0.0174533f);
	if(m_safe <= 0.0f && inView && distance < sight * quiet && navigation->walkStraight(eye, seen, hit)){
		if(guard.alert <= 0.0f) AudioPlay("Alert Sound");
		guard.alert = 2.5f;
	}
	guard.alert = (std::max)(0.0f, guard.alert - dt);

	const bool chasing = guard.alert > 0.0f;
	if(chasing) guard.agent.SetTarget(player->position.x, player->position.y, player->position.z);
	else if(!guard.route.empty()){
		const Vector3& point = guard.route[guard.next];
		guard.agent.SetTarget(point.x, point.y, point.z);
	}
	const NavAgent::Move move = guard.agent.Update(navigation, position.x, position.y, position.z, chasing ? chaseSpeed : patrolSpeed, dt);
	position.x += move.x * dt;
	position.z += move.z * dt;
	const float moving = std::hypot(move.x, move.z);
	if(moving > 0.2f){
		const float follow = 1.0f - std::exp(-6.0f * dt);
		Vector3 forward(guard.forward.x + (move.x / moving - guard.forward.x) * follow, 0.0f, guard.forward.z + (move.z / moving - guard.forward.z) * follow);
		const float length = std::hypot(forward.x, forward.z);
		// 真後ろへ向き直る途中で長さが 0 に近づいたら、その場で向ける。
		guard.forward = length > 0.05f ? Vector3(forward.x / length, 0.0f, forward.z / length) : Vector3(move.x / moving, 0.0f, move.z / moving);
	}
	AimLamp(guard);
	if(move.arrived && !chasing && !guard.route.empty()) guard.next = (guard.next + 1) % guard.route.size();
}

// 見回りのランプ。光の届く所が、見つかる所。
void LanternGarden::AimLamp(const Guard& guard){
	const TransformComponent* body = Transform(guard.entity);
	TransformComponent* lamp = Transform(guard.lamp);
	if(!body || !lamp) return;
	lamp->position = Vector3(body->position.x + guard.forward.x * 0.35f, 1.25f, body->position.z + guard.forward.z * 0.35f);
	lamp->SetRotationEuler(Vector3(0.22f, std::atan2(guard.forward.x, guard.forward.z), 0.0f));
	if(auto* light = GetComponent<LightComponent>(guard.lamp)){
		const bool alert = guard.alert > 0.0f;
		light->light.Diffuse = DirectX::XMFLOAT4(alert ? 9.0f : 5.0f, alert ? 1.2f : 3.9f, alert ? 0.6f : 2.2f, 1.0f);
		light->dirty = true;
	}
}

void LanternGarden::SetLit(Lantern& lantern, bool lit){
	lantern.lit = lit;
	if(auto* material = GetComponent<MaterialComponent>(lantern.entity)) material->Material.EmissiveIntensity = lit ? 5.0f : 0.15f;
	if(auto* light = GetComponent<LightComponent>(lantern.light)){
		light->light.Enable = lit ? 1 : 0;
		light->dirty = true;
	}
}

void LanternGarden::SetGate(bool open){
	if(TransformComponent* gate = Transform(m_gate)) gate->position.y = m_gateHome.y - (open ? 3.0f : 0.0f);
	const auto* navigation = GetModuleTable<ScriptNavigationAPI>();
	if(!navigation) return;
	const float center[3] = { m_gateHome.x, 0.0f, m_gateHome.z };
	if(open) navigation->removeBlocker(kGateBlocker);
	else navigation->setBlocker(kGateBlocker, center, 1.6f, 2.0f);
	if(open) Log("gate open");
}

void LanternGarden::UpdateHud(){
	const std::string sneak = Game().ControlText("Garden/Sneak");
	const std::string left = Text("hud.lanterns", { std::to_string(m_lit), std::to_string(m_lanterns.size()) });
	const std::string right = Text("hud.time", { Seconds(m_time), std::to_string(m_lives) });
	const char* hint = m_alert ? "hud.alert" : m_lit < gateLanterns ? "hud.goal" : "hud.gate";
	const std::string all = left + right + Text(hint, { sneak });
	if(all == m_hud) return;
	m_hud = all;
	UISetText("HUD Lanterns", left.c_str());
	UISetText("HUD Time", right.c_str());
	UISetText("HUD Hint", Text(hint, { sneak }).c_str());
}

bool LanternGarden::Piloted() const { return autopilot || s_piloted; }

bool LanternGarden::HasNextStage() const { return stage < kStages; }

bool LanternGarden::GoToStage(int number){
	s_startNow = true;
	if(OpenScene(StagePath(number))) return true;
	s_startNow = false;
	return false;
}

void LanternGarden::OnNextStage(){ GoToStage(stage + 1); }

void LanternGarden::OnPlayPressed(){
	if(m_selected == stage) StartGame();
	else GoToStage(m_selected);
}

// 言語が変わってもよいよう、毎 Frame 作って、変わった時だけ書く。
void LanternGarden::OnMenuUpdate(float){
	if(UIWasClicked("Title Stage")){
		AudioPlay("UI Sound");
		m_selected = m_selected % m_unlocked + 1;
	}
	const std::string name = Text("title.stage", { std::to_string(m_selected), std::to_string(kStages), Text(("stage." + std::to_string(m_selected)).c_str()) });
	const float best = m_best[m_selected - 1];
	const std::string record = best > 0.0f ? Text("title.best", { Seconds(best) }) : "";
	if(name + record == m_titleText) return;
	m_titleText = name + record;
	UISetText("Title Stage Label", name.c_str());
	UISetText("Title Best", record.c_str());
}

void LanternGarden::Win(){
	float& best = m_best[stage - 1];
	const bool record = best <= 0.0f || m_time < best;
	if(record) best = m_time;
	++m_clears;
	m_unlocked = (std::max)(m_unlocked, (std::min)(stage + 1, kStages));
	YAML::Node save;
	save["Version"] = 2;
	save["Clears"] = m_clears;
	save["Unlocked"] = m_unlocked;
	for(const float time : m_best) save["BestTimes"].push_back(time);
	const bool saved = Game().Save(kSaveSlot, YAML::Dump(save));
	Game().SetStat("CLEARS", m_clears);
	Game().UnlockAchievement("FIRST_LIGHT");
	if(m_lives == lives) Game().UnlockAchievement("UNSEEN");
	if(stage == kStages) Game().UnlockAchievement("ALL_GARDENS");
	AudioPlay("Win Sound");
	Log("won time=" + Seconds(m_time) + " saved=" + (saved ? "1" : "0") + " achievement=" + (Game().IsAchievementUnlocked("FIRST_LIGHT") ? "1" : "0") +
		" stage=" + std::to_string(stage) + " unlocked=" + std::to_string(m_unlocked));
	FinishGame(true, Text(record ? "result.record" : "result.time", { Seconds(m_time), Seconds(best) }));
	m_pilotTime = 0.0f;
}

void LanternGarden::LoadRecord(){
	m_best.assign(kStages, 0.0f);
	m_clears = 0;
	m_unlocked = 1;
	if(const auto text = Game().Load(kSaveSlot)){
		try {
			const YAML::Node save = YAML::Load(*text);
			m_clears = save["Clears"].as<int>(0);
			if(save["Version"].as<int>(1) < 2){ // 庭が 1 つだった頃のセーブ
				m_best[0] = save["Best"].as<float>(0.0f);
				m_unlocked = m_clears > 0 ? 2 : 1;
			} else {
				m_unlocked = save["Unlocked"].as<int>(1);
				for(size_t i = 0; i < m_best.size() && i < save["BestTimes"].size(); ++i) m_best[i] = save["BestTimes"][i].as<float>(0.0f);
			}
		} catch(const std::exception& exception){
			Log(std::string("the save data is broken: ") + exception.what());
		}
	}
	m_unlocked = std::clamp(m_unlocked, 1, kStages);
	Log("record best=" + Seconds(m_best[stage - 1]) + " clears=" + std::to_string(m_clears) + " unlocked=" + std::to_string(m_unlocked));
}

// 検証用: 人と同じ UI を押して、設定 → 開始 → ポーズ → クリア → 次の庭 … と最後の庭まで進む。
void LanternGarden::Autopilot(float dt){
	m_pilotTime += dt;
	if(CurrentScreen() == Screen::Result && m_pilotTime >= 1.0f && m_pilotTime - dt < 1.0f){
		if(m_lit < static_cast<int>(m_lanterns.size())) Log("autopilot lost");
		else if(!HasNextStage()) Log("every garden is lit");
		else if(!UIClick("Result Next")) Log("cannot press Result Next");
	}
	if(m_pilotStep >= 1000) return;
	struct Step { float time; const char* widget; };
	static const Step steps[] = { { 0.5f, "Title Settings" }, { 1.0f, "Settings Language" }, { 1.5f, "Settings Language" },
		{ 2.0f, "Settings Back" }, { 2.5f, "Title Play" }, { 5.5f, "Pause Resume" } };
	if(m_pilotStep < static_cast<int>(std::size(steps)) && m_pilotTime >= steps[m_pilotStep].time){
		const char* widget = steps[m_pilotStep++].widget;
		if(!UIClick(widget)) Log(std::string("cannot press ") + widget);
		if(m_pilotStep == static_cast<int>(std::size(steps))) m_pilotStep = 1000;
	}
	if(m_pilotTime >= 4.5f && m_pilotTime - dt < 4.5f && CurrentScreen() == Screen::Playing) Show(Screen::Paused);
}
