#pragma once

#include "Scene/Schema/ComponentSchema.h"

// TOPPLE YARD - physics demolition (ISSUE-049, Docs/Games/DemoGames.md).
//
// A dusk quarry with towers and walls built from about 2000 dynamic bricks, ringed by a city of a few
// thousand static instances (GPU culling). Fire 12 heavy cannon balls; every brick that falls, slides
// or tips over scores. ToppleYardGame owns aiming, the ballistic preview, the ball pool, scoring, the
// camera and the HUD; ToppleBall queues contact impulses for dust bursts and impact sounds.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/ToppleYard/ToppleBall.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

class ToppleYardGame : public DemoGames::DemoGameBase {
public:
	ToppleYardGame() : DemoGames::DemoGameBase("ToppleYardGame") {}

	// ---- scene fields
	bool autopilot = false;
	int shots = 12;
	float launchSpeed = 36.0f;

	YAML::Node encode() override {
		YAML::Node node;
		node["Autopilot"] = autopilot;
		node["Shots"] = shots;
		node["LaunchSpeed"] = launchSpeed;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Autopilot"]) autopilot = node["Autopilot"].as<bool>();
		if(node["Shots"]) shots = (std::max)(1, node["Shots"].as<int>());
		if(node["LaunchSpeed"]) launchSpeed = (std::max)(5.0f, node["LaunchSpeed"].as<float>());
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("ToppleYardGame autopilot=%d shots=%d speed=%.1f", autopilot ? 1 : 0, shots, launchSpeed);
		ImGui::Text("phase=%d toppled=%d / %d fired=%d", static_cast<int>(m_session.phase), m_toppled,
			static_cast<int>(m_blocks.size()), m_fired);
	}

	void OnStart() override {
		using namespace DemoGames;
		UseActions({"ToppleYard"}, InputAssets::kToppleYard, {"ToppleYard/Aim", "ToppleYard/Fire", "ToppleYard/Start", "ToppleYard/Retry"});
		m_bound = false;
		m_session.Enter(DemoPhase::Title);
		m_session.countdownSeconds = 3.0f;
	}

	void OnUpdate(float dt) override {
		SampleActions(dt);
		if(!m_bound) return;
		m_visualTime += dt;
		UpdateVisuals(dt);
		UpdateCamera(dt);
	}

	void OnFixedUpdate(float dt) override {
		using namespace DemoGames;
		if(dt <= 0.0f) return;
		if(!m_bound && !Bind()) return;
		m_time += dt;
		m_shake = (std::max)(0.0f, m_shake - dt * 2.0f);
		m_bannerTime = (std::max)(0.0f, m_bannerTime - dt);
		StepBalls(dt);
		ScanBlocks(dt);

		switch(m_session.phase) {
		case DemoPhase::Title:
			m_session.phaseTime += dt;
			// the towers settle while the title is up; the count starts from the settled poses
			if(autopilot && m_session.phaseTime > 2.0f) DriveButton("ToppleYard/Start", true, true);
			if(m_session.phaseTime > 1.0f && Pressed("ToppleYard/Start")) BeginCountdown();
			break;
		case DemoPhase::Countdown: {
			const int beat = m_session.TickCountdown(dt);
			if(beat >= 1) {
				m_audio.Play(m_beepLow, 0.6f);
				DemoLog(Scene(), "[topple] countdown %d", beat);
			}
			if(m_session.CountdownDone()) {
				m_session.Enter(DemoPhase::Playing);
				m_audio.Play(m_beepHigh, 0.65f);
				CaptureRestPoses();
				DemoLog(Scene(), "[topple] go blocks=%d shots=%d autopilot=%d", static_cast<int>(m_blocks.size()), shots,
					autopilot ? 1 : 0);
			}
			break;
		}
		case DemoPhase::Playing:
			m_session.phaseTime += dt;
			StepAim(dt);
			if(m_session.phaseTime - m_lastTick >= 5.0f) {
				m_lastTick = m_session.phaseTime;
				DemoLog(Scene(), "[topple] tick t=%.1f fired=%d toppled=%d awake=%d thawed=%d", m_session.phaseTime, m_fired,
					m_toppled, m_awake, m_thawed);
			}
			// the round ends once every ball is spent and the yard has (mostly) settled
			if(m_fired >= shots && m_sinceShot > 4.0f && (m_awake < 12 || m_sinceShot > 10.0f)) Finish();
			break;
		case DemoPhase::Result:
			m_session.phaseTime += dt;
			if(m_session.phaseTime > 1.0f && Pressed("ToppleYard/Retry")) Rebuild();
			break;
		}
		ClearPresses();
	}

