#pragma once

#include "Scene/Schema/ComponentSchema.h"

// NIGHT APEX - arcade night race (ISSUE-049, Docs/Games/DemoGames.md).
//
// NightApexRace is the single manager: it steps every car (PhysX raycast-wheel vehicles), runs the
// AI drivers / autopilot, counts laps from checkpoint trigger callbacks, records and replays the
// best-lap ghost, drives the chase camera, the headlights and the audio, and draws the HUD.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/NightApex/NightApexCar.h"
#include "Game/DemoGames/NightApex/NightApexTrack.h"
#include "Net/NetScriptAPI.h"
#include "Scene/Component/UIComponents.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

class NightApexRace : public DemoGames::DemoGameBase {
public:
	NightApexRace() : DemoGames::DemoGameBase("NightApexRace") {}

	// ---- scene fields
	int laps = 3;
	bool autopilot = false;
	float trackWidth = 14.0f;
	int checkpointCount = 8;
	std::vector<Vector3> trackPoints;

	YAML::Node encode() override {
		YAML::Node node;
		node["Laps"] = laps;
		node["Autopilot"] = autopilot;
		node["TrackWidth"] = trackWidth;
		node["Checkpoints"] = checkpointCount;
		for(const Vector3& p : trackPoints) node["TrackPoints"].push_back(std::vector<float>{p.x, p.z});
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Laps"]) laps = (std::max)(1, node["Laps"].as<int>());
		if(node["Autopilot"]) autopilot = node["Autopilot"].as<bool>();
		if(node["TrackWidth"]) trackWidth = node["TrackWidth"].as<float>();
		if(node["Checkpoints"]) checkpointCount = (std::max)(2, node["Checkpoints"].as<int>());
		trackPoints.clear();
		if(node["TrackPoints"] && node["TrackPoints"].IsSequence()) {
			for(const auto& item : node["TrackPoints"]) {
				const auto xz = item.as<std::vector<float>>();
				if(xz.size() >= 2) trackPoints.emplace_back(xz[0], 0.0f, xz[1]);
			}
		}
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("NightApexRace laps=%d autopilot=%d points=%d", laps, autopilot ? 1 : 0,
			static_cast<int>(trackPoints.size()));
		ImGui::Text("phase=%d raceTime=%.2f", static_cast<int>(m_session.phase), m_raceTime);
	}

	void OnStart() override {
		using namespace DemoGames;
		UseActions({"NightApex"}, InputAssets::kNightApex,
			{"NightApex/Throttle", "NightApex/Brake", "NightApex/Steer", "NightApex/Handbrake", "NightApex/Start",
				"NightApex/Retry", "NightApex/Respawn", "NightApex/Room", "NightApex/Join",
				"Type/Digit0", "Type/Digit1", "Type/Digit2", "Type/Digit3", "Type/Digit4", "Type/Digit5", "Type/Digit6",
				"Type/Digit7", "Type/Digit8", "Type/Digit9", "Type/Period", "Type/Colon", "Type/Backspace"});
		m_track.Build(trackPoints);
		m_bound = false;
		m_session.Enter(DemoPhase::Title);
		m_session.countdownSeconds = 3.0f;
	}

	void OnUpdate(float dt) override {
		SampleActions(MenuOpen() ? 0.0f : dt);
		UpdateCamera(dt);
		UpdateLightsAndVisuals();
		UpdateAudio(dt);
	}

	void OnFixedUpdate(float dt) override {
		using namespace DemoGames;
		if(dt <= 0.0f) return;
		if(!m_bound && !Bind()) return;
		m_time += dt;
		m_bannerTime = (std::max)(0.0f, m_bannerTime - dt);
		m_shake = (std::max)(0.0f, m_shake - dt * 2.5f);
		StepNet(dt);

		switch(m_session.phase) {
		case DemoPhase::Title:
			m_session.phaseTime += dt;
			HoldAllCars(dt);
			if(StepRoomScreen()) break;
			// The check waits for a second driver for a while when it opened a room.
			if(autopilot && m_session.phaseTime > (m_online && Net().Peers().size() < 2 ? 15.0f : m_online ? 2.0f : 0.5f)) DriveButton("NightApex/Start", true, true);
			if(Pressed("NightApex/Start")) {
				if(!m_online) BeginCountdown();
				else CallRound();
			}
			break;
		case DemoPhase::Countdown: {
			// In a room the lights follow the clock everybody shares.
			if(m_online) m_session.phaseTime = (std::max)(m_session.countdownSeconds - static_cast<float>(m_startClock - Net().Time()), 0.0f) - dt;
			const int beat = m_session.TickCountdown(dt);
			HoldAllCars(dt);
			if(beat >= 1) {
				m_audio.Play(m_beepLow, 0.7f);
				DemoLog(Scene(), "[racer] countdown %d", beat);
			}
			if(m_session.CountdownDone()) BeginRace();
			break;
		}
		case DemoPhase::Playing:
			m_session.phaseTime += dt;
			StepRace(dt);
			if(m_cars[m_player].finished && m_cars[m_player].finishClock + 3.0f <= m_raceTime) {
				m_session.Enter(DemoPhase::Result);
				DemoLog(Scene(), "[racer] result pos=%d", m_cars[m_player].finishPosition);
			}
			break;
		case DemoPhase::Result:
			m_session.phaseTime += dt;
			StepRace(dt);
			if(Pressed("NightApex/Retry")) {
				if(m_online) CallRound();
				else {
					ResetGrid();
					BeginCountdown();
				}
			}
			break;
		}
		TellNet(dt);
		ClearPresses();
	}

	void OnDraw() override {
		if(!m_bound) return;
		DrawHud();
	}

private:
	using DemoPhase = DemoGames::DemoPhase;

	struct DriveInput {
		float throttle = 0.0f;
		float brake = 0.0f;
		float steer = 0.0f; // -1 left .. +1 right
		bool handbrake = false;
	};

	// What the owner of a car tells the others 30 times a second: the body and the pedals.
	struct DriveState {
		double time = 0.0;                 // shared clock
		int32_t round = 0, index = 0;
		float position[3]{}, rotation[4]{ 0, 0, 0, 1 }, velocity[3]{}, spin[3]{};
		float throttle = 0.0f, brake = 0.0f, steer = 0.0f, handbrake = 0.0f;
	};

	struct Wheel {
		Vector3 mount;      // chassis-local suspension mount
		bool front = false;
		ComponentRef<TransformComponent> visual;
		Vector3 visualBase;
		float compression = 0.0f;
		float previousCompression = 0.0f;
		bool grounded = false;
		bool onRoad = true;
		float hitDistance = 0.0f;
		float spin = 0.0f;   // rolling angle (rad), presentation only
	};

	struct GhostFrame {
		Vector3 position;
		DirectX::XMFLOAT4 rotation;
	};

	struct Car {
		int index = 0;
		NightApexCar* script = nullptr;
		ComponentRef<NightApexCar> scriptRef;
		DemoGames::DemoBody body;
		std::array<Wheel, 4> wheels;
		ComponentRef<LightComponent> headlight;
		ComponentRef<LightComponent> taillight;
		Vector3 gridPosition;
		DirectX::XMFLOAT4 gridRotation{0, 0, 0, 1};
		physx::PxRigidDynamic* configured = nullptr;   // the body the mass was set on (it is made again when the owner changes)
		bool isPlayer = false;
		// room: who drives it (0 = AI), and whether this PC simulates it
		uint32_t peer = 0;
		bool mine = true;
		DriveState heard;             // the last state from its owner (time 0 = none yet)
		float contactTime = 0.0f;     // just hit something here: trust the local physics for a moment
		float farTime = 0.0f;
		float skill = 1.0f;
		float laneBase = 0.0f;
		float lane = 0.0f;
		std::vector<float> speedProfile;
		DriveInput input;
		float steerSmoothed = 0.0f;
		// telemetry
		float speed = 0.0f;
		float forwardSpeed = 0.0f;
		float slip = 0.0f;
		bool drifting = false;
		float driftMeter = 0.0f;
		float boostTime = 0.0f;
		int groundedWheels = 0;
		// progress
		int hint = -1;
		float s = 0.0f;
		float lateral = 0.0f;
		float progress = 0.0f; // unwrapped metres since the grid
		int nextCheckpoint = 0;
		bool lapStarted = false;
		int lapsDone = 0;
		float lapStartClock = 0.0f;
		float lastLap = -1.0f;
		float bestLap = -1.0f;
		bool finished = false;
		float finishClock = 0.0f;
		int finishPosition = 0;
		float stuckTime = 0.0f;
		float flipTime = 0.0f;
		float wrongWayTime = 0.0f;
	};

