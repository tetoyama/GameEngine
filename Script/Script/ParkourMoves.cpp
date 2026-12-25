// ParkourCharacter の動き。物理の 1 歩ごとに、足元と壁を調べ、状態を選び、動かす。
#include "ParkourCharacter.h"
#include "ParkourMath.h"
#include "ParkourSpot.h"
#include "ParkourVaultPath.h"

#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"

using namespace parkour;

namespace {
constexpr float kReattach = 0.08f, kCoyote = 0.12f, kWallCoyote = 0.14f;
constexpr float kChain[] = {1.0f, 1.15f, 1.3f};
constexpr float kHang = 1.95f;             // ぶら下がった時の、足元から手までの高さ
constexpr float kHandRadius = 1.35f;       // 鉄棒から体の中心まで
constexpr float kRailEase = 0.4f;
float Limit(float value, float most){ return std::clamp(value, -most, most); }
}

// ---- 調べる ----
ParkourCharacter::Surface ParkourCharacter::Down(float reach) const {
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	constexpr float kLift = 0.08f, kThin = kRadius - 0.015f;
	const auto hit = physics.SphereCast(m_feet + kUp * (kThin + kLift), kThin, -kUp, reach + kLift);
	if(!hit || hit.distance <= 0.0f) return {};
	Surface result{true, hit.normal, hit.point, hit.distance - kLift};
	// 段の角では丸みの分だけ傾いて見えるので、面そのものの向きを確かめる。
	const Vector3 inward = Unit(Flat(m_feet - hit.point));
	for(const float side : {-0.012f, 0.012f}){
		const auto face = physics.Raycast(hit.point + inward * side + kUp * 0.05f, -kUp, 0.1f);
		if(face && face.distance > 0.0f && face.normal.y > result.normal.y) result.normal = face.normal;
	}
	return result;
}

ParkourCharacter::Surface ParkourCharacter::Wall(const Vector3& direction, float reach, float radius) const {
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const Vector3 origin = m_feet + kUp * (kHeight * 0.5f), aim = Unit(Flat(direction));
	const auto hit = physics.SphereCast(origin, radius, aim, reach);
	if(!hit || hit.distance <= 0.0f) return {};
	Vector3 normal = hit.normal;
	if(const auto face = physics.Raycast(origin, hit.point - origin, (hit.point - origin).length() + 0.05f); face && face.distance > 0.0f) normal = face.normal;
	if(std::fabs(normal.y) >= 0.5f) return {};
	normal = Unit(Flat(normal));
	return {true, normal, hit.point, Dot(origin - hit.point, normal) - kRadius};
}

// 前にある縁を探す。low と high は足元から見た縁の高さ。
ParkourCharacter::Ledge ParkourCharacter::FindLedge(const Vector3& direction, float reach, float low, float high) const {
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const Vector3 aim = Unit(Flat(direction));
	Ledge ledge;
	if(Dot(aim, aim) < 0.5f) return ledge;
	constexpr int kRows = 6;
	float nearest = reach + kRadius;
	for(int i = 0; i < kRows; ++i){
		const Vector3 origin = m_feet + kUp * (low + 0.12f + (high - low - 0.15f) * static_cast<float>(i) / (kRows - 1));
		const auto hit = physics.Raycast(origin, aim, nearest);
		if(!hit || hit.distance <= 0.0f || std::fabs(hit.normal.y) > 0.4f || hit.distance > nearest - 0.01f) continue;
		const Vector3 normal = Unit(Flat(hit.normal));
		const auto top = physics.Raycast(Vector3(hit.point.x, m_feet.y + high + 0.2f, hit.point.z) - normal * 0.08f, -kUp, high + 0.2f - low);
		if(!top || top.distance <= 0.001f || top.normal.y < kWalkable || top.point.y < hit.point.y - 0.06f) continue;
		nearest = hit.distance;
		ledge.found = true;
		ledge.edge = Vector3(hit.point.x, top.point.y, hit.point.z);
		ledge.normal = normal;
		ledge.height = top.point.y - m_feet.y;
		ledge.distance = Dot(m_feet - hit.point, normal) - kRadius;
	}
	if(!ledge.found) return ledge;
	// 奥行き。すぐ切れて、向こうの床が低すぎなければ、上に立たずに乗り越える。
	ledge.depth = 1.5f;
	for(float in = 0.2f; in < 1.5f; in += 0.1f){
		const auto top = physics.Raycast(ledge.edge - ledge.normal * in + kUp * 0.4f, -kUp, 0.65f);
		if(top) continue;
		ledge.depth = in - 0.1f;
		const auto floor = physics.Raycast(ledge.edge - ledge.normal * (in + kRadius) + kUp * 0.4f, -kUp, ledge.height + 2.4f);
		ledge.over = floor && floor.point.y <= m_feet.y + 0.3f;
		break;
	}
	return ledge;
}

bool ParkourCharacter::Headroom() const {
	return !PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).OverlapCapsule(m_feet + kUp * (kHeight * 0.5f + 0.04f), kRadius - 0.01f, kHeight - 0.05f);
}
bool ParkourCharacter::LowAhead() const {
	const Vector3 way = Unit(m_wish);
	if(Dot(way, way) < 0.5f) return false;
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const auto open = [&](float height){
		for(const float ahead : {0.0f, 0.125f, 0.25f}) if(physics.OverlapCapsule(m_feet + way * ahead + kUp * (height * 0.5f + 0.04f), kRadius - 0.01f, height - 0.03f)) return false;
		return true;
	};
	return !open(kHeight) && open(kLow);
}
bool ParkourCharacter::NearGround() const {
	const auto hit = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(m_feet + kUp * 0.1f, -kUp, 0.6f);
	return hit && hit.normal.y >= kWalkable;
}
const ParkourSpot* ParkourCharacter::Nearest(int kind, float reach, Vector3& point, Vector3& along) const {
	const ParkourSpot* best = nullptr;
	for(const ParkourSpot* spot : ParkourSpot::All()){
		if(static_cast<int>(spot->GetKind()) != kind || (spot == m_lastSpot && m_spotWait > 0.0f) || spot->Line().size() < 2) continue;
		const Vector3 from = m_feet + kUp * 1.2f;
		Vector3 direction;
		const Vector3 at = PointAt(spot->Line(), ClosestTo(spot->Line(), from), direction);
		if(const float gap = (at - from).length(); gap < reach){ reach = gap; best = spot; point = at; along = direction; }
	}
	return best;
}

// ---- 体 ----
void ParkourCharacter::Step(const Vector3& displacement, float dt){
	const CharacterMoveResult hit = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).MoveCharacter(displacement, dt);
	m_sides = hit.sides;
	m_above = hit.above;
	if(const auto* transform = GetComponent<TransformComponent>()) m_feet = transform->position;
}
void ParkourCharacter::Stand(bool tall){
	if(m_tall == tall) return;
	if(PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).ResizeCharacter(tall ? kHeight : kLow)) m_tall = tall;
}
void ParkourCharacter::Carry(float radiansPerSecond, float seconds){
	m_carryTurn = radiansPerSecond;
	m_carryTime = seconds;
}

void ParkourCharacter::TickTimers(float dt){
	for(float* timer : {&m_jumpBuffer, &m_slideBuffer, &m_coyote, &m_reattach, &m_chainTime, &m_carryTime, &m_spin, &m_spinWait, &m_slideWait, &m_wallWait, &m_wallCoyote,
		&m_kickedTime, &m_steerLock, &m_ledgeWait, &m_vaultGrace, &m_vaultAir, &m_spotWait, &m_wireWait}) *timer = (std::max)(*timer - dt, 0.0f);
	if(!m_slideHeld) m_slideReady = true;
	m_slideRelease = m_slideHeld ? 0.0f : m_slideRelease + dt;
	if(m_grounded){ m_spins = 0; m_wallTried = false; m_carryTime = 0.0f; m_kickedTime = 0.0f; }
	m_elapsed += dt;
	m_top = (std::max)(m_top, Planar(m_velocity));
}

void ParkourCharacter::FeelGround(){
	const bool free = m_move == Move::Ground || m_move == Move::Air || m_move == Move::Slide || m_move == Move::Roll || m_move == Move::HardLanding || m_move == Move::WallRun ||
		m_move == Move::WallCling || m_move == Move::WallSlide || (m_move == Move::Wire && m_wireShot > 0.0f);
	const bool before = m_grounded;
	m_grounded = false;
	if(!free || m_reattach > 0.0f || (!before && m_velocity.y > 0.5f)) return;
	const Surface floor = Down(before ? 0.3f : 0.05f);
	if(floor.found && floor.normal.y >= kWalkable){
		m_grounded = true;
		m_ground = floor.normal;
		return;
	}
	if(!before) return;
	m_ground = kUp;
	m_coyote = kCoyote;
	m_velocity.y = (std::min)(m_velocity.y, 0.0f);
	if(Planar(m_velocity) >= 6.5f) Carry(12.0f, kForever);      // 走って飛び出した勢いは保つ
}

void ParkourCharacter::Enter(Move move, const char* reason){
	static constexpr const char* kNames[] = {"ground", "air", "slide", "roll", "hard-landing", "wall-run", "wall-cling", "wall-slide", "vault", "hang", "climb", "pole", "vertical-pole", "rail", "wire"};
	if(!autopilot.empty() && move != m_move) Say(std::string("move ") + kNames[static_cast<int>(move)] + (reason ? std::string(" (") + reason + ")" : ""));
	if(move == Move::Air && m_move != Move::Air){ m_fall = 0.0f; m_stomp = false; }
	if(move != Move::Ground && move != Move::Air && move != Move::Slide) m_chain = 0;
	if(move == Move::Slide || move == Move::Roll) Stand(false);
	else if(m_move == Move::Slide || m_move == Move::Roll) Stand(true);
	m_move = move;
	m_elapsed = 0.0f;
}

