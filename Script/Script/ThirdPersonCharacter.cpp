#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace {
constexpr float kRadian = 3.14159265f / 180.0f;
// Character.animator の Speed: 0 = 立ち、0.35 = 歩き、1 = 走り。クリップはこの速さで足が滑らない。
constexpr float kWalkClip = 1.45f, kRunClip = 4.6f, kWalkValue = 0.35f;

float Approach(float value, float target, float step){
	return value < target ? (std::min)(value + step, target) : (std::max)(value - step, target);
}
float SpeedValue(float speed){
	return speed < kWalkClip ? speed / kWalkClip * kWalkValue
		: (std::min)(kWalkValue + (speed - kWalkClip) / (kRunClip - kWalkClip) * (1.0f - kWalkValue), 1.0f);
}
}

void ThirdPersonCharacter::Say(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO("[third-person] " + message);
}

void ThirdPersonCharacter::OnStart(){
	m_camera = FindEntity(cameraName.c_str());
	if(!m_camera) Say("missing entity: " + cameraName);
	if(const auto* transform = GetComponent<TransformComponent>()){
		m_home = m_pivot = transform->position;
		m_yaw = transform->GetRotationEuler().y;
	}
	m_pitch = startPitch * kRadian;
	m_distance = cameraDistance;
	GameAPI(GetModuleTable<ScriptGameAPI>()).SetCursorLocked(autopilot.empty());
	AudioPlay("BGM");
	Say("start");
}

void ThirdPersonCharacter::OnUpdate(float dt){
	if(autopilot.empty()) ReadInput(dt);
	else Pilot(dt);
	Animate(dt);
	PlaceCamera(dt);
}

void ThirdPersonCharacter::ReadInput(float dt){
	if(dt <= 0.0f) return;      // ポーズ中
	const GameAPI game(GetModuleTable<ScriptGameAPI>());
	// マウスは動かした量、Stick は倒している間の速さなので、別の Action にしてある。
	const float up = invertY != (game.Option("InvertY", 0.0f) > 0.5f) ? 1.0f : -1.0f;
	const Vector2 stick = ReadVector2("Player/LookStick");
	float turn = stick.x * stickSpeed * dt, tilt = stick.y * stickSpeed * 0.7f * dt;
	if(game.IsCursorLocked()){
		const Vector2 mouse = ReadVector2("Player/Look");
		const float sensitivity = mouseSensitivity * game.Option("MouseSensitivity", 1.0f);     // 後ろは設定画面の倍率
		turn += mouse.x * sensitivity;
		tilt += mouse.y * sensitivity;
	}
	m_yaw = std::remainder(m_yaw + turn * kRadian, 360.0f * kRadian);
	m_pitch = std::clamp(m_pitch + tilt * up * kRadian, -35.0f * kRadian, 70.0f * kRadian);

	// 進む向きはカメラから見た向き。
	Vector2 move = ReadVector2("Player/Move");
	const float length = std::hypot(move.x, move.y);
	if(length > 1.0f){ move.x /= length; move.y /= length; }
	const float speed = IsHeld("Player/Walk") ? walkSpeed : runSpeed;
	const float s = std::sin(m_yaw), c = std::cos(m_yaw);
	m_wish = Vector3((c * move.x + s * move.y) * speed, 0.0f, (c * move.y - s * move.x) * speed);
	if(WasPressed("Player/Jump")) m_sinceJump = 0.0f;
	if(WasPressed("Player/Wave")) SetAnimatorTrigger("Wave");
}

void ThirdPersonCharacter::Pilot(float dt){
	const auto* transform = GetComponent<TransformComponent>();
	m_wish = Vector3(0.0f, 0.0f, 0.0f);
	if(!transform || m_next >= autopilot.size()) return;
	const Vector3 goal = autopilot[m_next];
	const float dx = goal.x - transform->position.x, dz = goal.z - transform->position.z, distance = std::hypot(dx, dz);
	if(distance < 0.3f){
		char text[96];
		std::snprintf(text, sizeof(text), "point %d at height %.1f", static_cast<int>(m_next), transform->position.y);
		Say(text);
		if(++m_next == autopilot.size()) Say("arrived");
		else if(autopilot[m_next].y > 0.5f) m_sinceJump = 0.0f;
		return;
	}
	m_wish = Vector3(dx / distance * runSpeed, 0.0f, dz / distance * runSpeed);
	m_yaw += std::remainder(std::atan2(dx, dz) - m_yaw, 360.0f * kRadian) * (1.0f - std::exp(-1.5f * dt));
}

