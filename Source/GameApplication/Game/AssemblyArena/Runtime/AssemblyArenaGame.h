#pragma once

#include "Scene/Schema/ComponentSchema.h"

// Assembly Arena game component: owns the build editor (garage) and the arena
// world, and runs the per-step pipeline
//
//   input / autopilot -> locomotion -> weapons -> projectile + hazard queries
//   -> damage -> destroyed parts -> structural split -> mass / capabilities
//   -> physics representation (shapes, mass) -> visuals / HUD
//
// The vehicle data (Blueprint in the garage, Construct in the arena) is the
// source of truth; bodies and visuals are rebuilt from it.

#include "Engine/Scene/Component/CustomScriptComponent.h"
#include "Engine/Scene/Component/cameraComponent.h"

#include "Game/AssemblyArena/Core/BlueprintYaml.h"
#include "Game/AssemblyArena/Core/BuildEditor.h"
#include "Game/AssemblyArena/Core/PremadeBlueprints.h"
#include "Game/AssemblyArena/Runtime/ArenaAutopilot.h"
#include "Game/AssemblyArena/Runtime/ArenaCombat.h"
#include "Game/AssemblyArena/Runtime/ArenaCourse.h"
#include "Game/AssemblyArena/Runtime/ArenaHud.h"
#include "Game/AssemblyArena/Runtime/VehicleDynamics.h"
#include "Game/DemoGames/Common/DemoInputActions.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

class AssemblyArenaGame : public CustomScriptComponent {
	BEGIN_REFLECT(AssemblyArenaGame)
		REFLECT_FIELD(std::string, playerBlueprint, std::string("Asset/Blueprint/Scout.blueprint.yaml"))
		REFLECT_FIELD(std::string, dummyBlueprint, std::string("Asset/Blueprint/Bulwark.blueprint.yaml"))
		REFLECT_FIELD(std::string, customBlueprint, std::string("Asset/Blueprint/Custom.blueprint.yaml"))
		REFLECT_FIELD(Vector3, garagePosition, Vector3(0.0f, 0.0f, 0.0f))
		REFLECT_FIELD(Vector3, dummyPosition, Vector3(0.0f, 0.0f, 70.0f))
		REFLECT_FIELD(float, dummyYawDegrees, 180.0f)
		REFLECT_FIELD(bool, startInBuildMode, true)
		REFLECT_FIELD(float, debrisLifetime, 20.0f)

public:
	enum class Mode { Build, Play };
	using Construct = AssemblyArena::Construct;
	using ArenaConstruct = AssemblyArena::Runtime::ArenaConstruct;

	YAML::Node encode() override {
		YAML::Node node;
		ENCODE_FIELDS(node);
		if(m_autopilotNode) node["Autopilot"] = m_autopilotNode;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		DECODE_FIELDS(node);
		if(node["Autopilot"]){
			m_autopilotNode = YAML::Clone(node["Autopilot"]);
			m_ops = AssemblyArena::Runtime::ParseAutopilot(m_autopilotNode);
		}
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("Assembly Arena");
		INSPECTOR_FIELDS();
		ImGui::Separator();
		ImGui::Text("Mode: %s", m_mode == Mode::Build ? "Build" : "Play");
		ImGui::Text("Constructs: %zu", m_world.constructs.size());
		ImGui::Text("Autopilot ops: %zu (at %zu)", m_ops.size(), m_opIndex);
	}

	void OnStart() override {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		m_world = {};
		m_world.context = ctx;
		m_world.bodies.SetParkingOffset(0);
		m_world.bodies.Collect(ctx, "AA.Body.");
		m_world.visuals.cubes.SetParkingOffset(64);
		m_world.visuals.cubes.Collect(ctx, "AA.Cube.");
		m_world.visuals.balls.SetParkingOffset(448);
		m_world.visuals.balls.Collect(ctx, "AA.Ball.");
		m_world.muzzleEffects.SetParkingOffset(600);
		m_world.muzzleEffects.Collect(ctx, "AA.FxMuzzle.");
		m_world.hitEffects.SetParkingOffset(640);
		m_world.hitEffects.Collect(ctx, "AA.FxHit.");
		m_world.explosionEffects.SetParkingOffset(680);
		m_world.explosionEffects.Collect(ctx, "AA.FxBoom.");
		m_world.flashes.SetParkingOffset(720);
		m_world.flashes.Collect(ctx, "AA.Flash.");
		m_combat.Collect(ctx);
		m_course.Collect(ctx);
		EnsureActionMaps({"Arena", "ArenaBuild", "ArenaDrive"}, DemoGames::InputAssets::kAssemblyArena);

		for(int i = 0; i < 2; ++i){
			m_ghost[i] = R::FindEntityByName(ctx, "AA.Ghost." + std::to_string(i));
			m_ghostArrow[i] = R::FindEntityByName(ctx, "AA.GhostArrow." + std::to_string(i));
		}
		m_comMarker = R::FindEntityByName(ctx, "AA.ComMarker");
		m_camera = R::FindEntityByName(ctx, "AA.Camera");

		AssemblyArena::Blueprint playerDesign = LoadDesign(playerBlueprint, AssemblyArena::MakeScoutBlueprint());
		m_dummyDesign = LoadDesign(dummyBlueprint, AssemblyArena::MakeBulwarkBlueprint());
		m_editor.Reset(playerDesign);
		m_garageRevision = 0;

		ArenaConstruct* player = m_world.Spawn(playerDesign.name, R::ConstructRole::Player,
			Construct::FromBlueprint(playerDesign), GaragePose(), R::IdentityRotation());
		m_playerHandle = player ? player->handle : 0;
		m_garageRevision = m_editor.Revision();
		SpawnDummy();

		m_mode = startInBuildMode ? Mode::Build : Mode::Play;
		ApplyModeMaps();
		if(player) player->kinematic = m_mode == Mode::Build;
		SyncAllPhysics();
		SnapCamera();

		char line[256];
		std::snprintf(line, sizeof(line), "[arena] start player=%s parts=%zu dummy=%s parts=%zu bodies=%zu cubes=%zu balls=%zu",
			playerDesign.name.c_str(), playerDesign.parts.size(), m_dummyDesign.name.c_str(), m_dummyDesign.parts.size(),
			m_world.bodies.Capacity(), m_world.visuals.cubes.Capacity(), m_world.visuals.balls.Capacity());
		R::Log(ctx, line);
		if(player) LogMass("[build]", *player);
		R::Log(ctx, std::string("[arena] mode=") + (m_mode == Mode::Build ? "build" : "play"));
		if(!m_ops.empty()) R::Log(ctx, "[autopilot] start ops=" + std::to_string(m_ops.size()));
	}