// ---- 跳ぶ ----
void ParkourCharacter::Jump(float up, const char* sound){
	m_velocity.y = up;
	m_rising = up;
	m_jumpBuffer = m_coyote = m_wallCoyote = 0.0f;
	m_reattach = kReattach;
	m_grounded = false;
	if(m_move != Move::Air) Enter(Move::Air, "jump");
	m_fall = 0.0f;
	if(sound) AudioPlay(sound);
}
void ParkourCharacter::GroundJump(){
	// 着地してすぐ続けて跳ぶと、2 回目、3 回目と高くなる。
	m_vaultAir = 0.0f;
	m_chain = m_chainTime > 0.0f ? (m_chain + 1) % 3 : 0;
	const bool sliding = m_move == Move::Slide;
	const int chain = m_chain;
	if(sliding) Carry(1.0f, kForever);
	Jump(jumpSpeed * kChain[chain]);
	m_chain = chain;
}
void ParkourCharacter::WallKick(){
	const Vector3 planar = m_wallAlong * m_wallSpeed + m_wall * (wallKickOut * (std::max)(1.0f, m_wallSpeed / 10.0f));
	const float speed = Planar(planar);
	m_velocity = planar * (speed > 16.0f ? 16.0f / speed : 1.0f);
	m_facing = Unit(Flat(m_velocity), m_facing);
	m_kicked = m_wall;
	Jump(wallKickUp);
	m_kickedTime = 1.0f;
	m_wallWait = 0.25f;
	m_steerLock = 0.12f;
	m_kick = 0.24f;
	Carry(6.0f, 1.0f);
}

// ---- レール ----
bool ParkourCharacter::CatchRail(){
	if(m_jumpBuffer > 0.0f || m_reattach > 0.0f) return false;
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const ParkourSpot* best = nullptr;
	Vector3 way;
	const auto search = [&](const Vector3& feet){
		float nearest = railReach;
		for(const ParkourSpot* spot : ParkourSpot::All()){
			if(spot->GetKind() != ParkourSpot::Kind::Rail || spot->Line().size() < 2 || (spot == m_lastSpot && m_spotWait > 0.0f)) continue;
			const float along = ClosestTo(spot->Line(), feet);
			Vector3 tangent;
			const Vector3 at = PointAt(spot->Line(), along, tangent), to = at - feet;
			const float gap = to.length();
			if(gap >= nearest) continue;
			// 横へ離れていく所なら乗らない。上下と、レールに沿った速さは見ない。
			if(const Vector3 side = Along(Along(to, tangent), Unit(Along(kUp, tangent), kUp)); side.length() > 0.35f && Dot(m_velocity, Unit(side)) < -0.5f) continue;
			// 壁や床の向こうのレールへは吸い付かない。
			const Vector3 chest = m_feet + kUp * (kHeight * 0.6f), there = at + kUp * (kHeight * 0.6f);
			if(const auto wall = physics.Raycast(chest, there - chest, (there - chest).length()); wall && (there - chest).length() > 0.01f) continue;
			if(physics.OverlapCapsule(at + kUp * (kHeight * 0.5f + 0.1f), kRadius - 0.03f, kHeight - 0.1f)) continue;
			nearest = gap;
			best = spot;
			m_along = along;
			way = tangent;
		}
	};
	const float before = m_along;
	search(m_feet);
	if(!best && m_lastFeetKnown){                  // 速い時に、1 歩で通り過ぎた所
		const float moved = (m_feet - m_lastFeet).length();
		if(moved < 4.0f) for(int i = (std::min)(8, static_cast<int>(moved / 0.3f)), count = i + 1; i >= 1 && !best; --i) search(Vec3Lerp(m_lastFeet, m_feet, static_cast<float>(i) / static_cast<float>(count)));
	}
	if(!best){ m_along = before; return false; }
	// 進む向き: 空中で回った後は勢い、そうでなければ体の向き、入力、勢いの順に、はっきりしている物で決める。
	const float moving = Dot(m_velocity, way);
	float sign = 0.0f;
	const auto decide = [&](const Vector3& heading, float least){ if(const float along = Dot(heading, way); sign == 0.0f && std::fabs(along) > (std::max)(least, 0.1f * heading.length())) sign = along < 0.0f ? -1.0f : 1.0f; };
	if(m_move == Move::Air && m_spins > 0) decide(m_velocity, 0.5f);
	decide(m_facing, 0.0f);
	decide(m_wish, 0.0f);
	decide(m_velocity, 0.5f);
	m_spot = best;
	m_railSpeed = (sign == 0.0f ? 1.0f : sign) * std::clamp(std::fabs(moving), (std::min)(railMinSpeed, railMaxSpeed), railMaxSpeed);
	m_hop = m_railAsk = 0.0f;
	const float across = Dot(m_wish, Right(Unit(Flat(way * m_railSpeed))));
	m_railSide = std::fabs(across) < 0.4f ? 0.0f : across > 0.0f ? 1.0f : -1.0f;       // 倒したまま乗った分では、隣へ移らない
	m_from = m_feet;
	Enter(Move::Rail);
	AudioPlay("Landing Sound");
	return true;
}

// ---- 状態を選ぶ ----
bool ParkourCharacter::Transition(){
	const float speed = Planar(m_velocity), input = Planar(m_wish);
	const auto rail = [&]{ return CatchRail(); };
	const auto wire = [&]{
		if(!m_wireHeld || m_wireUsed || m_wireWait > 0.0f) return false;
		const auto* eye = GetComponent<TransformComponent>(m_camera);
		if(!eye) return false;
		const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
		const Vector3 chest = m_feet + kUp * 1.2f, view(std::sin(m_yaw), 0.0f, std::cos(m_yaw));
		const ParkourSpot* best = nullptr;
		float least = 0.45f;                    // 画面の中央から左右へ、これより外は選ばない
		for(const ParkourSpot* spot : ParkourSpot::All()){
			if(spot->GetKind() != ParkourSpot::Kind::Anchor || spot->Line().empty()) continue;
			const Vector3 to = spot->Line().front() - chest;
			const float distance = to.length(), ahead = Dot(to, view);
			if(to.y < 1.0f || distance > wireRange || distance < 2.5f || ahead < 1.0f) continue;
			const float side = std::fabs(Dot(to, Right(view))) / ahead;
			if(side >= least) continue;
			if(const auto wall = physics.Raycast(chest, to, distance); wall && wall.distance < distance - 0.6f) continue;
			least = side;
			best = spot;
		}
		if(!best) return false;
		m_spot = best;
		m_spotPoint = best->Line().front();
		m_wireShot = (std::max)(0.09f, (m_spotPoint - chest).length() / 160.0f);
		m_wireTime = 0.0f;
		m_wireUsed = true;
		Enter(Move::Wire);
		AudioPlay("Wire Sound");
		return true;
	};
	const auto roll = [&]{
		m_slideBuffer = 0.0f;
		m_slideReady = false;
		Enter(Move::Roll);
		AudioPlay("Roll Sound");
		return true;
	};

	switch(m_move){
	case Move::Ground:
		if(!m_grounded){ Enter(Move::Air); return true; }
		if(wire() || rail()) return true;
		if(m_vaultGrace > 0.0f && m_slideBuffer > 0.0f && m_jumpBuffer <= 0.0f){ m_vaultGrace = 0.0f; return roll(); }   // 乗り越えの直後
		if(m_jumpBuffer <= 0.0f && !m_slideHeld && input > 0.1f && m_ledgeWait <= 0.0f){
			const float reach = (std::max)(0.85f, speed * 0.2f);
			const Ledge ledge = FindLedge(m_wish, reach, 0.38f, vaultHeight);
			if(ledge.found && Dot(Unit(m_wish), ledge.normal) < -0.5f && ledge.distance <= (ledge.height > 1.33f ? (std::max)(0.75f, reach) : reach) && BeginVault(ledge)) return true;
		}
		if(speed < 4.0f) m_slideBuffer = 0.0f;                     // 遅い時の押下は歩きを選んだもの。後で滑り出さない
		if(m_jumpBuffer > 0.0f) return false;
		if((m_slideHeld || m_slideBuffer > 0.0f) && m_slideReady && speed >= 4.0f){ BeginSlide(false); return true; }
		if(m_slideHeld && LowAhead()){ BeginSlide(true); return true; }          // 低い所の手前
		return false;
	case Move::Slide: {
		const bool stand = Headroom();
		if(m_jumpBuffer > 0.0f && stand) return false;             // TickSlide で跳ぶ
		const bool under = m_slideHeld && LowAhead();
		if(m_grounded && !m_crouch && stand && !under && input > 0.1f && m_ledgeWait <= 0.0f && m_jumpBuffer <= 0.0f){       // 速い滑りは、走りと同じに乗り越える
			const float reach = (std::max)(0.85f, speed * 0.2f);
			const Ledge ledge = FindLedge(m_wish, reach, 0.38f, vaultHeight);
			// 下をくぐれる物は、くぐる。
			const bool blocked = ledge.found && PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).OverlapCapsule(ledge.edge - ledge.normal * 0.2f + kUp * (m_feet.y - ledge.edge.y + kLow * 0.5f + 0.04f), kRadius - 0.01f, kLow - 0.03f);
			if(blocked && Dot(Unit(m_wish), ledge.normal) < -0.5f && ledge.distance <= (ledge.height > 1.33f ? (std::max)(0.75f, reach) : reach) && BeginVault(ledge)) return true;
		}
		if(!m_grounded && m_coyote <= 0.0f){
			if(!Headroom()) return false;
			Carry(1.0f, kForever);
			Enter(Move::Air);
			return true;
		}
		if(rail()) return true;
		const bool flowing = m_slideStomp && m_grounded && Along(m_velocity, m_ground).y < -0.05f * speed;
		const bool stopped = m_grounded && (m_crouch || speed <= 2.2f) && !under;          // 頭の上が空いていれば立つ
		if(stand && (stopped || (m_slideRelease >= 0.2f && !flowing))){
			m_steer = speed > 1.0f;
			if(!m_grounded) Carry(1.0f, kForever);
			Enter(m_grounded ? Move::Ground : Move::Air);
			return true;
		}
		return false;
	}
	case Move::Roll:
		if(!m_grounded && m_coyote <= 0.0f && Headroom()){ Carry(12.0f, kForever); Enter(Move::Air); return true; }
		if(m_elapsed < kRollSeconds) return false;
		if(!Headroom()){ BeginSlide(true); return true; }
		if(speed > 1.0f) m_velocity = m_velocity * ((speed + (std::min)(speed * 0.25f, 1.5f)) / speed);
		m_steer = true;
		Enter(Move::Ground);
		return true;
	case Move::HardLanding:
		if(!m_grounded){ Enter(Move::Air); return true; }
		if(m_slideBuffer > 0.0f && m_elapsed < 0.14f) return roll();
		if(m_elapsed < kHardLandingSeconds) return false;
		m_steer = speed > 1.0f;
		Enter(Move::Ground);
		return true;
	case Move::Air:
		if(m_grounded){
			Land();
			return true;
		}
		return wire() || rail() || AirTransition();
	case Move::WallRun: case Move::WallCling: case Move::WallSlide:
		if(m_grounded){ Land(); return true; }
		return wire();
	case Move::Pole: case Move::Hang: case Move::VerticalPole:
		return m_elapsed > 0.2f && wire();
	default:
		return false;
	}
}

