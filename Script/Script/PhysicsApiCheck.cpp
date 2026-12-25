#include "PhysicsApiCheck.h"

#include "Scene/sceneManager.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
std::string Text(const Vector3& v){
	char text[96];
	std::snprintf(text, sizeof(text), "(%.2f %.2f %.2f)", v.x, v.y, v.z);
	return text;
}
bool Near(float a, float b, float tolerance = 0.05f){ return std::fabs(a - b) <= tolerance; }
}

void PhysicsApiCheck::Check(const char* what, bool passed, const std::string& detail){
	(passed ? m_passed : m_failed)++;
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug)
		scene->manager->debug->LOG_INFO(std::string("[physics-api] ") + (passed ? "pass " : "FAIL ") + what + " " + detail);
}

// 1 m の箱 (自分) が床に落ちて止まった後に、順に試す。
void PhysicsApiCheck::OnFixedUpdate(float){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const auto* transform = GetComponent<TransformComponent>();
	if(!physics || !transform) return;
	const Entity floor = FindEntity("Floor"), wall = FindEntity("Wall"), ball = FindEntity("Ball"), zone = FindEntity("Zone");
	for(const ScriptPhysicsContact& contact : physics.Contacts()){
		if(contact.other != floor) continue;
		if(contact.phase == ScriptContactPhase::Enter){ ++m_enters; m_enterNormal = contact.normal.y; }
		if(contact.phase == ScriptContactPhase::Exit) ++m_exits;
	}
	const Vector3 position = transform->position;
	++m_step;
	if(m_step == 120){
		Check("contact-enter", m_enters >= 1 && Near(m_enterNormal, 1.0f), "count=" + std::to_string(m_enters) + " normalY=" + std::to_string(m_enterNormal));
		// 中心から下へ。自分には当たらず、0.5 m 下の床に当たる。
		const ScriptPhysicsHit down = physics.Raycast(position, Vector3(0.0f, -3.0f, 0.0f), 5.0f);
		Check("raycast-floor", down && down.entity == floor && Near(down.distance, 0.5f) && Near(down.normal.y, 1.0f), "distance=" + std::to_string(down.distance) + " normal=" + Text(down.normal));
		const ScriptPhysicsHit side = physics.Raycast(position, Vector3(1.0f, 0.0f, 0.0f), 10.0f);
		Check("raycast-wall", side && side.entity == wall && Near(side.point.x, 3.5f) && Near(side.normal.x, -1.0f), "point=" + Text(side.point));
		Check("raycast-miss", !physics.Raycast(position, Vector3(1.0f, 0.0f, 0.0f), 2.0f), "");

		const auto has = [](const std::vector<Entity>& list, Entity entity){ return std::find(list.begin(), list.end(), entity) != list.end(); };
		const auto solid = physics.OverlapSphere(position, 2.5f), all = physics.OverlapSphere(position, 2.5f, true);
		Check("overlap", has(solid, floor) && has(solid, ball) && !has(solid, zone) && !has(solid, wall) && !has(solid, ref.GetEntityID()), "found=" + std::to_string(solid.size()));
		Check("overlap-triggers", has(all, zone) && all.size() == solid.size() + 1, "found=" + std::to_string(all.size()));

		Check("impulse-accepted", physics.AddImpulse(ball, Vector3(0.0f, 8.0f, 0.0f)), "");
		// 壁を挟んだ反対側へ。間の壁には止められず、着いた所からまた普通に動く。
		const Entity walker = FindEntity("Walker");
		const auto* place = GetComponent<TransformComponent>(walker);
		const bool moved = physics.TeleportCharacter(walker, Vector3(7.0f, 0.1f, 0.0f));
		Check("teleport", moved && place && Near(place->position.x, 7.0f) && Near(place->position.y, 0.1f), place ? Text(place->position) : "");
		Check("teleport-refused", !physics.TeleportCharacter(wall, Vector3(0.0f, 0.0f, 0.0f)), "");
		Check("static-refused", !physics.SetVelocity(wall, Vector3(1.0f, 0.0f, 0.0f)), "");
	}else if(m_step == 121){
		// 2 kg に 8 N s なので 4 m/s。1 歩ぶんの重力だけ減る。
		const Vector3 v = physics.Velocity(ball);
		Check("impulse-velocity", Near(v.y, 4.0f, 0.3f), Text(v));
		const bool set = physics.SetVelocity(ref.GetEntityID(), Vector3(0.0f, 5.0f, 0.0f));
		Check("set-velocity", set && Near(physics.Velocity(ref.GetEntityID()).y, 5.0f), "");
	}else if(m_step == 130){
		const Entity walker = FindEntity("Walker");
		for(int i = 0; i < 60; ++i) physics.MoveCharacter(walker, Vector3(-0.1f, -0.05f, 0.0f), 1.0f / 60.0f);
	}else if(m_step == 140){
		// 壁の右の面 (x = 4.5) に、半径 0.3 m と隙間の分だけ手前で止まる。
		const auto* place = GetComponent<TransformComponent>(FindEntity("Walker"));
		Check("move-after-teleport", place && Near(place->position.x, 4.82f) && Near(place->position.y, 0.0f), place ? Text(place->position) : "");
		Check("contact-exit", m_exits >= 1 && position.y > 1.0f, "count=" + std::to_string(m_exits) + " y=" + std::to_string(position.y));
		Check("done", m_failed == 0, "passed=" + std::to_string(m_passed) + " failed=" + std::to_string(m_failed));
	}
}
