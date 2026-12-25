#pragma once

// 走り・跳び・壁走り・乗り越え・ぶら下がり・鉄棒・レール・ワイヤーをつないで動くキャラクター。
// VIBE-RUSH の MIRAGE (MomentumParkourPlayer) の動きと数値を、このエンジンの CharacterControllerComponent の上に作り直した物。
//
//   ・CharacterControllerComponent (Radius 0.25, Height 1.7, Center 0,0.85,0, StepOffset 0.375, SlopeLimit 45) と、
//     Asset/Animator/Parkour.animator の AnimatorComponent を持つ Entity に付ける。原点は足元。
//   ・Scene に CameraComponent の Entity (既定の名前は "Camera") を置く。
//   ・鉄棒・レール・ワイヤーの場所には ParkourSpot を置く。壁と縁は、当たり判定から自分で見つける。
//
// 手触りの要点: 地上の発進・停止・方向転換は一瞬で、4 → 10 m/s の加速だけが滑らか。空中も同じだけ自由に動ける。
// ただし壁・レール・鉄棒・ワイヤー・滑り・乗り越えから離れた直後は、勢いを保って向きだけを変える。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

class ParkourSpot;

class ParkourCharacter : public IScriptComponent {

	const char* GetScriptName() const override { return "ParkourCharacter"; }

