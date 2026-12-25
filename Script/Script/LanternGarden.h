#pragma once

// サンプル「Lantern Garden」: 夜の庭で、見回りを避けながら灯籠をすべてともす。庭 (ステージ) は 1 つの Scene で、裏で読み込んでから移る。
// メニューは GameMenu、敵は経路探索 (NavAgent)、記録はセーブと実績の API を使う。

#include "GameMenu.h"
#include "ScriptRegistry.h"
#include "Navigation/NavigationScriptAPI.h"

#include <string>
#include <vector>

class LanternGarden : public GameMenu {

	const char* GetScriptName() const override { return "LanternGarden"; }

	BEGIN_SCRIPT_REFLECT(LanternGarden)
		SCRIPT_REFLECT_FIELD(float, walkSpeed, 4.6f, ScriptHeader("Player"), ScriptRange(1.0f, 10.0f), ScriptTooltip("m/s"))
		SCRIPT_REFLECT_FIELD(float, sneakSpeed, 2.4f, ScriptRange(0.5f, 10.0f), ScriptTooltip("Speed while sneaking; guards notice you from half as far"))
		SCRIPT_REFLECT_FIELD(int, lives, 3, ScriptRange(1.0f, 9.0f))
		SCRIPT_REFLECT_FIELD(float, patrolSpeed, 2.0f, ScriptHeader("Guards"), ScriptRange(0.5f, 10.0f))
		SCRIPT_REFLECT_FIELD(float, chaseSpeed, 3.7f, ScriptRange(0.5f, 10.0f))
		SCRIPT_REFLECT_FIELD(float, sight, 5.5f, ScriptRange(1.0f, 20.0f), ScriptTooltip("How far a guard sees (m)"))
		SCRIPT_REFLECT_FIELD(float, viewAngle, 48.0f, ScriptRange(10.0f, 180.0f), ScriptTooltip("Half of the view cone (degrees). The guard's lamp shows it"))
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, patrol, {}, ScriptTooltip("Patrol points, split evenly between the guards"))
		SCRIPT_REFLECT_FIELD(int, stage, 1, ScriptHeader("Rules"), ScriptRange(1.0f, 5.0f))
		SCRIPT_REFLECT_FIELD(int, gateLanterns, 6, ScriptTooltip("Lit lanterns needed to open the gate"))
		SCRIPT_REFLECT_FIELD(bool, autopilot, false, ScriptTooltip("Plays by itself (used by the automatic check)"))

public:
	LanternGarden(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnGameStart() override;
	void OnGameUpdate(float dt) override;
	void OnMenuUpdate(float dt) override;
	void OnPlayPressed() override;
	const char* LogName() const override { return "garden"; }
	bool HasNextStage() const override;
	void OnNextStage() override;

private:
	struct Guard {
		Entity entity{}, lamp{};
		Vector3 home, forward;
		NavAgent agent;
		std::vector<Vector3> route;
		size_t next = 0;
		float alert = 0.0f;   // 見失ってから探し続ける残り時間
	};
	struct Lantern {
		Entity entity{}, light{};
		Vector3 position;
		bool lit = false;
	};

	Entity Find(const std::string& name) const;
	class TransformComponent* Transform(Entity entity) const;
	void MovePlayer(float dt);
	void MoveGuard(Guard& guard, float dt);
	void AimLamp(const Guard& guard);
	bool GoToStage(int number);
	bool Piloted() const;
	void SetLit(Lantern& lantern, bool lit);
	void SetGate(bool open);
	void UpdateHud();
	void Win();
	void LoadRecord();
	void Autopilot(float dt);

	Entity m_player{}, m_gate{}, m_camera{};
	Vector3 m_playerHome, m_gateHome, m_cameraOffset;
	std::vector<Guard> m_guards;
	std::vector<Lantern> m_lanterns;
	NavAgent m_pilot;
	std::vector<float> m_best;     // 庭ごとの最速 (秒)。0 は未クリア
	float m_time = 0.0f, m_safe = 0.0f, m_pilotTime = 0.0f;
	int m_lives = 0, m_lit = 0, m_clears = 0, m_unlocked = 1, m_selected = 1, m_pilotStep = 0;
	bool m_navReady = false, m_alert = false, m_sneaking = false, m_startNow = false;
	std::string m_hud, m_titleText;
};
REGISTER_SCRIPT("LanternGarden", LanternGarden)
