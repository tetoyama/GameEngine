#pragma once

// 三人称視点 (eyeHeight を入れると、Player/View で一人称視点にも替わる) のキャラクター。雛形「Third Person」のプレイヤーで、自分のゲームの出発点にする。
// CharacterControllerComponent と AnimatorComponent (Asset/Animator/Character.animator) を持つ Entity に付け、
// Scene に CameraComponent の Entity (既定の名前は "Camera") を置く。カメラは壁の手前で止まる。
// flySpeed を入れると飛べる: Player/Jump を 2 回続けて押すか Player/Fly。飛んでいる間は Jump で上、Walk で下、Player/Fast で速く。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

class ThirdPersonCharacter : public IScriptComponent {

	const char* GetScriptName() const override { return "ThirdPersonCharacter"; }

	BEGIN_SCRIPT_REFLECT(ThirdPersonCharacter)
		SCRIPT_REFLECT_FIELD(float, runSpeed, 4.6f, ScriptHeader("Move"), ScriptRange(0.5f, 20.0f), ScriptTooltip("m/s"))
		SCRIPT_REFLECT_FIELD(float, walkSpeed, 1.6f, ScriptRange(0.2f, 10.0f), ScriptTooltip("While the Walk action is held"))
		SCRIPT_REFLECT_FIELD(float, acceleration, 28.0f, ScriptRange(1.0f, 200.0f))
		SCRIPT_REFLECT_FIELD(float, airAcceleration, 10.0f, ScriptRange(0.0f, 200.0f))
		SCRIPT_REFLECT_FIELD(float, turnRate, 12.0f, ScriptRange(1.0f, 60.0f), ScriptTooltip("How fast the body turns to where it is going"))
		SCRIPT_REFLECT_FIELD(float, jumpHeight, 1.3f, ScriptHeader("Jump"), ScriptRange(0.1f, 10.0f), ScriptTooltip("m"))
		SCRIPT_REFLECT_FIELD(float, gravity, 20.0f, ScriptRange(1.0f, 100.0f))
		SCRIPT_REFLECT_FIELD(float, coyoteTime, 0.1f, ScriptRange(0.0f, 0.5f), ScriptTooltip("Can still jump this long after leaving a ledge"))
		SCRIPT_REFLECT_FIELD(float, jumpBuffer, 0.12f, ScriptRange(0.0f, 0.5f), ScriptTooltip("A jump pressed this long before landing still counts"))
		SCRIPT_REFLECT_FIELD(float, fallHeight, -10.0f, ScriptTooltip("Below this height the character goes back to the start"))
		SCRIPT_REFLECT_FIELD(float, flySpeed, 0.0f, ScriptHeader("Fly"), ScriptRange(0.0f, 100.0f), ScriptTooltip("m/s. 0 = cannot fly. Press Jump twice (or Player/Fly) to start and stop"))
		SCRIPT_REFLECT_FIELD(float, fastFly, 4.0f, ScriptRange(1.0f, 20.0f), ScriptTooltip("Times the speed while Player/Fast is held"))
		SCRIPT_REFLECT_FIELD(std::string, cameraName, "Camera", ScriptHeader("Camera"))
		SCRIPT_REFLECT_FIELD(float, cameraDistance, 5.0f, ScriptRange(1.0f, 20.0f))
		SCRIPT_REFLECT_FIELD(float, cameraHeight, 1.5f, ScriptRange(0.0f, 5.0f), ScriptTooltip("Height it looks at, from the feet (m)"))
		SCRIPT_REFLECT_FIELD(float, eyeHeight, 0.0f, ScriptRange(0.0f, 3.0f), ScriptTooltip("Height of the eyes for the first-person view (m). Player/View switches. 0 = third person only"))
		SCRIPT_REFLECT_FIELD(float, startPitch, 14.0f, ScriptRange(-40.0f, 80.0f), ScriptTooltip("Degrees looking down at the start"))
		SCRIPT_REFLECT_FIELD(float, mouseSensitivity, 0.12f, ScriptRange(0.01f, 1.0f), ScriptTooltip("Degrees for one count of the mouse"))
		SCRIPT_REFLECT_FIELD(float, stickSpeed, 170.0f, ScriptRange(10.0f, 720.0f), ScriptTooltip("Degrees per second with the stick fully tilted"))
		SCRIPT_REFLECT_FIELD(bool, invertY, false)
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, autopilot, {}, ScriptHeader("Check"), ScriptTooltip("Runs through these points by itself (x, z). y = 1: jumps at the start of that leg. y > 1.5: flies there, to this height"))