void ParkourCharacter::Land(){
	const float scale = kChain[m_chain], impact = (std::min)(m_fall, (std::max)(-Dot(m_velocity, m_ground), 0.0f)), hard = 1.0588f * jumpSpeed * scale;
	const float downhill = std::sqrt((std::max)(1.0f - m_ground.y * m_ground.y, 0.0f));
	m_velocity.y = 0.0f;
	m_chainTime = 0.14f;
	m_rising = 0.0f;
	const float speed = Planar(m_velocity);
	m_steer = speed > 1.0f;
	m_kick = -0.22f * std::clamp(impact / 12.0f, 0.0f, 1.0f);
	m_landSink = std::clamp((impact - 2.0f) * 0.018f, 0.0f, 0.16f);      // 膝を曲げて沈む深さ
	m_landTime = 0.0f;
	if(m_stomp && downhill > 0.17f){                 // 坂へ踏み付けると、そのまま滑り出す
		const Vector3 slope = Unit(Flat(m_ground));
		m_velocity = slope * (std::max)(speed, 8.0f);
		m_slideReady = m_crouch = m_slideSpent = false;
		m_slideStomp = true;
		m_slideRelease = 0.0f;
		Enter(Move::Slide, "stomp");
		return;
	}
	const bool rollOut = m_vaultRoll && m_elapsed < 0.5f;       // 乗り越えから、すぐ着いた時だけ
	m_vaultRoll = false;
	if(rollOut || (impact > hard && m_slideBuffer > 0.0f)){
		m_slideBuffer = 0.0f;
		m_slideReady = false;
		m_vaultRolled = rollOut;
		Enter(Move::Roll);
		AudioPlay("Roll Sound");
		return;
	}
	if(impact > hard){
		m_velocity = m_velocity * 0.9f;
		m_shake = std::clamp((impact - 5.0f) / 13.0f, 0.0f, 1.0f);
		m_shakeTime = 0.0f;
		m_chain = 0;
		Enter(Move::HardLanding);
	}
	else Enter(Move::Ground);
	if(impact > 3.0f) AudioPlay("Landing Sound");
}

bool ParkourCharacter::AirTransition(){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const float speed = Planar(m_velocity), input = Planar(m_wish), falling = (std::max)(-m_velocity.y, 0.0f);
	const Vector3 heading = Unit(input > 0.1f ? m_wish : Flat(m_velocity), m_facing);
	const auto landsWithin = [&](float seconds){ return m_velocity.y < 0.0f && Down(falling * seconds + 0.5f * gravity * seconds * seconds + 0.05f).found; };
	const auto blocked = [&](const Vector3& normal){ return m_kickedTime > 0.0f && Dot(normal, m_kicked) > kWalkable; };

	if(m_jumpBuffer > 0.0f && m_coyote <= 0.0f){
		if(m_wallCoyote > 0.0f){ WallKick(); return true; }
		const Surface wall = Wall(heading, 0.3f, 0.2f);
		if(wall.found && wall.gap < 0.15f && !blocked(wall.normal) && !NearGround()){
			m_wall = wall.normal;
			m_wallAlong = Along(Flat(m_velocity), wall.normal);
			m_wallSpeed = Planar(m_wallAlong);
			m_wallAlong = Unit(m_wallAlong);
			WallKick();
			return true;
		}
		if(landsWithin(0.22f)) m_jumpBuffer = (std::max)(m_jumpBuffer, 0.05f);       // 着地まで覚えておく
		else if(m_spins < 2 && m_spinWait <= 0.0f && !m_stomp){
			++m_spins;
			m_spin = kSpinSeconds;
			m_spinShown = 0.0f;
			m_spinWait = 0.65f;
			m_jumpBuffer = 0.0f;
			m_velocity.y = (std::max)(m_velocity.y, 1.71f);
			m_fall = 0.0f;
			AudioPlay("Roll Sound");
		}
	}
	if(m_slideBuffer > 0.0f && m_vaultAir > 0.0f && !m_vaultRoll){        // 乗り越えて出た直後: 踏み付けではなく、早く降りてロール
		m_vaultRoll = true;
		m_slideBuffer = m_reattach = 0.0f;
		m_slideReady = false;
		m_velocity.y = (std::min)(m_velocity.y, -RollFall());
	}
	if(m_slideBuffer > 0.0f && !m_stomp && m_slideReady && !landsWithin(0.22f)){
		m_stomp = true;
		m_slideBuffer = 0.0f;
		m_slideReady = false;
		m_rising = 0.0f;
	}

	Vector3 point, along;
	if(m_jumpBuffer <= 0.0f && m_reattach <= 0.0f && !m_stomp){
		if(const ParkourSpot* pole = Nearest(static_cast<int>(ParkourSpot::Kind::VerticalPole), 0.85f, point, along)){
			m_spot = pole;
			m_along = ClosestTo(pole->Line(), m_feet + kUp * 1.0f);
			m_facing = Unit(Flat(point - m_feet), m_facing);
			m_spinSpeed = 0.0f;
			Enter(Move::VerticalPole);
			return true;
		}
		if(const ParkourSpot* pole = Nearest(static_cast<int>(ParkourSpot::Kind::Pole), 1.7f, point, along)){
			const Vector3 chest = m_feet + kUp * 1.2f;
			const auto wall = physics.Raycast(chest, point - chest, (point - chest).length());
			if(!wall || wall.distance > (point - chest).length() - 0.35f){
				m_spot = pole;
				m_spotPoint = point;
				// 体は、見ている側 (後ろへ倒していれば逆) を向いて掴まる。回る向きは勢いのまま。
				m_backHeld = m_stick.y < -0.3f;
				const Vector3 view = Vector3(std::sin(m_yaw), 0.0f, std::cos(m_yaw)) * (m_backHeld ? -1.0f : 1.0f);
				m_spotSide = Unit(Vec3Cross(along, kUp));                                  // 棒に直交する水平の向き
				const float seen = Dot(m_spotSide, view);
				if((std::fabs(seen) > 0.05f ? seen : Dot(m_spotSide, speed > 0.5f ? Flat(m_velocity) : m_facing)) < 0.0f) m_spotSide = -m_spotSide;
				const Vector3 body = m_feet + kUp * (kHang - kHandRadius) - point;
				m_angle = std::atan2(Dot(body, m_spotSide), -body.y);
				const Vector3 tangent = m_spotSide * std::cos(m_angle) + kUp * std::sin(m_angle);
				m_spinSpeed = Limit(Dot(m_velocity, tangent) / kHandRadius * 2.0f, poleSwing * kRadian);
				m_poleView = 1.0f;
				m_poleFace = std::cos(m_angle) >= 0.0f ? 1.0f : -1.0f;
				m_poleGrip = std::fabs(m_spinSpeed) > 0.01f ? (m_spinSpeed > 0.0f ? 1.0f : -1.0f) : m_poleFace;
				m_regrip = kForever;
				m_launch = m_spotSide * (m_spinSpeed * std::cos(m_angle) < 0.0f ? -1.0f : 1.0f);
				// カメラは、体の前へ回す。後ろへ倒しながら掴まった時は、反対側へ回り込む。
				m_recenter = false;
				m_poleLook = std::clamp(std::remainder(m_yaw + (m_backHeld ? 180.0f * kRadian : 0.0f) - std::atan2(m_spotSide.x, m_spotSide.z), 360.0f * kRadian), -15.0f * kRadian, 15.0f * kRadian);
				m_facing = m_spotSide * m_poleFace;
				m_from = m_feet;
				Enter(Move::Pole);
				AudioPlay("Grab Sound");
				return true;
			}
		}
	}
	const bool carried = m_carryTime > 0.0f;
	if(m_velocity.y > 0.1f && !carried) return false;
	if(input > 0.2f && !m_slideHeld && m_ledgeWait <= 0.0f && m_jumpBuffer <= 0.0f){
		const Ledge ledge = FindLedge(m_wish, 0.9f, -0.5f, kHang + 0.45f);
		if(ledge.found && Dot(Unit(m_wish), ledge.normal) < -0.35f){
			if(TryHang(ledge)) return true;
			if(ledge.height < kHang - 0.45f && ledge.height > 0.1f && ledge.distance < (std::max)(0.35f, speed * 0.1f) && BeginVault(ledge)) return true;
		}
	}
	if(m_velocity.y > 0.1f || m_wallWait > 0.0f || m_stomp || NearGround()) return false;

	// 壁。速ければ走り、正面なら駆け上がって張り付く。
	if(speed >= 3.6f){
		Surface best;
		for(const Vector3& side : {Unit(Flat(m_velocity)), Right(m_facing), -Right(m_facing)}){
			const Surface wall = Wall(side, 0.8f, 0.2f);
			if(wall.found && !blocked(wall.normal) && (!best.found || wall.gap < best.gap)) best = wall;
		}
		if(best.found){
			const Vector3 tangent = Along(Flat(m_velocity), best.normal);
			if(Planar(tangent) >= 0.35f * speed && Dot(m_wish, best.normal) < 0.6f){
				m_wall = best.normal;
				m_wallAlong = Unit(tangent);
				m_wallSpeed = (std::max)(speed, 3.6f);
				m_stall = 0.0f;
				m_wallRan = true;
				Enter(Move::WallRun);
				return true;
			}
		}
	}
	const Surface wall = Wall(heading, 0.25f, 0.2f);
	if(wall.found && wall.gap < 0.12f && !blocked(wall.normal) && Dot(heading, wall.normal) < (input > 0.1f ? -0.2f : -0.5f)){
		m_wall = wall.normal;
		m_wallAlong = Along(Flat(m_velocity), wall.normal);
		m_wallSpeed = Planar(m_wallAlong);
		m_wallAlong = Unit(m_wallAlong);
		m_facing = -wall.normal;
		m_wallRan = false;
		Enter(m_wallTried || input < 0.1f ? Move::WallSlide : Move::WallCling);
		m_wallTried = true;
		return true;
	}
	return false;
}

