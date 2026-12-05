#pragma once

// SHARDFALL - falling-block puzzle with crystal blocks (ISSUE-049, Docs/Games/DemoGames.md).
//
// ShardfallGame is the single manager. The rules live in ShardfallRules.h (pure model); this component
// feeds them keyboard or autopilot input each fixed step, mirrors the board onto a pool of cube
// entities, throws cleared rows out as PhysX debris with Effekseer bursts, animates the backdrop
// (floating shards, pulsing clustered lights) and draws the HUD, title and result screens.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/Shardfall/ShardfallPlanner.h"
#include "Game/DemoGames/Shardfall/ShardfallRules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

class ShardfallGame : public DemoGames::DemoGameBase {
public:
	ShardfallGame() : DemoGames::DemoGameBase("ShardfallGame") {}

	// ---- scene fields
	bool autopilot = false;
	int goalLines = 150;     // 0 = endless (until top-out)
	int startLevel = 1;
	uint32_t seed = 20491u;

	YAML::Node encode() override {
		YAML::Node node;
		node["Autopilot"] = autopilot;
		node["GoalLines"] = goalLines;
		node["StartLevel"] = startLevel;
		node["Seed"] = seed;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Autopilot"]) autopilot = node["Autopilot"].as<bool>();
		if(node["GoalLines"]) goalLines = (std::max)(0, node["GoalLines"].as<int>());
		if(node["StartLevel"]) startLevel = (std::max)(1, node["StartLevel"].as<int>());
		if(node["Seed"]) seed = node["Seed"].as<uint32_t>();
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("ShardfallGame autopilot=%d goal=%d seed=%u", autopilot ? 1 : 0, goalLines, seed);
		ImGui::Text("phase=%d score=%d lines=%d level=%d", static_cast<int>(m_session.phase), m_rules.Score(),
			m_rules.Lines(), m_rules.Level());
	}

	void OnStart() override {
		using namespace DemoGames;
		TrackKeys({VK_LEFT, VK_RIGHT, VK_DOWN, VK_UP, VK_SPACE, VK_RETURN, VK_SHIFT, VK_CONTROL,
			'A', 'D', 'S', 'W', 'X', 'Z', 'C', 'R'});
		m_bound = false;
		m_session.Enter(DemoPhase::Title);
		m_session.countdownSeconds = 3.0f;
		m_round = 0;
		m_rules.Reset(seed, startLevel);
	}

	void OnUpdate(float dt) override {
		SampleKeys();
		if(!m_bound) return;
		m_visualTime += dt;
		UpdateBoardVisuals(dt);
		UpdateBackdrop(dt);
		UpdateCamera(dt);
	}