	void OnFixedUpdate(float dt) override {
		namespace R = AssemblyArena::Runtime;
		if(dt <= 0.0f) return;
		SceneContext* ctx = m_ref.GetScene();
		m_fixedTime += dt;
		SyncGarageConstruct();
		SyncAllPhysics();

		// 1. Input (keyboard, or the verification autopilot).
		R::DriveInput input;
		bool fire = false;
		bool hasAim = false;
		Vector3 aim;
		if(!m_ops.empty()){
			StepAutopilot(dt, input, fire, aim, hasAim);
			// Driving is read back from the actions (only used while driving; the build ops act directly).
			if(m_mode == Mode::Play){
				DriveActions(input, fire);
				ReadDriveActions(input, fire);
			}
		}
		else if(m_mode == Mode::Play) ReadDriveActions(input, fire);

		// 2. Locomotion: player by input, the dummy parked, debris only drag.
		for(auto& construct : m_world.constructs){
			if(!construct || !construct->alive) continue;
			construct->cannonCooldown = (std::max)(0.0f, construct->cannonCooldown - dt);
			if(construct->handle == m_playerHandle){
				if(m_mode == Mode::Play) R::VehicleDynamics::Step(ctx, *construct, input, dt);
			} else {
				R::DriveInput idle;
				idle.brake = construct->parked;
				R::VehicleDynamics::Step(ctx, *construct, idle, dt);
			}
		}

		if(!m_ops.empty() && m_mode == Mode::Play) LogTelemetry(dt, input);

		// 3. Weapons.
		m_blockedCooldown = (std::max)(0.0f, m_blockedCooldown - dt);
		m_blockedFlash = (std::max)(0.0f, m_blockedFlash - dt);
		ArenaConstruct* player = Player();
		if(m_mode == Mode::Play && player && fire){
			const Vector3 aimPoint = hasAim ? aim : CameraAimPoint(*player);
			const auto result = m_combat.TryFire(m_world, *player, aimPoint);
			if(result == R::ArenaCombat::FireResult::NoWeapon){
				m_blockedFlash = 1.0f;
				if(m_blockedCooldown <= 0.0f){
					m_blockedCooldown = 1.0f;
					R::Log(ctx, "[arena] fire blocked construct=" + player->name + " reason=no weapon");
				}
			}
		}

		// 4. Queries: projectiles and hazards.
		m_combat.StepProjectiles(m_world, dt);
		if(m_mode == Mode::Play){
			m_course.StepHazards(m_world, m_combat, dt);
			if(player) m_course.StepRun(*player, dt);
		}

		// 5. Damage -> destruction -> split -> capabilities, all at the end of the step.
		m_combat.ResolveDamage(m_world);

		// 6. Physics representation follows the data.
		SyncAllPhysics();

		// Debris lifetime.
		for(auto& construct : m_world.constructs){
			if(!construct || !construct->alive) continue;
			construct->age += dt;
			const auto* transform = R::Get<TransformComponent>(ctx, construct->root);
			const bool fellOut = transform && transform->position.y < -30.0f;
			if(construct->role == R::ConstructRole::Debris && (construct->age > debrisLifetime || fellOut)){
				m_world.Despawn(*construct);
			}
		}
		m_world.Compact();
	}

	void OnUpdate(float dt) override {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		m_time += dt;
		m_messageAge += dt;
		if(m_ops.empty() && dt > 0.0f) HandleKeys();   // not while the pause menu holds the time
		SyncGarageConstruct();

		for(auto& construct : m_world.constructs){
			if(!construct || !construct->alive) continue;
			R::ConstructRenderBridge::SyncVisuals(ctx, *construct, m_world.visuals);
			R::ConstructRenderBridge::Update(ctx, *construct, dt, m_time);
		}
		UpdateGhost();
		m_combat.UpdateProjectileVisuals();
		m_combat.TickFeedback(dt);
		m_world.flashes.Update(ctx, dt);
		m_course.UpdateVisuals(m_time);
		UpdateCamera(dt);
	}