// ---- 地上 ----
void ParkourCharacter::TickGround(float dt){
	if(m_jumpBuffer > 0.0f && Headroom()){ GroundJump(); TickAir(dt); return; }
	const float input = (std::min)(Planar(m_wish), 1.0f), speed = Planar(m_velocity);
	Vector3 planar;
	if(input > 0.05f){
		float wanted = moveSpeed * input;
		if(m_slideHeld) wanted = (std::min)(wanted, 2.0f);
		else if(m_dash) wanted = Approach((std::max)(speed, wanted), dashSpeed, dashAcceleration * dt);
		else if(speed > wanted) wanted = Approach(speed, wanted, 14.0f * dt);
		Vector3 direction = Unit(m_wish);
		if(m_steer){
			const Vector3 before = Unit(Flat(m_velocity), direction);
			const Vector3 turned = Turn(before, direction, (360.0f + 180.0f * input) * kRadian * dt);
			if(Dot(turned, direction) > 0.999f) m_steer = false;
			direction = turned;
		}
		m_facing = direction;
		planar = direction * wanted;
	}
	else m_steer = false;
	// 坂に沿って進み、離れないように足元へ押し付ける。
	Vector3 slope = Along(planar, m_ground);
	slope = Unit(slope) * Planar(planar);
	const Vector3 before = m_feet;
	Step(slope * dt - kUp * (0.3f * (std::min)(1.0f, 0.05f + Planar(planar) * 0.15f)), dt);
	m_velocity = planar;
	if(m_sides && Planar(planar) > 0.1f){              // 壁に当たった分の速さは残さない
		const float moved = Dot(Flat(m_feet - before), Unit(planar)) / dt;
		if(moved < Planar(planar) * 0.7f) m_velocity = Unit(planar) * (std::max)(moved, 0.0f);
	}
}

void ParkourCharacter::BeginSlide(bool crouch){
	const float speed = Planar(m_velocity);
	m_crouch = crouch || speed < 4.0f;
	m_slideReady = m_slideSpent = m_slideStomp = false;
	m_slideBuffer = m_slideRelease = 0.0f;
	const Vector3 right = Right(Unit(Flat(m_velocity), m_facing));
	const float steer = Dot(m_wish, right), drift = Dot(m_velocity, right);
	m_slideMirror = std::fabs(steer) > 0.3f ? steer < 0.0f : std::fabs(drift) > 0.75f ? drift < 0.0f : !m_slideMirror;
	if(!m_crouch){
		float faster = speed;
		if(m_slideWait <= 0.0f){ faster = (std::max)(speed, (std::min)(speed + 1.5f, dashSpeed + 1.5f)); m_slideWait = 0.8f; }       // 連打しても、全力の速さ + 1.5 まで
		m_velocity = m_velocity * ((std::min)(faster, slideMaxSpeed) / speed);
	}
	Enter(Move::Slide, m_crouch ? "crouch" : nullptr);
	if(!m_crouch) AudioPlay("Roll Sound");
}

void ParkourCharacter::TickSlide(float dt){
	if(m_jumpBuffer > 0.0f && Headroom()){ GroundJump(); TickAir(dt); return; }
	float speed = Planar(m_velocity);
	const float input = (std::min)(Planar(m_wish), 1.0f);
	Vector3 direction = Unit(Flat(m_velocity), m_facing);
	if(m_grounded && !m_crouch && speed <= 2.2f){ m_crouch = m_slideSpent = true; Say("slide to crouch"); }
	if(input < 0.1f || m_slideBuffer > 0.0f) m_slideSpent = false;
	if(m_grounded && m_crouch && !m_slideSpent && m_slideWait <= 0.0f && input >= 0.3f && m_jumpBuffer <= 0.0f){       // しゃがみから滑り出す
		const Vector3 toward = Unit(m_wish);
		const float drift = Dot(m_velocity, Right(toward));
		m_slideMirror = std::fabs(drift) > 0.75f ? drift < 0.0f : !m_slideMirror;
		speed = (std::min)((std::max)(speed, (std::max)(4.0f, moveSpeed) + 1.5f), (std::max)(slideMaxSpeed, 4.0f));
		direction = toward;
		m_crouch = false;
		m_slideWait = 0.8f;
		m_slideBuffer = m_slideRelease = 0.0f;
		Say("crouch to slide");
		AudioPlay("Roll Sound");
	}
	if(m_grounded && m_crouch){
		const Vector3 gap = Flat(m_wish) * 1.8f - Flat(m_velocity);
		const float length = gap.length(), most = 12.0f * dt;
		const Vector3 planar = Flat(m_velocity) + (length > most ? gap * (most / length) : gap);
		speed = Planar(planar);
		if(speed > 0.05f) direction = Unit(planar);
	}else{
		const float ahead = Dot(m_wish, direction);
		if(m_grounded && ahead < -0.25f) speed = Approach(speed, 0.0f, 12.0f * -ahead * dt);
		else if(input > 0.1f) direction = Turn(direction, Unit(m_wish), 1.0f * dt);
		if(m_grounded){
			const float downhill = -Unit(Along(direction, m_ground)).y;      // 下りの間は減速しない
			if(downhill > 0.001f && ahead >= -0.25f) speed += 12.0f * downhill * dt;
			else speed = Approach(speed, 0.0f, (slideDeceleration + 12.0f * (std::max)(-downhill, 0.0f)) * dt);
		}
		speed = (std::min)(speed, slideMaxSpeed);
	}
	m_facing = direction;
	m_velocity = direction * speed;
	const Vector3 before = m_feet;
	Step(Unit(Along(m_velocity, m_ground)) * (speed * dt) - kUp * (m_grounded ? 0.25f : 0.1f), dt);
	if(m_sides && speed > 0.1f && Dot(Flat(m_feet - before), direction) < speed * dt * 0.5f) m_velocity = direction * (speed * 0.5f);
}

void ParkourCharacter::TickRoll(float dt){
	const float input = (std::min)(Planar(m_wish), 1.0f);
	float speed = (std::min)(Planar(m_velocity), 11.5f);
	Vector3 direction = Unit(Flat(m_velocity), m_facing);
	if(m_move == Move::Roll && input > 0.05f){
		direction = Turn(direction, Unit(m_wish), 900.0f * kRadian * dt);
		speed = (std::max)(speed, Approach(speed, dashSpeed * input, dashSpeed / 0.2f * dt));
	}
	else if(m_move == Move::HardLanding) speed = Approach(speed, 0.0f, 6.0f * dt);
	m_facing = direction;
	const float fall = m_velocity.y;
	m_velocity = direction * speed;
	if(m_grounded) Step(Unit(Along(m_velocity, m_ground)) * (speed * dt) - kUp * 0.2f, dt);
	else{   // 端から出たら、押し付けずに落ち始める
		m_velocity.y = (std::min)(fall, 0.0f) - gravity * dt;
		Step(m_velocity * dt, dt);
	}
}