void ThirdPersonCharacter::OnFixedUpdate(float dt){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const auto* transform = GetComponent<TransformComponent>();
	if(!physics || !transform || dt <= 0.0f) return;
	if(transform->position.y < fallHeight){ Respawn(); return; }
	m_sinceGround = m_grounded ? 0.0f : m_sinceGround + dt;
	m_sinceJump += dt;

	const float step = (m_grounded ? acceleration : airAcceleration) * dt;
	const float dx = m_wish.x - m_velocity.x, dz = m_wish.z - m_velocity.z, change = std::hypot(dx, dz);
	const float ratio = change > step ? step / change : 1.0f;
	m_velocity.x += dx * ratio;
	m_velocity.z += dz * ratio;
	if(m_sinceJump <= jumpBuffer && m_sinceGround <= coyoteTime){
		m_velocity.y = std::sqrt(2.0f * gravity * jumpHeight);
		m_sinceJump = m_sinceGround = 1.0f;
		m_grounded = false;
		SetAnimatorTrigger("Jump");
		AudioPlay("Jump Sound");
	}
	m_velocity.y = (std::max)(m_velocity.y - gravity * dt, -30.0f);
	if(m_grounded) m_velocity.y = (std::min)(m_velocity.y, -3.0f);   // 下り坂や階段で浮かないように押し付ける

	const Vector3 before = transform->position;
	const CharacterMoveResult move = physics.MoveCharacter(Vector3(m_velocity.x * dt, m_velocity.y * dt, m_velocity.z * dt), dt);
	const bool grounded = move.below && m_velocity.y <= 0.0f;
	if(grounded && !m_grounded && m_velocity.y < -4.0f) m_landed = true;
	m_grounded = grounded;
	if(m_grounded || (move.above && m_velocity.y > 0.0f)) m_velocity.y = 0.0f;
	// 壁に当たった分の速さは残さない。
	if(move.sides){
		if(const auto* now = GetComponent<TransformComponent>()){
			m_velocity.x = (now->position.x - before.x) / dt;
			m_velocity.z = (now->position.z - before.z) / dt;
		}
	}
}

void ThirdPersonCharacter::Animate(float dt){
	auto* transform = GetComponent<TransformComponent>();
	if(!transform) return;
	const float speed = std::hypot(m_velocity.x, m_velocity.z);
	SetAnimatorFloat("Speed", SpeedValue(speed));
	SetAnimatorBool("Grounded", m_sinceGround < 0.12f);     // 段差を降りる一瞬では落ちる姿勢にしない
	if(std::hypot(m_wish.x, m_wish.z) > 0.1f){
		const float current = transform->GetRotationEuler().y;
		const float turn = std::remainder(std::atan2(m_wish.x, m_wish.z) - current, 360.0f * kRadian);
		transform->SetRotationEuler(Vector3(0.0f, current + turn * (1.0f - std::exp(-turnRate * dt)), 0.0f));
	}
	if(m_landed){
		m_landed = false;
		AudioPlay("Landing Sound");
	}
	// 足が地面に着く瞬間は Animator の Event で届く。
	ScriptAnimationEventData event;
	while(PollAnimationEvent(m_eventCursor, event)){
		if(event.name && m_grounded && speed > 0.5f && std::string_view(event.name) == "Footstep") AudioPlay(event.intValue == 0 ? "Step Left Sound" : "Step Right Sound");
	}
}

void ThirdPersonCharacter::PlaceCamera(float dt){
	auto* place = GetComponent<TransformComponent>(m_camera);
	auto* lens = GetComponent<CameraComponent>(m_camera);
	const auto* transform = GetComponent<TransformComponent>();
	if(!place || !lens || !transform) return;
	// 横は遅れずに、高さは滑らかに追う (階段で画面が揺れない)。
	m_pivot.x = transform->position.x;
	m_pivot.z = transform->position.z;
	m_pivot.y += (transform->position.y - m_pivot.y) * (1.0f - std::exp(-12.0f * dt));
	const Vector3 target(m_pivot.x, m_pivot.y + cameraHeight, m_pivot.z);
	const Vector3 back(-std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch), -std::cos(m_yaw) * std::cos(m_pitch));

	// 間に壁があれば手前へ寄る。寄るのはすぐ、離れるのはゆっくり。
	constexpr float kMargin = 0.25f;
	float room = cameraDistance;
	if(const auto hit = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(target, back, cameraDistance + kMargin)) room = (std::max)(hit.distance - kMargin, 0.4f);
	m_distance = room < m_distance ? room : Approach(m_distance, room, 6.0f * dt);
	place->position = Vector3(target.x + back.x * m_distance, target.y + back.y * m_distance, target.z + back.z * m_distance);
	lens->isLock = true;
	lens->Target = target;
}

void ThirdPersonCharacter::Respawn(){
	Say("fell, back to the start");
	PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).TeleportCharacter(m_home);
	m_velocity = Vector3(0.0f, 0.0f, 0.0f);
	m_pivot = m_home;
	m_grounded = false;
}