	BEGIN_SCRIPT_REFLECT(ParkourCharacter)
		SCRIPT_REFLECT_FIELD(float, moveSpeed, 4.0f, ScriptHeader("Move"), ScriptRange(0.5f, 20.0f), ScriptTooltip("m/s at once when the stick is tilted"))
		SCRIPT_REFLECT_FIELD(float, dashSpeed, 10.0f, ScriptRange(1.0f, 40.0f), ScriptTooltip("m/s after running for a while with the stick fully tilted"))
		SCRIPT_REFLECT_FIELD(float, dashAcceleration, 6.0f, ScriptRange(0.5f, 100.0f))
		SCRIPT_REFLECT_FIELD(float, gravity, 12.753f, ScriptRange(1.0f, 60.0f))
		SCRIPT_REFLECT_FIELD(float, jumpSpeed, 9.69f, ScriptRange(1.0f, 40.0f), ScriptTooltip("m/s upwards. The second and third jump in a row are 1.15 and 1.3 times this"))
		SCRIPT_REFLECT_FIELD(float, slideDeceleration, 3.0f, ScriptHeader("Slide"), ScriptRange(0.0f, 30.0f))
		SCRIPT_REFLECT_FIELD(float, slideMaxSpeed, 18.0f, ScriptRange(1.0f, 60.0f))
		SCRIPT_REFLECT_FIELD(float, wallRunSpeed, 10.0f, ScriptHeader("Wall"), ScriptRange(1.0f, 40.0f))
		SCRIPT_REFLECT_FIELD(float, wallKickOut, 8.0f, ScriptRange(0.0f, 30.0f), ScriptTooltip("m/s away from the wall"))
		SCRIPT_REFLECT_FIELD(float, wallKickUp, 11.4f, ScriptRange(0.0f, 40.0f), ScriptTooltip("m/s upwards"))
		SCRIPT_REFLECT_FIELD(float, vaultHeight, 2.4f, ScriptHeader("Ledge"), ScriptRange(0.4f, 3.0f), ScriptTooltip("Highest edge it climbs over while running (m)"))
		SCRIPT_REFLECT_FIELD(float, poleSwing, 360.0f, ScriptHeader("Spots"), ScriptRange(30.0f, 1080.0f), ScriptTooltip("Fastest swing on a pole (degrees per second)"))
		SCRIPT_REFLECT_FIELD(float, railMinSpeed, 8.0f, ScriptRange(0.5f, 40.0f))
		SCRIPT_REFLECT_FIELD(float, railMaxSpeed, 20.0f, ScriptRange(1.0f, 60.0f))
		SCRIPT_REFLECT_FIELD(float, railReach, 1.0f, ScriptRange(0.1f, 3.0f), ScriptTooltip("Rides a rail that comes this close to the feet (m)"))
		SCRIPT_REFLECT_FIELD(float, wireRange, 25.0f, ScriptRange(1.0f, 100.0f))
		SCRIPT_REFLECT_FIELD(float, wireSpeed, 18.0f, ScriptRange(1.0f, 60.0f))
		SCRIPT_REFLECT_FIELD(std::string, wireName, "Wire", ScriptTooltip("Entity stretched along the wire: a model 1 m long in Z"))
		SCRIPT_REFLECT_FIELD(float, fallHeight, -20.0f, ScriptHeader("Level"), ScriptTooltip("Below this height the character goes back to the start"))
		SCRIPT_REFLECT_FIELD(std::string, cameraName, "Camera", ScriptHeader("Camera"))
		SCRIPT_REFLECT_FIELD(float, cameraDistance, 5.5f, ScriptRange(1.0f, 20.0f))
		SCRIPT_REFLECT_FIELD(float, cameraHeight, 1.55f, ScriptRange(0.0f, 5.0f), ScriptTooltip("Height it looks at, from the feet (m)"))
		SCRIPT_REFLECT_FIELD(float, fieldOfView, 65.0f, ScriptRange(30.0f, 110.0f))
		SCRIPT_REFLECT_FIELD(float, startPitch, 12.0f, ScriptRange(-40.0f, 75.0f))
		SCRIPT_REFLECT_FIELD(float, mouseSensitivity, 0.12f, ScriptRange(0.01f, 1.0f), ScriptTooltip("Degrees for one count of the mouse"))
		SCRIPT_REFLECT_FIELD(float, stickSpeed, 180.0f, ScriptRange(10.0f, 720.0f), ScriptTooltip("Degrees per second with the stick fully tilted"))
		SCRIPT_REFLECT_FIELD(bool, invertY, false)
		SCRIPT_REFLECT_FIELD(std::vector<std::string>, autopilot, {}, ScriptHeader("Check"), ScriptTooltip("Runs by itself: \"x z actions\". Actions: jump, slide, kick (jump off a wall, pole or rail), wire, spin, stomp, roll, walk, jog, stop, idle"))
		SCRIPT_REFLECT_FIELD(float, cameraTurn, 0.0f, ScriptRange(-180.0f, 180.0f), ScriptTooltip("Looks at the character from the side, for checking its motions (degrees)"))

public:
	ParkourCharacter(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	enum class Move { Ground, Air, Slide, Roll, HardLanding, WallRun, WallCling, WallSlide, Vault, Hang, Climb, Pole, VerticalPole, Rail, Wire };
	Move GetMove() const { return m_move; }
	const Vector3& GetVelocity() const { return m_velocity; }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnFixedUpdate(float dt) override;

private:
	struct Surface { bool found = false; Vector3 normal, point; float gap = 0.0f; };
	struct Ledge {
		bool found = false, over = false;           // over: 向こうへ乗り越える (柵)。そうでなければ上に立つ
		Vector3 edge, normal;                       // 縁の上の点と、壁の外向き (水平)
		float height = 0.0f, distance = 0.0f, depth = 0.0f;
	};

	// 入力と見た目 (毎フレーム)
	void ReadInput(float dt);
	void GuideCamera(float dt);                          // 鉄棒の前とレールの先へ、カメラを向ける
	void Pilot(float dt);
	void Animate(float dt);
	void FollowBody(int pose, float dt, bool entered);
	float VaultBody(float* frame = nullptr) const;       // 乗り越えの道すじの上の、足元の高さとコマ
	Vector3 HighBody() const;                            // 高い台を登る時の、見せる足元の位置
	void TickHighVault(float dt);
	void AdjustBody(int pose, float dt);                 // 傾き、ひねり、腕、頭、足の留め方
	void PlaceLimbs(int pose, float dt);                 // 手足を、掴んでいる所や触れている面に合わせる
	float ChooseStride() const;                          // 走り出す時の、足の運びの始まり
	void SwingBody(int pose, float dt);                  // ぶら下がった体と脚の揺れ
	void AirBody(int pose, float dt, float (&hold)[2], float (&stand)[2]);      // 空中の姿勢
	void PlaceCamera(float dt);
	void DrawWire();

	// 動き (物理の 1 歩ごと)
	void Enter(Move move, const char* reason = nullptr);
	void TickTimers(float dt);
	void FeelGround();
	bool Transition();
	bool AirTransition();
	void Land();
	void TickGround(float dt);
	void BeginSlide(bool crouch);
	bool LowAhead() const;                               // 立っては通れず、しゃがめば通れる所が、すぐ前にある
	void TickSlide(float dt);
	void TickRoll(float dt);
	void TickAir(float dt);
	void TickWall(float dt);
	void TickVault(float dt);
	void TickHang(float dt);
	void TickClimb(float dt);
	void TickPole(float dt);
	void TickVerticalPole(float dt);
	void TickRail(float dt);
	void TickWire(float dt);

	void Jump(float up, const char* sound = "Jump Sound");
	void GroundJump();
	void WallKick();
	void Carry(float radiansPerSecond, float seconds);
	void Fly(float dt);                                  // 重力と、保っている勢いか自由な操作
	void Step(const Vector3& displacement, float dt);    // 動かして、m_feet と当たった向きを更新する
	void Stand(bool tall);
	bool Headroom() const;
	bool NearGround() const;

	Surface Down(float reach) const;
	Surface Wall(const Vector3& direction, float reach, float radius) const;
	Ledge FindLedge(const Vector3& direction, float reach, float low, float high) const;
	bool BeginVault(const Ledge& ledge);
	bool TryHang(const Ledge& ledge);
	bool RollOutOfVault();                               // 乗り越えの途中の滑りの入力: 打ち切ってロールへ
	bool JumpOutOfVault();                               // 乗り越えの途中の跳ぶ入力: 手を着いた後なら打ち切って跳ぶ
	float RollFall() const;                              // 0.14 秒ほどで床に着く、下向きの速さ
	void LeaveVault();                                   // 乗り越えの後: 走りかロールへ、入りの速さで
	const ParkourSpot* Nearest(int kind, float reach, Vector3& point, Vector3& along) const;
	bool CatchRail();                                    // 足元か、前の 1 歩からの通り道に近いレールへ乗る
	void Respawn();
	void Say(const std::string& message) const;

	// 入力
	Vector3 m_wish;                      // 進みたい向き × 倒した量 (0..1)
	Vector2 m_stick{0.0f, 0.0f};
	bool m_dash = false, m_slideHeld = false, m_jumpHeld = false, m_wireHeld = false, m_wireUsed = false;
	float m_jumpBuffer = 0.0f, m_slideBuffer = 0.0f;

	// 体
	Move m_move = Move::Ground;
	Vector3 m_home, m_feet, m_velocity, m_facing{0.0f, 0.0f, 1.0f}, m_ground{0.0f, 1.0f, 0.0f};
	bool m_grounded = false, m_tall = true, m_sides = false, m_above = false;
	float m_elapsed = 0.0f, m_coyote = 0.0f, m_reattach = 0.0f, m_fall = 0.0f;
	bool m_steer = false;                // 着地の直後: 勢いの向きから入力の向きへ回り込む
	int m_chain = 0;
	float m_chainTime = 0.0f, m_rising = 0.0f;     // m_rising: ボタンを離すと弱まる跳躍の初速
	float m_carryTurn = 0.0f, m_carryTime = 0.0f;
	int m_spins = 0;
	float m_spin = 0.0f, m_spinWait = 0.0f;
	bool m_stomp = false;

	float m_slideWait = 0.0f, m_slideRelease = 0.0f;
	bool m_slideReady = true, m_crouch = false;
	bool m_slideSpent = false;                 // 滑りが止まってしゃがんだ: 入力を離すか押し直すまで、次は滑り出さない
	bool m_slideStomp = false;                 // 坂への踏み付けから: 下っている間は、離しても滑り続ける
	bool m_slideMirror = false;                // 前に出す足

	Vector3 m_wall, m_wallAlong, m_kicked;
	float m_wallSpeed = 0.0f, m_wallWait = 0.0f, m_wallCoyote = 0.0f, m_kickedTime = 0.0f, m_steerLock = 0.0f, m_stall = 0.0f;
	bool m_wallTried = false, m_wallRan = false;

	Ledge m_ledge;
	Vector3 m_from, m_to;
	float m_vaultSpeed = 0.0f, m_vaultRise = 0.0f, m_ledgeWait = 0.0f, m_vaultGrace = 0.0f, m_hangPush = 0.0f, m_shimmy = 0.0f;
	bool m_hangNeutral = false, m_vaultRoll = false;
	float m_vaultAir = 0.0f;                   // 乗り越えて空中へ出てから、滑りの入力でロールへ落ちられる時間
	int m_vaultPhase = 0, m_vaultKind = 0;     // kind: 0 = 越えて落ちる、1 = 越えて同じ高さの床へ、2 = 上に乗る
	float m_vaultAlong = 0.0f, m_vaultFloor = 0.0f;   // クリップの道すじの上の今の位置と、向こうの床の高さ
	float m_highFrame = 0.0f, m_highFrom = 0.0f;      // 高い台を登るクリップの今のコマと、始めのコマ
	Vector3 m_bodyAside;                              // 当たりの体と、見せる体の横のずれ
	float m_bodyShift = 0.0f;                  // 当たりの体と、見せる体の高さの差

	const ParkourSpot* m_spot = nullptr;
	const ParkourSpot* m_lastSpot = nullptr;
	Vector3 m_spotPoint, m_spotAlong, m_spotSide;
	float m_spotWait = 0.0f, m_angle = 0.0f, m_spinSpeed = 0.0f, m_along = 0.0f, m_railSpeed = 0.0f, m_hop = 0.0f;
	Vector3 m_hopFrom;
	bool m_backHeld = false;
	float m_railSide = 0.0f, m_railAsk = 0.0f;           // レールで横へ倒している向きと、隣を探し続ける時間
	Vector3 m_lastFeet;
	bool m_lastFeetKnown = false;
	// 鉄棒: 体の向き (m_spotSide と回転に対して)、跳び出す向き、手の握りの向き。1 か -1
	float m_poleFace = 1.0f, m_poleView = 1.0f, m_poleGrip = 1.0f, m_regrip = 1.0f;
	bool m_regripTurns = false;                // 握り直しで掌の向きも返すか
	Vector3 m_launch;

	float m_wireLength = 0.0f, m_wireWait = 0.0f, m_wireShot = 0.0f, m_wireTime = 0.0f;

	// 見た目
	Entity m_camera{}, m_wire{};
	float m_yaw = 0.0f, m_pitch = 0.0f, m_distance = 0.0f, m_roll = 0.0f, m_lens = 0.0f, m_boom = 0.0f, m_lift = 0.0f, m_tilt = 0.0f, m_kick = 0.0f, m_shake = 0.0f, m_shakeTime = 1.0f;
	Vector3 m_pivot;
	Vector3 m_wireScale;
	uint64_t m_eventCursor = 0;
	float m_stride = 0.0f;
	float m_phase = 0.0f, m_style = 0.0f, m_poseSpeed = 0.0f;    // 再生位置、同じ姿勢の中の種類、姿勢に入った時の速さ
	int m_pose = 0;
	float m_shownSpeed = 0.0f, m_cycle = 0.0f, m_still = 1.0f;   // 混ぜ具合に使う速さ、足の運び (0〜1)、止まっている時間
	mutable bool m_leftFirst = false;
	bool m_vaultRolled = false;                                  // 今のロールは乗り越えから
	float m_rollKind = 0.0f, m_spinShown = 1.0f, m_poseTime = 0.0f;
	float m_bodyYaw = 0.0f, m_shownTilt = 0.0f, m_releaseTilt = 0.0f, m_releaseTime = 1.0f;
	float m_poleFaceShown = 1.0f, m_poleTurn = 0.0f, m_swingShift = 0.0f;      // 向き直りの途中: 残りの回転と、姿勢のずれ
	// 鉄棒のカメラ: 体の前から左右 15 度まで。離した後も、回り切るまで続ける。
	bool m_recenter = false, m_looked = false;                   // 真ん中へ戻している、今のフレームに視点を動かした
	float m_poleLook = 0.0f, m_aimYaw = 0.0f, m_aimTime = 0.0f, m_railLook = 0.0f;
	float m_handHold[2] = {}, m_footHold[2] = {};                // 手足を合わせる強さ。左、右
	float m_contact = 1.0f;                                      // 今の姿勢に入ってからの、手足を合わせる強さ
	Vector3 m_shimmyGrip[2];
	bool m_shimmyHeld[2] = {};
	float m_shimmyWay = 0.0f;
	// 縁の掴まり: 手を支点に、腰と足がそれぞれ重りとして揺れる
	struct Weight { Vector3 at, speed, from; };
	Weight m_hangBody, m_hangLegs;
	bool m_hangSwings = false, m_flexing = false;
	float m_hangClock = 0.0f, m_hangRelease = 0.0f, m_hangLength = 0.0f, m_hangBelow = 0.5f, m_bow = 0.0f;
	Vector3 m_caught, m_hangPivot, m_hangBend, m_legSway;       // 掴んだ時の速さ、なめらかに追う支点、体と脚の振れ (軸 × 度)
	Vector3 m_flex, m_flexSpeed, m_flexFrom, m_flexVelocity, m_flexChange;
	float m_legLength = 0.0f, m_armLength = 0.0f;
	// 空中の手足: 付け根からの位置 (体の向きの空間) を、ばねで動かす。左手、右手、左足、右足。
	struct Limb { Vector3 at, speed; };
	Limb m_airLimb[4];
	float m_fist[2] = {};                                        // 指を曲げて握る強さ。左、右
	float m_block = 0.0f, m_blockWorst = -1.0f;                  // 台を避ける強さと、避け切れずに残った最大の重なり (m)
	std::string m_blockWhere;
	float m_blockTime = 0.0f;                                    // 2 cm より深く重なっていた時間
	bool m_airShaped = false, m_airLeft = false;
	float m_airClock = 0.0f, m_airReady = 0.0f, m_airShow = 0.0f, m_fallShown = 0.0f;
	Vector3 m_airVelocity, m_airPush;
	float m_slidePitch = 0.0f;                                   // 滑っている面の傾き (度)
	Vector3 m_smoothVelocity;                                    // 0.12 秒ならした速さ。今の速さとの差が加速
	float m_leanPitch = 0.0f, m_leanRoll = 0.0f, m_brake = 0.0f, m_landSink = 0.0f, m_landTime = 1.0f;
	float m_lookYaw = 0.0f, m_lookPitch = 0.0f, m_lookWeight = 0.0f, m_aim = 0.0f, m_railFeet = 0.0f;
	Vector3 m_hand;                                              // 糸を出す手 (World)
	bool m_handKnown = false;

	size_t m_leg = 0;
	float m_legTime = 0.0f, m_top = 0.0f;
	bool m_legStarted = false;
	float m_clock = 0.0f;                                        // 始めからの時間 (自動走行の記録に付ける)
};
REGISTER_SCRIPT("ParkourCharacter", ParkourCharacter)
