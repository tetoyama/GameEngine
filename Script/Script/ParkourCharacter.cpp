// ParkourCharacter の入力・カメラ・見た目。動きは ParkourMoves.cpp。
#include "ParkourCharacter.h"
#include "ParkourMath.h"
#include "ParkourSpot.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/footIKComponent.h"
#include "Scene/Component/poseAdjustComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <cstdio>
#include <sstream>
#include <string_view>

using namespace parkour;

namespace {
// Parkour.animator の Move。
enum Pose { Locomotion = 0, Rise, Fall, Slide, Roll, HardLanding, WallRunLeft, WallRunRight, WallSlide, Vault, Hang, Climb, Swing, PoleClimb, Rail, Crouch, WireShoot, WallCling, Stomp, Idle };
bool UsesPhase(int pose){ return pose != Locomotion && pose != Fall && pose != Slide && pose != WallSlide && pose != Rail && pose != Crouch && pose != Idle; }

// PoseAdjustComponent::reaches の並び。
enum Limb { kRightHand = 0, kLeftFoot, kRightFoot, kLeftHand };
float Fraction(float x){ return x - std::floor(x); }
Vector3 Rotated(const Vector3& v, const DirectX::XMFLOAT4& turn){
	DirectX::XMFLOAT3 out;
	DirectX::XMStoreFloat3(&out, DirectX::XMVector3Rotate(DirectX::XMVectorSet(v.x, v.y, v.z, 0.0f), DirectX::XMLoadFloat4(&turn)));
	return Vector3(out.x, out.y, out.z);
}
// 手足 1 本の、1 周の動き。contact の割合の間は同じ所を掴んだまま体が進み、残りで次の所へ移す。
float ContactHeight(float phase, float stride, float contact){
	phase = Fraction(phase);
	return phase < contact ? -stride * phase : -stride * contact * (1.0f - Smooth((phase - contact) / (1.0f - contact)));
}
float ContactRelease(float phase, float contact){
	phase = Fraction(phase);
	return phase > contact ? std::sin(180.0f * kRadian * (phase - contact) / (1.0f - contact)) : 0.0f;
}

// 立ち・歩き・走り・全力の混ぜ方。Speed (m/s) の区切りは .animator と同じ。
constexpr float kGait[] = {0.0f, 2.5f, 6.0f, 10.0f};
float Between(const float (&at)[4], const float (&value)[4], float x){
	for(int i = 1; i < 4; ++i) if(x < at[i]) return value[i - 1] + (value[i] - value[i - 1]) * (std::max)(x - at[i - 1], 0.0f) / (at[i] - at[i - 1]);
	return value[3];
}
float CycleSeconds(float speed){ static constexpr float kSeconds[] = {2.5f, 1.3333f, 0.9333f, 0.6667f}; return Between(kGait, kSeconds, speed); }
// 足が滑らない速さ。これより速い分は、足の運びを少し速めて、残りは足を留めて隠す。
float NaturalSpeed(float speed){ static constexpr float kSpeeds[] = {0.0f, 1.45f, 4.6f, 10.0f}; return Between(kGait, kSpeeds, speed); }
float CyclePace(float speed){
	if(speed > kGait[3]) return speed / kGait[3];
	return speed > 0.2f ? std::clamp(speed / NaturalSpeed(speed), 1.0f, 1.3f) : 1.0f;
}

// 左足が右足よりどれだけ前にあるか。歩き・走り・全力のクリップの 1 周を 20 等分した値 (脚の開きの角度 / 88.6 度)。
constexpr float kWalkLead[] = {.49f, .45f, .42f, .38f, .26f, .10f, -.07f, -.22f, -.34f, -.42f, -.48f, -.45f, -.43f, -.38f, -.27f, -.11f, .07f, .23f, .35f, .43f};
constexpr float kJogLead[] = {1.09f, .89f, .45f, -.23f, -.72f, -.89f, -.94f, -.97f, -1.01f, -1.05f, -1.08f, -.77f, -.21f, .34f, .70f, .86f, .94f, .98f, 1.02f, 1.05f};
constexpr float kSprintLead[] = {.77f, .75f, .42f, -.02f, -.45f, -.63f, -.88f, -.99f, -1.02f, -.95f, -.86f, -.81f, -.72f, -.19f, .34f, .71f, .85f, .97f, .91f, .82f};
float LeftLead(float phase, float speed){
	const float x = (phase - std::floor(phase)) * 20.0f;
	const int i = static_cast<int>(x) % 20;
	const auto at = [&](const float (&table)[20]){ return table[i] + (table[(i + 1) % 20] - table[i]) * (x - std::floor(x)); };
	if(speed <= kGait[1]) return at(kWalkLead);
	const float t = speed <= kGait[2] ? (speed - kGait[1]) / (kGait[2] - kGait[1]) : std::clamp((speed - kGait[2]) / (kGait[3] - kGait[2]), 0.0f, 1.0f);
	return speed <= kGait[2] ? at(kWalkLead) + (at(kJogLead) - at(kWalkLead)) * t : at(kJogLead) + (at(kSprintLead) - at(kJogLead)) * t;
}
}

void ParkourCharacter::Say(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(!scene || !scene->manager || !scene->manager->debug) return;
	char at[24] = "";
	if(!autopilot.empty()) std::snprintf(at, sizeof(at), "%.2f ", m_clock);
	scene->manager->debug->LOG_INFO(std::string("[parkour] ") + at + message);
}

void ParkourCharacter::OnStart(){
	m_camera = FindEntity(cameraName.c_str());
	if(!m_camera) Say("missing entity: " + cameraName);
	m_wire = FindEntity(wireName.c_str());
	if(auto* wire = GetComponent<TransformComponent>(m_wire)){ m_wireScale = wire->scale; wire->scale = Vector3(0.0f, 0.0f, 0.0f); }
	if(const auto* transform = GetComponent<TransformComponent>()){
		m_home = m_feet = m_pivot = transform->position;
		m_yaw = transform->GetRotationEuler().y;
		m_facing = Vector3(std::sin(m_yaw), 0.0f, std::cos(m_yaw));
		m_bodyYaw = m_yaw;
	}
	if(auto* adjust = GetComponent<PoseAdjustComponent>()){
		adjust->turns.clear();
		for(const char* bone : {"spine", "chest", "neck", "head"}) adjust->turns.push_back({bone});
		for(const char* bone : {"upper_arm.L", "upper_arm.R"}) adjust->turns.push_back({bone, Vector3(), true});
		adjust->reaches.clear();
		for(const char* bone : {"hand.R", "foot.L", "foot.R", "hand.L"}) adjust->reaches.push_back({bone});
		for(const int hand : {kRightHand, kLeftHand}){ adjust->reaches[hand].bendLimit = 45.0f; adjust->reaches[hand].twistLimit = 65.0f; adjust->reaches[hand].pulls = true; }
		adjust->keepOut.clear();
		for(const auto& [bone, radius] : {std::pair{"head", 0.11f}, {"neck", 0.07f}, {"chest", 0.12f}, {"spine", 0.11f}, {"hips", 0.11f}, {"upper_arm.L", 0.06f}, {"upper_arm.R", 0.06f}, {"lower_leg.L", 0.06f}, {"lower_leg.R", 0.06f}})
			adjust->keepOut.push_back({bone, radius});
		adjust->restYaw = 180.0f;
	}
	m_pitch = startPitch * kRadian;
	m_boom = m_distance = cameraDistance;
	GameAPI(GetModuleTable<ScriptGameAPI>()).SetCursorLocked(autopilot.empty());
	AudioPlay("BGM");
	Say("start");
}