public:
	ThirdPersonCharacter(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	// 居場所と向き。セーブと、別の場所へ移る時に使う。
	struct Pose { Vector3 position; float yaw = 0.0f, pitch = 0.0f; bool flying = false; };
	Pose GetPose() const;
	void SetPose(const Pose& pose);
	bool IsFlying() const { return m_flying; }
	// その場に立ったままにする。操作を受けず、落ちもしない (世界を選んでいる間など)。
	void Hold(bool held);
	// 飛べるようにする / 飛べなくする (flySpeed が 0 なら、もともと飛べない)。
	void AllowFlight(bool allowed){ m_mayFly = allowed; if(!allowed) SetFlying(false); }
	// 水の中にいる間 true。ゆっくり沈み、Player/Jump で浮かぶ。
	void Swim(bool swimming){ m_swimming = swimming; }
	// 一人称視点か。切り替えは設定 (Option "FirstPerson") に残る。
	bool IsFirstPerson() const { return m_firstPerson; }
	void SetFirstPerson(bool first);
	// カメラを決まった場所へ滑らかに移す (作業台をのぞき込む時など)。Unstage で元の視点へ戻る。
	void Stage(const Vector3& eye, const Vector3& target){ m_stageEye = eye; m_stageTarget = target; m_staged = true; }
	void Unstage(){ m_staged = false; }
	float Staged() const { return m_stage; }                 // 移り具合 0..1
	// 身に着けた物などの効き目。speed・jump・swim は倍率、airJumps は空中で跳べる回数、glide は Jump を押す間ゆっくり落ちる。
	struct Boost { float speed = 1.0f, jump = 1.0f, swim = 1.0f; int airJumps = 0; bool glide = false; };
	void SetBoost(const Boost& boost){ m_boost = boost; }
	bool IsGliding() const { return m_gliding; }
	bool IsGrounded() const { return m_grounded; }
	// 押される (たたかれた時など)。m/s
	void Push(const Vector3& velocity){ m_velocity = Vector3(m_velocity.x + velocity.x, m_velocity.y + velocity.y, m_velocity.z + velocity.z); if(velocity.y > 0.0f) m_grounded = false; }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnFixedUpdate(float dt) override;

private:
	void ReadInput(float dt);
	void SetFlying(bool flying);
	void Fly(float dt);
	void Pilot(float dt);
	void Animate(float dt);
	void PlaceCamera(float dt);
	void PlaceEye(float dt);
	void ShowBody();
	void Respawn();
	void Say(const std::string& message) const;
	bool Mine() const;                    // マルチプレイで、自分が動かすキャラクターか (1 人の時は true)

	Entity m_camera{};
	Vector3 m_home, m_wish, m_velocity, m_pivot;    // m_wish: 進みたい向き × 速さ (m/s)
	float m_yaw = 0.0f, m_pitch = 0.0f, m_distance = 0.0f;
	float m_sinceGround = 1.0f, m_sinceJump = 1.0f, m_sinceTap = 1.0f;
	uint64_t m_eventCursor = 0;
	size_t m_next = 0;
	bool m_grounded = false, m_landed = false, m_flying = false, m_placed = false, m_held = false, m_mayFly = true, m_swimming = false, m_firstPerson = false;
	bool m_bodyHidden = false, m_staged = false, m_gliding = false;
	Vector3 m_stageEye, m_stageTarget;
	float m_stage = 0.0f;
	int m_airJumps = 0;
	Boost m_boost;
};
REGISTER_SCRIPT("ThirdPersonCharacter", ThirdPersonCharacter)