	void OnDraw() override {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		R::ArenaHud hud(ctx);
		if(!hud.Available()) return;
		const bool autopilot = !m_ops.empty();
		if(m_mode == Mode::Build){
			R::BuildHudState state;
			state.selected = m_selected;
			state.cursor = m_cursor;
			state.rotation = m_rotation;
			state.symmetry = m_symmetry;
			state.check = m_editor.CheckPlace({m_selected, m_cursor, m_rotation}, m_symmetry);
			state.parts = m_editor.GetBlueprint().parts.size();
			state.maxParts = m_editor.Bounds().maxParts;
			state.mass = AssemblyArena::ComputeMassProperties(m_editor.GetBlueprint().parts);
			state.caps = AssemblyArena::ComputeCapabilities(m_editor.GetBlueprint());
			state.undoDepth = m_editor.UndoDepth();
			state.redoDepth = m_editor.RedoDepth();
			state.blueprintName = m_editor.GetBlueprint().name;
			state.message = m_message;
			state.messageAge = m_messageAge;
			hud.DrawBuild(state, autopilot, Prompt("{ArenaBuild/CursorForward} {ArenaBuild/CursorLeft} {ArenaBuild/CursorBack} {ArenaBuild/CursorRight} {ArenaBuild/CursorUp} {ArenaBuild/CursorDown} move  "
				"{ArenaBuild/RotateLeft} {ArenaBuild/RotateRight} rotate  {ArenaBuild/SelectPart1}-{ArenaBuild/SelectPart7} part  {ArenaBuild/Place} place  {ArenaBuild/Remove} remove  "
				"{ArenaBuild/Symmetry} mirror  {ArenaBuild/Modifier}+{ArenaBuild/Undo} undo  {ArenaBuild/Modifier}+{ArenaBuild/Redo} redo  {ArenaBuild/Save} save  {ArenaBuild/Load} load  {Arena/ToggleMode} drive"));
			return;
		}
		R::DriveHudState state;
		if(ArenaConstruct* player = Player()){
			const Vector3 velocity = R::ConstructPhysicsBridge::LinearVelocity(ctx, *player);
			state.speed = Vector3(velocity.x, 0.0f, velocity.z).length();
			state.caps = player->caps;
			state.weaponReady = player->cannonCooldown <= 0.0f;
			state.playerName = player->name;
			for(size_t t = 0; t < AssemblyArena::kPartTypeCount; ++t){
				const auto type = static_cast<AssemblyArena::PartType>(t);
				const int designed = m_editor.GetBlueprint().CountType(type);
				if(designed == 0) continue;
				float health = 0.0f;
				for(const auto& part : player->data.Parts()){
					if(part.type == type) health += part.HealthFraction();
				}
				state.integrity.push_back({type, health / static_cast<float>(designed)});
			}
		}
		state.checkpoint = m_course.NextCheckpoint();
		state.checkpointCount = m_course.CheckpointCount();
		state.runTime = m_course.RunTime();
		state.finished = m_course.Finished();
		state.blockedFlash = m_blockedFlash;
		if(ArenaConstruct* dummy = m_world.FindByHandle(m_dummyHandle)){
			char text[96];
			std::snprintf(text, sizeof(text), "target %s  %zu / %zu parts", dummy->name.c_str(), dummy->data.PartCount(),
				m_dummyDesign.parts.size());
			state.dummyStatus = text;
		}
		hud.DrawDrive(state, m_combat, ViewProjection(), autopilot, Prompt("{ArenaDrive/Throttle} drive  {ArenaDrive/Steer} steer  {ArenaDrive/Boost} thrust  "
			"{ArenaDrive/Fire} fire  {ArenaDrive/Brake} brake  {Arena/CinematicCamera} camera  {Arena/ToggleMode} garage"));
	}

	void OnStop() override {
		for(auto& construct : m_world.constructs){
			if(construct && construct->alive) m_world.Despawn(*construct);
		}
		m_world.constructs.clear();
	}

private:
	// ------------------------------------------------------------------ setup

	AssemblyArena::Blueprint LoadDesign(const std::string& path, AssemblyArena::Blueprint fallback) {
		namespace R = AssemblyArena::Runtime;
		AssemblyArena::Blueprint design;
		std::string error;
		std::vector<std::string> warnings;
		if(!path.empty() && AssemblyArena::LoadBlueprintFile(path, design, &error, &warnings)){
			for(const std::string& warning : warnings) R::Log(m_ref.GetScene(), "[build] blueprint warning: " + warning);
			R::Log(m_ref.GetScene(), "[build] loaded path=" + path + " parts=" + std::to_string(design.parts.size()));
			return design;
		}
		R::Log(m_ref.GetScene(), "[build] using built-in " + fallback.name + " (" + error + ")");
		return fallback;
	}

	void SpawnDummy() {
		namespace R = AssemblyArena::Runtime;
		ArenaConstruct* dummy = m_world.Spawn(m_dummyDesign.name, R::ConstructRole::Dummy,
			Construct::FromBlueprint(m_dummyDesign), dummyPosition, R::YawRotation(dummyYawDegrees * 0.0174532925f));
		if(dummy) dummy->parked = true;
		m_dummyHandle = dummy ? dummy->handle : 0;
	}

	Vector3 GaragePose() const { return garagePosition + Vector3(0.0f, 0.02f, 0.0f); }

	ArenaConstruct* Player() { return m_world.FindByHandle(m_playerHandle); }

	static void ReplaceData(ArenaConstruct& construct, Construct data, std::string name) {
		construct.data = std::move(data);
		construct.name = std::move(name);
		construct.shapesDirty = true;
		construct.visualRevision = 0;
		construct.wheels.clear();
		construct.mass = AssemblyArena::ComputeMassProperties(construct.data.Parts());
		construct.caps = AssemblyArena::ComputeCapabilities(construct.data, construct.mass);
	}

	// The garage construct mirrors the blueprint being edited.
	void SyncGarageConstruct() {
		if(m_mode != Mode::Build || m_garageRevision == m_editor.Revision()) return;
		ArenaConstruct* player = Player();
		if(!player) return;
		ReplaceData(*player, Construct::FromBlueprint(m_editor.GetBlueprint()), m_editor.GetBlueprint().name);
		m_garageRevision = m_editor.Revision();
	}

	void SyncAllPhysics() {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		for(auto& construct : m_world.constructs){
			if(!construct || !construct->alive) continue;
			R::ConstructPhysicsBridge::SyncShapes(ctx, *construct);
			R::ConstructPhysicsBridge::SyncBody(ctx, *construct);
		}
	}

	// ------------------------------------------------------------------ modes

	void EnterPlay() {
		namespace R = AssemblyArena::Runtime;
		ArenaConstruct* player = Player();
		if(!player) return;
		ReplaceData(*player, Construct::FromBlueprint(m_editor.GetBlueprint()), m_editor.GetBlueprint().name);
		player->kinematic = false;
		R::ConstructPhysicsBridge::Teleport(m_ref.GetScene(), *player, GaragePose(), R::IdentityRotation());
		m_course.Reset();
		m_mode = Mode::Play;
		ApplyModeMaps();
		SyncAllPhysics();
		SnapCamera();
		R::Log(m_ref.GetScene(), "[arena] mode=play construct=" + player->name + " " + player->caps.Summary());
		SetMessage(player->caps.CanDrive() ? "test drive" : "this design cannot drive");
	}