// ---- 空中 ----
void ParkourCharacter::Fly(float dt){
	const float input = (std::min)(Planar(m_wish), 1.0f);
	Vector3 planar = Flat(m_velocity);
	float speed = Planar(planar);
	if(m_steerLock <= 0.0f){
		const Vector3 wish = Unit(m_wish);
		if(m_carryTime > 0.0f && input > 0.05f && speed < moveSpeed * input && Dot(planar, wish) > -0.5f * speed) m_carryTime = 0.0f;     // 残す勢いはもう無い
		if(m_carryTime > 0.0f){
			if(input > 0.05f && speed > 0.01f){
				if(Dot(planar, wish) <= -0.5f * speed) planar += wish * (std::min)(18.0f * input * dt, -Dot(planar, wish));
				else{ m_facing = Turn(planar, wish, m_carryTurn * dt); planar = m_facing * speed; }
			}
		}
		else if(input > 0.05f){
			m_facing = wish;
			planar = wish * (m_dash ? Approach((std::max)(speed, moveSpeed * input), dashSpeed, 10.0f * dt) : moveSpeed * input);
		}
		else planar = Vector3();
	}
	if(m_stomp) m_velocity.y = -24.0f;
	else{
		if(m_rising > 0.0f){
			if(m_velocity.y <= 0.0f) m_rising = 0.0f;
			else if(!m_jumpHeld && m_velocity.y > m_rising * 0.592f){ m_velocity.y = m_rising * 0.592f; m_rising = 0.0f; }
		}
		m_velocity.y = (std::max)(m_velocity.y - gravity * dt, -60.0f);
	}
	m_velocity = Vector3(planar.x, m_velocity.y, planar.z);
	// 立てない急な斜面では、めり込む分を消して滑り落ちる。
	if(m_velocity.y < 0.0f) if(const Surface floor = Down(0.05f); floor.found && floor.normal.y < kWalkable && floor.normal.y > 0.05f){
		const float into = Dot(m_velocity, floor.normal);
		if(into < 0.0f) m_velocity -= floor.normal * into;
	}
	const Vector3 before = m_feet;
	Step(m_velocity * dt, dt);
	const Vector3 moved = (m_feet - before) / dt;
	if(m_above && m_velocity.y > 0.0f) m_velocity.y = m_rising = 0.0f;
	if(m_sides){ m_velocity.x = moved.x; m_velocity.z = moved.z; }
	if(m_velocity.y < 0.0f && moved.y > m_velocity.y * 0.1f && m_elapsed > 0.1f) m_velocity.y = (std::max)(m_velocity.y, -2.0f);        // 角に乗って落ちられない
	m_fall = (std::max)(m_fall, -m_velocity.y);
}
void ParkourCharacter::TickAir(float dt){
	if(m_jumpBuffer > 0.0f && m_coyote > 0.0f) GroundJump();
	Fly(dt);
}

// ---- 壁 ----
void ParkourCharacter::TickWall(float dt){
	if(m_jumpBuffer > 0.0f){ WallKick(); Fly(dt); return; }
	const bool run = m_move == Move::WallRun;
	const auto leave = [&](const char* why){
		m_velocity = run ? m_wallAlong * m_wallSpeed : Vector3(0.0f, m_velocity.y, 0.0f);
		m_wallCoyote = kWallCoyote;
		m_wallWait = 0.12f;
		Carry(6.0f, 1.0f);
		Enter(Move::Air, why);
		Fly(dt);
	};
	const Surface wall = Wall(-m_wall, run ? 0.8f : 0.35f, 0.2f);
	if(!wall.found) return leave("lost");
	if(Dot(wall.normal, m_wall) < 0.5f) return leave("corner");
	m_wall = wall.normal;
	m_spotPoint = wall.point;
	const float hold = Limit(wall.gap - 0.02f, 4.0f * dt);
	if(!run){
		const float outward = Dot(m_wish, m_wall);
		if(outward > 0.35f) return leave("steered");
		if(outward < -0.2f && !m_slideHeld && m_ledgeWait <= 0.0f && m_elapsed > 0.1f){
			m_velocity.y = (std::min)(m_velocity.y, 0.0f);
			if(TryHang(FindLedge(-m_wall, 0.6f, kHang - 0.5f, kHang + 0.45f))) return;
		}
		m_facing = -m_wall;
		if(m_move == Move::WallCling){
			m_velocity = Vector3(0.0f, m_elapsed < 0.24f ? 1.75f : 0.0f, 0.0f);
			if(m_elapsed >= 0.4f) Enter(Move::WallSlide);
		}
		else m_velocity = Vector3(0.0f, m_velocity.y < -2.5f ? Approach(m_velocity.y, -2.5f, 30.0f * dt) : (std::max)(m_velocity.y - gravity * 0.5f * dt, -2.5f), 0.0f);
		m_fall = -m_velocity.y;
		Step(m_velocity * dt - m_wall * hold, dt);
		return;
	}
	if(std::fabs(m_stick.x) > 0.5f && Dot(m_wish, m_wall) > 0.6f) return leave("steered");
	if(NearGround()) return leave("ground");
	m_wallAlong = Unit(Along(m_wallAlong, m_wall), m_wallAlong);
	if(Dot(m_wish, m_wallAlong) < -0.25f) m_wallSpeed = Approach(m_wallSpeed, 0.0f, 24.0f * dt);
	else if(m_wallSpeed < wallRunSpeed) m_wallSpeed = Approach(m_wallSpeed, wallRunSpeed, 10.0f * dt);
	if(m_wallSpeed < 3.6f) return leave("slow");
	// 頭の高さに壁があれば落ちない。
	const bool head = static_cast<bool>(PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(m_feet + kUp * 1.5f, -m_wall, wall.gap + kRadius + 0.3f));
	m_velocity.y = head ? 0.0f : (std::max)((std::min)(m_velocity.y, 0.0f) - gravity * 0.5f * dt, -2.5f);
	m_fall = 0.0f;
	m_facing = m_wallAlong;
	const Vector3 before = m_feet;
	m_velocity = m_wallAlong * m_wallSpeed + kUp * m_velocity.y;
	Step(m_velocity * dt - m_wall * hold, dt);
	m_stall = Dot(m_feet - before, m_wallAlong) < m_wallSpeed * dt * 0.9f ? m_stall + dt : 0.0f;
	if(m_stall >= 0.06f){ m_wallSpeed = (std::max)(Dot(m_feet - before, m_wallAlong) / dt, 0.0f); leave("stalled"); }
}

// ---- 縁 ----
bool ParkourCharacter::TryHang(const Ledge& ledge){
	if(!ledge.found || m_velocity.y > 0.1f || ledge.height < kHang - 0.45f || ledge.height > kHang + 0.45f || ledge.distance > 0.35f || NearGround()) return false;
	// 上がふさがった細い段は、登れないので掴まない。
	if(PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(ledge.edge - ledge.normal * 0.1f + kUp * 0.05f, kUp, 0.6f)) return false;
	m_ledge = ledge;
	m_caught = m_velocity;              // 掴んだ勢いは、体の揺れになる
	m_velocity = Vector3();
	m_facing = -ledge.normal;
	m_hangNeutral = false;
	m_hangPush = m_shimmy = 0.0f;
	Enter(Move::Hang);
	AudioPlay("Grab Sound");
	return true;
}

bool ParkourCharacter::BeginVault(const Ledge& ledge){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const bool high = ledge.height > kHighVault;
	const float in = high ? kRadius + 0.12f : ledge.over ? ledge.depth + kRadius + 0.12f : kRadius + (ledge.depth > 1.4f ? 0.7f : 0.35f);
	m_to = ledge.edge - ledge.normal * in + kUp * 0.03f;
	// 通り道: 縁の上と、行き先。立てる高さが無ければ越えない。
	const Vector3 centre = kUp * (kHeight * 0.5f + 0.03f), lip = ledge.edge + ledge.normal * (kRadius + 0.05f) + kUp * 0.03f;
	const bool blocked = physics.OverlapCapsule(m_to + centre, kRadius - 0.02f, kHeight - 0.08f) || (!ledge.over && !high && ledge.depth < 0.35f) ||
		physics.OverlapCapsule(lip + centre, kRadius - 0.03f, kHeight - 0.08f);
	if(blocked){ m_ledgeWait = 0.3f; return false; }
	m_ledge = ledge;
	m_from = m_feet;
	m_vaultSpeed = (std::max)(Planar(m_velocity), 3.0f);
	const float approach = Planar(lip - m_feet), climb = (std::max)(ledge.height + 0.03f, 0.0f);
	m_vaultRise = high ? 0.8f : (std::max)((std::max)(climb / 6.5f, 0.12f), approach / m_vaultSpeed);
	m_vaultPhase = 0;
	m_vaultRoll = false;
	const auto beyond = physics.Raycast(m_to + kUp * 0.3f, -kUp, ledge.height + 0.8f);
	m_vaultKind = high ? 3 : !ledge.over ? 2 : beyond ? 1 : 0;
	if(high){
		m_ledge.over = false;             // 登って、上に立つ
		m_highFrame = m_highFrom = (std::min)(VaultFrame(kVaultPaths[3], Dot(m_feet - ledge.edge, -ledge.normal)), 16.0f);
	}
	m_vaultFloor = beyond ? m_to.y + 0.3f - beyond.distance : ledge.edge.y - 1.0f;
	m_vaultAlong = Dot(m_feet - ledge.edge, -ledge.normal);
	m_facing = -ledge.normal;
	Enter(Move::Vault, high ? "high" : ledge.over ? "over" : "mount");
	AudioPlay("Grab Sound");
	return true;
}

// 0.14 秒ほどで床に着く、下向きの速さ。
float ParkourCharacter::RollFall() const {
	const Surface floor = Down(3.0f);
	return floor.found ? std::clamp((std::max)(floor.gap, 0.0f) / 0.14f - 0.5f * gravity * 0.14f, 0.0f, 8.5f) : 0.0f;
}

