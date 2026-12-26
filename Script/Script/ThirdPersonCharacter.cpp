#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Net/NetScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/Operations/ModelSubMeshStateSynchronization.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace {
constexpr float kDoubleTap = 0.3f;     // 秒。この間に 2 回跳ぶと、飛び始める / やめる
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
	if(!Mine()) return;         // 他の人のキャラクター。届いた姿をなぞるだけ
	m_camera = FindEntity(cameraName.c_str());
	if(!m_camera) Say("missing entity: " + cameraName);
	if(const auto* transform = GetComponent<TransformComponent>()){
		m_home = m_pivot = transform->position;
		m_yaw = transform->GetRotationEuler().y;
	}
	m_pitch = startPitch * kRadian;
	m_distance = cameraDistance;
	const GameAPI game(GetModuleTable<ScriptGameAPI>());
	game.SetCursorLocked(autopilot.empty());
	m_firstPerson = eyeHeight > 0.0f && autopilot.empty() && game.Option("FirstPerson", 0.0f) > 0.5f;
	AudioPlay("BGM");
	Say("start");
}

bool ThirdPersonCharacter::Mine() const { return NetAPI(GetModuleTable<ScriptNetAPI>(), ref).IsMine(); }

void ThirdPersonCharacter::OnUpdate(float dt){
	if(!Mine()) return;
	if(m_held) m_wish = Vector3(0.0f, 0.0f, 0.0f);
	else if(autopilot.empty()) ReadInput(dt);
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
	m_pitch = std::clamp(m_pitch + tilt * up * kRadian, (m_firstPerson ? -88.0f : -35.0f) * kRadian, (m_firstPerson ? 88.0f : 70.0f) * kRadian);
	if(eyeHeight > 0.0f && WasPressed("Player/View")){
		SetFirstPerson(!m_firstPerson);
		game.SetOption("FirstPerson", m_firstPerson ? 1.0f : 0.0f);
	}

	// 進む向きはカメラから見た向き。
	Vector2 move = ReadVector2("Player/Move");
	const float length = std::hypot(move.x, move.y);
	if(length > 1.0f){ move.x /= length; move.y /= length; }
	const float speed = m_flying ? flySpeed * (IsHeld("Player/Fast") ? fastFly : 1.0f) : (IsHeld("Player/Walk") ? walkSpeed : runSpeed) * m_boost.speed;
	const float s = std::sin(m_yaw), c = std::cos(m_yaw);
	m_wish = Vector3((c * move.x + s * move.y) * speed, 0.0f, (c * move.y - s * move.x) * speed);
	const bool jump = WasPressed("Player/Jump");
	m_sinceTap += dt;
	if(flySpeed > 0.0f && m_mayFly && (WasPressed("Player/Fly") || (jump && m_sinceTap < kDoubleTap))){
		SetFlying(!m_flying);
		m_sinceTap = 1.0f;
	}
	else if(jump){
		m_sinceTap = 0.0f;
		if(!m_flying) m_sinceJump = 0.0f;
	}
	if(m_swimming && !m_flying){
		const float swim = m_boost.swim;
		m_wish = Vector3(m_wish.x * 0.6f * swim, IsHeld("Player/Jump") ? 2.6f * swim : IsHeld("Player/Walk") ? -2.6f * swim : -0.7f, m_wish.z * 0.6f * swim);
		m_sinceJump = 1.0f;
	}
	// 部屋にいる間はポーズでも時間が進むので、画面を開いている人は立ち止まる。
	if(!game.IsCursorLocked() && NetAPI(GetModuleTable<ScriptNetAPI>(), ref).State() != NetState::Offline){
		m_wish = Vector3(0.0f, 0.0f, 0.0f);
		m_sinceJump = 1.0f;
	}
	if(m_flying) m_wish.y = ((IsHeld("Player/Jump") ? 1.0f : 0.0f) - (IsHeld("Player/Walk") ? 1.0f : 0.0f)) * speed * 0.7f;
	if(WasPressed("Player/Wave")) SetAnimatorTrigger("Wave");
}