void ParkourCharacter::OnUpdate(float dt){
	if(dt > 0.0f){
		m_clock += dt;
		if(autopilot.empty()) ReadInput(dt);
		else Pilot(dt);
		Recenter(dt);
	}
	Animate(dt);
	PlaceCamera(dt);
	DrawWire();
}

void ParkourCharacter::OnFixedUpdate(float dt){
	const auto* transform = GetComponent<TransformComponent>();
	if(!transform || dt <= 0.0f || !GetModuleTable<ScriptPhysicsAPI>()) return;
	m_feet = transform->position;
	if(m_feet.y < fallHeight){ Respawn(); return; }
	const auto& spots = ParkourSpot::All();
	if(m_spot && std::find(spots.begin(), spots.end(), m_spot) == spots.end()){
		m_spot = nullptr;
		if(m_move == Move::Pole || m_move == Move::VerticalPole || m_move == Move::Rail || m_move == Move::Wire) Enter(Move::Air, "spot gone");
	}
	TickTimers(dt);
	FeelGround();
	for(int i = 0; i < 4 && Transition(); ++i){}
	switch(m_move){
	case Move::Ground: TickGround(dt); break;
	case Move::Air: TickAir(dt); break;
	case Move::Slide: TickSlide(dt); break;
	case Move::Roll: case Move::HardLanding: TickRoll(dt); break;
	case Move::WallRun: case Move::WallCling: case Move::WallSlide: TickWall(dt); break;
	case Move::Vault: TickVault(dt); break;
	case Move::Hang: TickHang(dt); break;
	case Move::Climb: TickClimb(dt); break;
	case Move::Pole: TickPole(dt); break;
	case Move::VerticalPole: TickVerticalPole(dt); break;
	case Move::Rail: TickRail(dt); break;
	case Move::Wire: TickWire(dt); break;
	}
	if(m_move != Move::Pole) m_tilt = 0.0f;
}

// ---- 入力 ----
void ParkourCharacter::ReadInput(float dt){
	const GameAPI game(GetModuleTable<ScriptGameAPI>());
	const float up = invertY != (game.Option("InvertY", 0.0f) > 0.5f) ? 1.0f : -1.0f;
	const Vector2 look = ReadVector2("Player/LookStick");
	float turn = look.x * stickSpeed * dt, tilt = look.y * stickSpeed * 0.7f * dt;
	if(game.IsCursorLocked()){
		const Vector2 mouse = ReadVector2("Player/Look");
		const float sensitivity = mouseSensitivity * game.Option("MouseSensitivity", 1.0f);
		turn += mouse.x * sensitivity;
		tilt += mouse.y * sensitivity;
	}
	if(std::fabs(turn) > 0.02f) m_recenter = false;
	m_yaw = std::remainder(m_yaw + turn * kRadian, 360.0f * kRadian);
	m_pitch = std::clamp(m_pitch + tilt * up * kRadian, -65.0f * kRadian, 75.0f * kRadian);

	m_stick = ReadVector2("Player/Move");
	const float length = std::hypot(m_stick.x, m_stick.y);
	if(length > 1.0f){ m_stick.x /= length; m_stick.y /= length; }
	m_dash = length >= (m_dash ? 0.9f : 0.95f);
	const float s = std::sin(m_yaw), c = std::cos(m_yaw);
	m_wish = Vector3(c * m_stick.x + s * m_stick.y, 0.0f, c * m_stick.y - s * m_stick.x);
	m_jumpHeld = IsHeld("Player/Jump");
	m_slideHeld = IsHeld("Player/Slide");
	m_wireHeld = IsHeld("Player/Wire");
	if(!m_wireHeld) m_wireUsed = false;
	if(WasPressed("Player/Jump")) m_jumpBuffer = 0.14f;
	if(WasPressed("Player/Slide")) m_slideBuffer = 0.22f;
}

void ParkourCharacter::Recenter(float dt){
	if(m_move != Move::Pole){ m_recenter = false; return; }
	if(!m_recenter) return;
	const Vector3 ahead = m_spotSide * m_poleView;
	const float left = std::remainder(std::atan2(ahead.x, ahead.z) - m_yaw, 360.0f * kRadian);
	m_yaw += std::clamp(left, -dt, dt) * std::clamp(std::fabs(left) * 5.0f, 1.0f, 6.0f);
	if(std::fabs(left) < 0.02f) m_recenter = false;
}