	void EnterBuild() {
		namespace R = AssemblyArena::Runtime;
		ArenaConstruct* player = Player();
		if(!player) return;
		player->kinematic = true;
		R::ConstructPhysicsBridge::Teleport(m_ref.GetScene(), *player, GaragePose(), R::IdentityRotation());
		ReplaceData(*player, Construct::FromBlueprint(m_editor.GetBlueprint()), m_editor.GetBlueprint().name);
		m_garageRevision = m_editor.Revision();
		// A damaged target dummy is replaced by a fresh one.
		ArenaConstruct* dummy = m_world.FindByHandle(m_dummyHandle);
		bool damaged = !dummy || dummy->data.PartCount() != m_dummyDesign.parts.size();
		if(dummy && !damaged){
			for(const auto& part : dummy->data.Parts()) damaged = damaged || part.hp < part.Definition().maxHp;
		}
		if(damaged){
			if(dummy) m_world.Despawn(*dummy);
			SpawnDummy();
		}
		m_combat.Reset(m_world);
		m_mode = Mode::Build;
		ApplyModeMaps();
		SyncAllPhysics();
		SnapCamera();
		R::Log(m_ref.GetScene(), "[arena] mode=build");
		SetMessage("garage: vehicle repaired");
	}

	// ------------------------------------------------------------------ build actions

	void BuildPlace() {
		namespace R = AssemblyArena::Runtime;
		const AssemblyArena::PartPlacement placement{m_selected, m_cursor, m_rotation};
		const AssemblyArena::PlacementCheck check = m_editor.Place(placement, m_symmetry);
		const std::string part(AssemblyArena::GetPartDefinition(m_selected).id);
		char line[200];
		if(check.ok){
			std::snprintf(line, sizeof(line), "[build] place %s cell=(%d,%d,%d) rot=%d mirror=%d parts=%zu", part.c_str(),
				m_cursor.x, m_cursor.y, m_cursor.z, m_rotation, m_symmetry ? 1 : 0, m_editor.GetBlueprint().parts.size());
			SetMessage("placed " + part);
		} else {
			std::snprintf(line, sizeof(line), "[build] invalid place %s cell=(%d,%d,%d) reason=%s", part.c_str(),
				m_cursor.x, m_cursor.y, m_cursor.z, check.reason.c_str());
			SetMessage("cannot place: " + check.reason);
		}
		R::Log(m_ref.GetScene(), line);
		if(check.ok) LogEditorMass();
	}

	void BuildRemove() {
		namespace R = AssemblyArena::Runtime;
		const AssemblyArena::PlacementCheck check = m_editor.Remove(m_cursor, m_symmetry);
		char line[200];
		if(check.ok){
			std::snprintf(line, sizeof(line), "[build] remove cell=(%d,%d,%d) mirror=%d parts=%zu", m_cursor.x, m_cursor.y,
				m_cursor.z, m_symmetry ? 1 : 0, m_editor.GetBlueprint().parts.size());
			SetMessage("removed");
		} else {
			std::snprintf(line, sizeof(line), "[build] invalid remove cell=(%d,%d,%d) reason=%s", m_cursor.x, m_cursor.y,
				m_cursor.z, check.reason.c_str());
			SetMessage("cannot remove: " + check.reason);
		}
		R::Log(m_ref.GetScene(), line);
		if(check.ok) LogEditorMass();
	}

	void BuildUndo(bool redo) {
		namespace R = AssemblyArena::Runtime;
		const std::string label = redo ? m_editor.Redo() : m_editor.Undo();
		const char* verb = redo ? "redo" : "undo";
		if(label.empty()){
			R::Log(m_ref.GetScene(), std::string("[build] nothing to ") + verb);
			SetMessage(std::string("nothing to ") + verb);
			return;
		}
		R::Log(m_ref.GetScene(), std::string("[build] ") + verb + " " + label + " parts=" +
			std::to_string(m_editor.GetBlueprint().parts.size()));
		SetMessage(std::string(verb) + ": " + label);
		LogEditorMass();
	}

	void BuildSave(const std::string& path) {
		namespace R = AssemblyArena::Runtime;
		std::error_code ignored;
		const std::filesystem::path target(path);
		if(target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ignored);
		std::string error;
		if(!AssemblyArena::SaveBlueprintFile(path, m_editor.GetBlueprint(), &error)){
			R::Log(m_ref.GetScene(), "[build] save failed path=" + path + " " + error);
			SetMessage("save failed");
			return;
		}
		R::Log(m_ref.GetScene(), "[build] saved path=" + path + " parts=" +
			std::to_string(m_editor.GetBlueprint().parts.size()));
		// Read it straight back: the file must describe the same vehicle.
		AssemblyArena::Blueprint reloaded;
		const bool loaded = AssemblyArena::LoadBlueprintFile(path, reloaded, &error);
		bool same = loaded && reloaded.parts.size() == m_editor.GetBlueprint().parts.size();
		for(const auto& part : m_editor.GetBlueprint().parts){
			const int index = reloaded.FindIndex(part.cell);
			same = same && index >= 0 && reloaded.parts[static_cast<size_t>(index)].type == part.type &&
				reloaded.parts[static_cast<size_t>(index)].rotation == part.rotation;
		}
		R::Log(m_ref.GetScene(), same ? "[build] roundtrip ok" : "[build] roundtrip mismatch " + error);
		SetMessage("saved " + path);
	}

	void BuildLoad(const std::string& path) {
		namespace R = AssemblyArena::Runtime;
		AssemblyArena::Blueprint design;
		std::string error;
		std::vector<std::string> warnings;
		if(!AssemblyArena::LoadBlueprintFile(path, design, &error, &warnings)){
			R::Log(m_ref.GetScene(), "[build] load failed path=" + path + " " + error);
			SetMessage("load failed");
			return;
		}
		m_editor.Reset(design);
		R::Log(m_ref.GetScene(), "[build] loaded path=" + path + " parts=" + std::to_string(design.parts.size()) +
			" warnings=" + std::to_string(warnings.size()));
		SetMessage("loaded " + design.name);
		LogEditorMass();
	}