// 手を着いて体が浮き始めた後か、もう上にいる時だけ。跳んだ弧が手前へ落ちず、始めの間ぶつからないことも確かめる。
bool ParkourCharacter::JumpOutOfVault(){
	const Vector3 forward = -m_ledge.normal;
	const float past = Dot(m_feet - m_ledge.edge, forward), over = m_feet.y - m_ledge.edge.y;
	const bool gone = m_ledge.over && past >= m_ledge.depth + kRadius;
	const bool above = past >= -kRadius && (gone || over >= -0.02f), planted = m_elapsed >= 0.45f * m_vaultRise && m_feet.y - m_from.y >= 0.1f;
	if(!above && !planted) return false;
	const float launch = jumpSpeed * (m_jumpHeld ? 1.0f : 0.592f);
	if(!gone){
		const float square = launch * launch + 2.0f * gravity * over;
		if(square < 0.0f || past + m_vaultSpeed * (launch + std::sqrt(square)) / gravity < -0.5f * kRadius) return false;
	}
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const float apex = launch / gravity;
	for(float time = 0.025f; ; time += 0.025f){
		const float t = (std::min)(time, apex), rise = launch * t - 0.5f * gravity * t * t;
		if(physics.OverlapCapsule(m_feet + forward * (m_vaultSpeed * t) + kUp * (rise + kHeight * 0.5f + 0.03f), kRadius - 0.02f, kHeight - 0.08f)) return false;
		if(t >= apex || (t >= 0.1f && (gone || over + rise >= 0.0f))) break;
	}
	Say(m_vaultPhase == 0 ? "vault jump cancel (rising)" : "vault jump cancel");
	m_velocity = forward * m_vaultSpeed;
	m_vaultRoll = false;
	Carry(2.0f, kForever);
	m_ledgeWait = 0.1f;
	Jump(jumpSpeed);
	return true;
}

// 体が上に乗っていれば、その場でロール。柵なら向こう側へ抜けてから、0.14 秒ほどで床に着く速さで降りてロール。
bool ParkourCharacter::RollOutOfVault(){
	const Vector3 forward = -m_ledge.normal;
	const float past = Dot(m_feet - m_ledge.edge, forward);
	if(!m_ledge.over){
		// 足が上面に着いていれば、勢いで縁を越える少し手前からでもよい。
		const float over = m_feet.y - m_ledge.edge.y;
		if(past >= 0.0f ? over < -0.02f : over < 0.01f || past < -0.4f || past + m_vaultSpeed * 0.05f < 0.0f) return false;
		if(past < 0.0f) Step(forward * (0.02f - past), 1.0f / 60.0f);
		LeaveVault();
		return true;
	}
	if(m_vaultPhase == 0 || past < m_ledge.depth + kRadius) return false;
	const Surface floor = Down(3.0f);
	const float down = floor.found ? RollFall() : 8.5f;
	if(floor.found && floor.gap < 0.06f){ LeaveVault(); return true; }
	const float input = Planar(m_wish);
	m_velocity = (input > 0.05f && Dot(m_wish, forward) > 0.0f ? Unit(m_wish) : forward) * m_vaultSpeed;
	m_velocity.y = -down;
	m_ledgeWait = 0.1f;
	m_reattach = 0.0f;
	m_vaultAir = 0.5f;
	Carry(12.0f, kForever);
	Enter(Move::Air, "roll out");        // m_vaultRoll を残したまま、着地で取る
	return true;
}

void ParkourCharacter::LeaveVault(){
	const Vector3 forward = -m_ledge.normal;
	Vector3 wish = m_wish;
	wish -= forward * (std::min)(Dot(wish, forward), 0.0f);
	const bool moving = Planar(wish) > 0.05f;
	m_velocity = (moving ? Unit(wish) : forward) * (m_vaultSpeed * (moving || m_ledge.height <= 1.33f ? 1.0f : 0.8f));
	m_ledgeWait = 0.1f;
	m_steer = m_grounded = true;
	if(m_vaultRoll){
		m_vaultRoll = false;
		m_slideBuffer = 0.0f;
		m_slideReady = false;
		m_vaultRolled = true;
		Enter(Move::Roll, "vault");
		AudioPlay("Roll Sound");
		return;
	}
	m_vaultGrace = 0.15f;
	Enter(Move::Ground);
}

Vector3 ParkourCharacter::HighBody() const {
	const Vector3 forward = -m_ledge.normal;
	const VaultPathPoint start = HighRoot(m_highFrom, m_ledge.edge.y - m_from.y), now = HighRoot(m_highFrame, m_ledge.edge.y - m_from.y);
	const auto place = [&](const VaultPathPoint& p){ return Vector3(m_ledge.edge.x, m_from.y + p.height, m_ledge.edge.z) + forward * p.along; };
	// 始めの位置とのずれは、縁を掴むまでに消す。
	return place(now) + (m_from - place(start)) * (1.0f - Smooth((m_highFrame - m_highFrom) / (kHighGrab - m_highFrom)));
}
// 高い台: 踏み切って両手で縁を掴み、体を引き上げて上に立つ。見せる体はクリップの道すじ、当たりの体は台の角を避けて付いて行く。
void ParkourCharacter::TickHighVault(float dt){
	const Vector3 forward = -m_ledge.normal, before = m_feet;
	const float rate = m_highFrame < kHighGrab ? std::clamp(m_vaultSpeed / 4.8f, 1.2f, 2.0f) : m_vaultRoll ? 2.2f : 1.6f;
	m_highFrame = (std::min)(m_highFrame + 30.0f * rate * dt, 72.0f);
	const Vector3 body = HighBody();
	const float past = Dot(body - m_ledge.edge, forward), top = m_ledge.edge.y + 0.03f, lift = Smooth((m_highFrame - 38.0f) / 12.0f);
	const bool clear = m_feet.y > m_ledge.edge.y - 0.01f;
	Vector3 want = body;
	want.y = (std::max)(body.y, m_from.y) + (top - (std::max)(body.y, m_from.y)) * lift;
	if(!clear) want -= forward * (std::max)(past + kRadius + 0.04f, 0.0f);
	const Vector3 gap = want - m_feet;
	const float most = 9.0f * dt, length = gap.length();
	Step(length > most ? gap * (most / length) : gap, dt);
	m_velocity = dt > 0.0f ? (m_feet - before) * (1.0f / dt) : Vector3();
	if(m_highFrame > 52.0f && !clear){ m_ledgeWait = 0.3f; m_velocity = Vector3(); Enter(Move::Air, "blocked"); return; }
	if(clear && m_highFrame > (Planar(m_wish) > 0.1f ? 60.0f : 68.0f)){
		m_vaultSpeed = (std::min)(m_vaultSpeed, 6.0f);
		if(Planar(m_wish) <= 0.1f) m_vaultSpeed = 0.0f;
		LeaveVault();
	}
}
float ParkourCharacter::VaultBody(float* frame) const {
	if(m_vaultKind == 3){ if(frame) *frame = m_highFrame / 72.0f; return HighBody().y; }
	const VaultPath& path = kVaultPaths[m_vaultKind];
	const float at = VaultFrame(path, m_vaultAlong), height = VaultHeight(path, at);
	if(frame) *frame = at / static_cast<float>(path.frames);
	return m_vaultAlong < -0.2f || m_vaultKind == 2 ? m_from.y + (m_ledge.edge.y - m_from.y) * height : m_ledge.edge.y - (m_ledge.edge.y - m_vaultFloor) * (1.0f - height);
}

void ParkourCharacter::TickVault(float dt){
	{   // 縁までは体の位置どおり。越えた後は、速く走っていても動きが早回しになり過ぎないよう、進みに上限を付ける。
		constexpr float kFastest = 7.8f;       // m/s。クリップの約 1.6 倍の速さ
		const float past = Dot(m_feet - m_ledge.edge, -m_ledge.normal), aim = past <= 0.0f ? past : (std::max)(0.0f, past - (std::max)(0.0f, m_ledge.depth - 0.3f));
		m_vaultAlong = (std::max)(m_vaultAlong, aim <= 0.0f ? aim : (std::min)(aim, (std::max)(m_vaultAlong, 0.0f) + kFastest * dt));
	}
	// 途中で押された (押されている) 滑りは、打ち切れる最初の時まで覚えておく。後から跳ぶボタンを押せば取り消す。
	if(m_jumpBuffer > 0.0f && m_slideBuffer <= 0.0f) m_vaultRoll = false;
	else if(m_slideBuffer > 0.0f || m_slideHeld) m_vaultRoll = true;
	if(m_vaultRoll && RollOutOfVault()) return;
	const Vector3 forward = -m_ledge.normal, before = m_feet;
	if(m_vaultRoll && m_vaultPhase == 1 && m_ledge.over) m_vaultSpeed = Approach(m_vaultSpeed, (std::max)(m_vaultSpeed, 6.5f), 30.0f * dt);       // 遅くても、奥まで待たせない
	if(m_jumpBuffer > 0.0f && !m_vaultRoll && JumpOutOfVault()){ Fly(dt); return; }
	if(m_vaultKind == 3){ TickHighVault(dt); return; }
	if(m_vaultPhase == 0){
		const float t = (std::min)(m_elapsed / m_vaultRise, 1.0f);
		const Vector3 lip = m_ledge.edge + m_ledge.normal * (kRadius + 0.05f);
		const Vector3 at(m_from.x + (lip.x - m_from.x) * t, m_from.y + ((std::max)(m_ledge.edge.y + 0.03f, m_from.y) - m_from.y) * std::sin(t * 90.0f * kRadian), m_from.z + (lip.z - m_from.z) * t);
		Step(at - m_feet, dt);
		m_velocity = forward * m_vaultSpeed;
		if(t >= 1.0f){
			if(m_feet.y < m_ledge.edge.y - 0.1f){ m_ledgeWait = 0.3f; m_velocity = Vector3(); Enter(Move::Air, "blocked"); return; }
			m_vaultPhase = 1;
		}
		return;
	}
	const float left = Dot(m_to - m_feet, forward);
	m_velocity = forward * m_vaultSpeed;
	if(m_vaultPhase == 1){
		Step(forward * (std::min)(m_vaultSpeed * dt, (std::max)(left, 0.0f) + 0.02f) - (m_ledge.over ? Vector3() : kUp * 0.01f), dt);
		if(left <= 0.05f){
			if(m_ledge.over) m_vaultPhase = 2;
			else LeaveVault();
		}
		else if(Dot(m_feet - before, forward) < 0.2f * (std::min)(m_vaultSpeed * dt, left) && m_elapsed > m_vaultRise + 0.15f){ m_ledgeWait = 0.3f; Enter(Move::Air, "blocked"); }
		return;
	}
	// 向こう側へ、着地の衝撃なしに降りる。
	Step(forward * (m_vaultSpeed * dt) - kUp * std::clamp(m_feet.y - VaultBody(), 0.0f, 16.0f * dt), dt);
	if(Down(0.06f).found) LeaveVault();
	else if(m_elapsed > m_vaultRise + 0.7f){ m_vaultAir = 0.5f; Carry(2.0f, kForever); m_velocity.y = m_vaultRoll ? -(std::max)(RollFall(), 5.0f) : -5.0f; Enter(Move::Air); }
}