// 1 区間は「x z すること…」。次の点へ向かいながら、始めに跳んだり滑ったりする。
void ParkourCharacter::Pilot(float dt){
	const Vector3 wish = m_wish;
	const bool slideHeld = m_slideHeld, dash = m_dash;
	m_wish = Vector3();
	m_stick = Vector2(0.0f, 0.0f);
	m_slideHeld = m_wireHeld = m_dash = false;
	m_jumpHeld = true;
	if(m_leg >= autopilot.size()) return;
	std::istringstream line(autopilot[m_leg]);
	Vector3 goal;
	line >> goal.x >> goal.z;
	bool kick = false, stop = false, idle = false, back = false, land = false;
	float amount = 1.0f;
	const bool flying = m_legStarted && m_move == Move::Air;
	for(std::string action; line >> action;){
		if(action == "jump" && !m_legStarted) m_jumpBuffer = 0.14f;
		else if(action == "slide"){ m_slideHeld = true; if(!m_legStarted) m_slideBuffer = 0.22f; }
		else if(action == "wire") m_wireHeld = true;
		else if(action == "kick") kick = true;
		else if(action == "stop") stop = true;
		else if(action == "walk") amount = 0.25f;
		else if(action == "jog") amount = 0.6f;
		else if(action == "spin"){ if(flying && m_spins == 0 && m_elapsed > 0.3f) m_jumpBuffer = 0.14f; }
		else if(action == "stomp"){ if(flying && !m_stomp && m_elapsed > 0.35f) m_slideBuffer = 0.22f; }
		else if(action == "roll"){ if(flying && m_velocity.y < -4.0f) m_slideBuffer = 0.22f; }
		else if(action == "land") land = true;                    // 着くまで次へ移らない
		else if(action == "back") back = true;                    // 鉄棒で 1 度だけ後ろへ倒して、向き直る
		else if(action == "idle") idle = true;                    // 入力なし (鉄棒に任せて揺れる)
	}
	m_legStarted = true;
	m_legTime += dt;
	if(!m_wireHeld) m_wireUsed = false;
	const Vector3 to = Flat(goal - m_feet);
	const float distance = Planar(to);
	const bool attached = m_move == Move::WallRun || m_move == Move::WallCling || m_move == Move::WallSlide || m_move == Move::Pole || m_move == Move::VerticalPole || m_move == Move::Rail;
	const float swing = std::remainder(m_angle, 360.0f * kRadian);
	if(kick && attached && (m_move == Move::Pole ? m_elapsed > (back ? 4.0f : 0.4f) && m_spinSpeed * m_poleFace > 0.0f && swing * m_poleFace > 0.5f && swing * m_poleFace < 1.0f : m_elapsed > (m_move == Move::WallCling ? 0.2f : m_move == Move::VerticalPole ? 2.6f : 0.45f))) m_jumpBuffer = 0.14f;
	const bool settled = m_move == Move::Ground || m_move == Move::Hang || m_move == Move::Slide || m_move == Move::Roll || m_move == Move::Rail || m_move == Move::WallRun;
	if((distance < (stop ? 0.35f : 0.8f) && (settled || (m_move == Move::Air && !land))) || m_legTime > 12.0f){
		char text[128];
		std::snprintf(text, sizeof(text), "leg %d %s at height %.1f, %.1f m/s", static_cast<int>(m_leg), m_legTime > 12.0f ? "timed out" : "done", m_feet.y, Planar(m_velocity));
		Say(text);
		++m_leg;
		m_legTime = 0.0f;
		m_legStarted = false;
		if(m_leg == autopilot.size()){ std::snprintf(text, sizeof(text), "arrived, top speed %.1f m/s", m_top); Say(text); }
		else{ m_wish = wish; m_slideHeld = slideHeld; m_dash = dash; m_stick.y = 1.0f; }     // 区間の切れ目で入力を途切れさせない
		return;
	}
	const Vector3 direction = Unit(to);
	if(!m_recenter && (m_move != Move::Pole || m_poleView > 0.0f)) m_yaw += std::remainder(std::atan2(direction.x, direction.z) - m_yaw, 360.0f * kRadian) * Ease(5.0f, dt);
	if(idle) return;
	if(back && m_move == Move::Pole && m_elapsed > 1.0f && m_elapsed < 1.6f){ m_stick.y = -1.0f; return; }
	m_wish = direction * (stop && distance < 2.0f ? 0.6f : amount);
	m_dash = amount == 1.0f && !(stop && distance < 2.0f);
	m_stick.y = 1.0f;
}

// ---- 見た目 ----
void ParkourCharacter::Animate(float dt){
	auto* transform = GetComponent<TransformComponent>();
	if(!transform) return;
	const float speed = Planar(m_velocity);
	m_shownSpeed += (speed - m_shownSpeed) * Ease(14.0f, dt);
	m_still = m_move != Move::Ground || speed >= 0.3f ? 0.0f : m_still + dt;
	int pose = Locomotion;
	float pace = 1.0f;                 // 動きの速さ。進んだ距離に合わせる
	switch(m_move){
	case Move::Ground: if(m_still >= 0.12f) pose = Idle; break;
	case Move::Air: pose = m_stomp ? Stomp : m_velocity.y > 0.5f ? Rise : Fall; if(m_coyote > 0.0f && m_velocity.y <= 0.0f && !m_stomp) pose = Locomotion; break;
	case Move::Slide: pose = m_crouch ? Crouch : Slide; pace = m_crouch ? (std::max)(speed / 1.8f, 0.5f) : 1.0f; break;
	case Move::Roll: pose = Roll; break;
	case Move::HardLanding: pose = HardLanding; break;
	case Move::WallRun: pose = Dot(m_wall, Right(m_facing)) > 0.0f ? WallRunLeft : WallRunRight; pace = m_wallSpeed / 8.0f; break;
	case Move::WallCling: pose = WallCling; break;
	case Move::WallSlide: pose = WallSlide; break;
	case Move::Vault: pose = Vault; break;
	case Move::Hang: pose = Hang; break;
	case Move::Climb: pose = Climb; break;
	case Move::Pole: pose = Swing; break;
	case Move::Wire: pose = WireShoot; break;
	case Move::VerticalPole: pose = PoleClimb; pace = std::fabs(m_spinSpeed) / 1.2f; break;
	case Move::Rail: pose = Rail; break;
	}
	const bool entered = pose != m_pose;
	m_poseTime = entered ? 0.0f : m_poseTime + dt;
	if(entered){
		if(UsesPhase(pose)) m_phase = 0.0f;            // 使わない姿勢では残す。抜けていく途中の姿勢が見ている
		m_poseSpeed = pose == Rise ? m_velocity.y : pose == HardLanding ? speed : 0.0f;
		if(pose == Locomotion) m_cycle = ChooseStride();
	}
	m_pose = pose;
	if(pose == Swing){                 // 向き直り: 見た目は今の向きから、体の縦軸の周りに回って追い付く
		const float turn = m_angle * m_poleFace / (360.0f * kRadian);
		if(entered) m_swingShift = m_poleTurn = 0.0f;
		else if(m_poleFaceShown != m_poleFace){
			m_swingShift = std::remainder(m_phase - turn, 1.0f);
			m_bodyYaw += 180.0f * kRadian;
			m_poleTurn = std::remainder(m_poleTurn + 180.0f * kRadian, 360.0f * kRadian);
		}
		m_poleFaceShown = m_poleFace;
		m_swingShift *= 1.0f - Ease(9.0f, dt);
	}
	m_poleTurn *= 1.0f - Ease(14.0f, dt);
	FollowBody(pose, dt, entered);
	m_cycle += CyclePace(m_shownSpeed) * dt / CycleSeconds(m_shownSpeed);
	m_cycle -= std::floor(m_cycle);
	SetAnimatorInt("Move", pose);
	SetAnimatorFloat("Speed", m_shownSpeed);
	SetAnimatorFloat("Stride", m_cycle);
	SetAnimatorFloat("Pace", std::clamp(pace, 0.0f, 2.5f));
	SetAnimatorFloat("Phase", m_phase);
	SetAnimatorFloat("Style", m_style);
	SetAnimatorFloat("Roll", m_rollKind);
	AdjustBody(pose, dt);
	PlaceLimbs(pose, dt);

	ScriptAnimationEventData event;
	while(PollAnimationEvent(m_eventCursor, event)){
		const bool running = (m_move == Move::Ground && speed > 0.5f) || m_move == Move::WallRun;
		if(event.name && running && std::string_view(event.name) == "Footstep") AudioPlay(event.intValue == 0 ? "Step Left Sound" : "Step Right Sound");
	}
}