	void LogEditorMass() {
		namespace R = AssemblyArena::Runtime;
		const auto mass = AssemblyArena::ComputeMassProperties(m_editor.GetBlueprint().parts);
		const auto caps = AssemblyArena::ComputeCapabilities(m_editor.GetBlueprint());
		char line[200];
		std::snprintf(line, sizeof(line), "[build] mass=%.1f com=(%.2f,%.2f,%.2f) topSpeed=%.1f canDrive=%d canFire=%d",
			mass.mass, mass.centerOfMass.x, mass.centerOfMass.y, mass.centerOfMass.z, caps.topSpeed,
			caps.CanDrive() ? 1 : 0, caps.CanFire() ? 1 : 0);
		R::Log(m_ref.GetScene(), line);
	}

	void LogMass(const char* prefix, const ArenaConstruct& construct) {
		namespace R = AssemblyArena::Runtime;
		char line[200];
		std::snprintf(line, sizeof(line), "%s mass=%.1f com=(%.2f,%.2f,%.2f) topSpeed=%.1f", prefix, construct.mass.mass,
			construct.mass.centerOfMass.x, construct.mass.centerOfMass.y, construct.mass.centerOfMass.z,
			construct.caps.topSpeed);
		R::Log(m_ref.GetScene(), line);
	}

	void SetMessage(std::string message) {
		m_message = std::move(message);
		m_messageAge = 0.0f;
	}

	// ------------------------------------------------------------------ input actions
	// Maps (DemoInputActions.h / Asset/Input/AssemblyArena.inputactions): Arena is always on;
	// ArenaBuild and ArenaDrive follow the mode, so the same keys (W, Space) mean "move the
	// cursor / place" in the garage and "throttle / fire" on a test drive.

	// Help text: "{Map/Action}" becomes the key or button assigned now (Controls screen).
	std::string Prompt(std::string_view text) const {
		const input::InputActionSystem* actions = Actions();
		return actions ? actions->FillPrompts(text) : std::string(text);
	}

	void ApplyModeMaps() {
		if(input::InputActionSystem* actions = Actions()){
			actions->EnableMap("Arena", true);
			actions->EnableMap("ArenaBuild", m_mode == Mode::Build);
			actions->EnableMap("ArenaDrive", m_mode == Mode::Play);
		}
	}

	void HandleKeys() {
		if(WasPressed("Arena/ToggleMode")){
			if(m_mode == Mode::Build) EnterPlay();
			else EnterBuild();
			return;
		}
		if(m_mode == Mode::Play){
			if(WasPressed("Arena/CinematicCamera")) m_cinematicCamera = !m_cinematicCamera;
			return;
		}
		if(IsHeld("ArenaBuild/Modifier")){
			if(WasPressed("ArenaBuild/Undo")) BuildUndo(false);
			if(WasPressed("ArenaBuild/Redo")) BuildUndo(true);
			return;
		}
		const AssemblyArena::BuildBounds& bounds = m_editor.Bounds();
		auto move = [&](int dx, int dy, int dz){
			m_cursor.x = std::clamp(m_cursor.x + dx, bounds.min.x, bounds.max.x);
			m_cursor.y = std::clamp(m_cursor.y + dy, bounds.min.y, bounds.max.y);
			m_cursor.z = std::clamp(m_cursor.z + dz, bounds.min.z, bounds.max.z);
		};
		if(WasPressed("ArenaBuild/CursorForward")) move(0, 0, 1);
		if(WasPressed("ArenaBuild/CursorBack")) move(0, 0, -1);
		if(WasPressed("ArenaBuild/CursorLeft")) move(-1, 0, 0);
		if(WasPressed("ArenaBuild/CursorRight")) move(1, 0, 0);
		if(WasPressed("ArenaBuild/CursorUp")) move(0, 1, 0);
		if(WasPressed("ArenaBuild/CursorDown")) move(0, -1, 0);
		if(WasPressed("ArenaBuild/RotateLeft")) m_rotation = static_cast<uint8_t>((m_rotation + 3) % 4);
		if(WasPressed("ArenaBuild/RotateRight")) m_rotation = static_cast<uint8_t>((m_rotation + 1) % 4);
		for(int i = 0; i < static_cast<int>(AssemblyArena::kPartTypeCount); ++i){
			if(WasPressed("ArenaBuild/SelectPart" + std::to_string(i + 1))) m_selected = static_cast<AssemblyArena::PartType>(i);
		}
		if(WasPressed("ArenaBuild/Symmetry")){
			m_symmetry = !m_symmetry;
			SetMessage(m_symmetry ? "symmetry on" : "symmetry off");
		}
		if(WasPressed("ArenaBuild/Place")) BuildPlace();
		if(WasPressed("ArenaBuild/Remove")) BuildRemove();
		if(WasPressed("ArenaBuild/Save")) BuildSave(customBlueprint);
		if(WasPressed("ArenaBuild/Load")) BuildLoad(std::filesystem::exists(customBlueprint) ? customBlueprint : playerBlueprint);
		if(WasPressed("ArenaBuild/OrbitLeft")) m_orbitYaw -= 0.4f;
		if(WasPressed("ArenaBuild/OrbitRight")) m_orbitYaw += 0.4f;
	}

	// Keys read 1 / -1 (the same as before the action maps); the pad stick is analog.
	void ReadDriveActions(AssemblyArena::Runtime::DriveInput& input, bool& fire) const {
		input.throttle = ReadValue("ArenaDrive/Throttle");
		input.steer = ReadValue("ArenaDrive/Steer");
		input.boost = IsHeld("ArenaDrive/Boost");
		input.brake = IsHeld("ArenaDrive/Brake");
		fire = IsHeld("ArenaDrive/Fire");
	}

	// The verification autopilot's driving goes through the same actions as the player's.
	void DriveActions(const AssemblyArena::Runtime::DriveInput& input, bool fire) {
		input::InputActionSystem* actions = Actions();
		if(!actions) return;
		actions->Drive("ArenaDrive/Throttle", input::Value2{input.throttle, 0.0f}, false);
		actions->Drive("ArenaDrive/Steer", input::Value2{input.steer, 0.0f}, false);
		actions->Drive("ArenaDrive/Boost", input.boost, false);
		actions->Drive("ArenaDrive/Brake", input.brake, false);
		actions->Drive("ArenaDrive/Fire", fire, false);
	}