	void OnDraw() override {
		if(!m_bound) return;
		DrawHud();
	}

private:
	using DemoPhase = DemoGames::DemoPhase;

	struct Block {
		DemoGames::DemoVisual visual;
		DemoGames::DemoBody body;
		// Blocks stay kinematic ("frozen") until a ball or a moving block comes close: a 400-body yard
		// would otherwise keep the solver busy every step and tall stacks creep apart on their own.
		bool frozen = true;
		bool frozenApplied = false;
		Vector3 rest;
		DirectX::XMFLOAT4 restRotation{0, 0, 0, 1};
		float3 color{1, 1, 1};
		bool toppled = false;
		float flash = 0.0f;
	};
	struct Ball {
		DemoGames::DemoBody body;
		ComponentRef<ToppleBall> script;
		Vector3 parked;
		float life = 0.0f;
		bool live = false;
		int shot = 0;
	};
	struct Target {
		Vector3 position;  // aim point (lower third of the structure)
		float height = 0.0f;
	};

	bool Bind() {
		using namespace DemoGames;
		SceneContext* context = Scene();
		if(!context) return false;
		EntityRef pivot = DemoScene::FindByName(context, "Cannon Pivot");
		if(!pivot.IsValid()) return false;
		if(TransformComponent* t = ComponentRef<TransformComponent>(pivot).TryGet()) m_pivot = t->position;
		m_barrel = DemoVisual::From(DemoScene::FindByName(context, "Cannon Barrel"));
		m_turret = DemoVisual::From(DemoScene::FindByName(context, "Cannon Turret"));

		m_blocks.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Block ")) {
			Block b;
			b.visual = DemoVisual::From(ref);
			b.body = DemoBody::From(ref);
			if(MaterialComponent* m = b.visual.M()) b.color = float3(m->Material.BaseColor.x, m->Material.BaseColor.y, m->Material.BaseColor.z);
			m_blocks.push_back(b);
		}
		m_balls.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Ball ")) {
			Ball b;
			b.body = DemoBody::From(ref);
			b.script = ComponentRef<ToppleBall>(ref);
			if(TransformComponent* t = b.body.T()) b.parked = t->position;
			m_balls.push_back(b);
		}
		m_dots.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Aim Dot ")) m_dots.push_back(DemoVisual::From(ref));
		m_targets.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Target ")) {
			if(TransformComponent* t = ComponentRef<TransformComponent>(ref).TryGet()) {
				m_targets.push_back(Target{t->position, t->scale.y});
			}
		}

		EntityRef cameraEntity = DemoScene::FindByName(context, "Camera");
		m_cameraTransform = ComponentRef<TransformComponent>(cameraEntity);
		m_camera = ComponentRef<CameraComponent>(cameraEntity);

		m_audio.Bind(context, "Sfx ");
		m_music = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Music"));
		m_dustFx.Bind(context, "Fx Dust ");
		m_muzzleFx.Bind(context, "Fx Muzzle ");
		m_bigFx.Bind(context, "Fx Big ");

		m_beepLow = DemoSynth::Beep(523.25f, 0.22f, 0.5f);
		m_beepHigh = DemoSynth::Beep(1046.5f, 0.5f, 0.55f);
		m_fireSound = m_audio.Load("Asset/Audio/Synth/Shot.wav");
		m_boomSound = DemoSynth::Thud(55.0f, 0.85f);
		m_crashSound = DemoSynth::Crash(0.7f);
		m_impactSound = m_audio.Load("Asset/Audio/Synth/Impact.wav");
		m_clatterSound = m_audio.Load("Asset/Audio/Synth/Break.wav");
		m_finishSound = m_audio.Load("Asset/Audio/Synth/Clear.wav");
		m_tickSound = DemoSynth::Beep(1568.0f, 0.03f, 0.12f);
		if(AudioComponent* music = m_music.TryGet()) {
			if(!music->m_AudioData && !music->FilePath.empty()) music->m_AudioData = m_audio.Load(music->FilePath.c_str());
			DemoAudio::StartLoop(context, m_music, music->m_AudioData, 0.4f);
		}

		m_yaw = 0.0f;
		m_pitch = 0.12f;
		m_bound = true;
		DemoLog(context, "[topple] start blocks=%d balls=%d targets=%d dots=%d", static_cast<int>(m_blocks.size()),
			static_cast<int>(m_balls.size()), static_cast<int>(m_targets.size()), static_cast<int>(m_dots.size()));
		return true;
	}

	void BeginCountdown() {
		m_session.Enter(DemoPhase::Countdown);
		m_fired = 0;
		m_toppled = 0;
		m_score = 0;
		m_sinceShot = 0.0f;
		m_reload = 0.0f;
		m_lastTick = 0.0f;
		m_bestShot = 0;
		DemoGames::DemoLog(Scene(), "[topple] countdown begin");
	}

	// Puts every brick back on its settled pose and starts a new round.
	void Rebuild() {
		for(Block& b : m_blocks) {
			b.body.Teleport(b.rest, b.restRotation);
			b.frozen = true;
			b.frozenApplied = false;
			b.toppled = false;
			b.flash = 0.0f;
			b.visual.SetEmissive(0.0f, 0.0f, 0.0f, 0.0f);
		}
		for(Ball& ball : m_balls) {
			ball.live = false;
			ball.body.Teleport(ball.parked);
		}
		m_followBall = -1;
		m_lastMilestone = 0;
		m_loggedImpactShot = 0;
		DemoGames::DemoLog(Scene(), "[topple] rebuild blocks=%d", static_cast<int>(m_blocks.size()));
		BeginCountdown();
	}

	void CaptureRestPoses() {
		for(Block& b : m_blocks) {
			if(TransformComponent* t = b.visual.T()) {
				b.rest = t->position;
				DirectX::XMStoreFloat4(&b.restRotation, t->rotationVector());
			}
			b.toppled = false;
		}
		m_restCaptured = true;
		m_toppled = 0;
	}

	void Finish() {
		using namespace DemoGames;
		m_session.Enter(DemoPhase::Result);
		m_audio.Play(m_finishSound, 0.8f);
		const float percent = m_blocks.empty() ? 0.0f : 100.0f * static_cast<float>(m_toppled) / static_cast<float>(m_blocks.size());
		DemoLog(Scene(), "[topple] result toppled=%d of=%d percent=%.1f score=%d shots=%d best=%d stars=%d", m_toppled,
			static_cast<int>(m_blocks.size()), percent, m_score, m_fired, m_bestShot, Stars());
	}

	int Stars() const {
		const float f = m_blocks.empty() ? 0.0f : static_cast<float>(m_toppled) / static_cast<float>(m_blocks.size());
		return f >= 0.6f ? 3 : f >= 0.35f ? 2 : f >= 0.12f ? 1 : 0;
	}

	// ------------------------------------------------------------------ aiming and firing
	Vector3 AimDirection() const {
		return Vector3(std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch), std::cos(m_yaw) * std::cos(m_pitch));
	}
	Vector3 Muzzle() const { return m_pivot + AimDirection() * 3.2f; }

	void StepAim(float dt) {
		using namespace DemoGames;
		m_reload = (std::max)(0.0f, m_reload - dt);
		m_sinceShot += dt;
		bool fire = false;
		if(autopilot) {
			// The autopilot aims by itself (a solved arc); its trigger goes through the Fire action.
			AutoAim(dt, fire);
			DriveButton("ToppleYard/Fire", fire, fire);
			fire = Pressed("ToppleYard/Fire");
		} else {
			const input::Value2 aim = Vector("ToppleYard/Aim");
			m_yaw = Clamp(m_yaw + aim.x * 0.6f * dt, -0.75f, 0.75f);
			m_pitch = Clamp(m_pitch + aim.y * 0.35f * dt, -0.05f, 0.7f);
			fire = Pressed("ToppleYard/Fire");
		}
		if(fire && m_reload <= 0.0f && m_fired < shots) Fire();
	}

	// Ballistic low-arc pitch that reaches `target` from the muzzle height.
	float SolvePitch(const Vector3& target) const {
		const float g = 9.81f;
		const Vector3 d = target - m_pivot;
		const float x = DemoGames::LengthXZ(d) - 3.0f;
		const float y = d.y;
		const float v2 = launchSpeed * launchSpeed;
		const float disc = v2 * v2 - g * (g * x * x + 2.0f * y * v2);
		if(disc < 0.0f || x <= 0.1f) return 0.6f;
		return std::atan((v2 - std::sqrt(disc)) / (g * x));
	}

	void AutoAim(float dt, bool& fire) {
		using namespace DemoGames;
		if(m_targets.empty()) return;
		const Target& target = m_targets[static_cast<size_t>(m_fired) % m_targets.size()];
		const Vector3 aim = target.position;
		const Vector3 d = aim - m_pivot;
		const float wantYaw = std::atan2(d.x, d.z);
		const float wantPitch = SolvePitch(aim);
		m_yaw = MoveTowards(m_yaw, wantYaw, 0.8f * dt);
		m_pitch = MoveTowards(m_pitch, wantPitch, 0.5f * dt);
		const bool aimed = std::fabs(m_yaw - wantYaw) < 0.002f && std::fabs(m_pitch - wantPitch) < 0.002f;
		fire = aimed && (m_fired == 0 ? m_session.phaseTime > 1.0f : m_sinceShot > (autopilot ? 3.0f : 4.5f));
	}

	void Fire() {
		using namespace DemoGames;
		if(m_balls.empty()) return;
		Ball& ball = m_balls[static_cast<size_t>(m_fired) % m_balls.size()];
		const Vector3 dir = AimDirection();
		ball.body.Teleport(Muzzle());
		ball.body.SetVelocity(dir * launchSpeed, Vector3(0.0f, 0.0f, 0.0f));
		if(ToppleBall* s = ball.script.TryGet()) { s->pendingImpulse = 0.0f; s->contacts = 0; }
		ball.live = true;
		ball.life = 9.0f;
		ball.shot = ++m_fired;
		m_followBall = static_cast<int>(&ball - m_balls.data());
		m_followTime = 0.0f;
		m_sinceShot = 0.0f;
		m_reload = 1.2f;
		m_shotStartToppled = m_toppled;
		m_recoil = 1.0f;
		m_shake = (std::max)(m_shake, 0.5f);
		m_audio.Play(m_fireSound, 0.8f);
		m_audio.Play(m_boomSound, 0.7f);
		m_muzzleFx.Spawn(Muzzle(), 0.9f);
		DemoLog(Scene(), "[topple] shot n=%d yaw=%.3f pitch=%.3f t=%.2f", m_fired, m_yaw, m_pitch, m_session.phaseTime);
	}

	void StepBalls(float dt) {
		using namespace DemoGames;
		for(Ball& ball : m_balls) {
			if(!ball.live) continue;
			ball.life -= dt;
			ToppleBall* script = ball.script.TryGet();
			if(script && script->pendingImpulse > 0.0f) {
				const float impulse = script->pendingImpulse;
				if(impulse > 40.0f) {
					m_dustFx.Spawn(script->pendingPoint, Clamp(0.5f + impulse / 600.0f, 0.5f, 1.6f));
					m_audio.Play(impulse > 250.0f ? m_crashSound : m_impactSound, Clamp(impulse / 500.0f, 0.25f, 0.9f));
					m_shake = (std::max)(m_shake, Clamp(impulse / 900.0f, 0.1f, 0.7f));
					if(m_loggedImpactShot != ball.shot) {
						m_loggedImpactShot = ball.shot;
						DemoLog(Scene(), "[topple] impact shot=%d impulse=%.0f t=%.2f", ball.shot, impulse, m_session.phaseTime);
					}
				}
				script->pendingImpulse = 0.0f;
			}
			TransformComponent* t = ball.body.T();
			if(ball.life <= 0.0f || (t && t->position.y < -20.0f)) {
				ball.live = false;
				ball.body.Teleport(ball.parked);
			}
		}
		if(m_followBall >= 0) m_followTime += dt;
	}

	// ------------------------------------------------------------------ scoring
	// Thaws frozen blocks near anything that moves: live balls (with a look-ahead so a fast ball never meets a
	// kinematic wall) and thawed blocks that are still moving. Thawed blocks stay dynamic until the next rebuild.
	void WakeBlocks(float dt) {
		using namespace DemoGames;
		m_movers.clear();
		for(const Ball& ball : m_balls) {
			if(!ball.live) continue;
			TransformComponent* t = ball.body.T();
			if(!t) continue;
			const float speed = ball.body.Velocity().length();
			m_movers.push_back({t->position, 2.4f + speed * dt * 3.0f});
		}
		for(Block& b : m_blocks) {
			if(b.frozen) {
				if(!b.frozenApplied && b.body.Dynamic()) {
					b.body.SetKinematic(true);
					b.frozenApplied = true;
				}
				continue;
			}
			if(b.body.Velocity().length() > 0.25f) {
				if(TransformComponent* t = b.visual.T()) m_movers.push_back({t->position, 2.0f});
			}
		}
		m_thawed = 0;
		for(Block& b : m_blocks) {
			if(!b.frozen) {
				++m_thawed;
				continue;
			}
			TransformComponent* t = b.visual.T();
			if(!t || !b.frozenApplied) continue;
			for(const Mover& m : m_movers) {
				if((t->position - m.position).length() < m.radius) {
					b.frozen = false;
					b.body.SetKinematic(false);
					++m_thawed;
					break;
				}
			}
		}
	}

	void ScanBlocks(float dt) {
		using namespace DemoGames;
		WakeBlocks(dt);
		int awake = 0;
		int newly = 0;
		Vector3 burstAt;
		for(Block& b : m_blocks) {
			b.flash = (std::max)(0.0f, b.flash - dt * 1.5f);
			TransformComponent* t = b.visual.T();
			if(!t) continue;
			if(!m_restCaptured) continue;
			const Vector3 delta = t->position - b.rest;
			if(!b.frozen && b.body.Velocity().length() > 0.3f) ++awake; // still moving
			if(b.toppled || !m_session.Is(DemoPhase::Playing)) continue;
			// toppled = dropped, slid or tipped clearly away from the settled pose
			DirectX::XMFLOAT4 q;
			DirectX::XMStoreFloat4(&q, t->rotationVector());
			const float dotQ = std::fabs(q.x * b.restRotation.x + q.y * b.restRotation.y + q.z * b.restRotation.z + q.w * b.restRotation.w);
			const float angle = 2.0f * std::acos(Clamp(dotQ, 0.0f, 1.0f));
			if(delta.y < -0.6f || LengthXZ(delta) > 1.2f || angle > 0.6f) {
				b.toppled = true;
				b.flash = 1.0f;
				++newly;
				burstAt = t->position;
			}
		}
		m_awake = awake;
		if(newly > 0) {
			m_toppled += newly;
			m_score += newly * 10;
			const int thisShot = m_toppled - m_shotStartToppled;
			m_bestShot = (std::max)(m_bestShot, thisShot);
			m_tickCooldown -= dt;
			if(m_tickCooldown <= 0.0f) {
				m_audio.Play(m_clatterSound, Clamp(0.2f + newly * 0.03f, 0.2f, 0.6f), 0.85f + 0.3f * DemoGames::Clamp01(newly / 20.0f));
				m_tickCooldown = 0.08f;
			}
			if(newly >= 25) m_bigFx.Spawn(burstAt, 1.4f);
			const int milestone = m_toppled / 250;
			if(milestone > m_lastMilestone) {
				m_lastMilestone = milestone;
				m_banner = Format("%d BLOCKS DOWN", milestone * 250);
				m_bannerTime = 1.6f;
				DemoLog(Scene(), "[topple] toppled=%d t=%.2f", m_toppled, m_session.phaseTime);
			}
		} else {
			m_tickCooldown = 0.0f;
		}
	}

	// ------------------------------------------------------------------ visuals
	void UpdateVisuals(float dt) {
		using namespace DemoGames;
		m_recoil = (std::max)(0.0f, m_recoil - dt * 3.0f);
		const Vector3 dir = AimDirection();
		if(TransformComponent* barrel = m_barrel.T()) {
			barrel->position = m_pivot + dir * (1.6f - m_recoil * 0.6f);
			barrel->SetRotation(EulerQuaternion(-m_pitch, m_yaw, 0.0f));
		}
		if(TransformComponent* turret = m_turret.T()) turret->SetRotation(YawQuaternion(m_yaw));
		for(Block& b : m_blocks) {
			if(b.flash <= 0.0f && !b.toppled) continue;
			if(b.flash > 0.0f) b.visual.SetEmissive(1.0f, 0.55f, 0.15f, b.flash * 2.5f);
			else if(b.toppled) { b.visual.SetEmissive(0.0f, 0.0f, 0.0f, 0.0f); }
		}
		// ballistic preview dots (hidden while a ball is in the air)
		const bool show = m_session.Is(DemoPhase::Playing) && m_fired < shots && m_reload <= 0.0f;
		const Vector3 start = Muzzle();
		const Vector3 v = dir * launchSpeed;
		for(size_t i = 0; i < m_dots.size(); ++i) {
			TransformComponent* t = m_dots[i].T();
			if(!t) continue;
			const float time = 0.09f * static_cast<float>(i + 1);
			Vector3 p = start + v * time + Vector3(0.0f, -0.5f * 9.81f * time * time, 0.0f);
			if(!show || p.y < 0.0f) p = Vector3(0.0f, -50.0f, 0.0f);
			t->position = p;
			const float pulse = 0.5f + 0.5f * std::sin(m_visualTime * 6.0f - static_cast<float>(i) * 0.5f);
			m_dots[i].SetEmissive(1.0f, 0.8f, 0.3f, 1.0f + pulse * 1.5f);
		}
	}

	void UpdateCamera(float dt) {
		using namespace DemoGames;
		TransformComponent* camera = m_cameraTransform.TryGet();
		CameraComponent* lens = m_camera.TryGet();
		if(!camera || !lens) return;
		const Vector3 dir = Flat(AimDirection()).normalize();
		Vector3 wantPos, wantLook;
		float wantFov = 0.95f;
		bool following = false;
		if(m_session.Is(DemoPhase::Title) || m_session.Is(DemoPhase::Result)) {
			const float a = m_visualTime * 0.08f;
			wantPos = Vector3(std::sin(a) * 70.0f, 30.0f, 48.0f - std::cos(a) * 70.0f);
			wantLook = Vector3(0.0f, 6.0f, 48.0f);
			wantFov = 0.85f;
		} else if(m_followBall >= 0 && m_followTime < 2.6f && m_balls[static_cast<size_t>(m_followBall)].live) {
			// chase the ball from behind and above along the firing line (not its velocity, which flips on a
			// bounce and would put the camera inside the rubble); let go once it has slowed down in the yard
			const Ball& ball = m_balls[static_cast<size_t>(m_followBall)];
			const TransformComponent* b = ball.body.T();
			if(b && (m_followTime < 0.4f || ball.body.Velocity().length() > 8.0f)) {
				following = true;
				wantPos = b->position - dir * 15.0f + Vector3(0.0f, 7.5f, 0.0f);
				wantPos.y = (std::max)(wantPos.y, 6.0f);
				wantLook = b->position + dir * 8.0f;
				wantFov = 1.0f;
			}
		}
		if(!following && !(m_session.Is(DemoPhase::Title) || m_session.Is(DemoPhase::Result))) {
			wantPos = m_pivot - dir * 10.0f + Vector3(0.0f, 5.5f, 0.0f);
			wantLook = m_pivot + dir * 36.0f + Vector3(0.0f, 4.0f, 0.0f);
			wantFov = 0.9f;
		}
		if(!m_cameraInit) { m_camPos = wantPos; m_camLook = wantLook; m_camFov = wantFov; m_cameraInit = true; }
		const float rate = following ? 5.0f : 2.5f;
		m_camPos = Vec3Lerp(wantPos, m_camPos, std::exp(-rate * dt));
		m_camLook = Vec3Lerp(wantLook, m_camLook, std::exp(-rate * 1.4f * dt));
		m_camFov = Smooth(m_camFov, wantFov, 3.0f, dt);
		const float amount = m_shake * 0.3f;
		const Vector3 jitter(std::sin(m_visualTime * 41.0f) * amount, std::sin(m_visualTime * 57.0f + 0.7f) * amount, 0.0f);
		camera->position = m_camPos + jitter;
		lens->Target = m_camLook + jitter * 0.4f;
		lens->isLock = true;
		lens->FOV = m_camFov;
	}

	// ------------------------------------------------------------------ HUD
	void DrawHud() {
		using namespace DemoGames;
		DemoHud hud(Scene());
		const D2D1::ColorF accent = Rgba(1.0f, 0.62f, 0.22f);
		const D2D1::ColorF dim = Rgba(0.75f, 0.72f, 0.68f);
		const int total = static_cast<int>(m_blocks.size());

		if(m_session.Is(DemoPhase::Title)) {
			const float w = 560.0f, h = 290.0f;
			hud.Card(w, h, accent, 0.15f);
			const float x = hud.CardX(w), y = hud.CardY(h);
			hud.TextCenter("TOPPLE YARD", 640.0f, y + 26.0f, 62.0f, accent);
			hud.TextCenter(Format("%d blocks  -  %d cannon balls", total, shots), 640.0f, y + 102.0f, 18.0f, dim);
			const char* lines[] = {"{ToppleYard/Aim/Left} / {ToppleYard/Aim/Right}   turn the cannon", "{ToppleYard/Aim/Up} / {ToppleYard/Aim/Down}   raise / lower", "{ToppleYard/Fire}   fire",
				"every block that falls or tips over scores"};
			float ly = y + 136.0f;
			for(const char* line : lines) { hud.Text(Prompt(line), x + 90.0f, ly, 18.0f); ly += 26.0f; }
			const float blink = 0.55f + 0.45f * std::sin(m_visualTime * 4.0f);
			hud.TextCenter(m_session.phaseTime > 1.0f ? Prompt("press {ToppleYard/Start}") : std::string("settling..."), 640.0f, y + h - 38.0f, 20.0f,
				Rgba(1, 1, 1, blink));
			return;
		}

		hud.AccentPanel(24.0f, 20.0f, 330.0f, 104.0f, accent);
		hud.Text("TOPPLED", 40.0f, 28.0f, 15.0f, dim);
		hud.Text(Format("%d", m_toppled), 40.0f, 46.0f, 46.0f);
		hud.TextRight(Format("/ %d", total), 338.0f, 66.0f, 20.0f, dim);
		hud.Bar(40.0f, 108.0f, 298.0f, 6.0f, total > 0 ? static_cast<float>(m_toppled) / static_cast<float>(total) : 0.0f, accent);

		hud.AccentPanel(926.0f, 20.0f, 330.0f, 104.0f, accent);
		hud.Text("BALLS", 942.0f, 28.0f, 15.0f, dim);
		for(int i = 0; i < shots; ++i) {
			const bool left = i >= m_fired;
			hud.Dot(954.0f + 25.0f * static_cast<float>(i), 72.0f, 18.0f, left ? accent : Rgba(1, 1, 1, 0.12f));
		}
		hud.Text(Format("SCORE %d", m_score), 942.0f, 92.0f, 18.0f);

		// aim readout
		const float degYaw = m_yaw * 57.2958f;
		const float degPitch = m_pitch * 57.2958f;
		hud.Panel(24.0f, 640.0f, 300.0f, 56.0f);
		hud.Text(Format("AIM  %+.1f deg   ELEV  %.1f deg", degYaw, degPitch), 40.0f, 648.0f, 16.0f, dim);
		hud.Bar(40.0f, 676.0f, 268.0f, 8.0f, 1.0f - m_reload / 1.2f, m_reload <= 0.0f ? accent : Rgba(0.5f, 0.45f, 0.4f, 0.9f));
		if(autopilot) hud.Text("AUTOPILOT", 1120.0f, 670.0f, 15.0f, Rgba(1.0f, 0.75f, 0.4f, 0.8f));

		if(m_bannerTime > 0.0f) {
			const float alpha = Clamp01(m_bannerTime / 0.3f);
			hud.TextCenter(m_banner, 640.0f, 150.0f, 42.0f, Rgba(1.0f, 0.85f, 0.45f, alpha));
		}
		if(m_session.Is(DemoPhase::Countdown)) {
			const float beatFraction = m_session.phaseTime - std::floor(m_session.phaseTime);
			hud.Countdown((std::max)(1, m_session.lastBeat), beatFraction, accent);
		} else if(m_session.Is(DemoPhase::Playing) && m_session.phaseTime < 0.8f) {
			hud.Countdown(0, m_session.phaseTime / 0.8f, accent);
		}

		if(m_session.Is(DemoPhase::Result)) {
			const float w = 500.0f, h = 320.0f;
			hud.Card(w, h, accent, 0.3f * Clamp01(m_session.phaseTime * 2.0f));
			const float x = hud.CardX(w), y = hud.CardY(h);
			hud.TextCenter("DEMOLITION REPORT", 640.0f, y + 26.0f, 36.0f, accent);
			const int stars = Stars();
			for(int i = 0; i < 3; ++i) {
				hud.Dot(600.0f + 40.0f * static_cast<float>(i), y + 92.0f, 26.0f, i < stars ? accent : Rgba(1, 1, 1, 0.15f));
			}
			const float percent = total > 0 ? 100.0f * static_cast<float>(m_toppled) / static_cast<float>(total) : 0.0f;
			const std::pair<const char*, std::string> rows[] = {
				{"TOPPLED", Format("%d / %d", m_toppled, total)}, {"CLEARED", Format("%.1f %%", percent)},
				{"BEST SHOT", Format("%d", m_bestShot)}, {"SCORE", Format("%d", m_score)},
			};
			float ry = y + 126.0f;
			for(const auto& row : rows) {
				hud.Text(row.first, x + 60.0f, ry, 18.0f, dim);
				hud.TextRight(row.second, x + w - 60.0f, ry - 4.0f, 24.0f);
				ry += 36.0f;
			}
		}
	}

	// ---- state
	DemoGames::DemoSession m_session;
	bool m_bound = false;
	float m_time = 0.0f;
	float m_visualTime = 0.0f;
	float m_lastTick = 0.0f;
	float m_shake = 0.0f;
	float m_recoil = 0.0f;
	std::string m_banner;
	float m_bannerTime = 0.0f;

	Vector3 m_pivot;
	float m_yaw = 0.0f;
	float m_pitch = 0.12f;
	float m_reload = 0.0f;
	float m_sinceShot = 0.0f;
	int m_fired = 0;
	int m_toppled = 0;
	int m_score = 0;
	int m_awake = 0;
	struct Mover {
		Vector3 position;
		float radius = 0.0f;
	};
	std::vector<Mover> m_movers;
	int m_thawed = 0;
	int m_bestShot = 0;
	int m_shotStartToppled = 0;
	int m_lastMilestone = 0;
	int m_loggedImpactShot = 0;
	float m_tickCooldown = 0.0f;
	bool m_restCaptured = false;
	int m_followBall = -1;
	float m_followTime = 0.0f;

	DemoGames::DemoVisual m_barrel;
	DemoGames::DemoVisual m_turret;
	std::vector<Block> m_blocks;
	std::vector<Ball> m_balls;
	std::vector<DemoGames::DemoVisual> m_dots;
	std::vector<Target> m_targets;

	ComponentRef<TransformComponent> m_cameraTransform;
	ComponentRef<CameraComponent> m_camera;
	bool m_cameraInit = false;
	Vector3 m_camPos, m_camLook;
	float m_camFov = 0.95f;

	DemoGames::DemoAudio m_audio;
	ComponentRef<AudioComponent> m_music;
	DemoGames::DemoEffectPool m_dustFx;
	DemoGames::DemoEffectPool m_muzzleFx;
	DemoGames::DemoEffectPool m_bigFx;
	std::shared_ptr<AudioData> m_beepLow, m_beepHigh, m_fireSound, m_boomSound, m_crashSound, m_impactSound, m_clatterSound,
		m_finishSound, m_tickSound;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<ToppleYardGame>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Topple Yard game controller.";
	desc.Add({
		sc::Bool("Autopilot"),
		sc::Int("Shots").Min(1),
		sc::Float("LaunchSpeed").Min(5),
	});
}