// 走り出しの 1 歩目の足を選び、今の脚の開きに一番近い所から足の運びを始める。
// 支えの無い足、浮いている足、曲がる側の足、後ろにある足、前と違う足、の順。
float ParkourCharacter::ChooseStride() const {
	const auto* ik = GetComponent<FootIKComponent>();
	if(!ik || ik->feet[0].ankle < 0 || !ik->started) return 0.0f;
	const auto &left = ik->feet[0], &right = ik->feet[1];
	constexpr float kLeg = 0.8f;
	const float lead = 2.0f * std::asin(std::clamp((left.position[2] - right.position[2]) / (2.0f * kLeg), -1.0f, 1.0f)) / (88.6f * kRadian);
	const float side = Planar(m_velocity) > 0.01f ? Dot(Unit(Flat(m_velocity)), Right(Vector3(std::sin(m_bodyYaw), 0.0f, std::cos(m_bodyYaw)))) : 0.0f;
	bool swingLeft = !m_leftFirst;
	if(left.supported != right.supported) swingLeft = !left.supported;
	else if(left.supported && std::fabs(left.lift - right.lift) > 0.06f) swingLeft = left.lift > right.lift;
	else if(std::fabs(side) >= 0.35f) swingLeft = side < 0.0f;
	else if(std::fabs(lead) >= 0.2f) swingLeft = lead < 0.0f;
	m_leftFirst = swingLeft;
	const float target = swingLeft ? (std::min)(lead, 0.0f) : (std::max)(lead, 0.0f), speed = Planar(m_velocity);
	float best = 0.0f, error = 1.0e6f;
	for(int i = 0; i < 80; ++i){
		const float phase = static_cast<float>(i) / 80.0f, slope = LeftLead(phase + 0.02f, speed) - LeftLead(phase - 0.02f, speed);
		if(swingLeft ? slope < 0.04f : slope > -0.04f) continue;
		if(const float gap = std::fabs(LeftLead(phase, speed) - target); gap < error){ error = gap; best = phase; }
	}
	return best;
}

// 体ごとの回転と、クリップに足す動き。当たり判定とカメラは回さない。
void ParkourCharacter::AdjustBody(int pose, float dt){
	auto* transform = GetComponent<TransformComponent>();
	const float full = 360.0f * kRadian, speed = Planar(m_velocity);

	// 向き。レールの上では、進む向きに対して横を向いて立つ。
	const float heading = std::atan2(m_facing.x, m_facing.z), aside = pose == Rail ? 75.0f * kRadian : 0.0f;
	m_bodyYaw += std::remainder(heading + aside - m_bodyYaw, full) * Ease(pose == Locomotion || m_move == Move::Air ? 14.0f : 22.0f, dt);
	m_bodyYaw = std::remainder(m_bodyYaw, full);

	// 空中スピン: 縦軸の周りに 1 回転。途中で何かにつかまったら、残りを急いで回り切る。
	if(m_spinShown < 1.0f) m_spinShown = (std::min)(m_spinShown + dt / kSpinSeconds * (m_move == Move::Air ? 1.0f : 3.0f), 1.0f);
	const float spin = m_spinShown < 1.0f ? full * Smooth(m_spinShown) : 0.0f, spread = m_spinShown < 1.0f ? std::sin(180.0f * kRadian * m_spinShown) : 0.0f;

	// 鉄棒: 棒の周りの角度のまま傾き、離したら 0.2 秒で起き上がる。
	if(m_move == Move::Pole){ m_shownTilt = m_tilt; m_releaseTime = 0.0f; m_releaseTilt = std::remainder(m_tilt, full); }
	else{ m_releaseTime += dt; m_shownTilt = m_releaseTilt * (1.0f - Smooth(m_releaseTime / 0.2f)); }

	// 加速・減速・曲がりで体を傾ける。
	const Vector3 change = (Flat(m_velocity) - m_smoothVelocity) * (1.0f / 0.12f), forward = speed > 0.5f ? Unit(Flat(m_velocity)) : m_facing;
	const float turning = speed > 0.5f && Planar(m_smoothVelocity) > 0.5f ? std::remainder(std::atan2(forward.x, forward.z) - std::atan2(m_smoothVelocity.x, m_smoothVelocity.z), full) / 0.12f / kRadian : 0.0f;
	m_smoothVelocity += (Flat(m_velocity) - m_smoothVelocity) * Ease(1.0f / 0.12f, dt);
	const bool running = m_move == Move::Ground;
	const float along = Dot(change, forward), across = Dot(change, Right(forward)), fast = Smooth((speed - 1.5f) / 8.5f);
	m_leanPitch += ((running ? 9.0f * fast + std::clamp(along * 0.25f, -4.0f, 4.0f) : 0.0f) - m_leanPitch) * Ease(12.0f, dt);
	m_leanRoll += ((running ? -7.0f * fast * std::clamp(turning / 180.0f, -1.0f, 1.0f) : 0.0f) - m_leanRoll) * Ease(12.0f, dt);
	const float braking = running ? (std::max)(std::clamp(-along / 14.0f, 0.0f, 1.0f), 0.6f * std::clamp(std::fabs(across) / 21.0f, 0.0f, 1.0f)) : 0.0f;
	m_brake += (braking - m_brake) * Ease(braking > m_brake ? 20.0f : 4.0f, dt);
	float bank = 0.0f;
	if(pose == Rail && m_spot){            // 曲がるレールでは内側へ
		Vector3 now, ahead;
		const float way = m_railSpeed < 0.0f ? -1.0f : 1.0f;
		const std::vector<Vector3> line = m_spot->Line();
		PointAt(line, m_along, now);
		PointAt(line, std::clamp(m_along + 0.5f * way, 0.0f, Length(line)), ahead);
		bank = std::clamp(std::remainder(std::atan2(ahead.x, ahead.z) - std::atan2(now.x, now.z), full) / kRadian * 0.6f, -10.0f, 10.0f);
	}
	const Vector3 euler(m_shownTilt + m_leanPitch * kRadian, m_bodyYaw + spin, (m_leanRoll - bank) * kRadian);
	if(std::fabs(m_poleTurn) < 1.0e-3f) transform->SetRotationEuler(euler);
	else{
		DirectX::XMFLOAT4 turned;
		DirectX::XMStoreFloat4(&turned, DirectX::XMQuaternionMultiply(DirectX::XMQuaternionRotationRollPitchYaw(0.0f, m_poleTurn, 0.0f), DirectX::XMQuaternionRotationRollPitchYaw(euler.x, euler.y, euler.z)));
		transform->SetRotation(turned);
	}

	// 着地で膝を曲げて沈み、背中を丸める。
	m_landTime += dt;
	const float x = m_landTime / 0.14f, settle = (m_move == Move::Ground || m_move == Move::HardLanding) && x < 8.0f ? x * std::exp(1.0f - x) * (m_move == Move::HardLanding ? 0.5f : 1.0f) : 0.0f;
	const float sink = m_landSink * settle, bend = 10.0f * sink / 0.16f;
	if(auto* ik = GetComponent<FootIKComponent>()){
		const bool standing = m_move == Move::Ground || m_move == Move::HardLanding || (m_move == Move::Slide && m_crouch);
		ik->weight += ((standing ? 1.0f : 0.0f) - ik->weight) * Ease(standing ? 30.0f : 14.0f, dt);
		ik->lockFeet = m_move == Move::Ground;
		ik->drop += ((pose == Rail ? 0.14f : 0.07f * m_brake) + sink - ik->drop) * Ease(40.0f, dt);
	}

	auto* adjust = GetComponent<PoseAdjustComponent>();
	if(!adjust || adjust->turns.size() < 6 || adjust->reaches.size() < 4) return;
	adjust->turns[4].degrees = Vector3(0.0f, 0.0f, 65.0f * spread);
	adjust->turns[5].degrees = Vector3(0.0f, 0.0f, -65.0f * spread);

	// レール: 両足を前後に開いて、坂や曲がりに沿わせる。左足が前。
	const bool riding = pose == Rail && m_spot;
	m_railFeet = Approach(m_railFeet, riding ? 1.0f : 0.0f, dt / 0.12f);
	for(int side = 0; side < 2; ++side){
		auto& foot = adjust->reaches[1 + side];
		if(!riding) continue;
		foot.weight = Smooth(m_railFeet);
		foot.forward = foot.up = foot.bend = Vector3();
		const std::vector<Vector3> line = m_spot->Line();
		const float along = m_along + (side == 0 ? 0.3f : -0.3f) * (m_railSpeed < 0.0f ? -1.0f : 1.0f);
		Vector3 way;
		foot.target = m_feet + PointAt(line, std::clamp(along, 0.0f, Length(line)), way) - PointAt(line, m_along, way) + kUp * 0.13f;
	}

	// 糸: 右手を支点へ伸ばし、胸をその向きへひねる。離した後は 0.16 秒で戻す。
	const Vector3 anchor = m_spotPoint - (m_feet + kUp * 1.3f);
	const bool wired = m_move == Move::Wire && m_spot;
	m_aim = wired ? Smooth((m_poseTime / 0.26f - 0.05f) / 0.6f) : Approach(m_aim, 0.0f, dt / 0.16f);
	const float toward = std::clamp(std::remainder(std::atan2(anchor.x, anchor.z) - m_bodyYaw, full) / kRadian, -18.0f, 18.0f);
	if(wired){ adjust->reaches[0].target = m_spotPoint; adjust->reaches[0].forward = adjust->reaches[0].up = Vector3(); }

	// 頭は行く先を見る。立ち止まったら、少しだけカメラの向きへ。
	Vector3 look;
	float want = 0.0f;
	if(wired){ look = anchor; want = 1.0f; }
	else if(running || m_move == Move::Air || m_move == Move::Rail || m_move == Move::WallRun){
		look = speed > 0.5f ? (running && Planar(m_wish) > 0.1f ? m_wish : m_velocity) : Vector3(std::sin(m_yaw), 0.0f, std::cos(m_yaw));
		want = m_spinShown < 1.0f || m_stomp ? 0.0f : speed > 0.5f ? 0.75f : m_still > 0.8f ? 0.35f : 0.0f;
	}
	if(want > 0.0f){
		const float most = wired ? 35.0f : 12.0f;
		const float yaw = std::clamp(std::remainder(std::atan2(look.x, look.z) - m_bodyYaw, full) / kRadian, -65.0f, 65.0f);
		const float pitch = std::clamp(-std::atan2(look.y, (std::max)(Planar(look), 0.01f)) / kRadian, -most, wired ? 22.0f : most);
		const float ease = Ease(1.0f / (speed > 0.5f ? 0.18f : 0.7f), dt);
		m_lookYaw += (yaw - m_lookYaw) * ease;
		m_lookPitch += (pitch - m_lookPitch) * ease;
	}
	m_lookWeight += (want - m_lookWeight) * Ease(6.0f, dt);
	const float up = m_lookPitch * m_lookWeight - 0.5f * m_leanPitch, round = m_lookYaw * m_lookWeight;
	adjust->turns[0].degrees = Vector3(bend * 0.5f, 0.0f, 0.0f);
	adjust->turns[1].degrees = Vector3(bend * 0.5f, toward * m_aim, 0.0f);
	adjust->turns[2].degrees = Vector3(up * 0.4f, round * 0.4f, 0.0f);
	adjust->turns[3].degrees = Vector3(up * 0.6f, round * 0.6f, 0.0f);

	// 糸の出る所は、解いた後の手の位置から。
	const Vector3 tip = adjust->reaches[0].tip;
	m_handKnown = tip.length() > 0.1f;
	m_hand = transform->position + Rotated(tip, transform->GetRotation());
}