	// ------------------------------------------------------------------ autopilot

	// Once a second while the verification autopilot drives: where the player
	// is and what its wheels see, so a run that stalls can be read from the log.
	void LogTelemetry(float dt, const AssemblyArena::Runtime::DriveInput& input) {
		namespace R = AssemblyArena::Runtime;
		m_telemetryTimer -= dt;
		if(m_telemetryTimer > 0.0f) return;
		m_telemetryTimer = 1.0f;
		ArenaConstruct* player = Player();
		if(!player) return;
		SceneContext* ctx = m_ref.GetScene();
		const auto* transform = R::Get<TransformComponent>(ctx, player->root);
		if(!transform) return;
		int grounded = 0;
		for(const auto& [id, wheel] : player->wheels) grounded += wheel.grounded ? 1 : 0;
		const Vector3 velocity = R::ConstructPhysicsBridge::LinearVelocity(ctx, *player);
		char line[256];
		std::snprintf(line, sizeof(line),
			"[telemetry] t=%.1f op=%zu pos=(%.2f %.2f %.2f) vel=(%.2f %.2f %.2f) grounded=%d sim=%d throttle=%.2f steer=%.2f",
			m_fixedTime, m_opIndex, transform->position.x, transform->position.y, transform->position.z,
			velocity.x, velocity.y, velocity.z, grounded,
			R::ConstructPhysicsBridge::IsSimulated(ctx, *player) ? 1 : 0, input.throttle, input.steer);
		R::Log(ctx, line);
	}

	void StepAutopilot(float dt, AssemblyArena::Runtime::DriveInput& input, bool& fire, Vector3& aim, bool& hasAim) {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		if(m_opIndex >= m_ops.size()){
			// After the script: hold position.
			if(ArenaConstruct* player = Player()) input = R::AutopilotSteering::Brake(ForwardSpeed(*player));
			return;
		}
		const R::AutopilotOp& op = m_ops[m_opIndex];
		m_opTime += dt;
		bool next = true;
		ArenaConstruct* player = Player();

		if(op.op == "select"){
			AssemblyArena::PartType type;
			if(AssemblyArena::TryParsePartType(op.text, type)) m_selected = type;
		} else if(op.op == "cursor"){
			m_cursor = {static_cast<int>(op.x), static_cast<int>(op.y), static_cast<int>(op.z)};
		} else if(op.op == "rotate"){
			m_rotation = static_cast<uint8_t>(op.rotation & 3);
		} else if(op.op == "symmetry"){
			m_symmetry = op.flag;
		} else if(op.op == "place"){
			BuildPlace();
		} else if(op.op == "remove"){
			BuildRemove();
		} else if(op.op == "undo"){
			BuildUndo(false);
		} else if(op.op == "redo"){
			BuildUndo(true);
		} else if(op.op == "save"){
			BuildSave(op.text.empty() ? customBlueprint : op.text);
		} else if(op.op == "load"){
			BuildLoad(op.text.empty() ? customBlueprint : op.text);
		} else if(op.op == "wait"){
			next = m_opTime >= op.seconds;
			if(m_mode == Mode::Play && player) input = R::AutopilotSteering::Brake(ForwardSpeed(*player));
		} else if(op.op == "play"){
			if(m_mode != Mode::Play) EnterPlay();
		} else if(op.op == "build"){
			if(m_mode != Mode::Build) EnterBuild();
		} else if(op.op == "camera"){
			m_fixedCamera = true;
			m_fixedEye = Vector3(op.x, op.y, op.z);
			m_fixedTarget = Vector3(op.tx, op.ty, op.tz);
		} else if(op.op == "chase"){
			m_fixedCamera = false;
		} else if(op.op == "drive" || op.op == "stop"){
			next = StepDriveOp(op, input);
		} else if(op.op == "attack"){
			next = StepAttackOp(op, input, fire, aim, hasAim);
		} else if(op.op == "fire"){
			if(player){
				input = R::AutopilotSteering::Brake(ForwardSpeed(*player));
				const auto* transform = R::Get<TransformComponent>(ctx, player->root);
				if(transform){
					aim = transform->position + transform->front() * 30.0f + Vector3(0.0f, 1.0f, 0.0f);
					hasAim = true;
				}
			}
			fire = true;
			next = m_opTime >= op.seconds;
		} else if(op.op == "done"){
			char line[200];
			std::snprintf(line, sizeof(line), "[autopilot] done t=%.2f shots=%d hits=%d parts=%zu finished=%d",
				m_fixedTime, m_combat.ShotsFired(), m_combat.Hits(), player ? player->data.PartCount() : size_t{0},
				m_course.Finished() ? 1 : 0);
			R::Log(ctx, line);
		} else {
			R::Log(ctx, "[autopilot] unknown op " + op.op);
		}

		if(next){
			++m_opIndex;
			m_opTime = 0.0f;
		}
	}

	bool StepDriveOp(const AssemblyArena::Runtime::AutopilotOp& op, AssemblyArena::Runtime::DriveInput& input) {
		namespace R = AssemblyArena::Runtime;
		ArenaConstruct* player = Player();
		if(m_mode != Mode::Play || !player) return true;
		const auto* transform = R::Get<TransformComponent>(m_ref.GetScene(), player->root);
		if(!transform) return true;
		const Vector3 target(op.x, transform->position.y, op.z);
		const Vector3 flat(target.x - transform->position.x, 0.0f, target.z - transform->position.z);
		const float distance = flat.length();
		const float forwardSpeed = ForwardSpeed(*player);
		const bool stop = op.op == "stop";
		const float timeout = op.seconds > 0.0f ? op.seconds : 30.0f;
		if(m_opTime > timeout){
			R::Log(m_ref.GetScene(), "[autopilot] timeout op=" + op.op);
			return true;
		}
		if(stop){
			if(distance < 1.2f || (distance < 3.0f && flat.dot(transform->front()) < 0.0f)){
				input = R::AutopilotSteering::Brake(forwardSpeed);
				return std::fabs(forwardSpeed) < 0.25f;
			}
			const float approach = (std::min)(op.speed, 1.2f + distance * 0.55f);
			input = R::AutopilotSteering::Toward(transform->position, transform->front(), forwardSpeed, target, approach);
			return false;
		}
		input = R::AutopilotSteering::Toward(transform->position, transform->front(), forwardSpeed, target, op.speed);
		input.boost = op.flag;
		return distance < 2.0f;
	}