void ThirdPersonCharacter::Pilot(float dt){
	const auto* transform = GetComponent<TransformComponent>();
	m_wish = Vector3(0.0f, 0.0f, 0.0f);
	if(!transform || m_next >= autopilot.size()) return;
	const Vector3 goal = autopilot[m_next];
	const bool fly = flySpeed > 0.0f && goal.y > 1.5f;
	const float dx = goal.x - transform->position.x, dy = fly ? goal.y - transform->position.y : 0.0f, dz = goal.z - transform->position.z, distance = std::hypot(dx, dy, dz);
	if(fly != m_flying) SetFlying(fly);
	if(distance < 0.3f){
		char text[96];
		std::snprintf(text, sizeof(text), "point %d at height %.1f", static_cast<int>(m_next), transform->position.y);
		Say(text);
		if(++m_next == autopilot.size()) Say("arrived");
		else if(autopilot[m_next].y > 0.5f && autopilot[m_next].y <= 1.5f) m_sinceJump = 0.0f;
		return;
	}
	const float speed = fly ? (std::min)(flySpeed, distance * 3.0f) : runSpeed;      // 行き過ぎないように、近づいたら緩める
	m_wish = Vector3(dx / distance * speed, dy / distance * speed, dz / distance * speed);
	m_yaw += std::remainder(std::atan2(dx, dz) - m_yaw, 360.0f * kRadian) * (1.0f - std::exp(-1.5f * dt));
}

void ThirdPersonCharacter::SetFlying(bool flying){
	if(flying == m_flying) return;
	m_flying = flying;
	m_sinceJump = m_sinceGround = 1.0f;
	m_grounded = false;
	if(flying) m_velocity.y = 0.0f;
	Say(flying ? "fly" : "stop flying");
}

void ThirdPersonCharacter::Hold(bool held){
	m_held = held;
	if(held) m_velocity = Vector3(0.0f, 0.0f, 0.0f);
}

ThirdPersonCharacter::Pose ThirdPersonCharacter::GetPose() const {
	const auto* transform = GetComponent<TransformComponent>();
	return {m_placed || !transform ? m_home : transform->position, m_yaw, m_pitch, m_flying};
}

void ThirdPersonCharacter::SetPose(const Pose& pose){
	SetFlying(pose.flying && flySpeed > 0.0f && m_mayFly);
	m_home = m_pivot = pose.position;
	m_yaw = pose.yaw;
	m_pitch = pose.pitch;
	m_wish = m_velocity = Vector3(0.0f, 0.0f, 0.0f);
	m_placed = true;            // 体を移すのは、次に物理が動く時 (始まってすぐは、まだ体が無い)
	if(auto* transform = GetComponent<TransformComponent>()){
		transform->position = pose.position;
		transform->SetRotationEuler(Vector3(0.0f, pose.yaw, 0.0f));
	}
}

// 重力を受けずに、進みたい向きへ 3 方向に動く。降りて地面に着いたら、歩きに戻る。
void ThirdPersonCharacter::Fly(float dt){
	const float ease = 1.0f - std::exp(-9.0f * dt);
	m_velocity = Vector3(m_velocity.x + (m_wish.x - m_velocity.x) * ease, m_velocity.y + (m_wish.y - m_velocity.y) * ease, m_velocity.z + (m_wish.z - m_velocity.z) * ease);
	const Vector3 before = GetComponent<TransformComponent>()->position;
	const CharacterMoveResult move = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).MoveCharacter(Vector3(m_velocity.x * dt, m_velocity.y * dt, m_velocity.z * dt), dt);
	if(move.below && m_wish.y < 0.0f && autopilot.empty()){ SetFlying(false); return; }
	if(const auto* now = GetComponent<TransformComponent>(); now && (move.below || move.above || move.sides)){
		m_velocity = Vector3((now->position.x - before.x) / dt, (now->position.y - before.y) / dt, (now->position.z - before.z) / dt);
	}
}