// 手足を、掴んでいる所や触れている面に合わせる。クリップは動きの形、位置はここで決める。
void ParkourCharacter::PlaceLimbs(int pose, float dt){
	const auto* transform = GetComponent<TransformComponent>();
	auto* adjust = GetComponent<PoseAdjustComponent>();
	if(!transform || !adjust || adjust->reaches.size() < 4) return;
	const DirectX::XMFLOAT4& turned = transform->GetRotation();
	const auto world = [&](const Vector3& local){ return transform->position + Rotated(local, turned); };
	PoseAdjustComponent::Reach* const hands[] = {&adjust->reaches[kLeftHand], &adjust->reaches[kRightHand]};
	PoseAdjustComponent::Reach* const feet[] = {&adjust->reaches[kLeftFoot], &adjust->reaches[kRightFoot]};
	const Vector3 shoulders = (world(hands[0]->root) + world(hands[1]->root)) * 0.5f;
	float hold[2] = {}, stand[2] = {}, pull = 0.0f, wall = 0.0f;       // 合わせたい強さ。左、右
	Vector3 shift;
	// 指の向きと手の甲の向きで置く。
	const auto grip = [&](int side, const Vector3& at, const Vector3& fingers, const Vector3& back, float weight = 1.0f){
		hands[side]->target = at;
		hands[side]->forward = Vec3Cross(side ? fingers : -fingers, back);
		hands[side]->up = back;
		hold[side] = weight;
	};
	const auto plant = [&](int side, const Vector3& at, const Vector3& toes, const Vector3& top, const Vector3& knee){
		feet[side]->target = at;
		feet[side]->forward = toes;
		feet[side]->up = top;
		feet[side]->bend = knee;
		stand[side] = 1.0f;
	};
	const float sign[] = {-1.0f, 1.0f};
	switch(pose){
	case Hang: {
		const Vector3& out = m_ledge.normal;
		const Vector3 right = Right(-out), wrist = out * 0.025f - kUp * 0.02f;
		const float weight = std::fabs(m_style), way = m_style < 0.0f ? -1.0f : 1.0f;
		if(weight < 0.01f || way != m_shimmyWay) m_shimmyHeld[0] = m_shimmyHeld[1] = false;
		m_shimmyWay = way;
		for(int side = 0; side < 2; ++side){
			const Vector3 idle = m_ledge.edge + right * (0.18f * sign[side]) + wrist;
			Vector3 at = idle;
			if(weight >= 0.01f){           // 横へ伝う: 片手ずつ、縁の同じ所を掴んだまま体が通り、次の所へ移す
				constexpr float kSupport = 0.55f, kStride = 0.64f;
				const float q = Fraction(m_phase + ((side == 0) == (way < 0.0f) ? 0.0f : 0.5f));
				if(q < kSupport){
					if(!m_shimmyHeld[side]) m_shimmyGrip[side] = idle + right * (way * kStride * (kSupport * 0.5f - q));
					m_shimmyHeld[side] = true;
					at = m_shimmyGrip[side];
				}else{
					if(m_shimmyHeld[side]) m_shimmyHeld[side] = false;
					else if(m_shimmyGrip[side].length() < 0.01f || (m_shimmyGrip[side] - idle).length() > 1.0f) m_shimmyGrip[side] = idle;
					const float t = (q - kSupport) / (1.0f - kSupport);
					at = Vec3Lerp(m_shimmyGrip[side], idle + right * (way * kStride * kSupport * 0.5f), Smooth(t)) + (out * 0.04f - kUp * 0.05f) * std::sin(180.0f * kRadian * t);
				}
				at = Vec3Lerp(idle, at, weight);
			}
			grip(side, at, kUp, out);
		}
		shift = out * -0.1f;
		adjust->pull = kUp;
		adjust->pullRange = Vector2(-0.3f, 0.6f);
		pull = 1.0f;
		break;
	}
	case Climb: if(m_phase < 0.3f) hold[0] = hold[1] = 1.0f; break;                    // 体が縁を越えるまで手を離さない
	case WallCling: case WallSlide: {
		const Vector3& out = m_wall;
		const Vector3 right = Right(-out);
		const auto onWall = [&](const Vector3& at, float gap){ return at + out * (gap - Dot(at - m_spotPoint, out)); };
		adjust->wallPoint = m_spotPoint;
		adjust->wallNormal = out;
		wall = 1.0f;
		const float braking = std::clamp(-m_velocity.y / 2.5f, 0.0f, 1.0f), cycle = std::clamp(m_elapsed, 0.0f, 0.24f) * 1.75f / 0.96f;
		for(int side = 0; side < 2; ++side){
			if(pose == WallCling){          // 駆け上がる: 手と、反対の足を交互に
				const float hand = cycle + (side ? 0.5f : 0.0f), foot = cycle + (side ? 0.0f : 0.5f);
				grip(side, onWall(shoulders + kUp * (0.24f + ContactHeight(hand, 0.96f, 0.45f)) + right * (0.19f * sign[side]), 0.035f + 0.1f * ContactRelease(hand, 0.45f)), kUp, out);
				plant(side, onWall(transform->position + kUp * (0.63f + ContactHeight(foot, 0.96f, 0.45f)) + right * (0.15f * sign[side]), 0.1f + 0.1f * ContactRelease(foot, 0.45f)), kUp, out, right * (0.9f * sign[side]) - out * 0.2f);
			}else{                          // 滑り落ちる: 肩の高さに両手、片足は低く
				grip(side, onWall(Vector3(transform->position.x, shoulders.y, transform->position.z) + right * (0.18f * sign[side]), 0.03f), kUp, out);
				plant(side, onWall(world(feet[side]->start) - kUp * (side ? 0.15f + 0.1f * braking : 0.0f), side ? 0.12f : 0.19f), kUp, out, Vector3());
			}
		}
		break;
	}
	case PoleClimb: {
		if(!m_spot) break;
		Vector3 along;
		const Vector3 centre = PointAt(m_spot->Line(), m_along, along), away = -m_facing, right = Right(m_facing);
		// 体は棒から腕の長さだけ離し、足は膝より下で棒を挟む。左手と右足、右手と左足が組になって、交互に送る。
		constexpr float kContact = 0.55f;
		const float moving = Smooth((std::fabs(m_style) - 0.035f) / 0.385f), way = m_style < 0.0f ? -1.0f : 1.0f;
		const std::vector<Vector3> line = m_spot->Line();
		const float highest = (std::max)(line.front().y, line.back().y) - 0.04f, lowest = (std::min)(line.front().y, line.back().y) + 0.08f;
		const auto beat = [&](float phase, float still, float middle, float& release){      // 止まっている時と動いている時の高さ
			release = ContactRelease(phase, kContact) * moving;
			return still + (middle + (0.5f * kPoleStride * kContact + ContactHeight(phase, kPoleStride, kContact)) * way - still) * moving;
		};
		const float swing = std::sin(360.0f * kRadian * (m_phase + 0.1f)) * moving;
		shift = away * 0.05f + right * (0.025f * swing) + kUp * (0.025f * std::sin(720.0f * kRadian * m_phase) * moving);
		adjust->turns[0].degrees += Vector3(9.0f, 0.0f, 4.0f * swing);         // 腰を引いて、伸ばす手の側の肩を上げる
		adjust->turns[1].degrees += Vector3(-4.0f, 9.0f * swing, 5.0f * swing);
		adjust->turns[3].degrees += Vector3(-8.0f * moving * way, -6.0f * swing, 0.0f);
		const auto at = [&](float height){ return Vector3(centre.x, height, centre.z); };
		float thick = 0.05f;
		if(const auto hit = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(at(shoulders.y) + away * 0.5f, -away, 0.5f); hit && hit.distance > 0.0f) thick = std::clamp(0.5f - hit.distance, 0.02f, 0.3f);
		for(int side = 0; side < 2; ++side){
			float release = 0.0f;
			const float high = beat(m_phase + (side ? 0.5f : 0.0f), side ? 0.06f : 0.30f, 0.18f, release);
			grip(side, at((std::min)(transform->position.y + 1.32f + high, highest)) + right * (0.045f * sign[side]) + away * (thick + 0.05f + 0.09f * release), right * -sign[side], away);
			const float low = beat(m_phase + (side ? 0.06f : 0.56f), side ? 0.24f : 0.40f, 0.34f, release);
			const Vector3 out = right * sign[side];
			plant(side, at((std::max)(transform->position.y + low, lowest)) + out * (thick + 0.05f + 0.07f * release) + away * (0.05f + 0.05f * release),
				kUp * 0.35f - away * 0.8f + out * 0.45f, kUp * 0.8f + away * 0.5f + out * 0.2f, out * 0.8f - away * 0.6f);
		}
		break;
	}
	case Swing: {
		const Vector3 up = kUp * std::cos(m_angle) - m_spotSide * std::sin(m_angle), front = (m_spotSide * std::cos(m_angle) + kUp * std::sin(m_angle)) * m_poleFace;
		Vector3 bar = Right(m_spotSide);
		if(Dot(bar, Rotated(Vector3(1.0f, 0.0f, 0.0f), turned)) < 0.0f) bar = -bar;
		const float caught = Smooth(m_elapsed / 0.12f), change = std::clamp(m_regrip / 0.35f, 0.0f, 1.0f);
		for(int side = 0; side < 2; ++side){       // 持ち替え: 左手、右手の順に、離して掴み直す
			const float begin = side ? 0.45f : 0.0f;
			const float off = Smooth((change - begin) / 0.15f) * (1.0f - Smooth((change - begin - 0.3f) / 0.2f));
			const bool other = (m_poleGrip != m_poleFace) != (m_regripTurns && change < begin + 0.22f);      // 離れている間に、掌の向きを返す
			const Vector3 palm = other ? -front : front;                                     // 手首は棒のすぐ下、掌を棒に当てる
			grip(side, m_spotPoint + bar * (0.18f * sign[side]) - up * 0.07f - palm * 0.045f, up, -palm, caught * (1.0f - off));
		}
		adjust->pull = up;
		adjust->pullRange = Vector2(0.0f, 0.6f);
		pull = caught;
		break;
	}
	case Vault: {      // 高い台: 掴んでから体が上がり切るまで、両手を縁の上に置いたままにする
		if(m_move != Move::Vault || m_vaultKind != 3 || m_highFrame < 21.0f || m_highFrame > 52.0f) break;
		const Vector3 forward = -m_ledge.normal, right = Right(forward);
		const Vector3 middle = m_ledge.edge + right * Dot(HighBody() - m_ledge.edge, right);
		for(int side = 0; side < 2; ++side) grip(side, middle + right * (0.21f * sign[side]) + forward * 0.06f + kUp * 0.035f, forward, kUp);
		break;
	}
	default: break;
	}
	for(int side = 0; side < 2; ++side){
		m_handHold[side] = Approach(m_handHold[side], hold[side], dt / 0.1f);
		m_footHold[side] = Approach(m_footHold[side], stand[side], dt / 0.1f);
		hands[side]->weight = Smooth(m_handHold[side]);
		if(pose != Rail) feet[side]->weight = Smooth(m_footHold[side]);
	}
	if(m_aim > 0.0f && hold[1] <= 0.0f){ hands[1]->weight = m_aim; m_handHold[1] = 0.0f; }     // 糸を持つ手
	// 乗り越えの絵は、クリップの道すじの高さに体があるものとして作られている。
	const bool high = m_move == Move::Vault && m_vaultKind == 3;
	const float aim = m_move == Move::Vault ? VaultBody() - m_feet.y : 0.0f, follow = 1.0f - std::exp(-(m_move == Move::Vault ? 40.0f : 16.0f) * dt);
	m_bodyShift += (std::clamp(aim, -0.9f, 0.9f) - m_bodyShift) * follow;
	m_bodyAside += ((high ? Flat(HighBody() - m_feet) : Vector3()) - m_bodyAside) * follow;
	shift += m_bodyAside + kUp * m_bodyShift;
	adjust->shift = shift;
	adjust->wallWeight = wall;
	adjust->pullWeight = pull;
}