void ParkourCharacter::TickHang(float dt){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const Vector3 right = Right(-m_ledge.normal);
	const float input = Planar(m_wish), toward = -Dot(m_wish, m_ledge.normal);
	const auto drop = [&](const Vector3& velocity){
		m_velocity = velocity;
		m_ledgeWait = m_wallWait = 0.4f;
		Enter(Move::Air, "drop");
	};
	if(input < 0.3f) m_hangNeutral = true;
	m_hangPush = toward > 0.7f ? m_hangPush + dt : 0.0f;
	const bool up = m_elapsed > 0.12f && (m_jumpBuffer > 0.0f || (m_hangNeutral && toward > 0.6f) || m_hangPush > 0.35f);
	if(up){
		const Vector3 stand = m_ledge.edge - m_ledge.normal * (kRadius + 0.15f) + kUp * 0.03f;
		if(!physics.OverlapCapsule(stand + kUp * (kHeight * 0.5f + 0.03f), kRadius - 0.02f, kHeight - 0.08f)){
			m_jumpBuffer = 0.0f;
			m_from = m_feet;
			m_to = stand;
			Enter(Move::Climb);
			return;
		}
		if(m_jumpBuffer > 0.0f){ m_velocity = m_ledge.normal * 0.5f; m_ledgeWait = 0.4f; Jump(jumpSpeed); return; }
	}
	if(m_slideBuffer > 0.0f || (m_hangNeutral && toward < -0.6f)){ m_slideBuffer = 0.0f; m_slideReady = false; return drop(m_ledge.normal * 0.5f - kUp); }

	// 横へ伝う。その先にも同じ高さの縁がある間だけ。
	m_shimmy = Approach(m_shimmy, Dot(m_wish, right) * 1.6f, 8.0f * dt);
	Vector3 slide = right * (m_shimmy * dt);
	if(std::fabs(m_shimmy) > 0.05f){
		const Vector3 keep = m_feet;
		m_feet = keep + right * (m_shimmy > 0.0f ? 0.3f : -0.3f);
		const Ledge next = FindLedge(-m_ledge.normal, 0.5f, kHang - 0.35f, kHang + 0.35f);
		m_feet = keep;
		if(!next.found || std::fabs(next.edge.y - m_ledge.edge.y) > 0.12f || Dot(next.normal, m_ledge.normal) < 0.9f){ m_shimmy = 0.0f; slide = Vector3(); }
	}
	m_ledge.edge += slide;
	m_facing = -m_ledge.normal;
	const Vector3 wanted = m_ledge.edge + m_ledge.normal * (kRadius + 0.04f) - kUp * kHang, gap = wanted - m_feet;
	const float distance = gap.length() * (m_elapsed < 0.4f ? Ease(16.0f, dt) : 1.0f);       // 掴んだ時は、腕で受け止めて止まる
	Step(Unit(gap) * (std::min)(distance, 9.0f * dt), dt);
	m_velocity = right * m_shimmy;
	if(m_elapsed > 0.4f && (wanted - m_feet).length() > 0.5f) drop(Vector3());
}

void ParkourCharacter::TickClimb(float dt){
	const float t = Smooth((m_elapsed / kClimbSeconds - 0.1f) / 0.85f);
	const Vector3 corner(m_from.x, m_to.y + 0.04f, m_from.z);
	const Vector3 at = t < 0.7f ? Vec3Lerp(m_from, corner, t / 0.7f) : Vec3Lerp(corner, m_to, (t - 0.7f) / 0.3f);
	Step(at - m_feet, dt);
	m_velocity = Vector3();
	if(m_elapsed < kClimbSeconds) return;
	m_ledgeWait = 0.5f;
	m_grounded = Down(0.3f).found;
	Enter(m_grounded ? Move::Ground : Move::Air);
}

// ---- 鉄棒・立った棒・レール・ワイヤー ----
void ParkourCharacter::TickPole(float dt){
	const Vector3 tangent = m_spotSide * std::cos(m_angle) + kUp * std::sin(m_angle);
	const auto leave = [&]{ m_lastSpot = m_spot; m_spotWait = 0.5f; m_tilt = 0.0f; };
	if(m_jumpBuffer > 0.0f){
		// 倒した向きへ。倒していなければ、勢いの向きか、向き直った側へ。
		const Vector3 flying = tangent * (m_spinSpeed * kHandRadius), planar = Flat(flying);
		if(Planar(m_wish) > 0.1f) m_launch = Unit(m_wish);
		else if(Planar(planar) > 0.1f && Dot(planar, m_launch) >= 0.0f) m_launch = Unit(planar);
		m_velocity = m_launch * (std::max)(Planar(planar), 8.0f);
		m_facing = m_launch;
		leave();
		m_kick = 0.4f;
		Carry(6.0f, 0.3f);
		Jump((std::max)(7.98f, flying.y));
		return;
	}
	if(m_slideBuffer > 0.0f){
		m_slideBuffer = 0.0f;
		m_slideReady = false;
		m_velocity = tangent * (m_spinSpeed * kHandRadius);
		leave();
		Carry(6.0f, 0.3f);
		Enter(Move::Air, "drop");
		return;
	}
	// 後ろへ倒すたびに、体とカメラの向きが入れ替わる。回っている勢いは残り、次に倒すとその向きへ漕ぐ。
	const bool back = m_stick.y < (m_backHeld ? -0.1f : -0.3f);
	if(back && !m_backHeld){
		m_poleFace = -m_poleFace;
		m_poleView = -m_poleView;
		m_launch = m_spotSide * m_poleView;
		m_regrip = 0.0f;
		m_regripTurns = false;
		m_recenter = true;
		Say("pole turn");
	}
	m_backHeld = back;
	m_regrip += dt;
	const float most = poleSwing * kRadian;
	if(!back && std::hypot(m_stick.x, m_stick.y) > 0.1f){
		const bool driving = m_spinSpeed * m_poleFace <= most;
		m_spinSpeed = Approach(m_spinSpeed, m_poleFace * most, (driving ? 180.0f : 90.0f) * kRadian * dt);
	}else{
		m_spinSpeed -= gravity / kHandRadius * std::sin(m_angle) * dt;
		m_spinSpeed *= std::exp(-0.4f * dt);
	}
	// 回る向きが入れ替わったら、片手ずつ握り直す。下で行き来しているだけなら持ち替えない。
	if(const float way = m_spinSpeed > 0.0f ? 1.0f : -1.0f; std::fabs(m_spinSpeed) >= 60.0f * kRadian && way != m_poleGrip && (way == m_poleFace || std::cos(m_angle) < 0.0f)){
		m_poleGrip = way;
		m_regrip = 0.0f;
		m_regripTurns = true;
	}
	m_angle += m_spinSpeed * dt;
	const Vector3 hold = m_spotPoint + (m_spotSide * std::sin(m_angle) - kUp * std::cos(m_angle)) * kHang;
	const float ease = Smooth(m_elapsed / 0.12f);
	m_facing = m_spotSide * m_poleFace;
	m_tilt = -m_angle * m_poleFace * ease;
	const Vector3 wanted = Vec3Lerp(m_from, hold, ease);
	Step(wanted - m_feet, dt);
	m_velocity = tangent * (m_spinSpeed * kHandRadius);
	if(m_elapsed > 0.2f && (wanted - m_feet).length() > 0.5f){          // 壁や床につかえた
		leave();
		Enter(Move::Air, "blocked");
	}
}

void ParkourCharacter::TickVerticalPole(float dt){
	const float length = Length(m_spot->Line());
	const auto leave = [&]{ m_lastSpot = m_spot; m_spotWait = 0.35f; };
	if(m_jumpBuffer > 0.0f){
		const Vector3 away = Planar(m_wish) > 0.2f ? Unit(m_wish) : -m_facing;
		m_velocity = away * 4.0f;
		m_facing = away;
		leave();
		Jump(wallKickUp);
		return;
	}
	if(m_slideBuffer > 0.0f){ m_slideBuffer = 0.0f; m_slideReady = false; m_velocity = Vector3(); leave(); Enter(Move::Air, "drop"); return; }
	const float forward = m_stick.y;
	if(forward < -0.3f) m_spinSpeed = Approach((std::min)(m_spinSpeed, -2.0f), -10.0f, 18.0f * dt);
	else m_spinSpeed = Approach(m_spinSpeed, (std::max)(forward, 0.0f) * 1.8f, 9.0f * dt);
	if(std::fabs(m_stick.x) > 0.2f) m_facing = Turn(m_facing, Right(m_facing) * (m_stick.x > 0.0f ? -1.0f : 1.0f), 120.0f * kRadian * std::fabs(m_stick.x) * dt);
	m_along = std::clamp(m_along + m_spinSpeed * dt, 0.0f, (std::max)(length - 0.7f, 0.0f));
	Vector3 direction;
	const Vector3 at = PointAt(m_spot->Line(), m_along, direction);
	const Vector3 wanted = at - m_facing * (kRadius + 0.12f) - kUp * 1.0f, gap = wanted - m_feet;
	const float distance = gap.length();
	Step(distance > 12.0f * dt ? gap * (12.0f * dt / distance) : gap, dt);
	m_velocity = kUp * m_spinSpeed;
	if(m_spinSpeed < 0.0f && Down(0.08f).found){ leave(); m_grounded = true; m_velocity = Vector3(); Enter(Move::Ground); }
}