void ThirdPersonCharacter::OnFixedUpdate(float dt){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const auto* transform = GetComponent<TransformComponent>();
	if(!physics || !transform || dt <= 0.0f || !Mine()) return;
	if(m_placed){
		if(physics.TeleportCharacter(m_home)) m_placed = false;
		return;
	}
	if(m_held) return;
	if(transform->position.y < fallHeight){ Respawn(); return; }
	if(m_flying){ Fly(dt); return; }
	m_sinceGround = m_grounded ? 0.0f : m_sinceGround + dt;
	m_sinceJump += dt;

	const float step = (m_grounded ? acceleration : airAcceleration) * dt;
	const float dx = m_wish.x - m_velocity.x, dz = m_wish.z - m_velocity.z, change = std::hypot(dx, dz);
	const float ratio = change > step ? step / change : 1.0f;
	m_velocity.x += dx * ratio;
	m_velocity.z += dz * ratio;
	if(m_grounded || m_swimming) m_airJumps = 0;
	const bool fromGround = m_sinceGround <= coyoteTime, inAir = !fromGround && !m_swimming && m_airJumps < m_boost.airJumps;
	if(m_sinceJump <= jumpBuffer && (fromGround || inAir)){
		if(inAir) ++m_airJumps;
		m_velocity.y = std::sqrt(2.0f * gravity * jumpHeight * m_boost.jump);
		m_sinceJump = m_sinceGround = 1.0f;
		m_grounded = false;
		SetAnimatorTrigger("Jump");
		AudioPlay("Jump Sound");
	}
	if(m_swimming) m_velocity.y = Approach(m_velocity.y, m_wish.y, 14.0f * dt);
	else m_velocity.y = (std::max)(m_velocity.y - gravity * dt, -30.0f);
	m_gliding = m_boost.glide && !m_grounded && !m_swimming && m_velocity.y < 0.0f && IsHeld("Player/Jump");
	if(m_gliding) m_velocity.y = (std::max)(m_velocity.y, -2.2f);
	if(m_grounded && !m_swimming) m_velocity.y = (std::min)(m_velocity.y, -3.0f);   // 下り坂や階段で浮かないように押し付ける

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
	const float speed = m_flying ? 0.0f : std::hypot(m_velocity.x, m_velocity.z);     // 飛んでいる間は、立った姿勢
	SetAnimatorFloat("Speed", SpeedValue(speed));
	SetAnimatorBool("Grounded", m_flying || m_held || m_sinceGround < 0.12f);     // 段差を降りる一瞬では落ちる姿勢にしない
	if(m_firstPerson) transform->SetRotationEuler(Vector3(0.0f, m_yaw, 0.0f));
	else if(std::hypot(m_wish.x, m_wish.z) > 0.1f){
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

void ThirdPersonCharacter::SetFirstPerson(bool first){
	m_firstPerson = first && eyeHeight > 0.0f;
	m_distance = 0.4f;            // 戻した時は、頭の後ろから離れていく
}

// 一人称視点の間は、自分の体を描かない。
void ThirdPersonCharacter::ShowBody(){
	const bool hide = m_firstPerson || m_stage > 0.25f;
	if(!hide && !m_bodyHidden) return;
	auto* body = GetComponent<ModelRendererComponent>();
	if(!body || !body->model) return;
	// 部品がどれも既定のままなら、一覧は空。読み込みが終わると作り直されるので、一人称の間は毎回そろえて消す。
	if(body->subMeshes.size() != body->model->SubMeshes.size()) ModelSubMeshStateSynchronization::Synchronize(body->subMeshes, body->model->SubMeshes);
	for(auto& part : body->subMeshes) part.visible = !hide;
	m_bodyHidden = hide;
}

// いつもの視点と、Stage の視点の間を行き来する。
void ThirdPersonCharacter::PlaceCamera(float dt){
	PlaceEye(dt);
	m_stage = Approach(m_stage, m_staged ? 1.0f : 0.0f, dt / 0.42f);
	auto* place = GetComponent<TransformComponent>(m_camera);
	auto* lens = GetComponent<CameraComponent>(m_camera);
	if(m_stage <= 0.0f || !place || !lens) return;
	const float k = m_stage * m_stage * (3.0f - 2.0f * m_stage);
	const auto mix = [k](const Vector3& a, const Vector3& b){ return Vector3(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k); };
	// 見る点は、どちらも同じ距離にそろえてから混ぜる (向きがなめらかに変わる)。
	const auto ahead = [](const Vector3& eye, const Vector3& target){ const float x = target.x - eye.x, y = target.y - eye.y, z = target.z - eye.z, length = (std::max)(std::hypot(x, y, z), 1.0e-4f); return Vector3(x / length, y / length, z / length); };
	const Vector3 from = place->position, look = mix(ahead(from, lens->Target), ahead(m_stageEye, m_stageTarget)), eye = mix(from, m_stageEye);
	place->position = eye;
	lens->Target = Vector3(eye.x + look.x, eye.y + look.y, eye.z + look.z);
}

void ThirdPersonCharacter::PlaceEye(float dt){
	ShowBody();
	auto* place = GetComponent<TransformComponent>(m_camera);
	auto* lens = GetComponent<CameraComponent>(m_camera);
	const auto* transform = GetComponent<TransformComponent>();
	if(!place || !lens || !transform) return;
	// 横は遅れずに、高さは滑らかに追う (階段で画面が揺れない)。
	m_pivot.x = transform->position.x;
	m_pivot.z = transform->position.z;
	m_pivot.y += (transform->position.y - m_pivot.y) * (m_flying ? 1.0f : 1.0f - std::exp(-12.0f * dt));
	const Vector3 target(m_pivot.x, m_pivot.y + (m_firstPerson ? eyeHeight : cameraHeight), m_pivot.z);
	const Vector3 back(-std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch), -std::cos(m_yaw) * std::cos(m_pitch));

	if(m_firstPerson){
		// 目の位置に置く。Target は、見ている向きの少し先。
		place->position = target;
		lens->isLock = true;
		lens->Target = Vector3(target.x - back.x * 0.1f, target.y - back.y * 0.1f, target.z - back.z * 0.1f);
		return;
	}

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
