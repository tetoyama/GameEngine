#pragma once

#include "Scene/Schema/ComponentSchema.h"

// SHARDFALL - falling-block puzzle with crystal blocks (ISSUE-049, Docs/Games/DemoGames.md).
//
// The game itself is the platform-independent core (standard library only):
//   ShardfallRules.h   board, pieces, rotation / kicks, DAS / ARR, lock delay, scoring
//   ShardfallPlanner.h autopilot (placement search -> the same step inputs a player presses)
//   ShardfallSession.h state machine Title -> Countdown -> Playing -> Result and round stats
//   ShardfallDebris.h  line-clear shards (launch parameters + a CPU simulation for builds without PhysX)
// ShardfallGame is only the engine front-end: it maps keys to SessionInput each fixed step, mirrors the
// board onto a pool of cube entities, presents the events (sounds, Effekseer, banners, shake), animates
// the backdrop and draws the HUD. Debris uses pooled PhysX bodies when the physics system and the
// debris colliders exist ("auto"), otherwise the CPU path.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/Shardfall/ShardfallDebris.h"
#include "Game/DemoGames/Shardfall/ShardfallRules.h"
#include "Game/DemoGames/Shardfall/ShardfallSession.h"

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
	std::string debrisMode = "auto"; // auto | physics | cpu

	YAML::Node encode() override {
		YAML::Node node;
		node["Autopilot"] = autopilot;
		node["GoalLines"] = goalLines;
		node["StartLevel"] = startLevel;
		node["Seed"] = seed;
		node["DebrisMode"] = debrisMode;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Autopilot"]) autopilot = node["Autopilot"].as<bool>();
		if(node["GoalLines"]) goalLines = (std::max)(0, node["GoalLines"].as<int>());
		if(node["StartLevel"]) startLevel = (std::max)(1, node["StartLevel"].as<int>());
		if(node["Seed"]) seed = node["Seed"].as<uint32_t>();
		if(node["DebrisMode"]) debrisMode = node["DebrisMode"].as<std::string>();
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("ShardfallGame autopilot=%d goal=%d seed=%u debris=%s", autopilot ? 1 : 0, goalLines, seed,
			m_cpuDebris ? "cpu" : "physics");
		ImGui::Text("phase=%d score=%d lines=%d level=%d", static_cast<int>(m_session.GetPhase()), Rules().Score(),
			Rules().Lines(), Rules().Level());
	}

	void OnStart() override {
		UseActions({"Shardfall"}, DemoGames::InputAssets::kShardfall,
			{"Shardfall/MoveLeft", "Shardfall/MoveRight", "Shardfall/SoftDrop", "Shardfall/HardDrop", "Shardfall/RotateCw",
				"Shardfall/RotateCcw", "Shardfall/Hold", "Shardfall/Start", "Shardfall/Retry"});
		m_bound = false;
		DemoGames::Shardfall::SessionConfig config;
		config.autopilot = autopilot;
		// The autopilot's piece inputs go through the actions (DriveAutopilot), not straight into the rules.
		config.autopilotViaInput = true;
		config.goalLines = goalLines;
		config.startLevel = startLevel;
		config.seed = seed;
		m_session.Configure(config);
	}

	void OnUpdate(float dt) override {
		SampleActions(dt);
		if(!m_bound) return;
		m_visualTime += dt;
		UpdateBoardVisuals(dt);
		UpdateDebrisVisuals();
		UpdateBackdrop();
		UpdateCamera();
	}

	void OnFixedUpdate(float dt) override {
		using namespace DemoGames;
		if(dt <= 0.0f) return;
		if(!m_bound && !Bind()) return;
		for(Banner& b : m_banners) b.time = (std::max)(0.0f, b.time - dt);
		m_shake = (std::max)(0.0f, m_shake - dt * 3.0f);
		m_pulse = (std::max)(0.0f, m_pulse - dt * 1.6f);
		StepDebris(dt);

		if(autopilot && m_session.Is(Phase::Playing)) DriveAutopilot(m_session.NextAutopilotInput());
		const Shardfall::SessionEvents ev = m_session.Step(dt, ReadInput());
		if(ev.countdownBegan) {
			m_flash.fill(0.0f);
			m_rowDrop.fill(0.0f);
			m_lastTick = 0.0f;
			m_activeInit = false;
			for(Banner& b : m_banners) b.time = 0.0f;
			DemoLog(Scene(), "[shardfall] countdown begin round=%d", m_session.Round());
		}
		if(ev.countdownBeat >= 1) {
			m_audio.Play(m_beepLow, 0.6f);
			DemoLog(Scene(), "[shardfall] countdown %d", ev.countdownBeat);
		}
		if(ev.go) {
			m_audio.Play(m_beepHigh, 0.65f);
			DemoLog(Scene(), "[shardfall] go seed=%u level=%d goal=%d autopilot=%d debris=%s", m_session.RoundSeed(),
				Rules().Level(), goalLines, autopilot ? 1 : 0, m_cpuDebris ? "cpu" : "physics");
		}
		if(ev.stepped) PresentStep(ev.step);
		if(ev.ended) PresentEnd(ev.cleared);
		ClearPresses();
	}

	void OnDraw() override {
		if(!m_bound) return;
		DrawHud();
	}