void ParkourCharacter::TickRail(float dt){
	Vector3 tangent;
	Vector3 at = PointAt(m_spot->Line(), m_along, tangent);
	const Vector3 travel = tangent * (m_railSpeed < 0.0f ? -1.0f : 1.0f);
	const auto leave = [&](float up){
		m_velocity = travel * std::fabs(m_railSpeed);
		m_facing = Unit(Flat(travel), m_facing);
		m_lastSpot = m_spot;
		m_spotWait = 0.4f;
		Carry(12.0f, 0.65f);
		if(up > 0.0f) Jump((std::max)(up, m_velocity.y));
		else{ m_velocity.y = (std::max)(m_velocity.y, 0.0f); Enter(Move::Air, "end"); }
	};
	if(m_jumpBuffer > 0.0f){
		if(m_hop <= 0.0f) return leave(jumpSpeed);
		if(m_hop < 0.25f) m_jumpBuffer = (std::max)(m_jumpBuffer, dt * 2.0f);       // 跳び移りの途中の押下は、着いた所で跳ぶ
	}
	// 横へ倒すと、隣のレールへ跳び移る。まだ届かなければ、0.35 秒の間は探し続ける。
	const Vector3 side = Right(Unit(Flat(travel)));
	const float across = Dot(m_wish, side), held = m_railSide;
	if(std::fabs(across) >= 0.4f) m_railSide = across > 0.0f ? 1.0f : -1.0f;
	else if(across * m_railSide < 0.25f) m_railSide = 0.0f;
	m_railAsk = m_railSide == 0.0f ? 0.0f : m_railSide != held ? 0.35f : (std::max)(m_railAsk - dt, 0.0f);
	if(m_railAsk > 0.0f && m_hop <= 0.0f){
		const ParkourSpot* best = nullptr;
		float nearest = 1.0e6f;
		for(const ParkourSpot* spot : ParkourSpot::All()){
			if(spot == m_spot || spot->GetKind() != ParkourSpot::Kind::Rail) continue;
			Vector3 other;
			const float beside = ClosestTo(spot->Line(), at);
			const Vector3 to = PointAt(spot->Line(), beside, other) - at;
			const float lateral = Dot(to, side) * m_railSide, level = Dot(to, Unit(Along(kUp, travel), kUp)), along = Dot(other, travel);
			if(lateral < 0.3f || lateral > 6.0f || std::fabs(level) > 0.75f || std::fabs(along) < 0.866f) continue;
			// 着く所まで、レールが続いていること。
			if(const float land = beside + (along < 0.0f ? -1.0f : 1.0f) * std::fabs(m_railSpeed) * kRailEase; land < 1.0f || land > Length(spot->Line()) - 1.0f) continue;
			if(const float score = lateral + 2.0f * std::fabs(level); score < nearest){ nearest = score; best = spot; }
		}
		if(best){
			Vector3 other;
			const float speed = std::fabs(m_railSpeed);
			m_along = ClosestTo(best->Line(), at);
			PointAt(best->Line(), m_along, other);
			m_railSpeed = Dot(other, travel) < 0.0f ? -speed : speed;
			m_spot = best;
			m_hop = kRailEase;
			m_railAsk = 0.0f;
			m_hopFrom = m_feet;
			AudioPlay("Jump Sound");
			at = PointAt(m_spot->Line(), m_along, tangent);
		}
	}
	const float input = m_stick.y;                 // 前後は、レールの進む向きに対して
	const float push = (input < 0.0f ? 12.0f * input : 4.0f + 8.0f * input) - gravity * travel.y;
	const float speed = std::clamp(std::fabs(m_railSpeed) + push * dt, (std::min)(railMinSpeed, railMaxSpeed), railMaxSpeed);
	m_railSpeed = m_railSpeed < 0.0f ? -speed : speed;
	m_along += m_railSpeed * dt;
	const float length = Length(m_spot->Line());
	Vector3 wanted = PointAt(m_spot->Line(), m_along, tangent);
	m_facing = Unit(Flat(tangent * (m_railSpeed < 0.0f ? -1.0f : 1.0f)), m_facing);
	if(m_hop > 0.0f){
		m_hop = (std::max)(m_hop - dt, 0.0f);
		const float t = 1.0f - m_hop / kRailEase;
		m_hopFrom += m_facing * (speed * dt);
		wanted = Vec3Lerp(m_hopFrom, wanted, Smooth(t)) + kUp * (1.8f * t * (1.0f - t));
	}
	else if(m_elapsed < 0.1f) wanted = Vec3Lerp(m_from + m_facing * (speed * m_elapsed), wanted, Smooth(m_elapsed / 0.1f));
	Step(wanted - m_feet, dt);
	m_velocity = tangent * m_railSpeed;
	if((m_along < 0.0f || m_along > length) && m_hop <= 0.0f){          // 端と端が合っているレールへは、そのまま続ける
		const Vector3 end = PointAt(m_spot->Line(), m_along, tangent), heading = tangent * (m_railSpeed < 0.0f ? -1.0f : 1.0f);
		for(const ParkourSpot* spot : ParkourSpot::All()){
			if(spot == m_spot || spot->GetKind() != ParkourSpot::Kind::Rail || spot->Line().size() < 2) continue;
			for(const float way : {1.0f, -1.0f}){
				const float start = way > 0.0f ? 0.0f : Length(spot->Line());
				Vector3 other;
				if((PointAt(spot->Line(), start, other) - end).length() > 0.6f || Dot(other * way, heading) < 0.7f) continue;
				m_spot = spot;
				m_along = start;
				m_railSpeed = way * speed;
				return;
			}
		}
	}
	if(m_along < 0.0f || m_along > length) leave(0.0f);
	else if((wanted - m_feet).length() > 0.6f) leave(0.0f);
}

void ParkourCharacter::TickWire(float dt){
	const auto release = [&](bool boost){
		const float speed = m_velocity.length();
		if(boost && speed > 0.1f) m_velocity = m_velocity * ((speed + 3.0f) / speed);
		else m_velocity.y = (std::max)(m_velocity.y, 0.0f);
		m_wireWait = 0.35f;
		m_reattach = kReattach;
		Carry(90.0f * kRadian, kForever);
		Enter(Move::Air, boost ? "swing" : "release");
	};
	const Vector3 centre = m_feet + kUp * 1.2f;
	if(m_wireShot > 0.0f){                     // 糸が届くまでは普通に動く
		m_wireShot -= dt;
		m_facing = Turn(m_facing, Unit(Flat(m_spotPoint - centre), m_facing), 720.0f * kRadian * dt);
		if(m_grounded) Step(m_velocity * dt - kUp * 0.1f, dt);
		else Fly(dt);
		if(m_wireShot > 0.0f) return;
		const Vector3 radial = m_feet + kUp * 1.2f - m_spotPoint;
		m_wireLength = radial.length();
		const float speed = (std::max)(m_velocity.length(), wireSpeed);
		const Vector3 ahead = Planar(m_wish) > 0.2f && Dot(Unit(m_wish), Unit(Flat(-radial))) > 0.3f ? Unit(m_wish) : Unit(Flat(-radial), m_facing);
		m_velocity = Unit(Along(ahead, Unit(radial)), ahead) * speed;
		m_grounded = false;
		m_elapsed = 0.0f;
		return;
	}
	m_wireTime += dt;
	// 床を擦らない長さまで巻き取る。
	const auto floor = PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).Raycast(Vector3(m_spotPoint.x, m_feet.y + 0.6f, m_spotPoint.z), -kUp, 30.0f);
	const float room = floor ? m_spotPoint.y - floor.point.y - 1.5f : m_wireLength, target = (std::max)((std::min)(m_wireLength, room), 2.0f);
	m_wireLength = Approach(m_wireLength, target, (std::max)(4.0f, (m_wireLength - target) / 0.25f) * dt);
	const float speed = m_velocity.length();
	const Vector3 radial = Unit(centre - m_spotPoint, -kUp), tangent = Unit(Along(m_velocity, radial), m_facing);
	const float turn = speed * dt / m_wireLength;
	const Vector3 next = m_spotPoint + (radial * std::cos(turn) + tangent * std::sin(turn)) * m_wireLength, before = m_feet;
	Step(next - centre, dt);
	m_velocity = (tangent * std::cos(turn) - radial * std::sin(turn)) * speed;
	m_facing = Unit(Flat(m_velocity), m_facing);
	m_fall = 0.0f;
	const float moved = (m_feet - before).length(), wanted = (next - centre).length();
	if(m_wireTime > 0.1f && moved < wanted * 0.5f){ m_velocity = m_velocity * (moved / (std::max)(wanted, 0.001f)); release(false); return; }
	const float rise = Unit(m_velocity).y;
	if(!m_wireHeld) release(false);
	else if(rise > 0.15f && (rise > std::sin(60.0f * kRadian) || m_wireTime > 1.2f)) release(true);
}
