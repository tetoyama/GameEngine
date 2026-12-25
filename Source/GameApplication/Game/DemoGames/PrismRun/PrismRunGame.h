#pragma once

#include "Scene/Schema/ComponentSchema.h"

// PRISM RUN - neon arena action (ISSUE-049, Docs/Games/DemoGames.md).
//
// A glowing sphere rolls through a dark arena lit by ~400 colored point lights (clustered lighting).
// Collect prisms (trigger volumes) for 60 seconds, chain them for a combo multiplier, and avoid the
// rotating laser bars and sliding spike blocks (moving triggers). Space dashes: a sphere cast clips
// the dash at walls, and the dash phases through hazards. An Effekseer ribbon follows the sphere.
// PrismRunGame owns the loop; PrismRunner (on the sphere) only queues the physics callbacks.
// The result panel is runtime UI (ISSUE-059): the generated scene holds the widget entities
// ("Result UI" ...), this class fills in the numbers and reacts to the PLAY AGAIN / TITLE buttons.
// Scenes generated before the widgets existed fall back to the DemoHud drawing.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/PrismRun/PrismRunner.h"
#include "Engine/Scene/Component/UIComponents.h"
#include "Engine/Scene/System/UI/UISystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

class PrismRunGame : public DemoGames::DemoGameBase {
public:
	PrismRunGame() : DemoGames::DemoGameBase("PrismRunGame") {}

	// ---- scene fields
	bool autopilot = false;
	float roundSeconds = 60.0f;
	int shields = 3;
	float arenaHalf = 34.0f;
	uint32_t seed = 7741u;

	YAML::Node encode() override {
		YAML::Node node;
		node["Autopilot"] = autopilot;
		node["RoundSeconds"] = roundSeconds;
		node["Shields"] = shields;
		node["ArenaHalf"] = arenaHalf;
		node["Seed"] = seed;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Autopilot"]) autopilot = node["Autopilot"].as<bool>();
		if(node["RoundSeconds"]) roundSeconds = (std::max)(5.0f, node["RoundSeconds"].as<float>());
		if(node["Shields"]) shields = (std::max)(1, node["Shields"].as<int>());
		if(node["ArenaHalf"]) arenaHalf = node["ArenaHalf"].as<float>();
		if(node["Seed"]) seed = node["Seed"].as<uint32_t>();
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("PrismRunGame autopilot=%d seconds=%.0f", autopilot ? 1 : 0, roundSeconds);
		ImGui::Text("phase=%d score=%d collected=%d shields=%d", static_cast<int>(m_session.phase), m_score, m_collected,
			m_shields);
	}

	void OnStart() override {
		using namespace DemoGames;
		UseActions({"PrismRun"}, InputAssets::kPrismRun, {"PrismRun/Move", "PrismRun/Dash", "PrismRun/Start", "PrismRun/Retry"});
		m_bound = false;
		m_session.Enter(DemoPhase::Title);
		m_session.countdownSeconds = 3.0f;
	}

	void OnUpdate(float dt) override {
		SampleActions(dt);
		if(!m_bound) return;
		if(dt > 0.0f) LatchUiEvents();
		m_visualTime += dt;
		UpdateLights();
		UpdateVisuals(dt);
		UpdateCamera(dt);
	}

	void OnFixedUpdate(float dt) override {
		using namespace DemoGames;
		if(dt <= 0.0f) return;
		if(!m_bound && !Bind()) return;
		m_time += dt;
		m_shake = (std::max)(0.0f, m_shake - dt * 2.5f);
		m_flash = (std::max)(0.0f, m_flash - dt * 2.0f);
		m_bannerTime = (std::max)(0.0f, m_bannerTime - dt);
		StepHazards(dt);
		StepPrisms(dt);

		switch(m_session.phase) {
		case DemoPhase::Title:
			m_session.phaseTime += dt;
			HoldPlayer();
			if(autopilot && m_session.phaseTime > 0.5f) DriveButton("PrismRun/Start", true, true);
			if(Pressed("PrismRun/Start")) BeginCountdown();
			break;
		case DemoPhase::Countdown: {
			const int beat = m_session.TickCountdown(dt);
			HoldPlayer();
			if(beat >= 1) {
				m_audio.Play(m_beepLow, 0.6f);
				DemoLog(Scene(), "[prism] countdown %d", beat);
			}
			if(m_session.CountdownDone()) {
				m_session.Enter(DemoPhase::Playing);
				m_audio.Play(m_beepHigh, 0.65f);
				DemoLog(Scene(), "[prism] go prisms=%d hazards=%d lights=%d autopilot=%d", static_cast<int>(m_prisms.size()),
					static_cast<int>(m_hazards.size()), static_cast<int>(m_lights.size()), autopilot ? 1 : 0);
			}
			break;
		}
		case DemoPhase::Playing:
			m_session.phaseTime += dt;
			StepPlayer(dt);
			HandleEvents();
			if(m_session.phaseTime >= roundSeconds || m_shields <= 0) Finish();
			else if(m_session.phaseTime - m_lastTick >= 10.0f) {
				m_lastTick = m_session.phaseTime;
				const Vector3 p = PlayerPosition();
				DemoLog(Scene(), "[prism] tick t=%.1f score=%d collected=%d shields=%d pos=(%.1f %.1f)", m_session.phaseTime,
					m_score, m_collected, m_shields, p.x, p.z);
			}
			break;
		case DemoPhase::Result: {
			m_session.phaseTime += dt;
			Brake(dt);
			ClearEvents();
			// Enter is both "UI/Submit" (clicks the selected button) and "PrismRun/Retry": when the UI
			// used the press, the button decides (PLAY AGAIN or TITLE).
			const bool retryKey = Pressed("PrismRun/Retry") && !m_uiSubmitted;
			if(m_session.phaseTime > 1.0f) {
				if(m_uiRetry || retryKey) BeginCountdown();
				else if(m_uiTitle) ReturnToTitle();
			}
			break;
		}
		}
		ClearPresses();
		m_uiRetry = m_uiTitle = m_uiSubmitted = false;
	}

	void OnDraw() override {
		if(!m_bound) return;
		DrawHud();
	}

private:
	using DemoPhase = DemoGames::DemoPhase;

