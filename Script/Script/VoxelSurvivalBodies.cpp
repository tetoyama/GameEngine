// =======================================================================
//
// VoxelSurvivalBodies.cpp
//
// VoxelSurvival のうち、切り離されて動く物 (倒れた木) との関わり: 掘る、押す、ぶつかる、散った葉の落とし物。
// 動きそのものは Engine (Scene/System/Voxel/VoxelBodies.h) が受け持つ。
//
// =======================================================================
#include "VoxelSurvival.h"

#include <cmath>

#include "Scene/Component/cameraComponent.h"
#include "GameRuntime/GameScriptAPI.h"
#include "ThirdPersonCharacter.h"

using namespace craft;

namespace {
// 固い物がこの速さ (m/s) より速く当たると痛い。重いほど、速いほど強い。
float Blow(float speed, float mass){ return speed < 2.5f ? 0.0f : (std::min)((speed - 1.5f) * std::clamp(mass / 1500.0f, 0.3f, 1.6f) * 1.3f, 19.0f); }
}

// 切り口に立って見ている向きへ倒す。
Vector3 VoxelSurvival::Ahead() const {
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	const Point eye = Eye();
	return lens ? Vector3(lens->Target.x - eye[0], 0.0f, lens->Target.z - eye[2]) : Vector3(1.0f, 0.0f, 0.0f);
}

bool VoxelSurvival::DigBody(const ScriptVoxelBodyHit& hit, Stack* tool){
	const std::string block = hit.id < m_blockNames.size() ? m_blockNames[hit.id] : std::string();
	if(block.empty() || !m_voxel->BreakBody(hit)) return false;
	Chips(hit.centre, block, 14);
	Spoils(block, hit.centre, tool);
	++m_edits;
	return true;
}

// まとめて掘る: 近い順に、同じ幹をたどる。
int VoxelSurvival::ChopBody(const ScriptVoxelBodyHit& hit){
	const std::string block = m_blockNames[hit.id];
	std::vector<Vector3> trail{hit.centre};
	int count = DigBody(hit, &Held()) ? 1 : 0;
	while(count > 0 && count < veinLimit && !trail.empty() && m_rules.Harvests(block, Held())){
		const ScriptVoxelTouch touch = m_voxel->TouchBody(trail.back(), 1.3f);
		if(!touch || touch.id != hit.id){ trail.pop_back(); continue; }
		ScriptVoxelBodyHit next;
		next.body = touch.body;
		next.id = touch.id;
		std::copy(std::begin(touch.cell), std::end(touch.cell), next.cell);
		next.centre = touch.centre;
		if(!DigBody(next, &Held())) break;
		trail.push_back(next.centre);
		++count;
	}
	return count;
}

void VoxelSurvival::MoveBodies(float dt){
	m_blow -= dt;
	m_thud -= dt;
	int leaves = 0;
	for(const ScriptVoxelEvent& event : m_voxel->Events()){
		const std::string block = event.id < m_blockNames.size() ? m_blockNames[event.id] : std::string();
		if(event.kind == ScriptVoxelEvent::kLeaf){
			if(++leaves < 24) Chips(event.position, block, 3, {}, 1.2f, 0.8f);
			for(const Stack& stack : m_rules.Drops(block, {}, [this]{ return Random(); })) Drop(stack, event.position);
		}
		else if(event.kind == ScriptVoxelEvent::kDissolve) Drop({m_rules.Find(block), 1}, event.position);
		else if(event.kind == ScriptVoxelEvent::kContact){      // 液体が触れて変わった
			++m_edits;
			const std::string before = event.body < m_blockNames.size() ? m_blockNames[event.body] : std::string();
			const uint32_t old = BlockId(before);
			if((old && m_voxel->ShapeOf(old) == VoxelAPI::Shape::Liquid) || (event.id && m_voxel->ShapeOf(event.id) == VoxelAPI::Shape::Liquid)) Steam(event.position, 7);
			else Specks({event.position.x, event.position.y + 0.5f, event.position.z}, 3, {0.25f, 0.23f, 0.22f}, 0.5f, 0.1f, -1.2f, 0.0f, 0.8f);      // 焦げる
			Changed(PlaceOf(event.position));
		}
		else if(event.strength > 1.5f) Chips(event.position, BlockAt(PlaceOf({event.position.x, event.position.y - 0.6f, event.position.z})), static_cast<int>((std::min)(4.0f + event.strength * 2.0f, 22.0f)), {0.0f, 0.4f, 0.0f}, 2.6f, 1.6f);
		if(event.kind == ScriptVoxelEvent::kLand && m_thud <= 0.0f && event.strength > 1.5f){
			m_thud = 0.18f;
			const float away = std::hypot(event.position.x - m_feet.x, event.position.y - m_feet.y, event.position.z - m_feet.z);
			if(away < 40.0f) AudioPlay("Thud Sound");
			if(away < 14.0f && event.mass > 800.0f) GameAPI(GetModuleTable<ScriptGameAPI>()).Rumble(0.5f, 0.2f, 0.2f);
		}
	}
	if(leaves > 0){ ++m_edits; if(std::fmod(m_time, 0.3f) < dt) AudioPlay("Tap Sound"); }

	// 動いている物に当たった人と生き物。
	if(m_blow <= 0.0f && !m_life.Dead()) for(const float height : {0.3f, 1.0f, 1.6f}){
		const ScriptVoxelTouch touch = m_voxel->TouchBody({m_feet.x, m_feet.y + height, m_feet.z}, 0.5f);
		const float speed = std::hypot(touch.velocity.x, touch.velocity.y, touch.velocity.z), hurt = touch ? Blow(speed, touch.mass) : 0.0f;
		if(hurt <= 0.0f) continue;
		m_blow = 0.7f;
		m_life.Hurt(hurt * m_gifts.Less("guard"));
		if(ThirdPersonCharacter* player = Player()) player->Push({touch.velocity.x * 0.7f, 2.0f, touch.velocity.z * 0.7f});
		m_hurtFrom = std::atan2(-touch.velocity.x, -touch.velocity.z);
		break;
	}
	for(size_t n = 0; n < m_beasts.size();){
		Creature& beast = m_beasts[n];
		const ScriptVoxelTouch touch = beast.hurt > 0.0f ? ScriptVoxelTouch{} : m_voxel->TouchBody({beast.at[0], beast.at[1] + beast.Height() * 0.6f, beast.at[2]}, beast.Width() + 0.2f);
		const float hurt = touch ? Blow(std::hypot(touch.velocity.x, touch.velocity.y, touch.velocity.z), touch.mass) : 0.0f;
		if(hurt > 0.0f){
			beast.health -= hurt;
			beast.hurt = 0.4f;
			beast.flee = 5.0f;
			beast.speed = {touch.velocity.x * 0.7f, 2.5f, touch.velocity.z * 0.7f};
			AudioPlay("Hit Sound");
			if(beast.health <= 0.0f){ Slay(n); continue; }
		}
		++n;
	}
}