	void OnFixedUpdate(float dt) override {
		using namespace DemoGames;
		if(dt <= 0.0f) return;
		if(!m_bound && !Bind()) return;
		m_time += dt;
		for(Banner& b : m_banners) b.time = (std::max)(0.0f, b.time - dt);
		m_shake = (std::max)(0.0f, m_shake - dt * 3.0f);
		m_pulse = (std::max)(0.0f, m_pulse - dt * 1.6f);
		StepDebris(dt);

		switch(m_session.phase) {
		case DemoPhase::Title:
			m_session.phaseTime += dt;
			if((autopilot && m_session.phaseTime > 0.5f) || Pressed(VK_RETURN) || Pressed(VK_SPACE)) BeginCountdown();
			break;
		case DemoPhase::Countdown: {
			const int beat = m_session.TickCountdown(dt);
			if(beat >= 1) {
				m_audio.Play(m_beepLow, 0.6f);
				DemoLog(Scene(), "[shardfall] countdown %d", beat);
			}
			if(m_session.CountdownDone()) {
				m_session.Enter(DemoPhase::Playing);
				m_audio.Play(m_beepHigh, 0.65f);
				DemoLog(Scene(), "[shardfall] go seed=%u level=%d goal=%d autopilot=%d", m_roundSeed, m_rules.Level(),
					goalLines, autopilot ? 1 : 0);
			}
			break;
		}
		case DemoPhase::Playing:
			m_session.phaseTime += dt;
			StepGame(dt);
			break;
		case DemoPhase::Result:
			m_session.phaseTime += dt;
			if(m_session.phaseTime > 1.0f && (Pressed('R') || Pressed(VK_RETURN))) {
				++m_round;
				BeginCountdown();
			}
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
	using Piece = DemoGames::Shardfall::Piece;
	using Rules = DemoGames::Shardfall::Rules;
	static constexpr int W = DemoGames::Shardfall::kWidth;
	static constexpr int H = DemoGames::Shardfall::kVisible;

	struct Debris {
		DemoGames::DemoBody body;
		DemoGames::DemoVisual visual;
		Vector3 parked;
		float life = 0.0f;   // > 0 while flying
		float glow = 0.0f;
		float3 color{1, 1, 1};
	};
	struct Shard {
		DemoGames::DemoVisual visual;
		Vector3 base;
		float spin = 0.0f;
		float phase = 0.0f;
		float tilt = 0.0f;
	};
	struct GlowLight {
		ComponentRef<LightComponent> light;
		float range = 12.0f;
		float hueOffset = 0.0f;
	};
	struct Banner {
		std::string text;
		D2D1::ColorF color = DemoGames::Rgba(1, 1, 1);
		float time = 0.0f;
		float duration = 1.4f;
	};

	// ---- palette (crystal tones, one per shape)
	static float3 PieceColor(Piece p) {
		switch(p) {
		case Piece::I: return float3(0.35f, 0.85f, 1.0f);   // ice
		case Piece::O: return float3(1.0f, 0.78f, 0.25f);   // citrine
		case Piece::T: return float3(0.78f, 0.36f, 1.0f);   // amethyst
		case Piece::S: return float3(0.35f, 1.0f, 0.55f);   // peridot
		case Piece::Z: return float3(1.0f, 0.32f, 0.42f);   // garnet
		case Piece::J: return float3(0.32f, 0.45f, 1.0f);   // sapphire
		case Piece::L: return float3(1.0f, 0.52f, 0.2f);    // topaz
		default: return float3(0.6f, 0.6f, 0.65f);
		}
	}
	static D2D1::ColorF PieceUi(Piece p, float a = 1.0f) {
		const float3 c = PieceColor(p);
		return DemoGames::Rgba(c.x, c.y, c.z, a);
	}

	static Vector3 CellPosition(float x, float y) { return Vector3(x - 4.5f, y + 0.5f, 0.0f); }
	static Vector3 Hidden(int i) { return Vector3(static_cast<float>(i % 20) * 1.2f - 12.0f, -80.0f, 40.0f); }

	bool Bind() {
		using namespace DemoGames;
		SceneContext* context = Scene();
		if(!context) return false;
		m_cells.clear();
		for(int i = 0; i < W * H; ++i) m_cells.push_back(DemoVisual::From(DemoScene::FindByName(context, Format("Cell %03d", i))));
		for(int i = 0; i < 4; ++i) {
			m_active[static_cast<size_t>(i)] = DemoVisual::From(DemoScene::FindByName(context, Format("Active %d", i)));
			m_ghost[static_cast<size_t>(i)] = DemoVisual::From(DemoScene::FindByName(context, Format("Ghost %d", i)));
		}
		if(!m_cells.front().T() || !m_active[0].T()) return false;

		m_debris.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Debris ")) {
			Debris d;
			d.body = DemoBody::From(ref);
			d.visual = DemoVisual::From(ref);
			if(TransformComponent* t = d.body.T()) d.parked = t->position;
			m_debris.push_back(d);
		}
		m_shards.clear();
		DemoRng rng(911u);
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Shard ")) {
			Shard s;
			s.visual = DemoVisual::From(ref);
			if(TransformComponent* t = s.visual.T()) s.base = t->position;
			s.spin = rng.Range(0.08f, 0.35f) * (rng.Next01() < 0.5f ? -1.0f : 1.0f);
			s.phase = rng.Range(0.0f, kTwoPi);
			s.tilt = rng.Range(-0.6f, 0.6f);
			m_shards.push_back(s);
		}
		m_lights.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Glow Light ")) {
			GlowLight g;
			g.light = ComponentRef<LightComponent>(ref);
			if(LightComponent* l = g.light.TryGet()) g.range = l->light.Param.x;
			g.hueOffset = static_cast<float>(m_lights.size()) * 0.137f;
			m_lights.push_back(g);
		}
		m_frameGlow.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Frame Glow ")) m_frameGlow.push_back(DemoVisual::From(ref));

		EntityRef cameraEntity = DemoScene::FindByName(context, "Camera");
		m_cameraTransform = ComponentRef<TransformComponent>(cameraEntity);
		m_camera = ComponentRef<CameraComponent>(cameraEntity);
		if(TransformComponent* t = m_cameraTransform.TryGet()) m_cameraBase = t->position;
		if(CameraComponent* c = m_camera.TryGet()) m_cameraLook = c->Target;

		m_audio.Bind(context, "Sfx ");
		m_music = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Music"));
		m_clearFx.Bind(context, "Fx Clear ");
		m_burstFx.Bind(context, "Fx Burst ");
		m_dropFx.Bind(context, "Fx Drop ");

		m_beepLow = DemoSynth::Beep(523.25f, 0.22f, 0.5f);
		m_beepHigh = DemoSynth::Beep(1046.5f, 0.5f, 0.55f);
		m_moveSound = DemoSynth::Beep(880.0f, 0.04f, 0.18f);
		m_rotateSound = DemoSynth::Beep(1318.5f, 0.05f, 0.18f);
		m_holdSound = DemoSynth::Chime({659.25f, 987.77f}, 0.05f, 0.25f);
		m_lockSound = m_audio.Load("Asset/Audio/Landing.wav");
		m_dropSound = m_audio.Load("Asset/Game/Platformer/Sound/Impact.wav");
		m_crackSound = m_audio.Load("Asset/Audio/Bone.wav");
		m_levelSound = m_audio.Load("Asset/Game/Platformer/Sound/Checkpoint.wav");
		m_clearSound = m_audio.Load("Asset/Game/Platformer/Sound/Clear.wav");
		m_overSound = DemoSynth::Thud(70.0f, 0.8f);
		m_lineChime[0] = DemoSynth::Chime({783.99f, 1046.5f}, 0.05f, 0.3f);
		m_lineChime[1] = DemoSynth::Chime({783.99f, 987.77f, 1174.66f}, 0.05f, 0.3f);
		m_lineChime[2] = DemoSynth::Chime({783.99f, 987.77f, 1174.66f, 1567.98f}, 0.05f, 0.3f);
		m_lineChime[3] = DemoSynth::Chime({523.25f, 783.99f, 1046.5f, 1318.5f, 1567.98f, 2093.0f}, 0.045f, 0.32f);
		if(AudioComponent* music = m_music.TryGet()) {
			if(!music->m_AudioData && !music->FilePath.empty()) music->m_AudioData = m_audio.Load(music->FilePath.c_str());
			DemoAudio::StartLoop(context, m_music, music->m_AudioData, 0.2f);
		}