	// ------------------------------------------------------------------ binding
	bool Bind() {
		using namespace DemoGames;
		SceneContext* context = Scene();
		if(!context || !m_track.Valid()) return false;
		m_physics = DemoScene::Physics(context);

		m_cars.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, "Car ")) {
			ComponentRef<NightApexCar> script(ref);
			if(!script.TryGet()) continue; // child parts share the prefix
			Car car;
			car.index = static_cast<int>(m_cars.size());
			car.scriptRef = script;
			car.body = DemoBody::From(ref);
			const NameComponent* name = ComponentRef<NameComponent>(ref).TryGet();
			const std::string base = name ? name->name : std::string("Car");
			static const char* labels[4] = {"FL", "FR", "RL", "RR"};
			const Vector3 mounts[4] = {
				Vector3(-0.93f, -0.05f, 1.38f), Vector3(0.93f, -0.05f, 1.38f),
				Vector3(-0.93f, -0.05f, -1.38f), Vector3(0.93f, -0.05f, -1.38f)};
			for(int w = 0; w < 4; ++w) {
				car.wheels[w].mount = mounts[w];
				car.wheels[w].front = w < 2;
				EntityRef wheel = DemoScene::FindByName(context, base + " Wheel " + labels[w]);
				car.wheels[w].visual = ComponentRef<TransformComponent>(wheel);
				if(TransformComponent* t = car.wheels[w].visual.TryGet()) car.wheels[w].visualBase = t->position;
			}
			car.headlight = ComponentRef<LightComponent>(DemoScene::FindByName(context, base + " Headlight"));
			car.taillight = ComponentRef<LightComponent>(DemoScene::FindByName(context, base + " Tail Light"));
			if(TransformComponent* t = car.body.T()) {
				car.gridPosition = t->position;
				DirectX::XMStoreFloat4(&car.gridRotation, t->rotationVector());
			}
			if(NightApexCar* s = script.TryGet()) {
				car.isPlayer = s->IsPlayer();
				car.skill = s->skill;
				car.laneBase = car.lane = s->lane;
			}
			const float lateralAccel = 8.6f * car.skill;
			car.speedProfile = m_track.SpeedProfile(lateralAccel, 7.5f, 60.0f);
			m_cars.push_back(car);
		}
		if(m_cars.empty()) return false;
		m_player = 0;
		for(size_t i = 0; i < m_cars.size(); ++i) {
			if(m_cars[i].isPlayer) { m_player = i; break; }
		}

		EntityRef cameraEntity = DemoScene::FindByName(context, "Camera");
		m_cameraTransform = ComponentRef<TransformComponent>(cameraEntity);
		m_camera = ComponentRef<CameraComponent>(cameraEntity);
		EntityRef ghost = DemoScene::FindByName(context, "Ghost");
		m_ghostTransform = ComponentRef<TransformComponent>(ghost);

		m_audio.Bind(context, "Sfx ");
		m_engineLoop = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Engine Loop"));
		m_screechLoop = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Screech Loop"));
		m_music = ComponentRef<AudioComponent>(DemoScene::FindByName(context, "Music"));
		m_sparks.Bind(context, "Fx Spark ");
		m_boostFx.Bind(context, "Fx Boost ");
		m_fireworks.Bind(context, "Fx Firework ");

		m_beepLow = DemoSynth::Beep(523.25f, 0.22f, 0.5f);
		m_beepHigh = DemoSynth::Beep(1046.5f, 0.55f, 0.55f);
		m_checkpointSound = DemoSynth::Chime({1318.5f, 1760.0f}, 0.06f, 0.3f);
		m_crashSound = DemoSynth::Crash(0.75f);
		m_boostSound = DemoSynth::Whoosh(0.5f, 0.55f);
		m_lapSound = m_audio.Load("Asset/Audio/Synth/Checkpoint.wav");
		m_finishSound = m_audio.Load("Asset/Audio/Synth/Clear.wav");
		DemoAudio::StartLoop(context, m_engineLoop, DemoSynth::EngineLoop(), 0.0f, 0.8f);
		DemoAudio::StartLoop(context, m_screechLoop, DemoSynth::ScreechLoop(), 0.0f, 1.0f);
		if(AudioComponent* music = m_music.TryGet()) {
			if(!music->m_AudioData && !music->FilePath.empty()) music->m_AudioData = m_audio.Load(music->FilePath.c_str());
			DemoAudio::StartLoop(context, m_music, music->m_AudioData, 0.45f);
		}

		m_bound = true;
		ResetGrid();
		DemoLog(context, "[racer] start cars=%d laps=%d autopilot=%d track=%.1f points=%d", static_cast<int>(m_cars.size()),
			laps, autopilot ? 1 : 0, m_track.Length(), static_cast<int>(m_track.Count()));
		return true;
	}

	void ResetGrid() {
		for(Car& car : m_cars) {
			if(car.mine) car.body.Teleport(car.gridPosition, car.gridRotation);
			car.input = {};
			car.steerSmoothed = 0.0f;
			car.drifting = false;
			car.driftMeter = 0.0f;
			car.boostTime = 0.0f;
			car.hint = -1;
			car.s = m_track.Project(car.gridPosition, -1, &car.hint, &car.lateral);
			car.progress = car.s > m_track.Length() * 0.5f ? car.s - m_track.Length() : car.s;
			car.nextCheckpoint = 0;
			car.lapStarted = false;
			car.lapsDone = 0;
			car.lastLap = -1.0f;
			car.bestLap = -1.0f;
			car.finished = false;
			car.finishPosition = 0;
			car.stuckTime = car.flipTime = car.wrongWayTime = 0.0f;
			car.lane = car.laneBase;
			for(Wheel& w : car.wheels) { w.compression = w.previousCompression = 0.0f; w.grounded = false; }
			if(NightApexCar* script = car.scriptRef.TryGet()) {
				script->pendingCheckpoints.clear();
				script->pendingImpact = 0.0f;
			}
		}
		m_raceTime = 0.0f;
		m_recording.clear();
		m_ghostLap = -1;
		m_ghostActive = false;
		HideGhost();
	}

	void BeginCountdown() {
		m_session.Enter(DemoPhase::Countdown);
		m_cameraBlend = 0.0f;
		DemoGames::DemoLog(Scene(), "[racer] countdown begin");
	}

	void BeginRace() {
		m_session.Enter(DemoPhase::Playing);
		m_raceTime = 0.0f;
		// events queued while the grid was held (start-up contacts) must not count as a crossing
		for(Car& car : m_cars) {
			if(NightApexCar* script = car.scriptRef.TryGet()) {
				script->pendingCheckpoints.clear();
				script->pendingImpact = 0.0f;
			}
		}
		m_audio.Play(m_beepHigh, 0.8f);
		Banner("GO!", 1.0f, DemoGames::Rgba(0.3f, 1.0f, 0.55f));
		DemoGames::DemoLog(Scene(), "[racer] go");
	}

	// ------------------------------------------------------------------ room (Net/NetScriptAPI.h)
	//
	// Every PC runs the physics of all cars. Its own car is the truth, so steering never waits for the
	// network. The cars of the others are predicted: the same vehicle physics with the pedals they last
	// sent, pulled softly towards where their owner's state says they are NOW (the state moved forward by
	// its age). So cars side by side are where they look, and a bump pushes both. Right after a bump the
	// pull rests: the states that arrive then were sent before it. No rollback: PhysX cannot step back.
	// The host also drives the AI cars, gives out the cars and calls the start.
	//   value "grid"    = who drives each car ("1,2,0,0", 0 = AI)
	//   value "round"   = number and start time (shared clock) of the race
	//   message "drive" = DriveState, message "car" = laps and times
	NetAPI Net() const { return NetAPI(ScriptNetAPI::Table(), m_ref); }

	bool MenuOpen() const {
		const UIRectComponent* menu = ComponentRef<UIRectComponent>(DemoGames::DemoScene::FindByName(Scene(), "Pause UI")).TryGet();
		return menu && menu->visible;
	}

	// The host calls the next race. Everybody, the host too, starts it when the value arrives.
	void CallRound() {
		const NetAPI net = Net();
		if(net.State() != NetState::Host) return;
		char text[64];
		std::snprintf(text, sizeof(text), "%d %.4f", m_round + 1, net.Time() + 3.4);
		net.SetValue("round", text);
	}

	void StepNet(float dt) {
		using namespace DemoGames;
		(void)dt;
		const NetAPI net = Net();
		const NetState state = net.State();
		const bool online = state == NetState::Host || state == NetState::Client;
		if(online != m_online) {
			m_online = online;
			m_round = 0;
			m_grid.clear();
			m_take.clear();
			m_typing = false;
			for(Car& car : m_cars) {
				const NightApexCar* script = car.scriptRef.TryGet();
				car.peer = 0;
				car.heard = {};
				car.mine = net.IsMine(car.body.entity.GetEntityID());
				car.isPlayer = script && script->IsPlayer();
				if(car.isPlayer) m_player = car.index;
			}
			ResetGrid();
			m_session.Enter(DemoPhase::Title);
			m_cameraInit = false;
			if(!online) Banner("LEFT THE ROOM", 2.0f, Rgba(1.0f, 0.75f, 0.2f));
			DemoLog(Scene(), "[racer] room %s", online ? (state == NetState::Host ? "host" : "client") : "none");
		}
		if(!online) return;

		if(state == NetState::Host) GiveCars(net);
		for(Car& car : m_cars) car.mine = net.IsMine(car.body.entity.GetEntityID());
		if(const std::string grid = net.Value("grid"); grid != m_grid) {
			m_grid = grid;
			const char* at = grid.c_str();
			for(Car& car : m_cars) {
				car.peer = static_cast<uint32_t>(std::strtoul(at, nullptr, 10));
				car.isPlayer = car.peer != 0 && car.peer == net.Self();
				if(car.isPlayer) m_player = car.index;
				if(const char* comma = std::strchr(at, ',')) at = comma + 1; else at = "";
			}
			DemoLog(Scene(), "[racer] grid %s", grid.c_str());
		}
		int round = 0;
		double start = 0.0;
		if(std::sscanf(net.Value("round").c_str(), "%d %lf", &round, &start) == 2 && round != m_round) {
			m_round = round;
			m_startClock = start;
			// Joined in the middle of a race: take over the car where the AI left it.
			if(net.Time() < start + 1.0) ResetGrid();
			BeginCountdown();
			DemoLog(Scene(), "[racer] round %d", round);
		}
		while(const auto message = net.Receive("car", m_carCursor)) ReadCar(net, message->data, message->from, false);
		while(const auto message = net.Receive("take", m_takeCursor)) if(message->from == NetTo::Host && message->data.size() > sizeof(DriveState)) m_take = message->data;
		while(const auto message = net.Receive("drive", m_driveCursor)) ReadDrive(net, message->data, message->from);
		if(!m_take.empty() && ReadCar(net, m_take.substr(sizeof(DriveState)), NetTo::Host, true)) {
			DriveState state;
			std::memcpy(&state, m_take.data(), sizeof(state));
			m_take.clear();
			if(Sane(state)) Place(m_cars[state.index], state);
		}
		while(const auto message = net.Receive("#joined", m_joinCursor)) Banner("A DRIVER JOINED", 1.6f, Rgba(0.4f, 0.85f, 1.0f));
		while(const auto message = net.Receive("#left", m_leftCursor)) Banner("A DRIVER LEFT", 1.6f, Rgba(1.0f, 0.75f, 0.2f));
	}

	// Host: the first free car for everybody who has none.
	void GiveCars(const NetAPI& net) {
		const auto peers = net.Peers();
		const auto here = [&](uint32_t id) { return std::any_of(peers.begin(), peers.end(), [&](const auto& peer) { return peer.id == id; }); };
		for(Car& car : m_cars) if(car.peer && !here(car.peer)) car.peer = 0;
		for(const auto& peer : peers) {
			if(std::any_of(m_cars.begin(), m_cars.end(), [&](const Car& car) { return car.peer == peer.id; })) continue;
			for(Car& car : m_cars) {
				if(car.peer) continue;
				if(peer.id != net.Self()) {
					const DriveState state = StateOf(car, net.Time());
					net.Send("take", std::string(reinterpret_cast<const char*>(&state), sizeof(state)) + CarText(car), peer.id);
					if(!net.SetOwner(car.body.entity.GetEntityID(), peer.id)) break;
				}
				car.peer = peer.id;
				break;
			}
		}
		std::string grid;
		for(const Car& car : m_cars) grid += (grid.empty() ? "" : ",") + std::to_string(car.peer);
		net.SetValue("grid", grid);
	}

	std::string CarText(const Car& car) const {
		char text[256];
		std::snprintf(text, sizeof(text), "%d %d %d %d %d %d %.3f %.3f %.3f %.3f %.2f", m_round, car.index, car.lapsDone, car.nextCheckpoint,
			car.lapStarted ? 1 : 0, car.finished ? 1 : 0, car.finishClock, car.lapStartClock, car.bestLap, car.lastLap, car.progress);
		return text;
	}

	DriveState StateOf(const Car& car, double time) const {
		DriveState state;
		state.time = time;
		state.round = m_round;
		state.index = car.index;
		if(const physx::PxRigidDynamic* body = car.body.Dynamic()) {
			const physx::PxTransform pose = body->getGlobalPose();
			const physx::PxVec3 v = body->getLinearVelocity(), w = body->getAngularVelocity();
			const float values[] = { pose.p.x, pose.p.y, pose.p.z, pose.q.x, pose.q.y, pose.q.z, pose.q.w, v.x, v.y, v.z, w.x, w.y, w.z };
			std::memcpy(state.position, values, sizeof(state.position));
			std::memcpy(state.rotation, values + 3, sizeof(state.rotation));
			std::memcpy(state.velocity, values + 7, sizeof(state.velocity));
			std::memcpy(state.spin, values + 10, sizeof(state.spin));
		}
		state.throttle = car.input.throttle;
		state.brake = car.input.brake;
		state.steer = car.input.steer;
		state.handbrake = car.input.handbrake ? 1.0f : 0.0f;
		return state;
	}

	// Numbers from another PC are checked before they reach the physics.
	bool Sane(const DriveState& state) const {
		if(state.index < 0 || state.index >= static_cast<int>(m_cars.size()) || !std::isfinite(state.time)) return false;
		float speed = 0.0f, spin = 0.0f, turn = 0.0f, place = 0.0f;
		for(int i = 0; i < 3; ++i) { speed += state.velocity[i] * state.velocity[i]; spin += state.spin[i] * state.spin[i]; place = (std::max)(place, std::fabs(state.position[i])); }
		for(const float q : state.rotation) turn += q * q;
		const float pedals = state.throttle + state.brake + state.steer + state.handbrake;
		return std::isfinite(speed + spin + turn + pedals + place) && speed < 200.0f * 200.0f && spin < 40.0f * 40.0f && place < 1.0e4f && std::fabs(turn - 1.0f) < 0.05f;
	}

	void ReadDrive(const NetAPI& net, const std::string& data, uint32_t from) {
		DriveState state;
		if(data.size() != sizeof(state)) return;
		std::memcpy(&state, data.data(), sizeof(state));
		if(!Sane(state) || state.time > net.Time() + 0.5) return;
		Car& car = m_cars[state.index];
		if(car.mine || net.Owner(car.body.entity.GetEntityID()) != from || state.time <= car.heard.time) return;
		car.heard = state;
	}

	void Place(Car& car, const DriveState& state) {
		car.body.Teleport(Vector3(state.position[0], state.position[1], state.position[2]), { state.rotation[0], state.rotation[1], state.rotation[2], state.rotation[3] });
		car.body.SetVelocity(Vector3(state.velocity[0], state.velocity[1], state.velocity[2]), Vector3(state.spin[0], state.spin[1], state.spin[2]));
		car.hint = -1;
		car.farTime = 0.0f;
	}

	bool ReadCar(const NetAPI& net, const std::string& text, uint32_t from, bool take) {
		int round = 0, index = 0, lapsDone = 0, next = 0, started = 0, finished = 0;
		float finishClock = 0, lapStart = 0, best = 0, last = 0, progress = 0;
		if(std::sscanf(text.c_str(), "%d %d %d %d %d %d %f %f %f %f %f", &round, &index, &lapsDone, &next, &started, &finished,
			&finishClock, &lapStart, &best, &last, &progress) != 11) return true;
		if(round != m_round || index < 0 || index >= static_cast<int>(m_cars.size())) return false;
		Car& car = m_cars[index];
		if(take ? !car.mine : (car.mine || net.Owner(car.body.entity.GetEntityID()) != from)) return false;
		if(next < 0 || next >= checkpointCount || !std::isfinite(progress + finishClock + lapStart + best + last)) return true;
		car.lapsDone = lapsDone;
		car.nextCheckpoint = next;
		car.lapStarted = started != 0;
		car.finished = finished != 0;
		car.finishClock = finishClock;
		car.lapStartClock = lapStart;
		car.bestLap = best;
		car.lastLap = last;
		car.progress = progress;
		return true;
	}

	void TellNet(float dt) {
		if(!m_online) return;
		const NetAPI net = Net();
		m_tellTimer += dt;
		if(m_tellTimer >= 0.1f) {
			m_tellTimer = 0.0f;
			for(const Car& car : m_cars) if(car.mine) net.Send("car", CarText(car), NetTo::All, false);
		}
		m_driveTimer += dt;
		if(m_driveTimer >= 1.0f / 30.0f) {
			m_driveTimer = (std::min)(m_driveTimer - 1.0f / 30.0f, 1.0f / 30.0f);
			for(const Car& car : m_cars) if(car.mine) {
				const DriveState state = StateOf(car, net.Time());
				net.Send("drive", std::string_view(reinterpret_cast<const char*>(&state), sizeof(state)), NetTo::All, false);
			}
		}
		// Compared between the two PCs by Tools/Verify/Test-Multiplayer.ps1.
		if(autopilot && std::floor(net.Time()) != m_logged) {
			m_logged = std::floor(net.Time());
			std::string log;
			char text[96];
			const float late = static_cast<float>(net.Time() - m_logged);      // both sides report the same instant
			for(const Car& car : m_cars) if(const TransformComponent* t = car.body.T()) {
				const Vector3 p = t->position - car.body.Velocity() * late;
				std::snprintf(text, sizeof(text), " p%d(%.2f %.2f %.2f)=%d", car.index + 1, p.x, p.y, p.z, car.lapsDone);
				log += text;
			}
			DemoGames::DemoLog(Scene(), "[racer-net] t=%.2f%s snaps=%d", net.Time(), log.c_str(), m_snaps);
		}
	}

	// The title keys of the room. true: a key was used here.
	bool StepRoomScreen() {
		using namespace DemoGames;
		const NetAPI net = Net();
		if(!net || autopilot) return false;
		const NetState state = net.State();
		const bool offline = state == NetState::Offline;
		if(offline != m_searching) { m_searching = offline; net.Search(offline); }
		if(state == NetState::Joining) { if(Pressed("NightApex/Join")) net.Leave(); return true; }
		if(!offline) { if(Pressed("NightApex/Room")) { net.Leave(); return true; } return false; }
		if(m_typing) {
			for(int i = 0; i < 10; ++i) if(Pressed("Type/Digit" + std::to_string(i))) m_address += static_cast<char>('0' + i);
			if(Pressed("Type/Period")) m_address += '.';
			if(Pressed("Type/Colon")) m_address += ':';
			if(Pressed("Type/Backspace") && !m_address.empty()) m_address.pop_back();
			if(m_address.size() > 21) m_address.resize(21);
			if(Pressed("NightApex/Join")) m_typing = false;
			else if(Pressed("NightApex/Start")) { m_typing = false; if(!m_address.empty()) net.Join(m_address, "Driver"); }
			return true;
		}
		if(Pressed("NightApex/Room")) { net.Host("Driver", "NIGHT APEX"); return true; }
		if(Pressed("NightApex/Join")) { m_typing = true; return true; }
		const auto rooms = net.Rooms();
		for(size_t i = 0; i < rooms.size() && i < 3; ++i)
			if(Pressed("Type/Digit" + std::to_string(i + 1))) { net.Join(rooms[i].address, "Driver"); return true; }
		return false;
	}

	void DrawRoomScreen(DemoGames::DemoHud& hud, float y) const {
		using namespace DemoGames;
		const NetAPI net = Net();
		const float x = hud.W() * 0.5f;
		const D2D1::ColorF soft = Rgba(0.75f, 0.8f, 0.9f), cyan = Rgba(0.35f, 0.9f, 1.0f);
		hud.Panel(x - 290.0f, y - 8.0f, 580.0f, 2.0f, Rgba(1, 1, 1, 0.15f));
		if(m_online) {
			std::string drivers = "DRIVERS";
			for(const Car& car : m_cars) if(car.peer) drivers += car.isPlayer ? Format("   P%d (YOU)", car.index + 1) : Format("   P%d", car.index + 1);
			hud.TextCenter(drivers, x, y, 18.0f, cyan);
			const auto addresses = net.State() == NetState::Host ? net.Addresses() : std::vector<std::string>{};
			if(!addresses.empty()) hud.TextCenter("ADDRESS OF THIS ROOM   " + addresses.front(), x, y + 26.0f, 18.0f, Rgba(1, 1, 1));
			hud.TextCenter(Prompt("{NightApex/Room} leave the room"), x, y + 52.0f, 16.0f, soft);
			return;
		}
		if(net.State() == NetState::Joining) { hud.TextCenter("CONNECTING...", x, y + 14.0f, 20.0f, cyan); return; }
		if(m_typing) {
			hud.TextCenter("ADDRESS   " + m_address + (std::fmod(m_time, 1.0f) < 0.5f ? "_" : " "), x, y, 22.0f, Rgba(1, 1, 1));
			hud.TextCenter(Prompt("{NightApex/Start} connect      {NightApex/Join} cancel"), x, y + 34.0f, 16.0f, soft);
			return;
		}
		hud.TextCenter(Prompt("RACE WITH FRIENDS      {NightApex/Room} open a room      {NightApex/Join} join an address"), x, y, 16.0f, soft);
		const auto rooms = net.Rooms();
		const std::string problem = net.Problem();
		if(!problem.empty() && rooms.empty()) hud.TextCenter(problem, x, y + 24.0f, 16.0f, Rgba(1.0f, 0.5f, 0.4f));
		else for(size_t i = 0; i < rooms.size() && i < 3; ++i)
			hud.TextCenter(Format("%d   JOIN %s   %d/%d", static_cast<int>(i) + 1, rooms[i].address.c_str(), rooms[i].players, rooms[i].maxPlayers), x, y + 24.0f + 20.0f * i, 16.0f, cyan);
	}

	// A car somebody else drives: the same physics with their pedals, pulled towards their truth.
	void PredictCar(Car& car, float dt, bool holding) {
		using namespace DemoGames;
		if(NightApexCar* script = car.scriptRef.TryGet()) {
			script->pendingCheckpoints.clear();       // laps come from the owner
			if(script->pendingImpact > 600.0f) car.contactTime = 0.25f;
		}
		car.contactTime = (std::max)(0.0f, car.contactTime - dt);
		const DriveState& heard = car.heard;
		const double silence = Net().Time() - heard.time;
		const bool known = heard.time > 0.0 && silence < 1.0;
		car.input = {};
		if(known) {
			car.input.throttle = Clamp01(heard.throttle);
			car.input.brake = Clamp01(heard.brake);
			car.input.steer = Clamp(heard.steer, -1.0f, 1.0f);
			car.input.handbrake = heard.handbrake > 0.5f;
		} else {
			car.input.brake = 1.0f;                   // the line is quiet: roll to a stop
		}
		StepVehicle(car, dt, holding);
		ProcessEvents(car);
		physx::PxRigidDynamic* body = car.body.Dynamic();
		if(!body || !known) return;

		// where the owner has it now: the state moved forward by its age, along the turn it was in
		const float age = Clamp(static_cast<float>(silence), 0.0f, 0.3f);
		const physx::PxVec3 spin(heard.spin[0], heard.spin[1], heard.spin[2]), v0(heard.velocity[0], heard.velocity[1], heard.velocity[2]);
		const auto turned = [&](float seconds) {
			const float angle = spin.magnitude() * seconds;
			return angle > 1.0e-5f ? physx::PxQuat(angle, spin.getNormalized()) : physx::PxQuat(physx::PxIdentity);
		};
		const physx::PxVec3 wantPosition = physx::PxVec3(heard.position[0], heard.position[1], heard.position[2]) + turned(age * 0.5f).rotate(v0) * age;
		const physx::PxVec3 wantVelocity = turned(age).rotate(v0);
		const physx::PxQuat wantRotation = (turned(age) * physx::PxQuat(heard.rotation[0], heard.rotation[1], heard.rotation[2], heard.rotation[3])).getNormalized();
		const physx::PxTransform pose = body->getGlobalPose();
		const physx::PxVec3 off = wantPosition - pose.p;
		physx::PxQuat turn = (wantRotation * pose.q.getConjugate()).getNormalized();
		if(turn.w < 0.0f) turn = -turn;
		const float half = std::acos(Clamp(turn.w, -1.0f, 1.0f));
		const physx::PxVec3 axis(turn.x, turn.y, turn.z);
		const physx::PxVec3 twist = axis.magnitudeSquared() > 1.0e-8f ? axis.getNormalized() * (half * 2.0f) : physx::PxVec3(0.0f);

		// too far to pull smoothly (respawn, a lost connection that came back): put it there
		car.farTime = off.magnitude() > 2.5f || twist.magnitude() > 1.0f ? car.farTime + dt : 0.0f;
		if(off.magnitude() > 9.0f || car.farTime > 0.7f) {
			DriveState now = heard;
			const float place[] = { wantPosition.x, wantPosition.y, wantPosition.z, wantRotation.x, wantRotation.y, wantRotation.z, wantRotation.w };
			std::memcpy(now.position, place, sizeof(now.position));
			std::memcpy(now.rotation, place + 3, sizeof(now.rotation));
			Place(car, now);
			++m_snaps;
			return;
		}
		const float pull = (1.0f - std::exp(-9.0f * dt)) * (car.contactTime > 0.0f ? 0.1f : 1.0f);
		body->setLinearVelocity(body->getLinearVelocity() + (wantVelocity + off * 4.0f - body->getLinearVelocity()) * pull);
		body->setAngularVelocity(body->getAngularVelocity() + (spin + twist * 5.0f - body->getAngularVelocity()) * pull);
	}

	// ------------------------------------------------------------------ race step
	void HoldAllCars(float dt) {
		for(Car& car : m_cars) {
			if(!car.mine) { PredictCar(car, dt, true); continue; }
			car.input = {};
			car.input.brake = 1.0f;
			car.input.handbrake = true;
			if(car.isPlayer && !autopilot && Held("NightApex/Throttle")) car.input.throttle = 1.0f; // rev
			StepVehicle(car, dt, true);
		}
	}

	void StepRace(float dt) {
		using namespace DemoGames;
		m_raceTime = m_online ? static_cast<float>(Net().Time() - m_startClock) : m_raceTime + dt;
		const bool resultPhase = m_session.Is(DemoPhase::Result);

		for(Car& car : m_cars) {
			UpdateProgress(car);
			if(!car.mine) { PredictCar(car, dt, false); continue; }
			if(car.isPlayer && autopilot) {
				// The autopilot drives the player's car through the same actions as the keyboard / pad.
				DriveAutopilot(AiInput(car, car.finished || resultPhase ? 0.7f : 1.0f));
				car.input = PlayerInput();
			} else if(car.isPlayer && !resultPhase && !car.finished) {
				car.input = PlayerInput();
				if(Pressed("NightApex/Respawn")) Respawn(car, "manual");
			} else {
				car.input = AiInput(car, car.finished || (car.isPlayer && resultPhase) ? 0.7f : 1.0f);
			}
			StepVehicle(car, dt, false);
			ProcessEvents(car);
			CheckRecovery(car, dt);
		}

		// positions (finished cars by finish order, then by progress)
		std::vector<size_t> order(m_cars.size());
		for(size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
			const Car& ca = m_cars[a];
			const Car& cb = m_cars[b];
			if(ca.finished != cb.finished) return ca.finished;
			if(ca.finished) return m_online ? ca.finishClock < cb.finishClock : ca.finishPosition < cb.finishPosition;
			return ca.progress > cb.progress;
		});
		for(size_t rank = 0; rank < order.size(); ++rank) {
			if(m_online && m_cars[order[rank]].finished) m_cars[order[rank]].finishPosition = static_cast<int>(rank) + 1;
			if(order[rank] == m_player) m_playerPosition = static_cast<int>(rank) + 1;
		}

		UpdateGhost(dt);

		m_tickTimer += dt;
		if(m_tickTimer >= 5.0f) {
			m_tickTimer -= 5.0f;
			const Car& p = m_cars[m_player];
			DemoLog(Scene(), "[racer] tick t=%.1f speed=%.1f pos=%d lap=%d s=%.1f", m_raceTime, p.speed * 3.6f,
				m_playerPosition, p.lapsDone + 1, p.s);
		}
	}

	// Keys read 1.0 (the same as before the action maps); triggers and the stick are analog.
	DriveInput PlayerInput() const {
		DriveInput in;
		in.throttle = Value("NightApex/Throttle");
		in.brake = Value("NightApex/Brake");
		in.steer = Value("NightApex/Steer");
		in.handbrake = Held("NightApex/Handbrake");
		return in;
	}

	void DriveAutopilot(const DriveInput& in) {
		DriveValue("NightApex/Throttle", in.throttle);
		DriveValue("NightApex/Brake", in.brake);
		DriveValue("NightApex/Steer", in.steer);
		DriveButton("NightApex/Handbrake", in.handbrake, false);
	}

	DriveInput AiInput(Car& car, float pace) {
		using namespace DemoGames;
		DriveInput in;
		TransformComponent* t = car.body.T();
		if(!t || car.speedProfile.empty()) return in;

		// lane: keep the preferred line, move over when a car is close ahead on the same line
		float desiredLane = car.laneBase;
		for(const Car& other : m_cars) {
			if(&other == &car) continue;
			const float ahead = m_track.Delta(car.s, other.s);
			if(ahead > 2.0f && ahead < 16.0f && std::fabs(other.lateral - car.lateral) < 2.6f) {
				const float side = other.lateral > 0.0f ? -1.0f : 1.0f;
				desiredLane = Clamp(other.lateral + side * 3.6f, -trackWidth * 0.5f + 2.2f, trackWidth * 0.5f - 2.2f);
			}
		}
		car.lane = MoveTowards(car.lane, desiredLane, 2.5f / 60.0f);

		const float look = 7.0f + car.speed * 0.42f;
		const DemoGames::NightApex::TrackSample target = m_track.Sample(car.s + look);
		const Vector3 aim = target.position + target.right * car.lane;
		const Vector3 forward = Flat(t->front()).normalize();
		const Vector3 right = Vector3(forward.z, 0.0f, -forward.x);
		const Vector3 to = Flat(aim - t->position);
		const float angle = std::atan2(to.dot(right), to.dot(forward));
		const float maxSteer = MaxSteer(car.speed);
		in.steer = Clamp(angle * 1.6f / maxSteer, -1.0f, 1.0f);

		// target speed from the profile a little ahead (reaction margin)
		const size_t n = car.speedProfile.size();
		const size_t here = m_track.IndexAt(car.s + 4.0f + car.speed * 0.25f);
		float vTarget = car.speedProfile[here % n];
		vTarget = (std::min)(vTarget, car.speedProfile[(here + 2) % n] + 1.0f);
		vTarget *= pace;
		const float v = car.forwardSpeed;
		if(v < vTarget - 0.8f) {
			in.throttle = 1.0f;
		} else if(v > vTarget + 1.2f) {
			in.brake = Clamp((v - vTarget) / 5.0f, 0.25f, 1.0f);
		} else {
			in.throttle = 0.4f;
		}
		if(std::fabs(angle) > 1.2f && car.speed < 8.0f) in.throttle = 0.6f; // pointing the wrong way: creep around
		return in;
	}

	static float MaxSteer(float speed) {
		return DemoGames::Lerp(0.62f, 0.14f, DemoGames::Clamp01(speed / 55.0f));
	}

	// ------------------------------------------------------------------ vehicle physics
	void StepVehicle(Car& car, float dt, bool holding) {
		using namespace DemoGames;
		physx::PxRigidDynamic* body = car.body.Dynamic();
		if(!body || !m_physics) return;
		if(car.configured != body) {
			body->setMass(kMass);
			body->setMassSpaceInertiaTensor(physx::PxVec3(2100.0f, 2300.0f, 900.0f));
			body->setCMassLocalPose(physx::PxTransform(physx::PxVec3(0.0f, -0.32f, 0.0f)));
			body->setAngularDamping(0.55f);
			body->setLinearDamping(0.01f);
			body->setMaxAngularVelocity(8.0f);
			body->setSolverIterationCounts(8, 2);
			car.configured = body;
		}

		const physx::PxTransform pose = body->getGlobalPose();
		const physx::PxVec3 fwd = pose.q.rotate(physx::PxVec3(0, 0, 1));
		const physx::PxVec3 right = pose.q.rotate(physx::PxVec3(1, 0, 0));
		const physx::PxVec3 up = pose.q.rotate(physx::PxVec3(0, 1, 0));
		const physx::PxVec3 com = pose.transform(body->getCMassLocalPose().p);
		const physx::PxVec3 linear = body->getLinearVelocity();
		const physx::PxVec3 angular = body->getAngularVelocity();
		car.forwardSpeed = linear.dot(fwd);
		car.speed = physx::PxVec3(linear.x, 0.0f, linear.z).magnitude();
		const float lateralSpeed = linear.dot(right);
		car.slip = car.speed > 3.0f ? std::atan2(lateralSpeed, std::fabs(car.forwardSpeed)) : 0.0f;

		// steering (smoothed, speed-sensitive)
		const float steerRate = car.input.steer == 0.0f ? 5.5f : 3.6f;
		car.steerSmoothed = MoveTowards(car.steerSmoothed, car.input.steer, steerRate * dt);
		float steerAngle = car.steerSmoothed * MaxSteer(car.speed);
		// counter-steer assist while sliding: bias the front wheels toward the travel direction
		if(car.drifting) steerAngle += Clamp(car.slip * 0.35f, -0.25f, 0.25f);

		// drift state and boost meter
		const bool sliding = std::fabs(car.slip) > 0.2f && car.speed > 11.0f;
		if(sliding && !holding) {
			car.drifting = true;
			car.driftMeter = Clamp01(car.driftMeter + dt * 0.42f);
		} else if(car.drifting && std::fabs(car.slip) < 0.1f) {
			car.drifting = false;
			if(car.driftMeter > 0.3f && !holding) {
				car.boostTime = 0.6f + car.driftMeter * 1.6f;
				if(car.isPlayer) {
					m_audio.Play(m_boostSound, 0.6f);
					m_boostFx.Spawn(Vector3(pose.p.x, pose.p.y, pose.p.z) - Vector3(fwd.x, fwd.y, fwd.z) * 2.0f, 0.8f);
					Banner(Format("DRIFT BOOST  %d%%", static_cast<int>(car.driftMeter * 100.0f)), 1.2f, Rgba(0.4f, 0.85f, 1.0f));
					DemoLog(Scene(), "[racer] boost car=%d meter=%.2f t=%.2f", car.index, car.driftMeter, m_raceTime);
					m_shake = (std::max)(m_shake, 0.35f);
				}
			}
			car.driftMeter = 0.0f;
		}
		car.boostTime = (std::max)(0.0f, car.boostTime - dt);

		PhysicsQueryFilter filter;
		filter.StaticOnly().Ignore(car.body.entity);

		const float rayLength = kRestLength + kWheelRadius;
		car.groundedWheels = 0;
		float totalLoad = 0.0f;
		std::array<float, 4> loads{};
		std::array<physx::PxVec3, 4> contacts{};
		for(int w = 0; w < 4; ++w) {
			Wheel& wheel = car.wheels[w];
			const physx::PxVec3 mount = pose.transform(physx::PxVec3(wheel.mount.x, wheel.mount.y, wheel.mount.z));
			const PhysicsQueryHit hit = m_physics->Raycast(Vector3(mount.x, mount.y, mount.z), Vector3(-up.x, -up.y, -up.z),
				rayLength, filter);
			wheel.previousCompression = wheel.compression;
			wheel.spin = std::remainder(wheel.spin + car.forwardSpeed * dt / kWheelRadius, 6.2831853f);
			wheel.grounded = hit.hit;
			if(!hit.hit) {
				wheel.compression = 0.0f;
				wheel.hitDistance = rayLength;
				continue;
			}
			wheel.hitDistance = hit.distance;
			wheel.onRoad = (hit.collider.layerBits & 8u) != 0u;
			wheel.compression = Clamp(rayLength - hit.distance, 0.0f, kRestLength);
			const float compressionSpeed = (wheel.compression - wheel.previousCompression) / dt;
			float spring = kSpring * wheel.compression + kDamper * compressionSpeed;
			spring = (std::max)(0.0f, spring);
			physx::PxRigidBodyExt::addForceAtPos(*body, up * spring, mount, physx::PxForceMode::eFORCE, true);
			loads[w] = spring;
			totalLoad += spring;
			contacts[w] = physx::PxVec3(hit.point.x, hit.point.y, hit.point.z);
			++car.groundedWheels;
		}

		const float boost = car.boostTime > 0.0f ? 1.0f : 0.0f;
		const float topSpeed = kTopSpeed + boost * 7.0f;
		float driveForce = car.input.throttle * kEngineForce *
			Clamp01(1.0f - (car.forwardSpeed / topSpeed) * (car.forwardSpeed / topSpeed));
		driveForce += boost * 5200.0f;
		bool reversing = false;
		if(car.input.brake > 0.0f && car.forwardSpeed < 1.5f && car.input.throttle <= 0.0f && !holding) {
			driveForce = -car.input.brake * kEngineForce * 0.45f * Clamp01(1.0f + car.forwardSpeed / 12.0f);
			reversing = true;
		}

		for(int w = 0; w < 4; ++w) {
			Wheel& wheel = car.wheels[w];
			if(!wheel.grounded) continue;
			const float steer = wheel.front ? steerAngle : 0.0f;
			const physx::PxVec3 wheelForward = fwd * std::cos(steer) + right * std::sin(steer);
			const physx::PxVec3 wheelSide = right * std::cos(steer) - fwd * std::sin(steer);
			const physx::PxVec3 r = contacts[w] - com;
			const physx::PxVec3 velocity = linear + angular.cross(r);
			const float sideSpeed = velocity.dot(wheelSide);
			const float rollSpeed = velocity.dot(wheelForward);

			float grip = kGrip * (wheel.onRoad ? 1.0f : 0.72f);
			float stiffness = kCornering;
			if(!wheel.front) {
				if(car.input.handbrake && !holding) { grip *= 0.5f; stiffness *= 0.35f; }
				else if(car.drifting && car.input.throttle > 0.5f) { grip *= 0.82f; }
			}
			const float load = (std::max)(loads[w], 0.0f);
			float lateral = -sideSpeed * stiffness;
			float longitudinal = 0.0f;
			if(!wheel.front) longitudinal += driveForce * 0.5f;
			const float brake = holding ? 1.0f : (reversing ? 0.0f : car.input.brake);
			if(brake > 0.0f) {
				const float share = wheel.front ? 0.3f : 0.2f;
				longitudinal -= Clamp(rollSpeed * 3000.0f, -1.0f, 1.0f) * brake * kBrakeForce * share;
			}
			if(car.input.handbrake && !wheel.front && !holding) {
				longitudinal -= Clamp(rollSpeed * 2000.0f, -1.0f, 1.0f) * 1400.0f;
			}
			// rolling resistance
			longitudinal -= rollSpeed * 18.0f;
			// friction circle
			const float maxForce = grip * load + (holding ? 4000.0f : 0.0f);
			const float magnitude = std::sqrt(lateral * lateral + longitudinal * longitudinal);
			if(magnitude > maxForce && magnitude > 1e-3f) {
				const float scale = maxForce / magnitude;
				lateral *= scale;
				longitudinal *= scale;
			}
			physx::PxVec3 force = wheelSide * lateral + wheelForward * longitudinal;
			// apply near the centre of mass height so tyre forces do not roll the car over (arcade)
			const float lift = (com - contacts[w]).dot(up) * 0.8f;
			const physx::PxVec3 at = contacts[w] + up * lift;
			physx::PxRigidBodyExt::addForceAtPos(*body, force, at, physx::PxForceMode::eFORCE, true);
		}

		// aero: drag and downforce
		const float v2 = car.speed * car.speed;
		body->addForce(-linear * (car.speed * 0.42f), physx::PxForceMode::eFORCE, true);
		if(car.groundedWheels > 0) body->addForce(-up * (v2 * 1.1f), physx::PxForceMode::eFORCE, true);

		// drift yaw assist: keep the slide controllable (cap the slip angle) and let the steering rotate the car
		if(car.drifting && car.groundedWheels >= 2) {
			const float limit = 0.75f;
			if(std::fabs(car.slip) > limit) {
				const float excess = car.slip - (car.slip > 0.0f ? limit : -limit);
				body->addTorque(up * (excess * 9000.0f), physx::PxForceMode::eFORCE, true);
			}
			body->addTorque(up * (car.steerSmoothed * 2600.0f), physx::PxForceMode::eFORCE, true);
		}
		// airborne: gentle self-righting
		if(car.groundedWheels == 0) {
			const physx::PxVec3 axis = up.cross(physx::PxVec3(0, 1, 0));
			body->addTorque(axis * 9000.0f - angular * 600.0f, physx::PxForceMode::eFORCE, true);
		}
		(void)totalLoad;
	}

	// ------------------------------------------------------------------ laps and events
	void UpdateProgress(Car& car) {
		TransformComponent* t = car.body.T();
		if(!t) return;
		const float previous = car.s;
		car.s = m_track.Project(t->position, car.hint, &car.hint, &car.lateral);
		car.progress += m_track.Delta(previous, car.s);
	}

	void ProcessEvents(Car& car) {
		using namespace DemoGames;
		NightApexCar* script = car.scriptRef.TryGet();
		if(!script) return;
		for(int cp : script->pendingCheckpoints) OnCheckpoint(car, cp);
		script->pendingCheckpoints.clear();
		if(script->pendingImpact > 2200.0f) {
			if(car.isPlayer || DistanceToPlayer(car) < 30.0f) {
				const float volume = Clamp(script->pendingImpact / 16000.0f, 0.2f, 0.9f);
				m_audio.Play(m_crashSound, volume, 0.9f + 0.2f * static_cast<float>(car.index % 3) / 2.0f);
				m_sparks.Spawn(script->pendingImpactPoint + Vector3(0, 0.4f, 0), 0.5f);
				if(car.isPlayer) m_shake = (std::max)(m_shake, Clamp(script->pendingImpact / 12000.0f, 0.2f, 1.0f));
			}
		}
		script->pendingImpact = 0.0f;
	}

	float DistanceToPlayer(const Car& car) const {
		const TransformComponent* a = car.body.T();
		const TransformComponent* b = m_cars[m_player].body.T();
		return a && b ? (a->position - b->position).length() : 1e9f;
	}

	void OnCheckpoint(Car& car, int cp) {
		using namespace DemoGames;
		if(car.finished || (!m_session.Is(DemoPhase::Playing) && !m_session.Is(DemoPhase::Result))) return;
		if(cp != car.nextCheckpoint) return;
		if(cp == 0) {
			if(car.lapStarted) {
				const float lap = m_raceTime - car.lapStartClock;
				car.lastLap = lap;
				++car.lapsDone;
				const bool best = car.bestLap < 0.0f || lap < car.bestLap;
				if(best) car.bestLap = lap;
				if(car.isPlayer) OnPlayerLap(car, lap, best);
				else DemoLog(Scene(), "[racer] rival lap car=%d lap=%d time=%.2f", car.index, car.lapsDone, lap);
				if(car.lapsDone >= laps) {
					car.finished = true;
					car.finishClock = m_raceTime;
					car.finishPosition = static_cast<int>(std::count_if(m_cars.begin(), m_cars.end(), [](const Car& other) { return other.finished; }));
					if(car.isPlayer) OnPlayerFinish(car);
					else DemoLog(Scene(), "[racer] rival finish car=%d pos=%d total=%.2f", car.index, car.finishPosition, m_raceTime);
				}
			}
			car.lapStarted = true;
			car.lapStartClock = m_raceTime;
			if(car.isPlayer) {
				m_recording.clear();
				m_ghostLap = car.lapsDone;
				if(!m_ghost.empty() && !car.finished) {
					m_ghostActive = true;
					DemoLog(Scene(), "[racer] ghost playing lap=%d best=%.2f", car.lapsDone + 1, m_ghostBest);
				}
			}
		} else if(car.isPlayer) {
			m_audio.Play(m_checkpointSound, 0.45f);
			const float split = m_raceTime - car.lapStartClock;
			Banner(Format("CHECKPOINT %d/%d   %s", cp, checkpointCount - 1, FormatTime(split).c_str()), 1.1f,
				Rgba(0.95f, 0.95f, 1.0f));
			DemoLog(Scene(), "[racer] checkpoint car=%d cp=%d t=%.2f", car.index, cp, m_raceTime);
		}
		car.nextCheckpoint = (cp + 1) % checkpointCount;
	}

	void OnPlayerLap(Car& car, float lap, bool best) {
		using namespace DemoGames;
		m_audio.Play(m_lapSound, 0.7f);
		DemoLog(Scene(), "[racer] lap %d time=%.2f best=%.2f pos=%d", car.lapsDone, lap, car.bestLap, m_playerPosition);
		if(best && (m_ghostBest < 0.0f || lap < m_ghostBest) && !m_recording.empty()) {
			m_ghost = m_recording;
			m_ghostBest = lap;
			DemoLog(Scene(), "[racer] ghost armed best=%.2f frames=%d", lap, static_cast<int>(m_ghost.size()));
			Banner(Format("NEW BEST LAP  %s", FormatTime(lap).c_str()), 2.0f, Rgba(0.35f, 0.95f, 1.0f));
		} else {
			Banner(Format("LAP %d  %s", car.lapsDone, FormatTime(lap).c_str()), 1.6f, Rgba(1, 1, 1));
		}
		if(car.lapsDone == laps - 1) Banner("FINAL LAP", 1.6f, Rgba(1.0f, 0.75f, 0.2f));
	}

	void OnPlayerFinish(Car& car) {
		using namespace DemoGames;
		m_audio.Play(m_finishSound, 0.8f);
		if(TransformComponent* t = car.body.T()) {
			for(int k = 0; k < 3; ++k) {
				const DemoGames::NightApex::TrackSample s = m_track.Sample(car.s + 25.0f);
				m_fireworks.Spawn(s.position + s.right * (-8.0f + 8.0f * k) + Vector3(0, 6.0f + 2.0f * k, 0));
			}
			(void)t;
		}
		m_ghostActive = false;
		HideGhost();
		Banner(Format("FINISH  P%d", car.finishPosition), 3.0f, Rgba(1.0f, 0.85f, 0.25f));
		DemoLog(Scene(), "[racer] finish pos=%d total=%.2f best=%.2f", car.finishPosition, m_raceTime, car.bestLap);
	}

	void CheckRecovery(Car& car, float dt) {
		using namespace DemoGames;
		TransformComponent* t = car.body.T();
		if(!t) return;
		const Vector3 up = t->up();
		car.flipTime = up.y < 0.35f ? car.flipTime + dt : 0.0f;
		const bool racing = m_session.Is(DemoPhase::Playing) || m_session.Is(DemoPhase::Result);
		car.stuckTime = racing && car.speed < 1.2f && (car.input.throttle > 0.0f || !car.isPlayer || autopilot)
			? car.stuckTime + dt : 0.0f;
		const bool offTrack = std::fabs(car.lateral) > trackWidth * 0.5f + 6.0f || t->position.y < -5.0f;
		const Vector3 forward = Flat(t->front()).normalize();
		const DemoGames::NightApex::TrackSample here = m_track.Sample(car.s);
		car.wrongWayTime = forward.dot(here.tangent) < -0.3f && car.speed > 3.0f ? car.wrongWayTime + dt : 0.0f;
		if(car.flipTime > 1.5f) Respawn(car, "flipped");
		else if(car.stuckTime > 3.0f) Respawn(car, "stuck");
		else if(offTrack) Respawn(car, "off-track");
		else if(!car.isPlayer || autopilot) { if(car.wrongWayTime > 2.5f) Respawn(car, "wrong-way"); }
	}

	void Respawn(Car& car, const char* reason) {
		using namespace DemoGames;
		const DemoGames::NightApex::TrackSample s = m_track.Sample(car.s - 6.0f);
		const float lane = Clamp(car.lane, -3.0f, 3.0f);
		const Vector3 position = s.position + s.right * lane + Vector3(0, 0.9f, 0);
		car.body.Teleport(position, YawQuaternion(std::atan2(s.tangent.x, s.tangent.z)));
		car.stuckTime = car.flipTime = car.wrongWayTime = 0.0f;
		car.drifting = false;
		car.driftMeter = 0.0f;
		DemoLog(Scene(), "[racer] respawn car=%d reason=%s t=%.2f", car.index, reason, m_raceTime);
	}

	// ------------------------------------------------------------------ ghost
	void UpdateGhost(float dt) {
		(void)dt;
		Car& player = m_cars[m_player];
		TransformComponent* t = player.body.T();
		if(t && player.lapStarted && !player.finished && m_session.Is(DemoPhase::Playing)) {
			GhostFrame frame;
			frame.position = t->position;
			DirectX::XMStoreFloat4(&frame.rotation, t->rotationVector());
			if(m_recording.size() < 60 * 240) m_recording.push_back(frame);
		}
		if(!m_ghostActive || m_ghost.empty()) { HideGhost(); return; }
		const float lapClock = m_raceTime - player.lapStartClock;
		const size_t index = static_cast<size_t>(lapClock * 60.0f);
		if(index >= m_ghost.size()) { HideGhost(); return; }
		if(TransformComponent* ghost = m_ghostTransform.TryGet()) {
			ghost->position = m_ghost[index].position;
			ghost->SetRotation(m_ghost[index].rotation);
		}
	}

	void HideGhost() {
		if(TransformComponent* ghost = m_ghostTransform.TryGet()) ghost->position = Vector3(0.0f, -60.0f, 0.0f);
	}

	// ------------------------------------------------------------------ presentation
	void UpdateLightsAndVisuals() {
		using namespace DemoGames;
		if(!m_bound) return;
		for(Car& car : m_cars) {
			TransformComponent* t = car.body.T();
			if(!t) continue;
			DirectX::XMFLOAT4 q;
			DirectX::XMStoreFloat4(&q, t->rotationVector());
			const Vector3 forward = Rotate(q, Vector3(0, 0, 1));
			const Vector3 up = Rotate(q, Vector3(0, 1, 0));
			if(LightComponent* light = car.headlight.TryGet()) {
				const Vector3 p = t->position + forward * 2.4f + up * 0.15f;
				const Vector3 d = (forward * 0.985f - up * 0.17f).normalize();
				light->light.Position = DirectX::XMFLOAT4(p.x, p.y, p.z, 1.0f);
				light->light.Direction = DirectX::XMFLOAT4(d.x, d.y, d.z, 0.0f);
				light->dirty = true;
			}
			if(LightComponent* light = car.taillight.TryGet()) {
				const Vector3 p = t->position - forward * 2.5f + up * 0.25f;
				const bool braking = car.input.brake > 0.1f;
				light->light.Position = DirectX::XMFLOAT4(p.x, p.y, p.z, 1.0f);
				light->light.Param.x = braking ? 8.0f : 5.0f;
				light->dirty = true;
			}
			// wheels: suspension travel, steering and rolling
			for(Wheel& wheel : car.wheels) {
				TransformComponent* wt = wheel.visual.TryGet();
				if(!wt) continue;
				const float travel = wheel.grounded ? wheel.hitDistance - kWheelRadius : kRestLength;
				wt->position = Vector3(wheel.visualBase.x, wheel.mount.y - travel, wheel.visualBase.z);
				const float steer = wheel.front ? car.steerSmoothed * MaxSteer(car.speed) : 0.0f;
				wt->SetRotation(EulerQuaternion(wheel.spin, steer, 0.0f));
			}
		}
	}

	void UpdateCamera(float dt) {
		using namespace DemoGames;
		if(!m_bound) return;
		TransformComponent* camera = m_cameraTransform.TryGet();
		CameraComponent* lens = m_camera.TryGet();
		const Car& player = m_cars[m_player];
		TransformComponent* target = player.body.T();
		if(!camera || !lens || !target) return;

		DirectX::XMFLOAT4 q;
		DirectX::XMStoreFloat4(&q, target->rotationVector());
		Vector3 heading = Flat(Rotate(q, Vector3(0, 0, 1)));
		heading = heading.length() > 1e-3f ? heading.normalize() : Vector3(0, 0, 1);
		// blend the heading toward the velocity while sliding so drifts read on screen
		if(player.speed > 6.0f) {
			const Vector3 velocity = Flat(player.body.Velocity()).normalize();
			heading = (heading * 0.65f + velocity * 0.35f).normalize();
		}
		const float speedFrac = Clamp01(player.speed / 55.0f);
		const float distance = 6.2f + speedFrac * 2.2f;
		Vector3 chasePos = target->position - heading * distance + Vector3(0, 2.25f + speedFrac * 0.35f, 0);
		Vector3 chaseLook = target->position + heading * 5.0f + Vector3(0, 0.9f, 0);
		float chaseFov = 1.0f + speedFrac * 0.32f + (player.boostTime > 0.0f ? 0.1f : 0.0f);

		const float orbitAngle = m_time * 0.18f;
		const Vector3 center = player.gridPosition + Vector3(14.0f, 0.0f, 0.0f);
		Vector3 orbitPos = center + Vector3(std::cos(orbitAngle) * 14.0f, 4.6f, std::sin(orbitAngle) * 14.0f);
		Vector3 orbitLook = center + Vector3(0, 0.8f, 0);

		Vector3 wantPos = chasePos, wantLook = chaseLook;
		float wantFov = chaseFov;
		if(m_session.Is(DemoPhase::Title)) {
			wantPos = orbitPos; wantLook = orbitLook; wantFov = 0.9f;
		} else if(m_session.Is(DemoPhase::Countdown)) {
			m_cameraBlend = Clamp01(m_cameraBlend + dt / 2.2f);
			const float k = m_cameraBlend * m_cameraBlend * (3.0f - 2.0f * m_cameraBlend);
			wantPos = Vec3Lerp(orbitPos, chasePos, k);
			wantLook = Vec3Lerp(orbitLook, chaseLook, k);
			wantFov = Lerp(0.9f, chaseFov, k);
		} else if(m_session.Is(DemoPhase::Result)) {
			const float a = m_time * 0.3f;
			wantPos = target->position + Vector3(std::cos(a) * 9.0f, 3.2f, std::sin(a) * 9.0f);
			wantLook = target->position + Vector3(0, 0.6f, 0);
			wantFov = 0.95f;
		}

		if(!m_cameraInit) {
			m_camPos = wantPos; m_camLook = wantLook; m_camFov = wantFov;
			m_cameraInit = true;
		}
		const bool chasing = m_session.Is(DemoPhase::Playing);
		const float rate = chasing ? 9.0f : 3.0f;
		m_camPos = Vec3Lerp(wantPos, m_camPos, std::exp(-rate * dt));
		m_camLook = Vec3Lerp(wantLook, m_camLook, std::exp(-rate * 1.6f * dt));
		m_camFov = Smooth(m_camFov, wantFov, 3.0f, dt);

		// shake: impacts, boost and a faint road buzz at speed (deterministic, time based)
		const float buzz = chasing ? speedFrac * speedFrac * 0.025f : 0.0f;
		const float amount = m_shake * 0.22f + buzz + (player.boostTime > 0.0f ? 0.03f : 0.0f);
		const Vector3 jitter(std::sin(m_time * 47.0f) * amount, std::sin(m_time * 61.0f + 1.3f) * amount,
			std::sin(m_time * 53.0f + 2.1f) * amount * 0.5f);

		camera->position = m_camPos + jitter;
		lens->Target = m_camLook + jitter * 0.5f;
		lens->isLock = true;
		lens->FOV = m_camFov;
	}

	void UpdateAudio(float dt) {
		using namespace DemoGames;
		if(!m_bound) return;
		if(dt <= 0.0f) { // paused
			DemoAudio::SetLoop(m_engineLoop, 0.0f, 1.0f);
			DemoAudio::SetLoop(m_screechLoop, 0.0f, 1.0f);
			return;
		}
		const Car& p = m_cars[m_player];
		static constexpr float gearTop[] = {13.0f, 22.0f, 31.0f, 40.0f, 49.0f, 99.0f};
		float low = 0.0f;
		int gear = 0;
		while(gear < 5 && p.forwardSpeed > gearTop[gear]) { low = gearTop[gear]; ++gear; }
		const float high = gear < 5 ? gearTop[gear] : 62.0f;
		const float rpm = Clamp01((std::fabs(p.forwardSpeed) - low * 0.75f) / (high - low * 0.75f));
		m_gear = gear + 1;
		m_rpm = rpm;
		const bool racing = !m_session.Is(DemoPhase::Title);
		float pitch = 0.62f + rpm * 0.95f + p.input.throttle * 0.06f + (p.boostTime > 0.0f ? 0.08f : 0.0f);
		if(!m_session.Is(DemoPhase::Playing) && p.input.throttle > 0.0f) pitch = 1.35f; // revving on the grid
		DemoAudio::SetLoop(m_engineLoop, racing ? 0.3f + p.input.throttle * 0.22f : 0.12f, pitch);
		const float screech = p.groundedWheels >= 2 ? Clamp((std::fabs(p.slip) - 0.14f) * 1.8f, 0.0f, 0.55f) : 0.0f;
		DemoAudio::SetLoop(m_screechLoop, screech, 0.95f + std::fabs(p.slip) * 0.2f);
	}

	void Banner(std::string text, float seconds, D2D1::ColorF color) {
		m_banner = std::move(text);
		m_bannerTime = seconds;
		m_bannerColor = color;
	}

	static const char* Ordinal(int n) {
		switch(n) { case 1: return "st"; case 2: return "nd"; case 3: return "rd"; default: return "th"; }
	}

	void DrawHud() {
		using namespace DemoGames;
		DemoHud hud(Scene());
		if(!hud.ui.IsAvailable()) return;
		const float W = hud.W();
		const float H = hud.H();
		const Car& p = m_cars[m_player];
		const D2D1::ColorF accent = Rgba(1.0f, 0.22f, 0.32f);
		const D2D1::ColorF cyan = Rgba(0.35f, 0.9f, 1.0f);

		if(m_session.Is(DemoPhase::Title)) {
			const float w = 640.0f, h = 446.0f;
			hud.Card(w, h, accent, 0.25f);
			const float x = hud.CardX(w), y = hud.CardY(h);
			hud.TextCenter("NIGHT APEX", W * 0.5f, y + 34.0f, 64.0f, Rgba(1, 1, 1));
			hud.TextCenter("ARCADE NIGHT RACE", W * 0.5f, y + 110.0f, 20.0f, accent);
			hud.TextCenter(Format("%d LAPS  -  4 CARS  -  BEAT THE GHOST", laps), W * 0.5f, y + 146.0f, 18.0f, Rgba(0.8f, 0.85f, 0.95f));
			const std::pair<const char*, const char*> help[] = {
				{"{NightApex/Throttle}", "THROTTLE"}, {"{NightApex/Brake}", "BRAKE / REVERSE"}, {"{NightApex/Steer}", "STEER"},
				{"{NightApex/Handbrake}", "DRIFT (RELEASE FOR BOOST)"}, {"{NightApex/Respawn}", "RESET CAR"}};
			float ly = y + 182.0f;
			for(const auto& [control, action] : help) {
				hud.Text(Prompt(control), x + 150.0f, ly, 16.0f, Rgba(1.0f, 1.0f, 1.0f));
				hud.Text(action, x + 280.0f, ly, 16.0f, Rgba(0.75f, 0.8f, 0.9f));
				ly += 20.0f;
			}
			const float pulse = 0.55f + 0.45f * std::sin(m_time * 4.0f);
			DrawRoomScreen(hud, y + 304.0f);
			const bool waiting = m_online && Net().State() != NetState::Host;
			if(!m_typing) hud.TextCenter(waiting ? std::string("WAITING FOR THE HOST TO START") : Prompt("press {NightApex/Start} to start"), W * 0.5f, y + h - 44.0f, 22.0f, Rgba(1, 1, 1, pulse));
			return;
		}

		// ---- top left: lap and times
		hud.AccentPanel(20.0f, 20.0f, 300.0f, 128.0f, accent);
		const int lapShown = (std::min)(laps, p.lapsDone + 1);
		hud.Text("LAP", 36.0f, 28.0f, 16.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(Format("%d/%d", lapShown, laps), 36.0f, 44.0f, 40.0f);
		const float lapClock = p.lapStarted && !p.finished ? m_raceTime - p.lapStartClock : (p.finished ? p.lastLap : m_raceTime);
		hud.Text("TIME", 150.0f, 28.0f, 16.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(FormatTime(m_session.Is(DemoPhase::Countdown) ? 0.0f : lapClock), 150.0f, 46.0f, 28.0f);
		hud.Text("BEST", 36.0f, 98.0f, 14.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(p.bestLap > 0.0f ? FormatTime(p.bestLap) : std::string("-:--.--"), 36.0f, 114.0f, 20.0f, cyan);
		hud.Text("LAST", 150.0f, 98.0f, 14.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(p.lastLap > 0.0f ? FormatTime(p.lastLap) : std::string("-:--.--"), 150.0f, 114.0f, 20.0f);
		if(m_ghostActive) hud.Text("GHOST", 250.0f, 28.0f, 14.0f, cyan);

		// ---- top right: position
		hud.AccentPanel(W - 200.0f, 20.0f, 180.0f, 96.0f, accent);
		hud.Text("POS", W - 184.0f, 28.0f, 16.0f, Rgba(0.7f, 0.75f, 0.85f));
		const int position = p.finished ? p.finishPosition : m_playerPosition;
		hud.Text(Format("%d", position), W - 184.0f, 40.0f, 60.0f, position == 1 ? Rgba(1.0f, 0.85f, 0.25f) : Rgba(1, 1, 1));
		hud.Text(Format("%s / %d", Ordinal(position), static_cast<int>(m_cars.size())), W - 140.0f, 72.0f, 22.0f);

		// ---- bottom right: speedometer
		const float sx = W - 300.0f, sy = H - 150.0f;
		hud.AccentPanel(sx, sy, 280.0f, 130.0f, accent);
		const int kmh = static_cast<int>(std::lround(p.speed * 3.6f));
		hud.TextRight(Format("%d", kmh), sx + 200.0f, sy + 8.0f, 64.0f, p.boostTime > 0.0f ? cyan : Rgba(1, 1, 1));
		hud.Text("km/h", sx + 208.0f, sy + 44.0f, 18.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(Format("%d", m_gear), sx + 236.0f, sy + 10.0f, 30.0f, accent);
		// rev bar (segmented)
		const int segments = 16;
		for(int i = 0; i < segments; ++i) {
			const float f = static_cast<float>(i) / segments;
			const bool lit = f < m_rpm;
			const D2D1::ColorF c = f > 0.8f ? Rgba(1.0f, 0.2f, 0.25f, lit ? 1.0f : 0.15f)
				: Rgba(0.95f, 0.95f, 1.0f, lit ? 0.9f : 0.15f);
			hud.Panel(sx + 16.0f + i * 15.5f, sy + 86.0f, 12.0f, 8.0f, c);
		}
		hud.Text("DRIFT", sx + 16.0f, sy + 100.0f, 13.0f, Rgba(0.7f, 0.75f, 0.85f));
		const float meter = p.boostTime > 0.0f ? 1.0f : p.driftMeter;
		hud.Bar(sx + 66.0f, sy + 104.0f, 196.0f, 8.0f, meter, p.boostTime > 0.0f ? cyan : Rgba(0.3f, 0.7f, 1.0f, 0.9f));

		// ---- bottom left: minimap
		DrawMinimap(hud, 20.0f, H - 210.0f, 250.0f, 190.0f);

		// ---- banners and warnings
		if(m_bannerTime > 0.0f && !m_banner.empty()) {
			const float alpha = Clamp01(m_bannerTime * 2.5f);
			const float bw = DemoHud::TextWidth(m_banner, 30.0f) + 60.0f;
			hud.Panel((W - bw) * 0.5f, 128.0f, bw, 50.0f, Rgba(0.02f, 0.03f, 0.06f, 0.7f * alpha));
			hud.TextCenter(m_banner, W * 0.5f, 136.0f, 30.0f,
				Rgba(m_bannerColor.r, m_bannerColor.g, m_bannerColor.b, alpha));
		}
		if(p.wrongWayTime > 0.8f && m_session.Is(DemoPhase::Playing)) {
			const float pulse = 0.5f + 0.5f * std::sin(m_time * 10.0f);
			hud.TextCenter("WRONG WAY", W * 0.5f, H * 0.35f, 46.0f, Rgba(1.0f, 0.2f, 0.2f, pulse));
		}
		if(p.drifting && m_session.Is(DemoPhase::Playing)) {
			hud.TextCenter(Format("DRIFT  %d%%", static_cast<int>(p.driftMeter * 100.0f)), W * 0.5f, H - 120.0f, 26.0f, cyan);
		}

		if(m_session.Is(DemoPhase::Countdown)) {
			const int beat = (std::max)(1, m_session.lastBeat);
			const float fraction = m_session.phaseTime - std::floor(m_session.phaseTime);
			hud.Countdown(beat, fraction, Rgba(1.0f, 0.85f, 0.25f));
		} else if(m_session.Is(DemoPhase::Playing) && m_session.phaseTime < 0.8f) {
			hud.Countdown(0, m_session.phaseTime / 0.8f, Rgba(0.3f, 1.0f, 0.55f));
		}

		if(m_session.Is(DemoPhase::Result)) DrawResult(hud);
	}

	void DrawMinimap(DemoGames::DemoHud& hud, float x, float y, float w, float h) {
		using namespace DemoGames;
		hud.Panel(x, y, w, h, Rgba(0.02f, 0.03f, 0.06f, 0.65f));
		const float pad = 14.0f;
		const float spanX = (std::max)(1.0f, m_track.MaxX() - m_track.MinX());
		const float spanZ = (std::max)(1.0f, m_track.MaxZ() - m_track.MinZ());
		const float scale = (std::min)((w - pad * 2.0f) / spanX, (h - pad * 2.0f) / spanZ);
		const float ox = x + (w - spanX * scale) * 0.5f;
		const float oy = y + (h - spanZ * scale) * 0.5f;
		auto map = [&](const Vector3& p, float& mx, float& my) {
			mx = ox + (p.x - m_track.MinX()) * scale;
			my = oy + (m_track.MaxZ() - p.z) * scale;
		};
		for(size_t i = 0; i < m_track.Count(); i += 2) {
			float mx, my;
			map(m_track.Point(i), mx, my);
			hud.Dot(mx, my, 3.0f, Rgba(0.75f, 0.8f, 0.9f, 0.55f));
		}
		float sx, sy;
		map(m_track.Point(0), sx, sy);
		hud.Dot(sx, sy, 7.0f, Rgba(1, 1, 1, 0.9f));
		static const D2D1::ColorF colors[4] = {
			D2D1::ColorF(1.0f, 0.2f, 0.25f, 1.0f), D2D1::ColorF(0.1f, 0.85f, 1.0f, 1.0f),
			D2D1::ColorF(1.0f, 0.7f, 0.1f, 1.0f), D2D1::ColorF(0.75f, 0.35f, 1.0f, 1.0f)};
		for(size_t i = 0; i < m_cars.size(); ++i) {
			if(i == m_player) continue;
			const TransformComponent* t = m_cars[i].body.T();
			if(!t) continue;
			float mx, my;
			map(t->position, mx, my);
			hud.Dot(mx, my, 8.0f, colors[i % 4]);
		}
		if(m_ghostActive) {
			if(const TransformComponent* g = m_ghostTransform.TryGet()) {
				if(g->position.y > -10.0f) {
					float mx, my;
					map(g->position, mx, my);
					hud.Dot(mx, my, 7.0f, Rgba(0.4f, 1.0f, 1.0f, 0.6f));
				}
			}
		}
		if(const TransformComponent* t = m_cars[m_player].body.T()) {
			float mx, my;
			map(t->position, mx, my);
			hud.Dot(mx, my, 13.0f, Rgba(1, 1, 1));
			hud.Dot(mx, my, 9.0f, colors[0]);
		}
	}

	void DrawResult(DemoGames::DemoHud& hud) {
		using namespace DemoGames;
		const Car& p = m_cars[m_player];
		const float w = 560.0f, h = 340.0f;
		const D2D1::ColorF gold = Rgba(1.0f, 0.82f, 0.25f);
		hud.Card(w, h, gold, 0.35f);
		const float x = hud.CardX(w), y = hud.CardY(h);
		const float W = hud.W();
		hud.TextCenter("RACE RESULT", W * 0.5f, y + 22.0f, 26.0f, Rgba(0.75f, 0.8f, 0.9f));
		hud.TextCenter(Format("%d%s PLACE", p.finishPosition, Ordinal(p.finishPosition)), W * 0.5f, y + 58.0f, 56.0f,
			p.finishPosition == 1 ? gold : Rgba(1, 1, 1));
		hud.Text("TOTAL", x + 70.0f, y + 140.0f, 18.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(FormatTime(p.finishClock), x + 190.0f, y + 136.0f, 26.0f);
		hud.Text("BEST LAP", x + 70.0f, y + 176.0f, 18.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(FormatTime(p.bestLap), x + 190.0f, y + 172.0f, 26.0f, Rgba(0.35f, 0.9f, 1.0f));
		hud.Text("GHOST", x + 70.0f, y + 212.0f, 18.0f, Rgba(0.7f, 0.75f, 0.85f));
		hud.Text(m_ghostBest > 0.0f ? FormatTime(m_ghostBest) : std::string("-"), x + 190.0f, y + 208.0f, 26.0f);
		const float pulse = 0.55f + 0.45f * std::sin(m_time * 4.0f);
		const bool waiting = m_online && Net().State() != NetState::Host;
		hud.TextCenter(waiting ? "WAITING FOR THE HOST" : "PRESS R TO RACE AGAIN", W * 0.5f, y + h - 52.0f, 22.0f, Rgba(1, 1, 1, pulse));
		if(!m_online) return;
		// everybody's place, right of the own times
		std::vector<const Car*> order;
		for(const Car& car : m_cars) order.push_back(&car);
		std::stable_sort(order.begin(), order.end(), [](const Car* a, const Car* b) {
			if(a->finished != b->finished) return a->finished;
			return a->finished ? a->finishClock < b->finishClock : a->progress > b->progress;
		});
		for(size_t i = 0; i < order.size(); ++i) {
			const Car& car = *order[i];
			const std::string who = car.peer ? Format("P%d", car.index + 1) : std::string("AI");
			hud.Text(Format("%d  %s  %s", static_cast<int>(i) + 1, who.c_str(), car.finished ? FormatTime(car.finishClock).c_str() : "RACING"),
				x + 340.0f, y + 140.0f + 26.0f * i, 18.0f, car.isPlayer ? gold : Rgba(0.85f, 0.9f, 1.0f));
		}
	}

	// ------------------------------------------------------------------ tuning
	static constexpr float kMass = 1200.0f;
	static constexpr float kRestLength = 0.42f;
	static constexpr float kWheelRadius = 0.34f;
	static constexpr float kSpring = 26000.0f;
	static constexpr float kDamper = 3200.0f;
	static constexpr float kEngineForce = 11500.0f;
	static constexpr float kBrakeForce = 15000.0f;
	static constexpr float kTopSpeed = 58.0f;
	static constexpr float kGrip = 1.3f;
	static constexpr float kCornering = 7000.0f;

	// ------------------------------------------------------------------ state
	bool m_bound = false;
	DemoGames::NightApex::Track m_track;
	PhysicSystem* m_physics = nullptr;
	std::vector<Car> m_cars;
	size_t m_player = 0;
	int m_playerPosition = 1;
	DemoGames::DemoSession m_session;
	// room
	bool m_online = false;
	bool m_searching = false;
	bool m_typing = false;
	int m_round = 0;
	double m_startClock = 0.0;
	double m_logged = 0.0;
	float m_tellTimer = 0.0f, m_driveTimer = 0.0f;
	int m_snaps = 0;               // how often a predicted car had to be put back
	std::string m_grid, m_take, m_address;
	uint64_t m_driveCursor = 0, m_carCursor = 0, m_takeCursor = 0, m_joinCursor = 0, m_leftCursor = 0;
	float m_time = 0.0f;
	float m_raceTime = 0.0f;
	float m_tickTimer = 0.0f;

	std::vector<GhostFrame> m_recording;
	std::vector<GhostFrame> m_ghost;
	float m_ghostBest = -1.0f;
	int m_ghostLap = -1;
	bool m_ghostActive = false;
	ComponentRef<TransformComponent> m_ghostTransform;

	ComponentRef<TransformComponent> m_cameraTransform;
	ComponentRef<CameraComponent> m_camera;
	bool m_cameraInit = false;
	float m_cameraBlend = 0.0f;
	Vector3 m_camPos;
	Vector3 m_camLook;
	float m_camFov = 1.0f;
	float m_shake = 0.0f;

	DemoGames::DemoAudio m_audio;
	ComponentRef<AudioComponent> m_engineLoop;
	ComponentRef<AudioComponent> m_screechLoop;
	ComponentRef<AudioComponent> m_music;
	std::shared_ptr<AudioData> m_beepLow, m_beepHigh, m_checkpointSound, m_crashSound, m_boostSound;
	std::shared_ptr<AudioData> m_lapSound, m_finishSound;
	DemoGames::DemoEffectPool m_sparks, m_boostFx, m_fireworks;
	int m_gear = 1;
	float m_rpm = 0.0f;

	std::string m_banner;
	float m_bannerTime = 0.0f;
	D2D1::ColorF m_bannerColor = D2D1::ColorF(1, 1, 1, 1);
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<NightApexRace>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Night Apex race controller.";
	desc.Add({
		sc::Int("Laps").Min(1),
		sc::Bool("Autopilot"),
		sc::Float("TrackWidth").Units("m"),
		sc::Int("Checkpoints").Min(2),
		sc::Array("TrackPoints", sc::FloatArray({}, 2), "Track centerline points [x, z].").Conditional(),
	});
}