	bool StepAttackOp(const AssemblyArena::Runtime::AutopilotOp& op, AssemblyArena::Runtime::DriveInput& input,
		bool& fire, Vector3& aim, bool& hasAim) {
		namespace R = AssemblyArena::Runtime;
		ArenaConstruct* player = Player();
		if(!player) return true;
		input = R::AutopilotSteering::Brake(ForwardSpeed(*player));
		ArenaConstruct* target = m_world.FindByName(op.text);
		const float timeout = op.seconds > 0.0f ? op.seconds : 10.0f;
		if(!target || m_opTime > timeout){
			R::Log(m_ref.GetScene(), std::string("[autopilot] attack ") + (target ? "timeout" : "no target"));
			return true;
		}
		if(m_combat.SplitCount(target->handle) > 0){
			R::Log(m_ref.GetScene(), "[autopilot] attack complete target=" + op.text);
			return true;
		}
		// Aim at the first listed cell that still has a part.
		for(const AssemblyArena::Int3& cell : op.cells){
			const int index = target->data.IndexAt(cell);
			if(index < 0) continue;
			aim = R::PartWorldPosition(m_ref.GetScene(), *target, target->data.Parts()[static_cast<size_t>(index)]);
			hasAim = true;
			fire = true;
			break;
		}
		return false;
	}

	float ForwardSpeed(const ArenaConstruct& construct) const {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		const auto* transform = R::Get<TransformComponent>(ctx, construct.root);
		if(!transform) return 0.0f;
		return R::ConstructPhysicsBridge::LinearVelocity(ctx, construct).dot(transform->front());
	}

	// ------------------------------------------------------------------ camera, ghost

	Vector3 CameraAimPoint(const ArenaConstruct& shooter) const {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		const auto* camera = R::Get<TransformComponent>(ctx, m_camera);
		const CameraComponent* lens = R::Get<CameraComponent>(ctx, m_camera);
		if(!camera || !lens) return Vector3();
		const Vector3 direction = (lens->Target - camera->position).normalize();
		if(PhysicSystem* physics = R::GetPhysics(ctx)){
			PhysicsQueryFilter filter;
			filter.Triggers(PhysicsTriggerQuery::Include).Ignore(EntityRef(shooter.root, ctx));
			const PhysicsQueryHit hit = physics->Raycast(camera->position, direction, 150.0f, filter);
			if(hit.hit && hit.distance > 4.0f) return hit.point;
		}
		return camera->position + direction * 150.0f;
	}

	void CameraGoal(Vector3& eye, Vector3& target) {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		if(m_fixedCamera){
			eye = m_fixedEye;
			target = m_fixedTarget;
			return;
		}
		if(m_mode == Mode::Build){
			target = GaragePose() + Vector3(0.0f, 0.7f, 0.0f);
			const float distance = 8.2f;
			eye = target + Vector3(std::sin(m_orbitYaw) * distance, 3.6f, std::cos(m_orbitYaw) * distance);
			return;
		}
		ArenaConstruct* player = Player();
		const auto* transform = player ? R::Get<TransformComponent>(ctx, player->root) : nullptr;
		if(!transform){
			eye = Vector3(0.0f, 6.0f, -10.0f);
			target = Vector3();
			return;
		}
		Vector3 forward = transform->front();
		forward.y = 0.0f;
		forward = forward.length() > 0.01f ? forward.normalize() : Vector3(0.0f, 0.0f, 1.0f);
		const Vector3 base = transform->position;
		if(m_cinematicCamera){
			const Vector3 side = Vec3Cross(Vector3(0.0f, 1.0f, 0.0f), forward).normalize();
			eye = base + side * 7.0f + forward * 3.0f + Vector3(0.0f, 2.2f, 0.0f);
			target = base + Vector3(0.0f, 0.8f, 0.0f);
			return;
		}
		eye = base - forward * 8.0f + Vector3(0.0f, 3.4f, 0.0f);
		target = base + forward * 7.0f + Vector3(0.0f, 1.0f, 0.0f);
	}

	void SnapCamera() {
		Vector3 eye;
		Vector3 target;
		CameraGoal(eye, target);
		m_cameraEye = eye;
		m_cameraTarget = target;
		ApplyCamera();
	}

	void UpdateCamera(float dt) {
		namespace R = AssemblyArena::Runtime;
		Vector3 eye;
		Vector3 target;
		CameraGoal(eye, target);
		const float blend = m_fixedCamera ? 1.0f : R::ExpBlend(m_mode == Mode::Build ? 8.0f : 5.0f, dt);
		m_cameraEye = m_cameraEye + (eye - m_cameraEye) * blend;
		m_cameraTarget = m_cameraTarget + (target - m_cameraTarget) * R::ExpBlend(9.0f, dt);
		if(m_fixedCamera) m_cameraTarget = target;
		ApplyCamera();
	}

	void ApplyCamera() {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		auto* transform = R::Get<TransformComponent>(ctx, m_camera);
		auto* camera = R::Get<CameraComponent>(ctx, m_camera);
		if(!transform || !camera) return;
		transform->position = m_cameraEye;
		camera->isLock = true;
		camera->Target = m_cameraTarget;
		const Vector3 direction = m_cameraTarget - m_cameraEye;
		if(direction.length() > 0.001f) transform->SetRotation(R::LookRotation(direction));
	}