		m_bound = true;
		ResetRound();
		DemoLog(context, "[shardfall] start cells=%d debris=%d shards=%d lights=%d autopilot=%d",
			static_cast<int>(m_cells.size()), static_cast<int>(m_debris.size()), static_cast<int>(m_shards.size()),
			static_cast<int>(m_lights.size()), autopilot ? 1 : 0);
		return true;
	}

	void ResetRound() {
		m_roundSeed = seed + static_cast<uint32_t>(m_round) * 7919u;
		m_rules.Reset(m_roundSeed, startLevel);
		m_driver.Reset();
		m_flash.fill(0.0f);
		m_rowDrop.fill(0.0f);
		m_bestCombo = 0;
		m_quads = 0;
		m_tSpins = 0;
		m_cleared = false;
		m_lastTick = 0.0f;
		m_activeInit = false;
		for(Banner& b : m_banners) b.time = 0.0f;
	}

	void BeginCountdown() {
		ResetRound();
		m_session.Enter(DemoPhase::Countdown);
		DemoLog(Scene(), "[shardfall] countdown begin round=%d", m_round);
	}

	// ------------------------------------------------------------------ game step
	DemoGames::Shardfall::StepInput ReadInput() {
		DemoGames::Shardfall::StepInput in;
		in.leftHeld = Held(VK_LEFT) || Held('A');
		in.rightHeld = Held(VK_RIGHT) || Held('D');
		in.softDropHeld = Held(VK_DOWN) || Held('S');
		const bool left = Pressed(VK_LEFT), a = Pressed('A');
		const bool right = Pressed(VK_RIGHT), d = Pressed('D');
		in.leftPressed = left || a;
		in.rightPressed = right || d;
		in.hardDropPressed = Pressed(VK_SPACE);
		const bool up = Pressed(VK_UP), x = Pressed('X'), w = Pressed('W');
		in.rotateCwPressed = up || x || w;
		const bool z = Pressed('Z'), ctrl = Pressed(VK_CONTROL);
		in.rotateCcwPressed = z || ctrl;
		const bool c = Pressed('C'), shift = Pressed(VK_SHIFT);
		in.holdPressed = c || shift;
		return in;
	}

	void StepGame(float dt) {
		using namespace DemoGames;
		const Shardfall::StepInput in = autopilot ? m_driver.Next(m_rules, true) : ReadInput();
		const Shardfall::StepEvents ev = m_rules.Step(dt, in);

		if(ev.moved) m_audio.Play(m_moveSound, 0.35f);
		if(ev.rotated) m_audio.Play(m_rotateSound, 0.35f, ev.kickIndex > 0 ? 1.15f : 1.0f);
		if(ev.held) {
			m_audio.Play(m_holdSound, 0.5f);
			DemoLog(Scene(), "[shardfall] hold piece=%c t=%.2f", Shardfall::PieceLetter(m_rules.Hold()), m_rules.Time());
		}
		if(ev.spawned) m_activeInit = false;
		if(ev.locked) OnLock(ev);
		if(ev.gameOver) {
			EndGame(false);
			return;
		}
		if(goalLines > 0 && m_rules.Lines() >= goalLines) {
			EndGame(true);
			return;
		}
		if(m_rules.Time() - m_lastTick >= 10.0f) {
			m_lastTick = m_rules.Time();
			int aggregate = 0, holes = 0, bump = 0, maxHeight = 0, wells = 0;
			m_rules.Features(aggregate, holes, bump, maxHeight, wells);
			DemoLog(Scene(), "[shardfall] tick t=%.1f pieces=%d lines=%d score=%d level=%d height=%d holes=%d",
				m_rules.Time(), m_rules.Pieces(), m_rules.Lines(), m_rules.Score(), m_rules.Level(), maxHeight, holes);
		}
	}

	void OnLock(const DemoGames::Shardfall::StepEvents& ev) {
		using namespace DemoGames;
		for(const Shardfall::Cell& c : ev.lockedCells) {
			if(c.x >= 0 && c.x < W && c.y >= 0 && c.y < H) m_flash[static_cast<size_t>(c.y * W + c.x)] = 1.0f;
		}
		if(ev.hardDropped) {
			m_audio.Play(m_dropSound ? m_dropSound : m_lockSound, 0.55f);
			m_shake = (std::max)(m_shake, 0.35f + 0.03f * static_cast<float>(ev.hardDropRows));
			float cx = 0.0f, low = 99.0f;
			for(const Shardfall::Cell& c : ev.lockedCells) { cx += static_cast<float>(c.x) * 0.25f; low = (std::min)(low, static_cast<float>(c.y)); }
			m_dropFx.Spawn(CellPosition(cx, low) + Vector3(0, -0.4f, -0.6f), 0.5f);
		} else {
			m_audio.Play(m_lockSound, 0.45f);
		}

		if(ev.linesCleared > 0) {
			OnClear(ev);
		}
		if(ev.levelUp) {
			m_audio.Play(m_levelSound, 0.7f);
			PushBanner(Format("LEVEL %d", m_rules.Level()), Rgba(1.0f, 0.85f, 0.35f), 1.8f);
			m_burstFx.Spawn(Vector3(0.0f, 12.0f, -1.5f), 1.3f);
			DemoLog(Scene(), "[shardfall] level %d lines=%d t=%.2f", m_rules.Level(), m_rules.Lines(), m_rules.Time());
		}
		if(m_rules.Pieces() % 25 == 0) {
			DemoLog(Scene(), "[shardfall] lock n=%d piece=%c score=%d lines=%d", m_rules.Pieces(),
				Shardfall::PieceLetter(ev.lockedKind), m_rules.Score(), m_rules.Lines());
		}
	}

	void OnClear(const DemoGames::Shardfall::StepEvents& ev) {
		using namespace DemoGames;
		const int lines = ev.linesCleared;
		m_bestCombo = (std::max)(m_bestCombo, ev.combo);
		if(lines == 4) ++m_quads;
		if(ev.tSpin) ++m_tSpins;

		// rows above the cleared ones fall into place visually
		for(int r = 0; r < H; ++r) {
			const float drop = static_cast<float>(ev.rowSource[static_cast<size_t>(r)] - r);
			m_rowDrop[static_cast<size_t>(r)] = (std::max)(0.0f, drop);
		}
		// every removed cell becomes a physics shard
		DemoRng rng(static_cast<uint32_t>(m_rules.Pieces() * 2654435761u + 17u));
		for(const auto& [cell, kind] : ev.clearedCells) {
			if(cell.y >= H) continue;
			SpawnDebris(CellPosition(static_cast<float>(cell.x), static_cast<float>(cell.y)), PieceColor(kind), rng, lines);
		}
		for(int i = 0; i < lines && i < 4; ++i) {
			const int row = ev.clearedRows[static_cast<size_t>(i)];
			if(row < H) m_clearFx.Spawn(CellPosition(4.5f, static_cast<float>(row)) + Vector3(0, 0, -0.8f), 0.55f + 0.1f * lines);
		}
		if(lines == 4 || ev.tSpin) m_burstFx.Spawn(CellPosition(4.5f, static_cast<float>(ev.clearedRows[0]) + 1.5f) + Vector3(0, 0, -1.0f), 1.1f);

		m_audio.Play(m_lineChime[(std::min)(lines, 4) - 1], 0.6f);
		m_audio.Play(m_crackSound, 0.55f, 0.9f + 0.08f * lines);
		if(lines == 4) m_audio.Play(m_clearSound, 0.55f);
		m_shake = (std::max)(m_shake, 0.25f + 0.18f * lines);
		m_pulse = (std::min)(1.0f, 0.35f + 0.18f * lines);

		static const char* names[] = {"", "SINGLE", "DOUBLE", "TRIPLE", "QUAD"};
		std::string text = ev.tSpin ? Format("T-SPIN %s", names[(std::min)(lines, 4)]) : std::string(names[(std::min)(lines, 4)]);
		const D2D1::ColorF color = lines == 4 ? Rgba(0.45f, 0.95f, 1.0f) : ev.tSpin ? Rgba(0.85f, 0.5f, 1.0f) : Rgba(0.95f, 0.97f, 1.0f);
		PushBanner(text, color, 1.4f);
		if(ev.backToBack) PushBanner("BACK-TO-BACK", Rgba(1.0f, 0.75f, 0.3f), 1.4f);
		if(ev.combo >= 1) PushBanner(Format("COMBO x%d", ev.combo + 1), Rgba(1.0f, 0.55f, 0.75f), 1.2f);

		DemoLog(Scene(), "[shardfall] clear lines=%d total=%d score=%d gained=%d combo=%d b2b=%d tspin=%d t=%.2f", lines,
			m_rules.Lines(), m_rules.Score(), ev.scoreGained, ev.combo, ev.backToBack ? 1 : 0, ev.tSpin ? 1 : 0,
			m_rules.Time());
	}

	void EndGame(bool cleared) {
		using namespace DemoGames;
		m_cleared = cleared;
		m_session.Enter(DemoPhase::Result);
		if(cleared) {
			m_audio.Play(m_clearSound, 0.8f);
			for(int i = 0; i < 3; ++i) m_burstFx.Spawn(Vector3(-4.0f + 4.0f * i, 10.0f + 2.0f * (i % 2), -1.5f), 1.4f);
			DemoLog(Scene(), "[shardfall] goal reached lines=%d t=%.2f", m_rules.Lines(), m_rules.Time());
		} else {
			m_audio.Play(m_overSound, 0.8f);
			m_shake = 0.8f;
			// the whole stack collapses into debris
			DemoRng rng(4242u);
			int thrown = 0;
			for(int y = 0; y < H && thrown < static_cast<int>(m_debris.size()); ++y) {
				for(int x = 0; x < W && thrown < static_cast<int>(m_debris.size()); ++x) {
					const Piece p = m_rules.At(x, y);
					if(p == Piece::None || ((x + y) & 1)) continue;
					SpawnDebris(CellPosition(static_cast<float>(x), static_cast<float>(y)), PieceColor(p), rng, 2);
					++thrown;
				}
			}
			DemoLog(Scene(), "[shardfall] gameover lines=%d t=%.2f", m_rules.Lines(), m_rules.Time());
		}
		DemoLog(Scene(), "[shardfall] result cleared=%d score=%d lines=%d level=%d pieces=%d quads=%d tspins=%d combo=%d time=%.2f",
			cleared ? 1 : 0, m_rules.Score(), m_rules.Lines(), m_rules.Level(), m_rules.Pieces(), m_quads, m_tSpins,
			m_bestCombo + 1, m_rules.Time());
	}

	void PushBanner(const std::string& text, D2D1::ColorF color, float duration) {
		// newest on top; shift the others down
		for(size_t i = m_banners.size() - 1; i > 0; --i) m_banners[i] = m_banners[i - 1];
		m_banners[0] = Banner{text, color, duration, duration};
	}

	// ------------------------------------------------------------------ debris (PhysX)
	void SpawnDebris(const Vector3& position, const float3& color, DemoGames::DemoRng& rng, int lines) {
		using namespace DemoGames;
		if(m_debris.empty()) return;
		Debris& d = m_debris[m_nextDebris % m_debris.size()];
		++m_nextDebris;
		const float side = position.x >= 0.0f ? 1.0f : -1.0f;
		const float power = 1.0f + 0.25f * static_cast<float>(lines);
		d.body.Teleport(position + Vector3(0, 0, -0.2f), EulerQuaternion(rng.Range(-0.2f, 0.2f), rng.Range(-0.2f, 0.2f), 0.0f));
		d.body.SetVelocity(
			Vector3(side * rng.Range(1.5f, 6.0f) * power, rng.Range(3.0f, 8.0f) * power, -rng.Range(1.5f, 5.5f)),
			Vector3(rng.Range(-9.0f, 9.0f), rng.Range(-9.0f, 9.0f), rng.Range(-9.0f, 9.0f)));
		d.life = 2.6f + rng.Range(0.0f, 0.6f);
		d.glow = 1.0f;
		d.color = color;
		d.visual.SetColor(color.x, color.y, color.z, 3.0f);
	}

	void StepDebris(float dt) {
		for(size_t i = 0; i < m_debris.size(); ++i) {
			Debris& d = m_debris[i];
			if(d.life <= 0.0f) continue;
			d.life -= dt;
			d.glow = (std::max)(0.0f, d.glow - dt * 0.9f);
			d.visual.SetEmissive(d.color.x, d.color.y, d.color.z, 0.25f + d.glow * 2.75f);
			TransformComponent* t = d.body.T();
			if(d.life <= 0.0f || (t && t->position.y < -12.0f)) {
				d.life = 0.0f;
				d.body.Teleport(d.parked);
			}
		}
	}

	// ------------------------------------------------------------------ visuals
	void UpdateBoardVisuals(float dt) {
		using namespace DemoGames;
		const bool over = m_session.Is(DemoPhase::Result) && !m_cleared;
		for(float& drop : m_rowDrop) drop = MoveTowards(drop, 0.0f, dt * (6.0f + drop * 10.0f));
		for(float& f : m_flash) f = (std::max)(0.0f, f - dt * 3.0f);

		int maxHeight = 0;
		for(int y = 0; y < H; ++y) for(int x = 0; x < W; ++x) if(m_rules.At(x, y) != Piece::None) maxHeight = y + 1;
		const float danger = Clamp01((static_cast<float>(maxHeight) - 13.0f) / 5.0f);

		for(int y = 0; y < H; ++y) {
			for(int x = 0; x < W; ++x) {
				const size_t i = static_cast<size_t>(y * W + x);
				const DemoVisual& v = m_cells[i];
				TransformComponent* t = v.T();
				if(!t) continue;
				const Piece p = m_rules.At(x, y);
				if(p == Piece::None || (over && ((x + y) & 1) == 0 && m_session.phaseTime > 0.05f)) {
					t->position = Hidden(static_cast<int>(i));
					continue;
				}
				t->position = CellPosition(static_cast<float>(x), static_cast<float>(y) + m_rowDrop[static_cast<size_t>(y)]);
				float3 c = PieceColor(p);
				if(over) c = float3(c.x * 0.35f + 0.1f, c.y * 0.35f + 0.1f, c.z * 0.35f + 0.12f);
				const float shimmer = 0.5f + 0.5f * std::sin(m_visualTime * 1.7f + static_cast<float>(x) * 0.6f + static_cast<float>(y) * 0.35f);
				const float glow = 0.32f + 0.12f * shimmer + m_flash[i] * 2.2f + m_pulse * 0.6f + danger * 0.25f * (0.5f + 0.5f * std::sin(m_visualTime * 8.0f));
				v.SetColor(c.x, c.y, c.z);
				v.SetEmissive(c.x, c.y, c.z, glow);
			}
		}

		// active piece (smoothed) and ghost
		const bool playing = m_session.Is(DemoPhase::Playing) && m_rules.HasActive();
		const auto& active = m_rules.Active();
		const auto cells = active.Cells();
		const int ghostY = playing ? m_rules.GhostY() : 0;
		const float lock = m_rules.LockProgress();
		const float3 c = PieceColor(active.kind);
		for(int k = 0; k < 4; ++k) {
			TransformComponent* at = m_active[static_cast<size_t>(k)].T();
			TransformComponent* gt = m_ghost[static_cast<size_t>(k)].T();
			if(!at || !gt) continue;
			const auto& cell = cells[static_cast<size_t>(k)];
			if(!playing || cell.y >= H + 1) {
				at->position = Hidden(200 + k);
				gt->position = Hidden(210 + k);
				continue;
			}
			const Vector3 target = CellPosition(static_cast<float>(cell.x), static_cast<float>(cell.y));
			if(!m_activeInit) m_activePos[static_cast<size_t>(k)] = target;
			Vector3& shown = m_activePos[static_cast<size_t>(k)];
			shown = Vec3Lerp(target, shown, std::exp(-28.0f * dt));
			at->position = shown;
			const float pulse = 0.55f + 0.35f * std::sin(m_visualTime * 6.0f) + lock * 1.6f;
			m_active[static_cast<size_t>(k)].SetColor(c.x, c.y, c.z);
			m_active[static_cast<size_t>(k)].SetEmissive(c.x, c.y, c.z, pulse);

			const int gy = cell.y - (active.y - ghostY);
			gt->position = CellPosition(static_cast<float>(cell.x), static_cast<float>(gy)) + Vector3(0, 0, 0.38f);
			m_ghost[static_cast<size_t>(k)].SetColor(c.x * 0.25f, c.y * 0.25f, c.z * 0.25f);
			m_ghost[static_cast<size_t>(k)].SetEmissive(c.x, c.y, c.z, 0.55f);
		}
		m_activeInit = playing;
	}

	void UpdateBackdrop(float dt) {
		using namespace DemoGames;
		(void)dt;
		const float level = static_cast<float>(m_rules.Level());
		for(size_t i = 0; i < m_shards.size(); ++i) {
			Shard& s = m_shards[i];
			TransformComponent* t = s.visual.T();
			if(!t) continue;
			const float a = m_visualTime * s.spin + s.phase;
			t->position = s.base + Vector3(0.0f, std::sin(m_visualTime * 0.4f + s.phase) * 0.8f, 0.0f);
			t->SetRotation(EulerQuaternion(s.tilt, a, s.tilt * 0.5f));
		}
		// lights drift through hues with the level and flash on clears
		for(size_t i = 0; i < m_lights.size(); ++i) {
			LightComponent* l = m_lights[i].light.TryGet();
			if(!l) continue;
			const float hue = std::fmod(m_lights[i].hueOffset + level * 0.09f + m_visualTime * 0.01f, 1.0f);
			const float3 rgb = Hue(hue);
			const float breathe = 0.75f + 0.25f * std::sin(m_visualTime * 0.9f + static_cast<float>(i));
			const float k = 1.1f * breathe + m_pulse * 2.0f;
			l->light.Diffuse = DirectX::XMFLOAT4(rgb.x * k, rgb.y * k, rgb.z * k, 1.0f);
			l->light.Param.x = m_lights[i].range * (1.0f + m_pulse * 0.4f);
			l->dirty = true;
		}
		const float3 frame = Hue(std::fmod(0.55f + level * 0.09f, 1.0f));
		for(const DemoVisual& v : m_frameGlow) v.SetEmissive(frame.x, frame.y, frame.z, 1.6f + m_pulse * 3.0f);
	}

	static float3 Hue(float h) {
		const float r = DemoGames::Clamp01(std::fabs(h * 6.0f - 3.0f) - 1.0f);
		const float g = DemoGames::Clamp01(2.0f - std::fabs(h * 6.0f - 2.0f));
		const float b = DemoGames::Clamp01(2.0f - std::fabs(h * 6.0f - 4.0f));
		return float3(0.25f + r * 0.75f, 0.25f + g * 0.75f, 0.25f + b * 0.75f);
	}

	void UpdateCamera(float dt) {
		using namespace DemoGames;
		(void)dt;
		TransformComponent* camera = m_cameraTransform.TryGet();
		CameraComponent* lens = m_camera.TryGet();
		if(!camera || !lens) return;
		const float sway = m_session.Is(DemoPhase::Title) ? 1.6f : 0.35f;
		const Vector3 drift(std::sin(m_visualTime * 0.23f) * sway, std::sin(m_visualTime * 0.31f) * sway * 0.4f, 0.0f);
		const float amount = m_shake * 0.12f;
		const Vector3 jitter(std::sin(m_visualTime * 53.0f) * amount, std::sin(m_visualTime * 67.0f + 1.1f) * amount, 0.0f);
		camera->position = m_cameraBase + drift + jitter;
		lens->Target = m_cameraLook + drift * 0.3f + jitter * 0.4f;
		lens->isLock = true;
	}

	// ------------------------------------------------------------------ HUD
	void DrawMini(const DemoGames::DemoHud& hud, Piece p, float cx, float cy, float cell, float alpha) const {
		if(p == Piece::None) return;
		const auto& box = DemoGames::Shardfall::Shapes::Get().Box(p, 0);
		float minX = 9, maxX = -9, minY = 9, maxY = -9;
		for(const auto& c : box) {
			minX = (std::min)(minX, static_cast<float>(c.x)); maxX = (std::max)(maxX, static_cast<float>(c.x));
			minY = (std::min)(minY, static_cast<float>(c.y)); maxY = (std::max)(maxY, static_cast<float>(c.y));
		}
		const float ox = cx - (maxX - minX + 1.0f) * cell * 0.5f - minX * cell;
		const float oy = cy - (maxY - minY + 1.0f) * cell * 0.5f - minY * cell;
		const D2D1::ColorF color = PieceUi(p, alpha);
		for(const auto& c : box) {
			const float x = ox + static_cast<float>(c.x) * cell;
			const float y = oy + static_cast<float>(c.y) * cell;
			hud.Panel(x + 1.0f, y + 1.0f, cell - 2.0f, cell - 2.0f, color);
			hud.Panel(x + 1.0f, y + 1.0f, cell - 2.0f, cell * 0.22f, DemoGames::Rgba(1, 1, 1, 0.28f * alpha));
		}
	}

	void DrawHud() {
		using namespace DemoGames;
		DemoHud hud(Scene());
		const D2D1::ColorF accent = Rgba(0.45f, 0.85f, 1.0f);
		const D2D1::ColorF dim = Rgba(0.62f, 0.7f, 0.85f);

		if(m_session.Is(DemoPhase::Title)) {
			DrawTitle(hud, accent);
			return;
		}

		// left column: hold + stats
		const float lx = 262.0f, lw = 190.0f;
		hud.AccentPanel(lx, 70.0f, lw, 150.0f, accent);
		hud.Text("HOLD", lx + 16.0f, 78.0f, 18.0f, dim);
		DrawMini(hud, m_rules.Hold(), lx + lw * 0.5f, 152.0f, 28.0f, m_rules.HoldUsed() ? 0.35f : 1.0f);

		hud.AccentPanel(lx, 240.0f, lw, 300.0f, accent);
		float y = 250.0f;
		auto stat = [&](const char* label, const std::string& value, float size) {
			hud.Text(label, lx + 16.0f, y, 15.0f, dim);
			hud.Text(value, lx + 16.0f, y + 18.0f, size);
			y += 26.0f + size;
		};
		stat("SCORE", Format("%d", m_rules.Score()), 30.0f);
		stat("LEVEL", Format("%d", m_rules.Level()), 26.0f);
		stat("LINES", goalLines > 0 ? Format("%d / %d", m_rules.Lines(), goalLines) : Format("%d", m_rules.Lines()), 22.0f);
		hud.Bar(lx + 16.0f, y - 6.0f, lw - 32.0f, 6.0f, static_cast<float>(m_rules.Lines() % 10) / 10.0f, accent);
		y += 8.0f;
		stat("TIME", FormatTime(m_rules.Time()), 22.0f);

		// right column: next queue
		const float rx = 828.0f, rw = 170.0f;
		hud.AccentPanel(rx, 70.0f, rw, 470.0f, accent);
		hud.Text("NEXT", rx + 16.0f, 78.0f, 18.0f, dim);
		DrawMini(hud, m_rules.Next(0), rx + rw * 0.5f, 150.0f, 30.0f, 1.0f);
		for(int i = 1; i < DemoGames::Shardfall::kPreview; ++i) {
			DrawMini(hud, m_rules.Next(i), rx + rw * 0.5f, 220.0f + 78.0f * static_cast<float>(i - 1), 20.0f, 0.85f);
		}

		// controls hint
		if(!autopilot) {
			hud.Text("<- -> move   Up/X rotate   Z ccw   Down soft   Space drop   C hold", 262.0f, 680.0f, 15.0f,
				Rgba(0.7f, 0.76f, 0.9f, 0.75f));
		} else {
			hud.Text("AUTOPILOT", 262.0f, 680.0f, 15.0f, Rgba(0.45f, 0.85f, 1.0f, 0.8f));
		}

		// banners over the board
		float by = 250.0f;
		for(const Banner& b : m_banners) {
			if(b.time <= 0.0f) continue;
			const float age = b.duration - b.time;
			const float alpha = Clamp01(b.time / 0.35f) * Clamp01(age / 0.08f);
			const float size = 40.0f * (1.0f + 0.25f * Clamp01(1.0f - age * 6.0f));
			hud.TextCenter(b.text, 640.0f, by, size, Rgba(b.color.r, b.color.g, b.color.b, alpha));
			by += size + 8.0f;
		}

		if(m_session.Is(DemoPhase::Countdown)) {
			const float beatFraction = m_session.phaseTime - std::floor(m_session.phaseTime);
			hud.Countdown((std::max)(1, m_session.lastBeat), beatFraction, accent);
		} else if(m_session.Is(DemoPhase::Playing) && m_session.phaseTime < 0.8f) {
			hud.Countdown(0, m_session.phaseTime / 0.8f, accent);
		}

		if(m_session.Is(DemoPhase::Result)) DrawResult(hud, accent);
	}

	void DrawTitle(const DemoGames::DemoHud& hud, D2D1::ColorF accent) const {
		using namespace DemoGames;
		const float w = 560.0f, h = 330.0f;
		hud.Card(w, h, accent, 0.25f);
		const float x = hud.CardX(w), y = hud.CardY(h);
		hud.TextCenter("SHARDFALL", 640.0f, y + 26.0f, 62.0f, accent);
		hud.TextCenter("crystal falling-block puzzle", 640.0f, y + 100.0f, 18.0f, Rgba(0.7f, 0.78f, 0.95f));
		const char* lines[] = {
			"Left / Right   move  (hold to slide)",
			"Up / X   rotate      Z   rotate back",
			"Down   soft drop     Space   hard drop",
			"C / Shift   hold",
		};
		float ly = y + 140.0f;
		for(const char* line : lines) { hud.Text(line, x + 80.0f, ly, 18.0f); ly += 28.0f; }
		const float blink = 0.55f + 0.45f * std::sin(m_visualTime * 4.0f);
		hud.TextCenter(goalLines > 0 ? Format("clear %d lines  -  press Enter", goalLines) : std::string("press Enter"),
			640.0f, y + h - 46.0f, 20.0f, Rgba(1.0f, 1.0f, 1.0f, blink));
	}

	void DrawResult(const DemoGames::DemoHud& hud, D2D1::ColorF accent) const {
		using namespace DemoGames;
		const float w = 520.0f, h = 340.0f;
		const D2D1::ColorF tone = m_cleared ? accent : Rgba(1.0f, 0.4f, 0.45f);
		hud.Card(w, h, tone, 0.35f * Clamp01(m_session.phaseTime * 2.0f));
		const float x = hud.CardX(w), y = hud.CardY(h);
		hud.TextCenter(m_cleared ? "GOAL CLEAR" : "TOP OUT", 640.0f, y + 24.0f, 48.0f, tone);
		const std::pair<const char*, std::string> rows[] = {
			{"SCORE", Format("%d", m_rules.Score())},
			{"LINES", Format("%d", m_rules.Lines())},
			{"LEVEL", Format("%d", m_rules.Level())},
			{"TIME", FormatTime(m_rules.Time())},
			{"QUADS / T-SPINS", Format("%d / %d", m_quads, m_tSpins)},
			{"BEST COMBO", Format("%d", m_bestCombo + 1)},
		};
		float ry = y + 98.0f;
		for(const auto& row : rows) {
			hud.Text(row.first, x + 60.0f, ry, 18.0f, Rgba(0.62f, 0.7f, 0.85f));
			hud.TextRight(row.second, x + w - 60.0f, ry - 4.0f, 24.0f);
			ry += 34.0f;
		}
		if(m_session.phaseTime > 1.0f) hud.TextCenter("R / Enter  -  play again", 640.0f, y + h - 34.0f, 17.0f, Rgba(1, 1, 1, 0.8f));
	}

	// ---- state
	DemoGames::DemoSession m_session;
	Rules m_rules;
	DemoGames::Shardfall::AutoDriver m_driver;
	bool m_bound = false;
	int m_round = 0;
	uint32_t m_roundSeed = 0;
	float m_time = 0.0f;
	float m_visualTime = 0.0f;
	float m_shake = 0.0f;
	float m_pulse = 0.0f;
	float m_lastTick = 0.0f;
	int m_bestCombo = 0;
	int m_quads = 0;
	int m_tSpins = 0;
	bool m_cleared = false;

	std::vector<DemoGames::DemoVisual> m_cells;
	std::array<DemoGames::DemoVisual, 4> m_active{};
	std::array<DemoGames::DemoVisual, 4> m_ghost{};
	std::array<Vector3, 4> m_activePos{};
	bool m_activeInit = false;
	std::array<float, W * H> m_flash{};
	std::array<float, DemoGames::Shardfall::kHeight> m_rowDrop{};
	std::vector<Debris> m_debris;
	size_t m_nextDebris = 0;
	std::vector<Shard> m_shards;
	std::vector<GlowLight> m_lights;
	std::vector<DemoGames::DemoVisual> m_frameGlow;
	std::array<Banner, 3> m_banners{};

	ComponentRef<TransformComponent> m_cameraTransform;
	ComponentRef<CameraComponent> m_camera;
	Vector3 m_cameraBase;
	Vector3 m_cameraLook;

	DemoGames::DemoAudio m_audio;
	ComponentRef<AudioComponent> m_music;
	DemoGames::DemoEffectPool m_clearFx;
	DemoGames::DemoEffectPool m_burstFx;
	DemoGames::DemoEffectPool m_dropFx;
	std::shared_ptr<AudioData> m_beepLow, m_beepHigh, m_moveSound, m_rotateSound, m_holdSound, m_lockSound, m_dropSound,
		m_crackSound, m_levelSound, m_clearSound, m_overSound;
	std::array<std::shared_ptr<AudioData>, 4> m_lineChime{};
};