// 再生位置を、時間ではなく体の動き (進んだ距離、棒の周りの角度、縁までの距離など) から決める。
// m_style は、使わない姿勢の間は変えない。抜けていく途中の姿勢が別の種類へ飛ぶため。
void ParkourCharacter::FollowBody(int pose, float dt, bool entered){
	const auto advance = [&](float amount){ m_phase = m_phase + amount - std::floor(m_phase + amount); };
	const auto style = [&](float target, float rate){ m_style = entered ? target : Approach(m_style, target, rate * dt); };
	switch(pose){
	case Rise: {
		const float t = m_elapsed, kick = t < 0.18f ? 0.55f * t / 0.18f : 0.55f + 0.24f * (1.0f - std::exp(-2.4f * (t - 0.18f)));
		m_phase = (std::max)(m_phase, std::clamp((std::max)(kick, 1.0f - m_velocity.y / (std::max)(m_poseSpeed, 0.1f)), 0.0f, 1.0f));
		break;
	}
	case Roll: {      // 曲がる側か、流れている側の肩から転がる。まっすぐなら真っすぐ
		if(entered){
			const Vector3 right = Right(m_facing);
			const float steer = Dot(m_wish, right), drift = Dot(m_velocity, right), side = std::fabs(steer) > 0.3f ? steer : std::fabs(drift) > 0.75f ? drift : 0.0f;
			m_rollKind = (m_vaultRolled ? 3.0f : 0.0f) + (side > 0.0f ? 0.0f : side < 0.0f ? 2.0f : 1.0f);
		}
		const float from = m_vaultRolled ? 0.15f : 0.0f;
		m_phase = from + (1.0f - from) * std::clamp(m_elapsed / kRollSeconds, 0.0f, 1.0f);
		break;
	}
	case Stomp: m_phase = std::clamp(m_poseTime / 0.11f, 0.0f, 1.0f); break;
	case HardLanding: {
		const float t = std::clamp(m_elapsed / kHardLandingSeconds, 0.0f, 1.0f), carry = Smooth((m_poseSpeed - 2.0f) / 8.0f), end = 1.0f - 0.31f * carry;
		if(t < 0.29f) m_phase = 0.25f * t / 0.29f;
		else{ const float r = (t - 0.29f) / 0.71f; m_phase = 0.25f + (end - 0.25f) * r * (0.65f + 0.35f * r); }
		break;
	}
	case WallRunLeft: case WallRunRight: advance(m_wallSpeed * dt / 5.5f); break;
	case WallCling: m_phase = std::clamp(m_elapsed, 0.0f, 0.24f) * 1.75f / 0.96f; break;
	case Vault: {      // 縁から体までの距離で決める。係数はクリップの体の道すじから
		float at = 0.0f;
		VaultBody(&at);
		m_phase = (std::max)(m_phase, std::clamp(at, 0.0f, 1.0f));
		if(entered) m_style = static_cast<float>(m_vaultKind);
		break;
	}
	case Hang: style(std::clamp(m_shimmy / 1.0f, -1.0f, 1.0f), 6.0f); advance(dt * (1.0f - std::fabs(m_style)) + std::fabs(m_shimmy) * dt / 0.64f); break;
	case Climb: m_phase = std::clamp(m_elapsed / kClimbSeconds, 0.0f, 1.0f); break;
	case Swing: {
		m_phase = Fraction(m_angle * m_poleFace / (360.0f * kRadian) + m_swingShift);
		break;
	}
	case PoleClimb: {                                 // 滑り降りる時は、手足を動かさずに握ったまま
		const bool sliding = m_spinSpeed < -1.9f;
		style(sliding ? 0.0f : m_spinSpeed > 0.1f ? 1.0f : m_spinSpeed < -0.1f ? -1.0f : 0.0f, 7.0f);
		if(!sliding) advance(std::fabs(m_spinSpeed) * dt / kPoleStride);
		break;
	}
	case Crouch: style(std::clamp(Planar(m_velocity) / 1.8f, 0.0f, 1.0f), 6.0f); break;
	case WireShoot: m_phase = std::clamp(m_poseTime / 0.26f, 0.0f, 1.0f); break;
	default: break;
	}
}