private:
	using Piece = DemoGames::Shardfall::Piece;
	using Phase = DemoGames::Shardfall::Phase;
	static constexpr int W = DemoGames::Shardfall::kWidth;
	static constexpr int H = DemoGames::Shardfall::kVisible;

	struct DebrisEntity {
		DemoGames::DemoBody body;
		DemoGames::DemoVisual visual;
		Vector3 parked;
	};
	struct Crystal {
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

	const DemoGames::Shardfall::Rules& Rules() const { return m_session.GetRules(); }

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
	static Vector3 ToVector(const DemoGames::Shardfall::Vec3f& v) { return Vector3(v.x, v.y, v.z); }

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

		m_debrisEntities.clear();
		bool collidersPresent = true;
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Debris ")) {
			DebrisEntity d;
			d.body = DemoBody::From(ref);
			d.visual = DemoVisual::From(ref);
			if(TransformComponent* t = d.body.T()) d.parked = t->position;
			if(!d.body.collider.TryGet()) collidersPresent = false;
			m_debrisEntities.push_back(d);
		}
		const bool physicsAvailable = DemoScene::Physics(context) != nullptr && collidersPresent && !m_debrisEntities.empty();
		m_cpuDebris = debrisMode == "cpu" || (debrisMode != "physics" && !physicsAvailable);
		m_debris.Resize(m_debrisEntities.size());
		m_debris.Seed(seed ^ 0x5A17u);

		m_crystals.clear();
		DemoRng rng(911u);
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Shard ")) {
			Crystal s;
			s.visual = DemoVisual::From(ref);
			if(TransformComponent* t = s.visual.T()) s.base = t->position;
			s.spin = rng.Range(0.08f, 0.35f) * (rng.Next01() < 0.5f ? -1.0f : 1.0f);
			s.phase = rng.Range(0.0f, kTwoPi);
			s.tilt = rng.Range(-0.6f, 0.6f);
			m_crystals.push_back(s);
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
		m_lockSound = m_audio.Load("Asset/Audio/Synth/Landing.wav");
		m_dropSound = m_audio.Load("Asset/Audio/Synth/Impact.wav");
		m_crackSound = m_audio.Load("Asset/Audio/Synth/Break.wav");
		m_levelSound = m_audio.Load("Asset/Audio/Synth/Checkpoint.wav");
		m_clearSound = m_audio.Load("Asset/Audio/Synth/Clear.wav");
		m_overSound = DemoSynth::Thud(70.0f, 0.8f);
		m_lineChime[0] = DemoSynth::Chime({783.99f, 1046.5f}, 0.05f, 0.3f);
		m_lineChime[1] = DemoSynth::Chime({783.99f, 987.77f, 1174.66f}, 0.05f, 0.3f);
		m_lineChime[2] = DemoSynth::Chime({783.99f, 987.77f, 1174.66f, 1567.98f}, 0.05f, 0.3f);
		m_lineChime[3] = DemoSynth::Chime({523.25f, 783.99f, 1046.5f, 1318.5f, 1567.98f, 2093.0f}, 0.045f, 0.32f);
		if(AudioComponent* music = m_music.TryGet()) {
			if(!music->m_AudioData && !music->FilePath.empty()) music->m_AudioData = m_audio.Load(music->FilePath.c_str());
			DemoAudio::StartLoop(context, m_music, music->m_AudioData, 0.45f);
		}

		m_bound = true;
		DemoLog(context, "[shardfall] start cells=%d debris=%d shards=%d lights=%d autopilot=%d debrisMode=%s",
			static_cast<int>(m_cells.size()), static_cast<int>(m_debrisEntities.size()), static_cast<int>(m_crystals.size()),
			static_cast<int>(m_lights.size()), autopilot ? 1 : 0, m_cpuDebris ? "cpu" : "physics");
		return true;
	}

	// ------------------------------------------------------------------ input
	DemoGames::Shardfall::SessionInput ReadInput() {
		DemoGames::Shardfall::SessionInput in;
		DemoGames::Shardfall::StepInput& p = in.play;
		p.leftHeld = Held("Shardfall/MoveLeft");
		p.rightHeld = Held("Shardfall/MoveRight");
		p.softDropHeld = Held("Shardfall/SoftDrop");
		p.leftPressed = Pressed("Shardfall/MoveLeft");
		p.rightPressed = Pressed("Shardfall/MoveRight");
		const bool hardDrop = Pressed("Shardfall/HardDrop");
		p.hardDropPressed = hardDrop;
		p.rotateCwPressed = Pressed("Shardfall/RotateCw");
		p.rotateCcwPressed = Pressed("Shardfall/RotateCcw");
		p.holdPressed = Pressed("Shardfall/Hold");
		const bool start = Pressed("Shardfall/Start");
		const bool retry = Pressed("Shardfall/Retry");
		in.start = start || (hardDrop && m_session.Is(Phase::Title));
		in.retry = start || retry;
		return in;
	}

	// The planner's decision for this step, written into the same actions a player presses.
	void DriveAutopilot(const DemoGames::Shardfall::StepInput& ap) {
		DriveButton("Shardfall/MoveLeft", ap.leftHeld, ap.leftPressed);
		DriveButton("Shardfall/MoveRight", ap.rightHeld, ap.rightPressed);
		DriveButton("Shardfall/SoftDrop", ap.softDropHeld, false);
		DriveButton("Shardfall/HardDrop", ap.hardDropPressed, ap.hardDropPressed);
		DriveButton("Shardfall/RotateCw", ap.rotateCwPressed, ap.rotateCwPressed);
		DriveButton("Shardfall/RotateCcw", ap.rotateCcwPressed, ap.rotateCcwPressed);
		DriveButton("Shardfall/Hold", ap.holdPressed, ap.holdPressed);
	}

	// ------------------------------------------------------------------ event presentation
	void PresentStep(const DemoGames::Shardfall::StepEvents& ev) {
		using namespace DemoGames;
		if(ev.moved) m_audio.Play(m_moveSound, 0.35f);
		if(ev.rotated) m_audio.Play(m_rotateSound, 0.35f, ev.kickIndex > 0 ? 1.15f : 1.0f);
		if(ev.held) {
			m_audio.Play(m_holdSound, 0.5f);
			DemoLog(Scene(), "[shardfall] hold piece=%c t=%.2f", Shardfall::PieceLetter(Rules().Hold()), Rules().Time());
		}
		if(ev.spawned) m_activeInit = false;
		if(ev.locked) PresentLock(ev);
		if(Rules().Time() - m_lastTick >= 10.0f) {
			m_lastTick = Rules().Time();
			int aggregate = 0, holes = 0, bump = 0, maxHeight = 0, wells = 0;
			Rules().Features(aggregate, holes, bump, maxHeight, wells);
			DemoLog(Scene(), "[shardfall] tick t=%.1f pieces=%d lines=%d score=%d level=%d height=%d holes=%d",
				Rules().Time(), Rules().Pieces(), Rules().Lines(), Rules().Score(), Rules().Level(), maxHeight, holes);
		}
	}

	void PresentLock(const DemoGames::Shardfall::StepEvents& ev) {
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
		if(ev.linesCleared > 0) PresentClear(ev);
		if(ev.levelUp) {
			m_audio.Play(m_levelSound, 0.7f);
			PushBanner(Format("LEVEL %d", Rules().Level()), Rgba(1.0f, 0.85f, 0.35f), 1.8f);
			m_burstFx.Spawn(Vector3(0.0f, 12.0f, -1.5f), 1.3f);
			DemoLog(Scene(), "[shardfall] level %d lines=%d t=%.2f", Rules().Level(), Rules().Lines(), Rules().Time());
		}
		if(Rules().Pieces() % 25 == 0) {
			DemoLog(Scene(), "[shardfall] lock n=%d piece=%c score=%d lines=%d", Rules().Pieces(),
				Shardfall::PieceLetter(ev.lockedKind), Rules().Score(), Rules().Lines());
		}
	}

	void PresentClear(const DemoGames::Shardfall::StepEvents& ev) {
		using namespace DemoGames;
		const int lines = ev.linesCleared;
		// rows above the cleared ones fall into place visually
		for(int r = 0; r < H; ++r) {
			const float drop = static_cast<float>(ev.rowSource[static_cast<size_t>(r)] - r);
			m_rowDrop[static_cast<size_t>(r)] = (std::max)(0.0f, drop);
		}
		// every removed cell becomes a shard
		for(const auto& [cell, kind] : ev.clearedCells) {
			if(cell.y >= H) continue;
			SpawnDebris(static_cast<float>(cell.x), static_cast<float>(cell.y), kind, lines);
		}
		for(int i = 0; i < lines && i < 4; ++i) {
			const int row = ev.clearedRows[static_cast<size_t>(i)];
			if(row < H) m_clearFx.Spawn(CellPosition(4.5f, static_cast<float>(row)) + Vector3(0, 0, -0.8f), 0.55f + 0.1f * lines);
		}
		if(lines == 4 || ev.tSpin) m_burstFx.Spawn(CellPosition(4.5f, static_cast<float>(ev.clearedRows[0]) + 1.5f) + Vector3(0, 0, -1.0f), 1.1f);

		m_audio.Play(m_lineChime[static_cast<size_t>((std::min)(lines, 4) - 1)], 0.6f);
		m_audio.Play(m_crackSound, 0.55f, 0.9f + 0.08f * lines);
		if(lines == 4) m_audio.Play(m_clearSound, 0.55f);
		m_shake = (std::max)(m_shake, 0.25f + 0.18f * lines);
		m_pulse = (std::min)(1.0f, 0.35f + 0.18f * lines);

		static const char* names[] = {"", "SINGLE", "DOUBLE", "TRIPLE", "QUAD"};
		const char* name = names[(std::min)(lines, 4)];
		const std::string text = ev.tSpin ? Format("T-SPIN %s", name) : std::string(name);
		const D2D1::ColorF color = lines == 4 ? Rgba(0.45f, 0.95f, 1.0f) : ev.tSpin ? Rgba(0.85f, 0.5f, 1.0f) : Rgba(0.95f, 0.97f, 1.0f);
		PushBanner(text, color, 1.4f);
		if(ev.backToBack) PushBanner("BACK-TO-BACK", Rgba(1.0f, 0.75f, 0.3f), 1.4f);
		if(ev.combo >= 1) PushBanner(Format("COMBO x%d", ev.combo + 1), Rgba(1.0f, 0.55f, 0.75f), 1.2f);

		DemoLog(Scene(), "[shardfall] clear lines=%d total=%d score=%d gained=%d combo=%d b2b=%d tspin=%d t=%.2f", lines,
			Rules().Lines(), Rules().Score(), ev.scoreGained, ev.combo, ev.backToBack ? 1 : 0, ev.tSpin ? 1 : 0,
			Rules().Time());
	}

	void PresentEnd(bool cleared) {
		using namespace DemoGames;
		const Shardfall::SessionStats& stats = m_session.Stats();
		if(cleared) {
			m_audio.Play(m_clearSound, 0.8f);
			for(int i = 0; i < 3; ++i) m_burstFx.Spawn(Vector3(-4.0f + 4.0f * i, 10.0f + 2.0f * (i % 2), -1.5f), 1.4f);
			DemoLog(Scene(), "[shardfall] goal reached lines=%d t=%.2f", Rules().Lines(), Rules().Time());
		} else {
			m_audio.Play(m_overSound, 0.8f);
			m_shake = 0.8f;
			// the stack crumbles: every other cell becomes a shard
			int thrown = 0;
			const int limit = static_cast<int>(m_debris.Size());
			for(int y = 0; y < H && thrown < limit; ++y) {
				for(int x = 0; x < W && thrown < limit; ++x) {
					const Piece p = Rules().At(x, y);
					if(p == Piece::None || ((x + y) & 1)) continue;
					SpawnDebris(static_cast<float>(x), static_cast<float>(y), p, 2);
					++thrown;
				}
			}
			DemoLog(Scene(), "[shardfall] gameover lines=%d t=%.2f", Rules().Lines(), Rules().Time());
		}
		DemoLog(Scene(), "[shardfall] result cleared=%d score=%d lines=%d level=%d pieces=%d quads=%d tspins=%d combo=%d time=%.2f",
			cleared ? 1 : 0, Rules().Score(), Rules().Lines(), Rules().Level(), Rules().Pieces(), stats.quads, stats.tSpins,
			stats.bestCombo + 1, Rules().Time());
	}

	void PushBanner(const std::string& text, D2D1::ColorF color, float duration) {
		// the same text still on screen (e.g. two singles in a row): restart it instead of stacking a copy
		for(Banner& b : m_banners) {
			if(b.time > 0.0f && b.text == text) {
				b = Banner{text, color, duration, duration};
				return;
			}
		}
		// newest on top; shift the others down
		for(size_t i = m_banners.size() - 1; i > 0; --i) m_banners[i] = m_banners[i - 1];
		m_banners[0] = Banner{text, color, duration, duration};
	}

	// ------------------------------------------------------------------ debris
	void SpawnDebris(float boardX, float boardY, Piece kind, int lines) {
		using namespace DemoGames;
		const Vector3 at = CellPosition(boardX, boardY) + Vector3(0.0f, 0.0f, -0.2f);
		const int index = m_debris.Spawn(Shardfall::Vec3f{at.x, at.y, at.z}, boardX, kind, lines);
		if(index < 0) return;
		const Shardfall::Shard& s = m_debris.At(static_cast<size_t>(index));
		DebrisEntity& e = m_debrisEntities[static_cast<size_t>(index)];
		const float3 c = PieceColor(kind);
		e.visual.SetColor(c.x, c.y, c.z, 3.0f);
		if(m_cpuDebris) {
			if(TransformComponent* t = e.visual.T()) {
				t->position = at;
				t->SetRotation(EulerQuaternion(s.euler.x, s.euler.y, s.euler.z));
			}
		} else {
			e.body.Teleport(at, EulerQuaternion(s.euler.x, s.euler.y, s.euler.z));
			e.body.SetVelocity(ToVector(s.velocity), ToVector(s.spin));
		}
	}

	void StepDebris(float dt) {
		m_debris.Step(dt, m_cpuDebris);
		for(size_t i = 0; i < m_debris.Size() && i < m_debrisEntities.size(); ++i) {
			const DemoGames::Shardfall::Shard& s = m_debris.At(i);
			DebrisEntity& e = m_debrisEntities[i];
			bool park = s.expired;
			if(!m_cpuDebris && s.life > 0.0f) {
				const TransformComponent* t = e.body.T();
				if(t && t->position.y < -12.0f) park = true;
			}
			if(!park) continue;
			if(m_cpuDebris) {
				if(TransformComponent* t = e.visual.T()) t->position = e.parked;
			} else {
				e.body.Teleport(e.parked);
			}
		}
	}

	void UpdateDebrisVisuals() {
		using namespace DemoGames;
		for(size_t i = 0; i < m_debris.Size() && i < m_debrisEntities.size(); ++i) {
			const Shardfall::Shard& s = m_debris.At(i);
			if(s.life <= 0.0f) continue;
			const DebrisEntity& e = m_debrisEntities[i];
			const float3 c = PieceColor(s.kind);
			e.visual.SetEmissive(c.x, c.y, c.z, 0.25f + s.glow * 2.75f);
			if(m_cpuDebris) {
				if(TransformComponent* t = e.visual.T()) {
					t->position = ToVector(s.position);
					t->SetRotation(EulerQuaternion(s.euler.x, s.euler.y, s.euler.z));
				}
			}
		}
	}

	// ------------------------------------------------------------------ visuals
	void UpdateBoardVisuals(float dt) {
		using namespace DemoGames;
		const bool over = m_session.Is(Phase::Result) && !m_session.Cleared();
		for(float& drop : m_rowDrop) drop = MoveTowards(drop, 0.0f, dt * (6.0f + drop * 10.0f));
		for(float& f : m_flash) f = (std::max)(0.0f, f - dt * 3.0f);

		int maxHeight = 0;
		for(int y = 0; y < H; ++y) for(int x = 0; x < W; ++x) if(Rules().At(x, y) != Piece::None) maxHeight = y + 1;
		const float danger = Clamp01((static_cast<float>(maxHeight) - 13.0f) / 5.0f);

		for(int y = 0; y < H; ++y) {
			for(int x = 0; x < W; ++x) {
				const size_t i = static_cast<size_t>(y * W + x);
				const DemoVisual& v = m_cells[i];
				TransformComponent* t = v.T();
				if(!t) continue;
				const Piece p = Rules().At(x, y);
				if(p == Piece::None || (over && ((x + y) & 1) == 0)) {
					t->position = Hidden(static_cast<int>(i));
					continue;
				}
				t->position = CellPosition(static_cast<float>(x), static_cast<float>(y) + m_rowDrop[static_cast<size_t>(y)]);
				float3 c = PieceColor(p);
				if(over) c = float3(c.x * 0.35f + 0.1f, c.y * 0.35f + 0.1f, c.z * 0.35f + 0.12f);
				const float shimmer = 0.5f + 0.5f * std::sin(m_visualTime * 1.7f + static_cast<float>(x) * 0.6f + static_cast<float>(y) * 0.35f);
				const float glow = 0.32f + 0.12f * shimmer + m_flash[i] * 2.2f + m_pulse * 0.6f +
					danger * 0.25f * (0.5f + 0.5f * std::sin(m_visualTime * 8.0f));
				v.SetColor(c.x, c.y, c.z);
				v.SetEmissive(c.x, c.y, c.z, glow);
			}
		}

		// active piece (smoothed) and ghost
		const bool playing = m_session.Is(Phase::Playing) && Rules().HasActive();
		const auto& active = Rules().Active();
		const auto cells = active.Cells();
		const int ghostY = playing ? Rules().GhostY() : 0;
		const float lock = Rules().LockProgress();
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

	void UpdateBackdrop() {
		using namespace DemoGames;
		const float level = static_cast<float>(Rules().Level());
		for(Crystal& s : m_crystals) {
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

	void UpdateCamera() {
		TransformComponent* camera = m_cameraTransform.TryGet();
		CameraComponent* lens = m_camera.TryGet();
		if(!camera || !lens) return;
		const float sway = m_session.Is(Phase::Title) ? 1.6f : 0.35f;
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

		if(m_session.Is(Phase::Title)) {
			DrawTitle(hud, accent);
			return;
		}

		// left column: hold + stats
		const float lx = 262.0f, lw = 190.0f;
		hud.AccentPanel(lx, 70.0f, lw, 150.0f, accent);
		hud.Text("HOLD", lx + 16.0f, 78.0f, 18.0f, dim);
		DrawMini(hud, Rules().Hold(), lx + lw * 0.5f, 152.0f, 28.0f, Rules().HoldUsed() ? 0.35f : 1.0f);

		hud.AccentPanel(lx, 240.0f, lw, 300.0f, accent);
		float y = 250.0f;
		auto stat = [&](const char* label, const std::string& value, float size) {
			hud.Text(label, lx + 16.0f, y, 15.0f, dim);
			hud.Text(value, lx + 16.0f, y + 18.0f, size);
			y += 26.0f + size;
		};
		stat("SCORE", Format("%d", Rules().Score()), 30.0f);
		stat("LEVEL", Format("%d", Rules().Level()), 26.0f);
		stat("LINES", goalLines > 0 ? Format("%d / %d", Rules().Lines(), goalLines) : Format("%d", Rules().Lines()), 22.0f);
		hud.Bar(lx + 16.0f, y - 6.0f, lw - 32.0f, 6.0f, static_cast<float>(Rules().Lines() % 10) / 10.0f, accent);
		y += 8.0f;
		stat("TIME", FormatTime(Rules().Time()), 22.0f);

		// right column: next queue
		const float rx = 828.0f, rw = 170.0f;
		hud.AccentPanel(rx, 70.0f, rw, 470.0f, accent);
		hud.Text("NEXT", rx + 16.0f, 78.0f, 18.0f, dim);
		DrawMini(hud, Rules().Next(0), rx + rw * 0.5f, 150.0f, 30.0f, 1.0f);
		for(int i = 1; i < DemoGames::Shardfall::kPreview; ++i) {
			DrawMini(hud, Rules().Next(i), rx + rw * 0.5f, 220.0f + 78.0f * static_cast<float>(i - 1), 20.0f, 0.85f);
		}

		if(!autopilot) {
			hud.Text(Prompt("{Shardfall/MoveLeft} / {Shardfall/MoveRight} move   {Shardfall/RotateCw} rotate   {Shardfall/RotateCcw} rotate back   {Shardfall/SoftDrop} soft   {Shardfall/HardDrop} drop   {Shardfall/Hold} hold"), 262.0f, 680.0f, 15.0f,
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

		if(m_session.Is(Phase::Countdown)) {
			const float t = m_session.PhaseTime();
			hud.Countdown((std::max)(1, m_session.LastBeat()), t - std::floor(t), accent);
		} else if(m_session.Is(Phase::Playing) && m_session.PhaseTime() < 0.8f) {
			hud.Countdown(0, m_session.PhaseTime() / 0.8f, accent);
		}

		if(m_session.Is(Phase::Result)) DrawResult(hud, accent);
	}

	void DrawTitle(const DemoGames::DemoHud& hud, D2D1::ColorF accent) const {
		using namespace DemoGames;
		const float w = 560.0f, h = 330.0f;
		hud.Card(w, h, accent, 0.25f);
		const float x = hud.CardX(w), y = hud.CardY(h);
		hud.TextCenter("SHARDFALL", 640.0f, y + 26.0f, 62.0f, accent);
		hud.TextCenter("crystal falling-block puzzle", 640.0f, y + 100.0f, 18.0f, Rgba(0.7f, 0.78f, 0.95f));
		const char* lines[] = {
			"{Shardfall/MoveLeft} / {Shardfall/MoveRight}   move  (hold to slide)",
			"{Shardfall/RotateCw}   rotate      {Shardfall/RotateCcw}   rotate back",
			"{Shardfall/SoftDrop}   soft drop     {Shardfall/HardDrop}   hard drop",
			"{Shardfall/Hold}   hold",
		};
		float ly = y + 140.0f;
		for(const char* line : lines) { hud.Text(Prompt(line), x + 80.0f, ly, 18.0f); ly += 28.0f; }
		const float blink = 0.55f + 0.45f * std::sin(m_visualTime * 4.0f);
		hud.TextCenter((goalLines > 0 ? Format("clear %d lines  -  ", goalLines) : std::string()) + Prompt("press {Shardfall/Start}"),
			640.0f, y + h - 46.0f, 20.0f, Rgba(1.0f, 1.0f, 1.0f, blink));
	}

	void DrawResult(const DemoGames::DemoHud& hud, D2D1::ColorF accent) const {
		using namespace DemoGames;
		const Shardfall::SessionStats& stats = m_session.Stats();
		const float w = 520.0f, h = 340.0f;
		const bool cleared = m_session.Cleared();
		const D2D1::ColorF tone = cleared ? accent : Rgba(1.0f, 0.4f, 0.45f);
		hud.Card(w, h, tone, 0.35f * Clamp01(m_session.PhaseTime() * 2.0f));
		const float x = hud.CardX(w), y = hud.CardY(h);
		hud.TextCenter(cleared ? "GOAL CLEAR" : "TOP OUT", 640.0f, y + 24.0f, 48.0f, tone);
		const std::pair<const char*, std::string> rows[] = {
			{"SCORE", Format("%d", Rules().Score())},
			{"LINES", Format("%d", Rules().Lines())},
			{"LEVEL", Format("%d", Rules().Level())},
			{"TIME", FormatTime(Rules().Time())},
			{"QUADS / T-SPINS", Format("%d / %d", stats.quads, stats.tSpins)},
			{"BEST COMBO", Format("%d", stats.bestCombo + 1)},
		};
		float ry = y + 98.0f;
		for(const auto& row : rows) {
			hud.Text(row.first, x + 60.0f, ry, 18.0f, Rgba(0.62f, 0.7f, 0.85f));
			hud.TextRight(row.second, x + w - 60.0f, ry - 4.0f, 24.0f);
			ry += 34.0f;
		}
		if(m_session.PhaseTime() > 1.0f) hud.TextCenter(Prompt("{Shardfall/Retry}  -  play again"), 640.0f, y + h - 34.0f, 17.0f, Rgba(1, 1, 1, 0.8f));
	}

	// ---- state
	DemoGames::Shardfall::Session m_session;
	DemoGames::Shardfall::DebrisField m_debris;
	bool m_cpuDebris = false;
	bool m_bound = false;
	float m_visualTime = 0.0f;
	float m_shake = 0.0f;
	float m_pulse = 0.0f;
	float m_lastTick = 0.0f;

	std::vector<DemoGames::DemoVisual> m_cells;
	std::array<DemoGames::DemoVisual, 4> m_active{};
	std::array<DemoGames::DemoVisual, 4> m_ghost{};
	std::array<Vector3, 4> m_activePos{};
	bool m_activeInit = false;
	std::array<float, W * H> m_flash{};
	std::array<float, DemoGames::Shardfall::kHeight> m_rowDrop{};
	std::vector<DebrisEntity> m_debrisEntities;
	std::vector<Crystal> m_crystals;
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

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<ShardfallGame>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Shardfall game controller.";
	desc.Add({
		sc::Bool("Autopilot"),
		sc::Int("GoalLines").Min(0),
		sc::Int("StartLevel").Min(1),
		sc::UInt("Seed"),
		sc::NameEnum("DebrisMode", { "auto", "physics", "cpu" }),
	});
}