	struct Prism {
		DemoGames::DemoVisual visual;
		Vector3 position;
		bool active = false;
		float respawn = 0.0f;
		float spin = 0.0f;
		int colorIndex = 0;
		float appear = 0.0f;
	};
	struct Hazard {
		DemoGames::DemoVisual visual;
		bool laser = false;
		Vector3 center;      // laser hub / spike path centre
		Vector3 axis;        // spike travel direction
		float length = 0.0f; // laser half length / spike travel half distance
		float speed = 0.0f;
		float phase = 0.0f;
		float angle = 0.0f;
		Vector3 position;
	};
	struct FloorLight {
		ComponentRef<LightComponent> light;
		float x = 0.0f, z = 0.0f;
		float range = 3.2f;
	};

	static constexpr float kMaxSpeed = 11.0f;
	static constexpr float kAccel = 34.0f;
	static constexpr float kDashSpeed = 27.0f;
	static constexpr float kDashTime = 0.2f;
	static constexpr float kDashCooldown = 1.0f;
	static constexpr float kRadius = 0.6f;

	static float3 Palette(int i) {
		static const float3 colors[] = {
			float3(0.1f, 0.9f, 1.0f), float3(1.0f, 0.2f, 0.75f), float3(0.55f, 0.3f, 1.0f),
			float3(0.2f, 1.0f, 0.45f), float3(1.0f, 0.75f, 0.15f), float3(0.25f, 0.45f, 1.0f),
		};
		return colors[((i % 6) + 6) % 6];
	}