void ParkourCharacter::DrawWire(){
	auto* wire = GetComponent<TransformComponent>(m_wire);
	if(!wire) return;
	if(m_move != Move::Wire || !m_spot){ wire->scale = Vector3(0.0f, 0.0f, 0.0f); return; }
	const Vector3 hand = m_handKnown ? m_hand : m_feet + kUp * 1.75f + m_facing * 0.1f, line = m_spotPoint - hand;
	const float full = line.length(), shot = (std::max)(0.09f, full / 160.0f), length = full * (m_wireShot > 0.0f ? std::clamp(1.0f - m_wireShot / shot, 0.05f, 1.0f) : 1.0f);
	const Vector3 direction = Unit(line, kUp);
	wire->position = hand + direction * (length * 0.5f);
	wire->scale = Vector3(m_wireScale.x, m_wireScale.y, m_wireScale.z * length);
	wire->SetRotationEuler(Vector3(-std::asin(std::clamp(direction.y, -1.0f, 1.0f)), std::atan2(direction.x, direction.z), 0.0f));
}

void ParkourCharacter::PlaceCamera(float dt){
	auto* place = GetComponent<TransformComponent>(m_camera);
	auto* lens = GetComponent<CameraComponent>(m_camera);
	const auto* transform = GetComponent<TransformComponent>();
	if(!place || !lens || !transform) return;
	const float speed = Planar(m_velocity), s = Smooth((speed - 4.0f) / 18.0f);

	// 状態ごとの寄り・高さ・広さ・見下ろし (度)・傾き (度)。
	float far0 = 0.82f * s, lift = 0.0f, wide = 4.0f * s, down = 0.0f, roll = 0.0f;
	switch(m_move){
	case Move::Air: far0 += 0.2f; down = std::clamp(-m_velocity.y * 0.48f, -5.5f, 9.0f); break;
	case Move::Slide: far0 = m_crouch ? -0.33f : -0.72f + 0.38f * s; lift = m_crouch ? -0.26f : -0.46f; wide = 1.6f * s; down = m_crouch ? 0.0f : 2.0f; break;
	case Move::Roll: far0 = -0.65f; lift = -0.17f; break;
	case Move::HardLanding: far0 = -0.32f; lift = -0.14f; down = 2.3f; break;
	case Move::Vault: far0 = 0.22f + 0.32f * s; wide = 2.1f; break;
	case Move::Hang: case Move::Climb: far0 = -0.86f; lift = 0.14f; wide = -2.6f; down = -2.3f; break;
	case Move::WallRun: far0 = 0.28f + 0.52f * s; wide = 1.2f + 2.2f * s; down = 1.0f; roll = (Dot(m_wall, Right(m_facing)) > 0.0f ? -1.0f : 1.0f) * (1.6f + 2.6f * s); break;
	case Move::WallCling: case Move::WallSlide: far0 = -0.23f; lift = 0.14f; down = 0.8f; break;
	case Move::VerticalPole: far0 = -1.0f; lift = -0.17f; wide = -3.0f; down = -1.2f; break;
	case Move::Rail: far0 = 0.55f + 0.6f * s; lift = 0.25f; wide = 2.0f + 3.0f * s; down = 1.5f; break;
	case Move::Wire: far0 = 0.36f + 0.58f * s; wide = 1.2f + 2.6f * s; break;
	case Move::Pole: far0 = 0.3f + 0.42f * s; wide = 1.2f * s; break;
	default: break;
	}
	wide = std::clamp(wide + 9.0f * Smooth((speed - 10.0f) / 10.0f), -6.0f, 16.0f);
	const float ease = Ease(7.5f, dt);
	m_kick *= std::exp(-7.0f * dt);
	m_boom += (far0 - m_boom + cameraDistance) * ease;
	m_lift += (lift - m_lift) * ease;
	m_lens += (wide - m_lens) * ease;
	m_roll += (roll - m_roll) * ease;
	m_stride += (down - m_stride) * ease;

	// 横は少し遅れて追う。速いほど遅れ、置いて行かれる幅には限りがある。
	const float blend = Smooth((speed - 6.0f) / 20.0f), response = (Planar(m_wish) > 0.05f ? 18.0f : 9.0f) * (1.0f - 0.5f * blend), most = 1.5f + 2.0f * blend;
	const Vector3 follow = transform->position + kUp * (m_bodyShift * 0.6f);
	m_pivot += (follow - m_pivot) * Ease(response, dt);
	if(const Vector3 lag = follow - m_pivot; lag.length() > most) m_pivot = follow - Unit(lag) * most;
	const Vector3 target = m_pivot + kUp * (cameraHeight + m_lift);

	const float shaking = m_shakeTime < 0.28f ? m_shake * (1.0f - m_shakeTime / 0.28f) * (1.0f - m_shakeTime / 0.28f) : 0.0f;
	m_shakeTime += dt;
	const float wave = m_shakeTime * 360.0f * kRadian;
	const float pitch = std::clamp(m_pitch + (m_stride + 1.15f * shaking * std::sin(wave * 9.0f)) * kRadian, -80.0f * kRadian, 80.0f * kRadian), yaw = m_yaw + cameraTurn * kRadian + 0.22f * shaking * std::sin(wave * 13.0f) * kRadian;
	const Vector3 back(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
	const float wanted = (std::max)(m_boom + m_kick * 2.0f, 1.0f);
	float room = wanted;
	if(const auto hit = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).SphereCast(target, 0.2f, back, wanted); hit && hit.distance > 0.0f) room = (std::max)(hit.distance - 0.05f, 0.5f);
	m_distance = room < m_distance ? room : (std::min)(m_distance + (std::min)((room - m_distance) * Ease(8.0f, dt), 5.0f * dt), room);
	place->position = target + back * m_distance;
	place->SetRotationEuler(Vector3(pitch, yaw, (m_roll + 0.35f * shaking * std::sin(wave * 7.0f)) * kRadian));
	lens->isLock = false;
	lens->FOV = (fieldOfView + m_lens) * kRadian;
}

void ParkourCharacter::Respawn(){
	Say("fell, back to the start");
	PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).TeleportCharacter(m_home);
	m_feet = m_pivot = m_home;
	m_velocity = Vector3();
	m_grounded = false;
	m_spot = nullptr;
	m_carryTime = m_rising = 0.0f;
	Enter(Move::Air, "respawn");
}