	DirectX::XMMATRIX ViewProjection() const {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		const CameraComponent* camera = R::Get<CameraComponent>(ctx, m_camera);
		const float width = ctx && ctx->manager ? ctx->manager->PlayerScreenSize.x : 1280.0f;
		const float height = ctx && ctx->manager ? ctx->manager->PlayerScreenSize.y : 720.0f;
		const float aspect = height > 1.0f ? width / height : 16.0f / 9.0f;
		const float fov = camera ? camera->FOV : 1.0f;
		const DirectX::XMMATRIX view = DirectX::XMMatrixLookAtLH(m_cameraEye.ToXMVECTOR(), m_cameraTarget.ToXMVECTOR(),
			DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
		return view * DirectX::XMMatrixPerspectiveFovLH(fov, aspect, camera ? camera->NearClip : 0.1f,
			camera ? camera->FarClip : 1000.0f);
	}

	// Ghost preview of the next placement (and its mirror) with validity colour.
	void UpdateGhost() {
		namespace R = AssemblyArena::Runtime;
		SceneContext* ctx = m_ref.GetScene();
		const bool visible = m_mode == Mode::Build;
		const AssemblyArena::PartPlacement placement{m_selected, m_cursor, m_rotation};
		const std::vector<AssemblyArena::PartPlacement> planned = m_editor.PlannedPlacements(placement, m_symmetry);
		const AssemblyArena::PlacementCheck check = m_editor.CheckPlace(placement, m_symmetry);
		const float pulse = 0.75f + 0.25f * std::sin(m_time * 6.0f);
		const R::Rgb color = check.ok ? R::Rgb{0.2f, 1.0f, 0.45f} : R::Rgb{1.0f, 0.18f, 0.15f};
		for(int i = 0; i < 2; ++i){
			auto* ghost = R::Get<TransformComponent>(ctx, m_ghost[i]);
			auto* arrow = R::Get<TransformComponent>(ctx, m_ghostArrow[i]);
			const bool show = visible && static_cast<size_t>(i) < planned.size();
			if(!show){
				if(ghost) ghost->position = R::ParkingPosition(700 + static_cast<size_t>(i));
				if(arrow) arrow->position = R::ParkingPosition(702 + static_cast<size_t>(i));
				continue;
			}
			const auto& cell = planned[static_cast<size_t>(i)];
			const Vector3 center = GaragePose() + R::ToVector(AssemblyArena::CellCenter(cell.cell));
			const Vector3 facing = R::ToVector(AssemblyArena::FacingVector(cell.rotation));
			R::SetPose(ghost, center, R::IdentityRotation(), Vector3(0.53f, 0.53f, 0.53f));
			R::SetPose(arrow, center + facing * 0.34f, R::YawRotation(AssemblyArena::RotationYaw(cell.rotation)),
				Vector3(0.14f, 0.14f, 0.2f));
			R::SetMaterial(R::Get<MaterialComponent>(ctx, m_ghost[i]), R::Rgb{color.r * 0.2f, color.g * 0.2f, color.b * 0.2f},
				0.0f, 0.5f, color, 1.4f * pulse);
			R::SetMaterial(R::Get<MaterialComponent>(ctx, m_ghostArrow[i]), color, 0.0f, 0.5f, color, 3.0f);
		}
		auto* marker = R::Get<TransformComponent>(ctx, m_comMarker);
		if(marker){
			if(visible && !m_editor.GetBlueprint().parts.empty()){
				const auto mass = AssemblyArena::ComputeMassProperties(m_editor.GetBlueprint().parts);
				const float size = 0.11f / AssemblyArena::Runtime::ConstructRenderBridge::kBallModelRadius;
				R::SetPose(marker, GaragePose() + R::ToVector(mass.centerOfMass) + Vector3(0.0f, 0.0f, 0.0f),
					R::IdentityRotation(), Vector3(size, size, size));
			} else {
				marker->position = R::ParkingPosition(705);
			}
		}
	}

	// ------------------------------------------------------------------ state

	AssemblyArena::Runtime::ArenaWorld m_world;
	AssemblyArena::Runtime::ArenaCombat m_combat;
	AssemblyArena::Runtime::ArenaCourse m_course;
	AssemblyArena::BuildEditor m_editor;
	AssemblyArena::Blueprint m_dummyDesign;
	uint32_t m_garageRevision = 0;
	uint32_t m_playerHandle = 0;
	uint32_t m_dummyHandle = 0;
	Mode m_mode = Mode::Build;

	AssemblyArena::PartType m_selected = AssemblyArena::PartType::Frame;
	AssemblyArena::Int3 m_cursor{0, 2, 0};
	uint8_t m_rotation = 0;
	bool m_symmetry = true;
	std::string m_message;
	float m_messageAge = 99.0f;

	Entity m_ghost[2]{};
	Entity m_ghostArrow[2]{};
	Entity m_comMarker{};
	Entity m_camera{};
	Vector3 m_cameraEye;
	Vector3 m_cameraTarget;
	float m_orbitYaw = 0.72f;
	bool m_cinematicCamera = false;
	bool m_fixedCamera = false;
	Vector3 m_fixedEye;
	Vector3 m_fixedTarget;

	YAML::Node m_autopilotNode;
	std::vector<AssemblyArena::Runtime::AutopilotOp> m_ops;
	size_t m_opIndex = 0;
	float m_telemetryTimer = 0.0f;
	float m_opTime = 0.0f;

	float m_time = 0.0f;
	float m_fixedTime = 0.0f;
	float m_blockedCooldown = 0.0f;
	float m_blockedFlash = 0.0f;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<AssemblyArenaGame>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Assembly Arena game controller (garage / arena flow).";
	desc.Add(sc::Any("Autopilot", "Verification autopilot script (ArenaAutopilot ops).").Conditional());
	desc.Annotate("playerBlueprint", "Blueprint (.blueprint.yaml) of the player machine.").AsAsset("blueprint");
	desc.Annotate("dummyBlueprint", "Blueprint (.blueprint.yaml) of the training dummy.").AsAsset("blueprint");
	desc.Annotate("customBlueprint", "Blueprint (.blueprint.yaml) saved from the garage.").AsAsset("blueprint");
}