	bool Bind() {
		using namespace DemoGames;
		SceneContext* context = Scene();
		if(!context) return false;
		EntityRef player = DemoScene::FindByName(context, "Player");
		if(!player.IsValid()) return false;
		m_player = DemoBody::From(player);
		m_playerVisual = DemoVisual::From(player);
		m_runner = ComponentRef<PrismRunner>(player);
		if(TransformComponent* t = m_player.T()) m_start = t->position;
		m_playerLight = ComponentRef<LightComponent>(DemoScene::FindByName(context, "Player Light"));
		m_trail = ComponentRef<TransformComponent>(DemoScene::FindByName(context, "Fx Trail"));
		m_trailEffect = ComponentRef<EffectComponent>(DemoScene::FindByName(context, "Fx Trail"));

		m_prisms.clear();
		int k = 0;
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Prism ")) {
			Prism p;
			p.visual = DemoVisual::From(ref);
			p.colorIndex = k++;
			if(TransformComponent* t = p.visual.T()) p.position = t->position;
			m_prisms.push_back(p);
		}
		m_pillars.clear();
		for(int c = 0; c < 64; ++c) {
			const EntityRef ref = DemoScene::FindByName(context, Format("Column %02d", c));
			if(!ref.IsValid()) break;
			if(TransformComponent* t = ComponentRef<TransformComponent>(ref).TryGet()) {
				m_pillars.push_back(Vector3(t->position.x, (std::max)(t->scale.x, t->scale.z) * 0.5f, t->position.z));
			}
		}
		m_hazards.clear();
		DemoRng rng(seed ^ 0xA5A5u);
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Laser ")) {
			Hazard h;
			h.visual = DemoVisual::From(ref);
			h.laser = true;
			if(TransformComponent* t = h.visual.T()) { h.center = t->position; h.length = t->scale.x * 0.5f; }
			h.speed = (m_hazards.size() % 2 ? -1.0f : 1.0f) * rng.Range(0.45f, 0.7f);
			h.phase = rng.Range(0.0f, kTwoPi);
			m_hazards.push_back(h);
		}
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Spike ")) {
			Hazard h;
			h.visual = DemoVisual::From(ref);
			if(TransformComponent* t = h.visual.T()) h.center = t->position;
			const bool alongX = m_hazards.size() % 2 == 0;
			h.axis = alongX ? Vector3(1, 0, 0) : Vector3(0, 0, 1);
			h.length = rng.Range(6.0f, 10.0f);
			h.speed = rng.Range(0.7f, 1.1f);
			h.phase = rng.Range(0.0f, kTwoPi);
			m_hazards.push_back(h);
		}
		m_lights.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Floor Light ")) {
			FloorLight f;
			f.light = ComponentRef<LightComponent>(ref);
			if(LightComponent* l = f.light.TryGet()) { f.x = l->light.Position.x; f.z = l->light.Position.z; f.range = l->light.Param.x; }
			m_lights.push_back(f);
		}
		m_pillarLights.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Column Light ")) m_pillarLights.push_back(ComponentRef<LightComponent>(ref));

		EntityRef cameraEntity = DemoScene::FindByName(context, "Camera");
		m_cameraTransform = ComponentRef<TransformComponent>(cameraEntity);
		m_camera = ComponentRef<CameraComponent>(cameraEntity);

		m_audio.Bind(context, "Sfx ");
		m_music = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Music"));
		m_collectFx.Bind(context, "Fx Collect ");
		m_hitFx.Bind(context, "Fx Hit ");
		m_dashFx.Bind(context, "Fx Dash ");

		m_beepLow = DemoSynth::Beep(523.25f, 0.22f, 0.5f);
		m_beepHigh = DemoSynth::Beep(1046.5f, 0.5f, 0.55f);
		m_collectSound = m_audio.Load("Asset/Audio/Synth/Coin.wav");
		m_comboSound = DemoSynth::Chime({1046.5f, 1318.5f, 1567.98f}, 0.04f, 0.28f);
		m_dashSound = DemoSynth::Whoosh(0.3f, 0.5f);
		m_hitSound = m_audio.Load("Asset/Audio/Synth/Impact.wav");
		m_bumpSound = m_audio.Load("Asset/Audio/Synth/Landing.wav");
		m_finishSound = m_audio.Load("Asset/Audio/Synth/Clear.wav");
		m_overSound = DemoSynth::Crash(0.7f);
		if(AudioComponent* music = m_music.TryGet()) {
			if(!music->m_AudioData && !music->FilePath.empty()) music->m_AudioData = m_audio.Load(music->FilePath.c_str());
			DemoAudio::StartLoop(context, m_music, music->m_AudioData, 0.5f);
		}
		if(EffectComponent* trail = m_trailEffect.TryGet()) trail->Play(context);

		BindResultUi(context);
		m_bound = true;
		ResetRound();
		DemoLog(context, "[prism] start prisms=%d lasers+spikes=%d lights=%d pillars=%d autopilot=%d",
			static_cast<int>(m_prisms.size()), static_cast<int>(m_hazards.size()),
			static_cast<int>(m_lights.size() + m_pillarLights.size()), static_cast<int>(m_pillars.size()), autopilot ? 1 : 0);
		return true;
	}

	void ResetRound() {
		using namespace DemoGames;
		m_rng = DemoRng(seed + static_cast<uint32_t>(m_round) * 977u);
		m_score = 0;
		m_collected = 0;
		m_combo = 0;
		m_bestCombo = 0;
		m_comboTimer = 0.0f;
		m_shields = shields;
		m_hits = 0;
		m_dashes = 0;
		m_invulnerable = 0.0f;
		m_dashTimer = 0.0f;
		m_dashCooldown = 0.0f;
		m_lastTick = 0.0f;
		m_velocity = Vector3();
		m_player.Teleport(m_start);
		for(size_t i = 0; i < m_prisms.size(); ++i) PlacePrism(m_prisms[i], true);
		ClearEvents();
	}

	void BeginCountdown() {
		++m_round;
		ResetRound();
		m_session.Enter(DemoPhase::Countdown);
		DemoGames::DemoLog(Scene(), "[prism] countdown begin round=%d", m_round);
	}

	void ReturnToTitle() {
		ResetRound();
		m_session.Enter(DemoPhase::Title);
		DemoGames::DemoLog(Scene(), "[prism] title");
	}

	void Finish() {
		using namespace DemoGames;
		const bool survived = m_shields > 0;
		m_session.Enter(DemoPhase::Result);
		m_audio.Play(survived ? m_finishSound : m_overSound, 0.8f);
		DemoLog(Scene(), "[prism] finish collected=%d score=%d combo=%d hits=%d dashes=%d survived=%d", m_collected, m_score,
			m_bestCombo, m_hits, m_dashes, survived ? 1 : 0);
	}

	Vector3 PlayerPosition() const {
		const TransformComponent* t = m_player.T();
		return t ? t->position : m_start;
	}

	void HoldPlayer() {
		m_player.SetVelocity(Vector3(), Vector3());
		if(TransformComponent* t = m_player.T()) {
			if(DemoGames::LengthXZ(t->position - m_start) > 0.05f) m_player.Teleport(m_start);
		}
		ClearEvents();
	}

	void Brake(float dt) {
		using namespace DemoGames;
		const Vector3 v = m_player.Velocity();
		const Vector3 flat(MoveTowards(v.x, 0.0f, kAccel * dt), 0.0f, MoveTowards(v.z, 0.0f, kAccel * dt));
		m_player.SetVelocity(Vector3(flat.x, v.y, flat.z), RollSpin(flat));
	}

	static Vector3 RollSpin(const Vector3& v) {
		// rolling without slipping: w = up x v / r
		return Vector3(v.z / kRadius, 0.0f, -v.x / kRadius);
	}

	// ------------------------------------------------------------------ player
	// Keys: full speed in eight directions (as before the action maps). The pad stick keeps its
	// magnitude below 1 (deadzone applied by the action), so it can walk.
	Vector3 ReadMove() {
		const input::Value2 axis = Vector("PrismRun/Move");
		Vector3 move(axis.x, 0.0f, axis.y);
		const float len = move.length();
		if(len <= 1e-3f) return Vector3();
		const bool digital = (axis.x == 0.0f || std::fabs(axis.x) == 1.0f) && (axis.y == 0.0f || std::fabs(axis.y) == 1.0f);
		return digital || len > 1.0f ? move * (1.0f / len) : move;
	}

	void StepPlayer(float dt) {
		using namespace DemoGames;
		Vector3 move;
		bool dash = false;
		if(autopilot) {
			// The autopilot's steering goes through the actions and is read back unchanged.
			Autopilot(move, dash);
			DriveVector("PrismRun/Move", move.x, move.z);
			DriveButton("PrismRun/Dash", dash, dash);
			const input::Value2 axis = Vector("PrismRun/Move");
			move = Vector3(axis.x, 0.0f, axis.y);
			dash = Pressed("PrismRun/Dash");
		} else {
			move = ReadMove();
			dash = Pressed("PrismRun/Dash");
		}

		m_dashCooldown = (std::max)(0.0f, m_dashCooldown - dt);
		m_invulnerable = (std::max)(0.0f, m_invulnerable - dt);
		m_comboTimer = (std::max)(0.0f, m_comboTimer - dt);
		if(m_comboTimer <= 0.0f && m_combo > 0) m_combo = 0;

		Vector3 v = m_player.Velocity();
		const Vector3 position = PlayerPosition();

		if(dash && m_dashCooldown <= 0.0f && m_dashTimer <= 0.0f) {
			Vector3 dir = move.length() > 0.1f ? move : Flat(m_velocity);
			if(dir.length() < 0.1f) dir = Vector3(0, 0, 1);
			dir = dir.normalize();
			// sphere cast against static geometry (walls, pillars) so the dash stops short of them
			float reach = kDashSpeed * kDashTime;
			if(PhysicSystem* physics = DemoScene::Physics(Scene())) {
				const PhysicsQueryHit hit = physics->SphereCast(position, kRadius * 0.9f, dir, reach,
					PhysicsQueryFilter{}.StaticOnly().Ignore(m_player.entity));
				if(hit.hit) reach = (std::max)(0.0f, hit.distance - 0.15f);
			}
			m_dashDir = dir;
			m_dashTimer = reach / kDashSpeed;
			m_dashCooldown = kDashCooldown;
			++m_dashes;
			m_audio.Play(m_dashSound, 0.55f, 1.1f);
			m_dashFx.Spawn(position, 0.7f);
			if(m_dashes <= 3 || m_dashes % 10 == 0) DemoLog(Scene(), "[prism] dash n=%d reach=%.2f t=%.2f", m_dashes, reach, m_session.phaseTime);
		}

		Vector3 flat;
		if(m_dashTimer > 0.0f) {
			m_dashTimer -= dt;
			flat = m_dashDir * kDashSpeed;
			if(m_dashTimer <= 0.0f) flat = m_dashDir * kMaxSpeed;
		} else {
			const Vector3 want = move * kMaxSpeed;
			flat = Vector3(MoveTowards(v.x, want.x, kAccel * dt), 0.0f, MoveTowards(v.z, want.z, kAccel * dt));
		}
		m_velocity = flat;
		m_player.SetVelocity(Vector3(flat.x, (std::min)(v.y, 2.0f), flat.z), RollSpin(flat));

		// safety: out of the arena (should not happen) -> back to start
		if(position.y < -5.0f || std::fabs(position.x) > arenaHalf + 4.0f || std::fabs(position.z) > arenaHalf + 4.0f) {
			m_player.Teleport(m_start);
			DemoLog(Scene(), "[prism] reset reason=out t=%.2f", m_session.phaseTime);
		}
	}

	// Steers toward the best prism and away from hazards; dashes across open distance or through a laser.
	void Autopilot(Vector3& move, bool& dash) {
		using namespace DemoGames;
		const Vector3 p = PlayerPosition();
		const Prism* best = nullptr;
		float bestCost = 1e30f;
		for(const Prism& prism : m_prisms) {
			if(!prism.active) continue;
			const Vector3 d = Flat(prism.position - p);
			float cost = d.length();
			for(const Hazard& h : m_hazards) {
				const float closeness = DistanceToHazard(h, prism.position);
				if(closeness < 2.5f) cost += 6.0f;
			}
			if(&prism == m_autoTarget) cost -= 3.0f; // keep the current target (hysteresis)
			if(cost < bestCost) { bestCost = cost; best = &prism; }
		}
		m_autoTarget = best;
		Vector3 desire = best ? Flat(best->position - p) : Flat(m_start - p);
		const float distance = desire.length();
		if(distance > 1e-3f) desire = desire * (1.0f / distance);

		// hazard repulsion (look slightly ahead along the current velocity)
		const Vector3 ahead = p + Flat(m_velocity) * 0.25f;
		Vector3 push;
		float danger = 0.0f;
		for(const Hazard& h : m_hazards) {
			Vector3 closest;
			const float dist = DistanceToHazard(h, ahead, &closest);
			const float reach = h.laser ? 2.6f : 3.0f;
			if(dist < reach) {
				Vector3 away = Flat(ahead - closest);
				if(away.length() < 1e-3f) away = Vector3(-desire.z, 0, desire.x);
				const float w = (reach - dist) / reach;
				push = push + away.normalize() * (w * 2.2f);
				danger = (std::max)(danger, w);
			}
		}
		// pillar avoidance (static obstacles)
		for(const Vector3& pillar : m_pillars) {
			Vector3 away = Flat(ahead - pillar);
			const float dist = away.length() - pillar.y;
			if(dist < 2.0f && away.length() > 1e-3f) push = push + away.normalize() * ((2.0f - dist) * 0.8f);
		}
		Vector3 steer = desire + push;
		if(steer.length() > 1e-3f) steer = steer.normalize();
		move = steer;
		// dash when the target is far and the way is clear, or to escape a laser that is about to hit
		dash = (distance > 8.0f && danger < 0.05f && m_dashCooldown <= 0.0f) || (danger > 0.6f && m_invulnerable <= 0.0f);
	}

	static float DistanceToHazard(const Hazard& h, const Vector3& point, Vector3* closestOut = nullptr) {
		using namespace DemoGames;
		Vector3 closest = h.position;
		if(h.laser) {
			const Vector3 dir(std::cos(h.angle), 0.0f, -std::sin(h.angle));
			const Vector3 rel = Flat(point - h.center);
			const float t = Clamp(rel.dot(dir), -h.length, h.length);
			closest = h.center + dir * t;
		}
		if(closestOut) *closestOut = closest;
		return LengthXZ(point - closest);
	}

	// ------------------------------------------------------------------ events
	void ClearEvents() {
		if(PrismRunner* runner = m_runner.TryGet()) {
			runner->pendingTriggers.clear();
			runner->pendingImpact = 0.0f;
		}
	}

	void HandleEvents() {
		using namespace DemoGames;
		PrismRunner* runner = m_runner.TryGet();
		if(!runner) return;
		for(const PrismRunner::TouchEvent& e : runner->pendingTriggers) {
			if(e.name.rfind("Prism ", 0) == 0) {
				const int index = std::atoi(e.name.c_str() + 6);
				if(index >= 0 && index < static_cast<int>(m_prisms.size())) Collect(m_prisms[static_cast<size_t>(index)]);
			} else if(e.name.rfind("Laser ", 0) == 0 || e.name.rfind("Spike ", 0) == 0) {
				Hit(e.entity);
			}
		}
		runner->pendingTriggers.clear();
		if(runner->pendingImpact > 6.0f) {
			m_audio.Play(m_bumpSound, Clamp(runner->pendingImpact / 30.0f, 0.2f, 0.6f));
			m_shake = (std::max)(m_shake, 0.25f);
		}
		runner->pendingImpact = 0.0f;
	}

	void Collect(Prism& prism) {
		using namespace DemoGames;
		if(!prism.active) return;
		prism.active = false;
		prism.respawn = 2.5f;
		++m_collected;
		m_combo = m_comboTimer > 0.0f ? m_combo + 1 : 1;
		m_comboTimer = 2.5f;
		m_bestCombo = (std::max)(m_bestCombo, m_combo);
		const int multiplier = (std::min)(5, 1 + (m_combo - 1) / 2);
		m_score += 100 * multiplier;
		m_flash = 1.0f;
		m_collectFx.Spawn(prism.position, 0.8f);
		m_audio.Play(m_collectSound, 0.6f, 1.0f + 0.05f * static_cast<float>((std::min)(m_combo, 8)));
		if(m_combo >= 3 && m_combo % 3 == 0) {
			m_audio.Play(m_comboSound, 0.5f);
			m_banner = Format("COMBO x%d", multiplier);
			m_bannerTime = 1.2f;
			DemoLog(Scene(), "[prism] combo chain=%d x%d t=%.2f", m_combo, multiplier, m_session.phaseTime);
		}
		DemoLog(Scene(), "[prism] collect n=%d score=%d chain=%d t=%.2f", m_collected, m_score, m_combo, m_session.phaseTime);
		if(TransformComponent* t = prism.visual.T()) t->position = Vector3(prism.position.x, -40.0f, prism.position.z);
	}

	void Hit(const EntityRef& hazardEntity) {
		using namespace DemoGames;
		if(m_invulnerable > 0.0f || m_dashTimer > 0.0f) return; // dashing phases through hazards
		--m_shields;
		++m_hits;
		m_invulnerable = 1.5f;
		m_shake = 0.9f;
		m_combo = 0;
		m_comboTimer = 0.0f;
		const Vector3 p = PlayerPosition();
		Vector3 from = p;
		if(const TransformComponent* t = ComponentRef<TransformComponent>(hazardEntity).TryGet()) from = t->position;
		for(const Hazard& h : m_hazards) {
			if(h.visual.entity == hazardEntity) {
				DistanceToHazard(h, p, &from);
				break;
			}
		}
		Vector3 away = Flat(p - from);
		if(away.length() < 1e-3f) away = Vector3(0, 0, -1);
		away = away.normalize();
		m_velocity = away * 14.0f;
		m_player.SetVelocity(Vector3(m_velocity.x, 3.0f, m_velocity.z), RollSpin(m_velocity));
		m_hitFx.Spawn(p, 0.9f);
		m_audio.Play(m_hitSound, 0.8f);
		m_banner = m_shields > 0 ? Format("SHIELD -1  (%d left)", m_shields) : std::string("SHIELDS DOWN");
		m_bannerTime = 1.4f;
		DemoLog(Scene(), "[prism] hit shields=%d t=%.2f", m_shields, m_session.phaseTime);
	}

	// ------------------------------------------------------------------ world
	void PlacePrism(Prism& prism, bool initial) {
		using namespace DemoGames;
		// random spot inside the arena that keeps clear of pillars, laser hubs and the start
		Vector3 spot;
		for(int attempt = 0; attempt < 40; ++attempt) {
			const float limit = arenaHalf - 3.0f;
			spot = Vector3(m_rng.Range(-limit, limit), 1.0f, m_rng.Range(-limit, limit));
			bool ok = LengthXZ(spot - m_start) > (initial ? 5.0f : 0.0f);
			for(const Vector3& pillar : m_pillars) if(LengthXZ(spot - pillar) < pillar.y + 1.8f) ok = false;
			for(const Hazard& h : m_hazards) if(h.laser && LengthXZ(spot - h.center) < 2.2f) ok = false;
			if(ok) break;
		}
		prism.position = spot;
		prism.active = true;
		prism.respawn = 0.0f;
		prism.appear = 0.0f;
		if(TransformComponent* t = prism.visual.T()) t->position = spot;
	}

	void StepPrisms(float dt) {
		for(Prism& prism : m_prisms) {
			prism.spin += dt * 1.8f;
			prism.appear = (std::min)(1.0f, prism.appear + dt * 2.5f);
			if(!prism.active) {
				prism.respawn -= dt;
				if(prism.respawn <= 0.0f && m_session.Is(DemoPhase::Playing)) PlacePrism(prism, false);
			}
		}
	}

	void StepHazards(float dt) {
		using namespace DemoGames;
		const float t = m_time;
		for(Hazard& h : m_hazards) {
			TransformComponent* tr = h.visual.T();
			if(!tr) continue;
			if(h.laser) {
				h.angle = h.phase + t * h.speed;
				h.position = h.center;
				tr->position = h.center;
				tr->SetRotation(YawQuaternion(h.angle));
			} else {
				h.position = h.center + h.axis * (std::sin(t * h.speed + h.phase) * h.length);
				tr->position = h.position;
				tr->SetRotation(YawQuaternion(t * 2.0f + h.phase));
			}
		}
		(void)dt;
	}

	// ------------------------------------------------------------------ visuals
	void UpdateLights() {
		using namespace DemoGames;
		const Vector3 p = PlayerPosition();
		const float t = m_visualTime;
		const float beat = std::pow(0.5f + 0.5f * std::cos(t * kTwoPi * 2.0f), 6.0f); // 120 bpm pulse
		for(size_t i = 0; i < m_lights.size(); ++i) {
			FloorLight& f = m_lights[i];
			LightComponent* l = f.light.TryGet();
			if(!l) continue;
			const float r = std::sqrt(f.x * f.x + f.z * f.z);
			const float wave = 0.5f + 0.5f * std::sin(r * 0.35f - t * 3.0f);
			const float nearPlayer = Clamp01(1.0f - LengthXZ(Vector3(f.x, 0, f.z) - p) / 7.0f);
			const float hue = std::fmod(0.55f + std::atan2(f.z, f.x) / kTwoPi * 0.5f + t * 0.03f + 1.0f, 1.0f);
			const float3 c = Hue(hue);
			const float k = 0.25f + 0.9f * wave * wave + 0.35f * beat + 1.6f * nearPlayer + m_flash * 0.8f;
			l->light.Diffuse = DirectX::XMFLOAT4(c.x * k, c.y * k, c.z * k, 1.0f);
			l->dirty = true;
		}
		for(size_t i = 0; i < m_pillarLights.size(); ++i) {
			LightComponent* l = m_pillarLights[i].TryGet();
			if(!l) continue;
			const float3 c = Palette(static_cast<int>(i));
			const float k = 1.4f + 0.8f * beat;
			l->light.Diffuse = DirectX::XMFLOAT4(c.x * k, c.y * k, c.z * k, 1.0f);
			l->dirty = true;
		}
		if(LightComponent* l = m_playerLight.TryGet()) {
			const float hurt = m_invulnerable > 0.0f ? 0.5f + 0.5f * std::sin(t * 30.0f) : 0.0f;
			const float k = 2.4f + m_flash * 2.0f;
			l->light.Position = DirectX::XMFLOAT4(p.x, p.y + 0.6f, p.z, 1.0f);
			l->light.Diffuse = DirectX::XMFLOAT4((0.6f + hurt) * k, (0.95f - hurt * 0.6f) * k, (1.0f - hurt * 0.6f) * k, 1.0f);
			l->dirty = true;
		}
	}

	static float3 Hue(float h) {
		const float r = DemoGames::Clamp01(std::fabs(h * 6.0f - 3.0f) - 1.0f);
		const float g = DemoGames::Clamp01(2.0f - std::fabs(h * 6.0f - 2.0f));
		const float b = DemoGames::Clamp01(2.0f - std::fabs(h * 6.0f - 4.0f));
		return float3(r, g, b);
	}

	void UpdateVisuals(float dt) {
		using namespace DemoGames;
		(void)dt;
		const Vector3 p = PlayerPosition();
		// player glow, flicker while invulnerable
		const bool blink = m_invulnerable > 0.0f && std::fmod(m_visualTime * 12.0f, 1.0f) < 0.5f;
		const float glow = blink ? 0.3f : (m_dashTimer > 0.0f ? 5.0f : 2.2f + m_flash * 2.0f);
		m_playerVisual.SetEmissive(0.55f, 0.95f, 1.0f, glow);
		if(TransformComponent* trail = m_trail.TryGet()) trail->position = p;

		for(Prism& prism : m_prisms) {
			TransformComponent* t = prism.visual.T();
			if(!t || !prism.active) continue;
			const float bob = std::sin(m_visualTime * 2.2f + static_cast<float>(prism.colorIndex)) * 0.18f;
			t->position = Vector3(prism.position.x, prism.position.y + bob, prism.position.z);
			t->SetRotation(EulerQuaternion(0.0f, prism.spin, 0.6155f));
			const float s = 0.2f + 0.8f * prism.appear;
			t->scale = Vector3(0.75f * s, 0.75f * s, 0.75f * s);
			const float3 c = Palette(prism.colorIndex);
			prism.visual.SetEmissive(c.x, c.y, c.z, 2.2f + 0.8f * std::sin(m_visualTime * 5.0f + static_cast<float>(prism.colorIndex)));
		}
		for(const Hazard& h : m_hazards) {
			const float pulse = 0.5f + 0.5f * std::sin(m_visualTime * (h.laser ? 9.0f : 5.0f) + h.phase);
			h.visual.SetEmissive(1.0f, h.laser ? 0.08f : 0.35f, h.laser ? 0.12f : 0.05f, 2.5f + 2.0f * pulse);
		}
	}

	void UpdateCamera(float dt) {
		using namespace DemoGames;
		TransformComponent* camera = m_cameraTransform.TryGet();
		CameraComponent* lens = m_camera.TryGet();
		if(!camera || !lens) return;
		const Vector3 p = PlayerPosition();
		Vector3 wantPos, wantLook;
		float wantFov = 0.95f;
		if(m_session.Is(DemoPhase::Title)) {
			const float a = m_visualTime * 0.12f;
			wantPos = Vector3(std::sin(a) * 40.0f, 26.0f, -std::cos(a) * 40.0f);
			wantLook = Vector3(0, 0, 0);
			wantFov = 0.9f;
		} else {
			const Vector3 lead = Flat(m_velocity) * 0.25f;
			wantPos = p + Vector3(0.0f, 15.0f, -12.5f) + lead;
			wantLook = p + Vector3(0.0f, 0.5f, 1.2f) + lead;
			wantFov = 0.92f + (m_dashTimer > 0.0f ? 0.12f : 0.0f);
		}
		if(!m_cameraInit) { m_camPos = wantPos; m_camLook = wantLook; m_camFov = wantFov; m_cameraInit = true; }
		const float rate = m_session.Is(DemoPhase::Title) ? 2.0f : 6.0f;
		m_camPos = Vec3Lerp(wantPos, m_camPos, std::exp(-rate * dt));
		m_camLook = Vec3Lerp(wantLook, m_camLook, std::exp(-rate * 1.5f * dt));
		m_camFov = Smooth(m_camFov, wantFov, 6.0f, dt);
		const float amount = m_shake * 0.25f;
		const Vector3 jitter(std::sin(m_visualTime * 51.0f) * amount, std::sin(m_visualTime * 63.0f + 1.0f) * amount, 0.0f);
		camera->position = m_camPos + jitter;
		lens->Target = m_camLook + jitter * 0.5f;
		lens->isLock = true;
		lens->FOV = m_camFov;
	}

	// ------------------------------------------------------------------ HUD
	void DrawHud() {
		using namespace DemoGames;
		DemoHud hud(Scene());
		const D2D1::ColorF accent = Rgba(0.2f, 0.95f, 1.0f);
		const D2D1::ColorF pink = Rgba(1.0f, 0.3f, 0.8f);
		const D2D1::ColorF dim = Rgba(0.62f, 0.7f, 0.85f);
		SyncResultUi(accent, pink);

		if(m_session.Is(DemoPhase::Title)) {
			const float w = 560.0f, h = 300.0f;
			hud.Card(w, h, pink, 0.2f);
			const float x = hud.CardX(w), y = hud.CardY(h);
			hud.TextCenter("PRISM RUN", 640.0f, y + 26.0f, 64.0f, accent);
			hud.TextCenter(Format("collect prisms for %.0f seconds", roundSeconds), 640.0f, y + 104.0f, 18.0f, dim);
			const char* lines[] = {"{PrismRun/Move}   roll", "{PrismRun/Dash}   dash (passes through hazards)",
				"chain pickups within 2.5 s for a multiplier", "lasers and spikes cost a shield"};
			float ly = y + 140.0f;
			for(const char* line : lines) { hud.Text(Prompt(line), x + 70.0f, ly, 18.0f); ly += 26.0f; }
			const float blink = 0.55f + 0.45f * std::sin(m_visualTime * 4.0f);
			hud.TextCenter(Prompt("press {PrismRun/Start}"), 640.0f, y + h - 40.0f, 20.0f, Rgba(1, 1, 1, blink));
			return;
		}

		// top bar: score / time / shields
		hud.AccentPanel(24.0f, 20.0f, 300.0f, 96.0f, accent);
		hud.Text("SCORE", 40.0f, 28.0f, 15.0f, dim);
		hud.Text(Format("%d", m_score), 40.0f, 46.0f, 44.0f);
		const float remaining = m_session.Is(DemoPhase::Playing) ? (std::max)(0.0f, roundSeconds - m_session.phaseTime)
			: m_session.Is(DemoPhase::Countdown) ? roundSeconds : 0.0f;
		hud.Panel(560.0f, 20.0f, 160.0f, 70.0f);
		hud.TextCenter(Format("%.1f", remaining), 640.0f, 26.0f, 44.0f, remaining < 10.0f ? pink : Rgba(1, 1, 1));
		hud.Bar(568.0f, 80.0f, 144.0f, 5.0f, remaining / roundSeconds, accent);

		hud.AccentPanel(956.0f, 20.0f, 300.0f, 96.0f, pink);
		hud.Text("SHIELDS", 972.0f, 28.0f, 15.0f, dim);
		for(int i = 0; i < shields; ++i) {
			const bool on = i < m_shields;
			hud.Panel(972.0f + 44.0f * static_cast<float>(i), 56.0f, 36.0f, 36.0f, on ? pink : Rgba(1, 1, 1, 0.12f));
		}
		hud.TextRight(Format("%d", m_collected), 1240.0f, 52.0f, 40.0f, accent);
		hud.TextRight("PRISMS", 1240.0f, 28.0f, 15.0f, dim);

		// combo + dash meters
		if(m_combo > 0) {
			const int multiplier = (std::min)(5, 1 + (m_combo - 1) / 2);
			hud.AccentPanel(24.0f, 130.0f, 220.0f, 56.0f, pink);
			hud.Text(Format("CHAIN %d  x%d", m_combo, multiplier), 40.0f, 136.0f, 22.0f, pink);
			hud.Bar(40.0f, 170.0f, 188.0f, 6.0f, m_comboTimer / 2.5f, pink);
		}
		hud.Panel(24.0f, 640.0f, 240.0f, 56.0f);
		hud.Text("DASH", 40.0f, 646.0f, 15.0f, dim);
		hud.Bar(40.0f, 674.0f, 208.0f, 10.0f, 1.0f - m_dashCooldown / kDashCooldown,
			m_dashCooldown <= 0.0f ? accent : Rgba(0.4f, 0.5f, 0.7f, 0.9f));
		if(autopilot) hud.Text("AUTOPILOT", 1120.0f, 670.0f, 15.0f, Rgba(0.45f, 0.85f, 1.0f, 0.8f));

		if(m_bannerTime > 0.0f) {
			const float alpha = Clamp01(m_bannerTime / 0.3f);
			hud.TextCenter(m_banner, 640.0f, 150.0f, 40.0f, Rgba(1.0f, 0.85f, 0.4f, alpha));
		}

		if(m_session.Is(DemoPhase::Countdown)) {
			const float beatFraction = m_session.phaseTime - std::floor(m_session.phaseTime);
			hud.Countdown((std::max)(1, m_session.lastBeat), beatFraction, accent);
		} else if(m_session.Is(DemoPhase::Playing) && m_session.phaseTime < 0.8f) {
			hud.Countdown(0, m_session.phaseTime / 0.8f, accent);
		}

		if(m_session.Is(DemoPhase::Result) && !m_resultUi.bound) {
			const float w = 500.0f, h = 300.0f;
			const bool survived = m_shields > 0;
			const D2D1::ColorF tone = survived ? accent : pink;
			hud.Card(w, h, tone, 0.35f * Clamp01(m_session.phaseTime * 2.0f));
			const float x = hud.CardX(w), y = hud.CardY(h);
			hud.TextCenter(survived ? "TIME UP" : "SHIELDS DOWN", 640.0f, y + 24.0f, 46.0f, tone);
			const std::pair<const char*, std::string> rows[] = {
				{"SCORE", Format("%d", m_score)}, {"PRISMS", Format("%d", m_collected)},
				{"BEST CHAIN", Format("%d", m_bestCombo)}, {"HITS / DASHES", Format("%d / %d", m_hits, m_dashes)},
			};
			float ry = y + 100.0f;
			for(const auto& row : rows) {
				hud.Text(row.first, x + 60.0f, ry, 18.0f, dim);
				hud.TextRight(row.second, x + w - 60.0f, ry - 4.0f, 24.0f);
				ry += 36.0f;
			}
			if(m_session.phaseTime > 1.0f) hud.TextCenter(Prompt("{PrismRun/Retry}  -  play again"), 640.0f, y + h - 34.0f, 17.0f, Rgba(1, 1, 1, 0.8f));
		}
	}

	// ------------------------------------------------------------------ result UI (widgets)
	struct ResultUi {
		bool bound = false;
		ComponentRef<UIRectComponent> root;
		ComponentRef<UIRectComponent> buttons;
		ComponentRef<UIImageComponent> dim, top, bottom;
		ComponentRef<UITextComponent> title;
		std::array<ComponentRef<UITextComponent>, 4> values;
	};

	UISystem* Ui() const {
		SceneContext* context = Scene();
		return context && context->system ? context->system->GetSystem<UISystem>() : nullptr;
	}

	void BindResultUi(SceneContext* context) {
		using namespace DemoGames;
		m_resultUi = ResultUi{};
		m_resultUi.root = ComponentRef<UIRectComponent>(DemoScene::FindByName(context, "Result UI"));
		m_resultUi.buttons = ComponentRef<UIRectComponent>(DemoScene::FindByName(context, "Result Buttons"));
		m_resultUi.dim = ComponentRef<UIImageComponent>(DemoScene::FindByName(context, "Result Dim"));
		m_resultUi.top = ComponentRef<UIImageComponent>(DemoScene::FindByName(context, "Result Card Top"));
		m_resultUi.bottom = ComponentRef<UIImageComponent>(DemoScene::FindByName(context, "Result Card Bottom"));
		m_resultUi.title = ComponentRef<UITextComponent>(DemoScene::FindByName(context, "Result Title"));
		bool complete = m_resultUi.root.TryGet() && m_resultUi.buttons.TryGet() && m_resultUi.dim.TryGet() &&
			m_resultUi.top.TryGet() && m_resultUi.bottom.TryGet() && m_resultUi.title.TryGet();
		for(size_t i = 0; i < m_resultUi.values.size(); ++i) {
			m_resultUi.values[i] = ComponentRef<UITextComponent>(DemoScene::FindByName(context, Format("Result Row %d Value", static_cast<int>(i))));
			complete = complete && m_resultUi.values[i].TryGet();
		}
		m_resultUi.bound = complete && Ui();
		if(UIRectComponent* root = m_resultUi.root.TryGet()) root->visible = false;
		DemoLog(context, "[prism] ui result panel=%s", m_resultUi.bound ? "widgets" : "hud");
	}

	// Frame side: button clicks and Submit are latched for FixedUpdate like the action presses.
	void LatchUiEvents() {
		UISystem* ui = m_resultUi.bound ? Ui() : nullptr;
		if(!ui) return;
		SceneContext* context = Scene();
		if(ui->WasClicked(context, "Result Play Again")) m_uiRetry = true;
		if(ui->WasClicked(context, "Result Title Button")) m_uiTitle = true;
		if(ui->AnyEvent(context, ScriptUIEventKind::Submit)) m_uiSubmitted = true;
		if(m_session.Is(DemoPhase::Result)) {
			const std::string selected = ui->SelectedName(context);
			if(!selected.empty() && selected != m_uiLoggedSelection) {
				m_uiLoggedSelection = selected;
				DemoGames::DemoLog(context, "[prism] ui result selected=%s t=%.2f", selected.c_str(), m_session.phaseTime);
			}
		} else {
			m_uiLoggedSelection.clear();
		}
	}

	// Render side: shows the panel in the result phase and fills it in (same look as the DemoHud card).
	void SyncResultUi(const D2D1::ColorF& accent, const D2D1::ColorF& pink) {
		using namespace DemoGames;
		if(!m_resultUi.bound) return;
		UIRectComponent* root = m_resultUi.root.TryGet();
		if(!root) return;
		const bool show = m_session.Is(DemoPhase::Result);
		root->visible = show;
		if(!show) return;
		const bool survived = m_shields > 0;
		const D2D1::ColorF tone = survived ? accent : pink;
		const ui::Color toneColor{ tone.r, tone.g, tone.b, 1.0f };
		if(UIImageComponent* dim = m_resultUi.dim.TryGet()) dim->color = { 0.0f, 0.0f, 0.02f, 0.35f * Clamp01(m_session.phaseTime * 2.0f) };
		if(UIImageComponent* top = m_resultUi.top.TryGet()) top->color = toneColor;
		if(UIImageComponent* bottom = m_resultUi.bottom.TryGet()) bottom->color = { tone.r, tone.g, tone.b, 0.5f };
		if(UITextComponent* title = m_resultUi.title.TryGet()) {
			title->text = survived ? "TIME UP" : "SHIELDS DOWN";
			title->color = toneColor;
		}
		const std::string values[4] = { Format("%d", m_score), Format("%d", m_collected), Format("%d", m_bestCombo),
			Format("%d / %d", m_hits, m_dashes) };
		for(size_t i = 0; i < m_resultUi.values.size(); ++i) {
			if(UITextComponent* text = m_resultUi.values[i].TryGet()) text->text = values[i];
		}
		if(UIRectComponent* buttons = m_resultUi.buttons.TryGet()) buttons->visible = m_session.phaseTime > 1.0f;
	}

	// ---- state
	DemoGames::DemoSession m_session;
	DemoGames::DemoRng m_rng;
	bool m_bound = false;
	int m_round = 0;
	float m_time = 0.0f;
	float m_visualTime = 0.0f;
	float m_lastTick = 0.0f;
	int m_score = 0;
	int m_collected = 0;
	int m_combo = 0;
	int m_bestCombo = 0;
	float m_comboTimer = 0.0f;
	int m_shields = 3;
	int m_hits = 0;
	int m_dashes = 0;
	float m_invulnerable = 0.0f;
	float m_dashTimer = 0.0f;
	float m_dashCooldown = 0.0f;
	Vector3 m_dashDir{0, 0, 1};
	Vector3 m_velocity;
	float m_shake = 0.0f;
	float m_flash = 0.0f;
	std::string m_banner;
	float m_bannerTime = 0.0f;
	const Prism* m_autoTarget = nullptr;
	ResultUi m_resultUi;
	bool m_uiRetry = false;
	bool m_uiTitle = false;
	bool m_uiSubmitted = false;
	std::string m_uiLoggedSelection;

	DemoGames::DemoBody m_player;
	DemoGames::DemoVisual m_playerVisual;
	ComponentRef<PrismRunner> m_runner;
	Vector3 m_start;
	ComponentRef<LightComponent> m_playerLight;
	ComponentRef<TransformComponent> m_trail;
	ComponentRef<EffectComponent> m_trailEffect;
	std::vector<Prism> m_prisms;
	std::vector<Hazard> m_hazards;
	std::vector<Vector3> m_pillars;   // x, half width (in y), z
	std::vector<FloorLight> m_lights;
	std::vector<ComponentRef<LightComponent>> m_pillarLights;

	ComponentRef<TransformComponent> m_cameraTransform;
	ComponentRef<CameraComponent> m_camera;
	bool m_cameraInit = false;
	Vector3 m_camPos, m_camLook;
	float m_camFov = 0.95f;

	DemoGames::DemoAudio m_audio;
	ComponentRef<AudioComponent> m_music;
	DemoGames::DemoEffectPool m_collectFx;
	DemoGames::DemoEffectPool m_hitFx;
	DemoGames::DemoEffectPool m_dashFx;
	std::shared_ptr<AudioData> m_beepLow, m_beepHigh, m_collectSound, m_comboSound, m_dashSound, m_hitSound, m_bumpSound,
		m_finishSound, m_overSound;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PrismRunGame>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Prism Run game controller.";
	desc.Add({
		sc::Bool("Autopilot"),
		sc::Float("RoundSeconds").Min(5).Units("s"),
		sc::Int("Shields").Min(1),
		sc::Float("ArenaHalf", "Half size of the arena.").Units("m"),
		sc::UInt("Seed"),
	});
}
