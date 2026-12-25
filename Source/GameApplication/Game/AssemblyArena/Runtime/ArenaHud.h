#pragma once

// Runtime HUD drawn with the player's 2D layer (not editor ImGui). Logical
// layout is 1280 x 720 and scales uniformly to the player view.

#include "Game/AssemblyArena/Core/BuildEditor.h"
#include "Game/AssemblyArena/Runtime/ArenaCombat.h"

#include "Graphics/mainRenderer.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace AssemblyArena::Runtime {

struct BuildHudState {
	PartType selected = PartType::Frame;
	Int3 cursor;
	uint8_t rotation = 0;
	bool symmetry = true;
	PlacementCheck check;
	size_t parts = 0;
	int maxParts = 64;
	Capabilities caps;
	MassProperties mass;
	size_t undoDepth = 0;
	size_t redoDepth = 0;
	std::string blueprintName;
	std::string message;
	float messageAge = 99.0f;
};

struct DriveHudState {
	float speed = 0.0f;
	Capabilities caps;
	int checkpoint = 0;
	int checkpointCount = 0;
	float runTime = 0.0f;
	bool finished = false;
	bool weaponReady = false;
	float blockedFlash = 0.0f;
	std::string playerName;
	std::vector<std::pair<PartType, float>> integrity;   // average health per part type present
	std::string dummyStatus;
};

class ArenaHud {
public:
	explicit ArenaHud(SceneContext* context) : m_context(context) {
		const float width = Width();
		const float height = Height();
		m_scale = (std::min)(width / 1280.0f, height / 720.0f);
		if(!(m_scale > 0.0f)) m_scale = 1.0f;
		m_offsetX = (width - 1280.0f * m_scale) * 0.5f;
		m_offsetY = (height - 720.0f * m_scale) * 0.5f;
	}

	bool Available() const { return Renderer() != nullptr; }

	void DrawBuild(const BuildHudState& state, bool autopilot, const std::string& help) {
		Title("ASSEMBLY ARENA", "GARAGE  /  BUILD", Cyan());

		// Left panel: selection and cursor.
		Panel(24, 92, 330, 286);
		Text("PART", 40, 104, 13, Dim());
		const PartDefinition& definition = GetPartDefinition(state.selected);
		Text(std::string(definition.displayName), 40, 120, 24, Accent(definition));
		char line[160];
		std::snprintf(line, sizeof(line), "%.0f kg   %.0f HP", definition.mass, definition.maxHp);
		Text(line, 40, 150, 15, Light());
		std::snprintf(line, sizeof(line), "cell (%d, %d, %d)   facing %s", state.cursor.x, state.cursor.y, state.cursor.z,
			FacingName(state.rotation));
		Text(line, 40, 176, 15, Light());
		Text(state.symmetry ? "symmetry  ON" : "symmetry  OFF", 40, 200, 15, state.symmetry ? Cyan() : Dim());
		if(state.check.ok){
			Text("READY TO PLACE", 40, 232, 18, Green());
		} else {
			Text("CANNOT PLACE", 40, 232, 18, Red());
			Text(state.check.reason, 40, 256, 16, Red());
		}
		// Part palette.
		for(size_t i = 0; i < kPartTypeCount; ++i){
			const PartDefinition& entry = kPartDefinitions[i];
			const bool active = entry.type == state.selected;
			const float y = 290.0f + static_cast<float>(i / 4) * 40.0f;
			const float x = 40.0f + static_cast<float>(i % 4) * 76.0f;
			Fill(x, y, 70, 32, active ? D2D1::ColorF(0.1f, 0.5f, 0.6f, 0.85f) : D2D1::ColorF(0.1f, 0.12f, 0.18f, 0.85f));
			std::snprintf(line, sizeof(line), "%zu %s", i + 1, ShortName(entry.type));
			Text(line, x + 6, y + 8, 13, active ? Light() : Dim(), false);
		}

		// Right panel: the vehicle as it stands.
		Panel(926, 92, 330, 250);
		Text("BLUEPRINT", 942, 104, 13, Dim());
		Text(state.blueprintName, 942, 120, 24, Light());
		std::snprintf(line, sizeof(line), "parts %zu / %d", state.parts, state.maxParts);
		Text(line, 942, 156, 16, Light());
		std::snprintf(line, sizeof(line), "mass %.0f kg", state.mass.mass);
		Text(line, 942, 180, 16, Light());
		std::snprintf(line, sizeof(line), "centre of mass (%.2f, %.2f, %.2f)", state.mass.centerOfMass.x,
			state.mass.centerOfMass.y, state.mass.centerOfMass.z);
		Text(line, 942, 204, 15, Yellow());
		std::snprintf(line, sizeof(line), "wheels %d  hover %d  thrust %d  guns %d", state.caps.wheels, state.caps.hovers,
			state.caps.thrusters, state.caps.cannons);
		Text(line, 942, 230, 15, Light());
		std::snprintf(line, sizeof(line), "top speed %.0f km/h  boost %.0f", state.caps.topSpeed * 3.6f,
			state.caps.boostTopSpeed * 3.6f);
		Text(line, 942, 254, 15, Light());
		std::snprintf(line, sizeof(line), "undo %zu   redo %zu", state.undoDepth, state.redoDepth);
		Text(line, 942, 280, 14, Dim());
		if(!state.caps.CanDrive()) Text("cannot drive: add wheels or hover pads", 942, 306, 14, Red());

		if(!state.message.empty() && state.messageAge < 4.0f){
			const float alpha = Clamp01(4.0f - state.messageAge);
			Text(state.message, 24, 650, 18, D2D1::ColorF(0.85f, 0.95f, 1.0f, alpha));
		}
		if(!autopilot){
			Fill(0, 678, 1280, 28, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.78f));
			Text(help, 24, 683, 14, Light(), false);
		}
	}

	void DrawDrive(const DriveHudState& state, const ArenaCombat& combat, const DirectX::XMMATRIX& viewProjection,
		bool autopilot, const std::string& help) {
		Title("ASSEMBLY ARENA", "TEST DRIVE", Orange());
		char line[160];

		// Speed and run.
		Panel(24, 92, 270, 128);
		std::snprintf(line, sizeof(line), "%.0f", state.speed * 3.6f);
		Text(line, 40, 100, 44, Light());
		Text("km/h", 140, 124, 16, Dim());
		std::snprintf(line, sizeof(line), "checkpoint %d / %d", state.checkpoint, state.checkpointCount);
		Text(line, 40, 160, 15, Cyan());
		std::snprintf(line, sizeof(line), state.finished ? "FINISHED  %.2f s" : "time %.2f s", state.runTime);
		Text(line, 40, 184, 15, state.finished ? Green() : Light());

		// Vehicle integrity by part type.
		Panel(24, 236, 270, 34.0f + 24.0f * static_cast<float>(state.integrity.size()));
		Text(state.playerName + "  integrity", 40, 244, 13, Dim());
		float y = 266.0f;
		for(const auto& [type, health] : state.integrity){
			Text(ShortName(type), 40, y, 14, Light(), false);
			Fill(120, y + 4, 150, 10, D2D1::ColorF(0.15f, 0.17f, 0.22f, 0.9f));
			const D2D1::ColorF bar = health > 0.6f ? Green() : (health > 0.3f ? Yellow() : Red());
			Fill(120, y + 4, 150 * Clamp01(health), 10, bar);
			y += 24.0f;
		}

		// Capability summary + weapon state.
		Panel(986, 92, 270, 110);
		std::snprintf(line, sizeof(line), "wheels %d   hover %d", state.caps.wheels, state.caps.hovers);
		Text(line, 1002, 104, 15, state.caps.CanDrive() ? Light() : Red());
		std::snprintf(line, sizeof(line), "top speed %.0f km/h", state.caps.topSpeed * 3.6f);
		Text(line, 1002, 128, 15, Light());
		if(state.caps.cannons > 0){
			std::snprintf(line, sizeof(line), "PULSE CANNON x%d  %s", state.caps.cannons, state.weaponReady ? "READY" : "...");
			Text(line, 1002, 156, 15, state.weaponReady ? Green() : Yellow());
		} else {
			const bool flash = state.blockedFlash > 0.0f && std::fmod(state.blockedFlash, 0.2f) > 0.1f;
			Text("WEAPONS OFFLINE", 1002, 156, 17, flash ? Light() : Red());
		}
		if(!state.dummyStatus.empty()) Text(state.dummyStatus, 1002, 180, 13, Dim());

		// Damage log: what hit what, newest first.
		float logY = 560.0f;
		for(const DamageNotice& notice : combat.Notices()){
			const float alpha = Clamp01(7.0f - notice.age);
			Text(notice.text, 24, logY, 16, notice.playerSide ? D2D1::ColorF(1.0f, 0.45f, 0.35f, alpha)
				: D2D1::ColorF(1.0f, 0.85f, 0.45f, alpha));
			logY -= 24.0f;
		}

		// Crosshair.
		const float cx = 640.0f;
		const float cy = 360.0f;
		Fill(cx - 12, cy - 1, 8, 2, Cyan());
		Fill(cx + 4, cy - 1, 8, 2, Cyan());
		Fill(cx - 1, cy - 12, 2, 8, Cyan());
		Fill(cx - 1, cy + 4, 2, 8, Cyan());

		// Hit markers at the struck parts.
		for(const HitMarker& marker : combat.Markers()){
			float sx = 0.0f;
			float sy = 0.0f;
			if(!Project(viewProjection, marker.position, sx, sy)) continue;
			const float grow = marker.destroyed ? 18.0f + marker.age * 40.0f : 8.0f + marker.age * 10.0f;
			const float alpha = Clamp01(1.0f - marker.age / 0.8f);
			const D2D1::ColorF color = marker.destroyed ? D2D1::ColorF(1.0f, 0.55f, 0.15f, alpha)
				: D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha);
			Fill(sx - grow, sy - 1, grow * 0.6f, 2, color);
			Fill(sx + grow * 0.4f, sy - 1, grow * 0.6f, 2, color);
			Fill(sx - 1, sy - grow, 2, grow * 0.6f, color);
			Fill(sx - 1, sy + grow * 0.4f, 2, grow * 0.6f, color);
			if(marker.destroyed && marker.age < 0.6f) Text("DESTROYED", sx + 14, sy - 26, 13, color, true);
		}

		if(!autopilot){
			Fill(0, 678, 1280, 28, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.78f));
			Text(help, 24, 683, 14, Light(), false);
		} else {
			Text("AUTOPILOT", 1150, 684, 14, Orange(), false);
		}
	}

private:
	static const char* FacingName(uint8_t rotation) {
		switch(rotation % 4){
			case 1: return "+X";
			case 2: return "-Z";
			case 3: return "-X";
			default: return "+Z";
		}
	}

	static const char* ShortName(PartType type) {
		switch(type){
			case PartType::Cockpit: return "Cockpit";
			case PartType::Frame: return "Frame";
			case PartType::Armor: return "Armor";
			case PartType::Wheel: return "Wheel";
			case PartType::Hover: return "Hover";
			case PartType::Thruster: return "Thrust";
			case PartType::Cannon: return "Cannon";
			default: return "?";
		}
	}

	static D2D1::ColorF Light() { return D2D1::ColorF(0.92f, 0.95f, 1.0f, 1.0f); }
	static D2D1::ColorF Dim() { return D2D1::ColorF(0.55f, 0.62f, 0.72f, 1.0f); }
	static D2D1::ColorF Cyan() { return D2D1::ColorF(0.25f, 0.9f, 1.0f, 1.0f); }
	static D2D1::ColorF Orange() { return D2D1::ColorF(1.0f, 0.6f, 0.2f, 1.0f); }
	static D2D1::ColorF Green() { return D2D1::ColorF(0.35f, 1.0f, 0.55f, 1.0f); }
	static D2D1::ColorF Red() { return D2D1::ColorF(1.0f, 0.3f, 0.3f, 1.0f); }
	static D2D1::ColorF Yellow() { return D2D1::ColorF(1.0f, 0.85f, 0.3f, 1.0f); }
	static D2D1::ColorF Accent(const PartDefinition& definition) {
		const float boost = definition.glowIntensity > 0.0f ? 1.0f : 0.0f;
		return D2D1::ColorF((std::min)(1.0f, definition.glow[0] * boost + definition.color[0] * (1.0f - boost) + 0.2f),
			(std::min)(1.0f, definition.glow[1] * boost + definition.color[1] * (1.0f - boost) + 0.2f),
			(std::min)(1.0f, definition.glow[2] * boost + definition.color[2] * (1.0f - boost) + 0.2f), 1.0f);
	}

	void Title(const char* title, const char* mode, const D2D1::ColorF& color) {
		Fill(24, 24, 330, 54, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.82f));
		Fill(24, 24, 4, 54, color);
		Text(title, 40, 30, 14, Dim(), false);
		Text(mode, 40, 46, 22, color);
	}

	void Panel(float x, float y, float width, float height) {
		Fill(x, y, width, height, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.78f));
		Fill(x, y, width, 2, D2D1::ColorF(0.25f, 0.9f, 1.0f, 0.5f));
	}

	void Fill(float x, float y, float width, float height, const D2D1::ColorF& color) {
		if(MainRenderer* renderer = Renderer()){
			renderer->FillRect2D(m_offsetX + x * m_scale, m_offsetY + y * m_scale, width * m_scale, height * m_scale, color);
		}
	}

	void Text(const std::string& text, float x, float y, float size, const D2D1::ColorF& color, bool shadow = true) {
		MainRenderer* renderer = Renderer();
		if(!renderer || text.empty()) return;
		const std::wstring wide(text.begin(), text.end());
		const float px = m_offsetX + x * m_scale;
		const float py = m_offsetY + y * m_scale;
		if(shadow){
			renderer->DrawText2D(wide, px + 2.0f * m_scale, py + 2.0f * m_scale, size * m_scale,
				D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.8f * color.a));
		}
		renderer->DrawText2D(wide, px, py, size * m_scale, color);
	}

	// World -> logical HUD coordinates.
	static bool Project(const DirectX::XMMATRIX& viewProjection, const Vector3& world, float& x, float& y) {
		const DirectX::XMVECTOR clip = DirectX::XMVector4Transform(
			DirectX::XMVectorSet(world.x, world.y, world.z, 1.0f), viewProjection);
		const float w = DirectX::XMVectorGetW(clip);
		if(w <= 0.05f) return false;
		const float ndcX = DirectX::XMVectorGetX(clip) / w;
		const float ndcY = DirectX::XMVectorGetY(clip) / w;
		if(std::fabs(ndcX) > 1.1f || std::fabs(ndcY) > 1.1f) return false;
		x = (ndcX * 0.5f + 0.5f) * 1280.0f;
		y = (0.5f - ndcY * 0.5f) * 720.0f;
		return true;
	}

	MainRenderer* Renderer() const {
		return m_context && m_context->manager ? m_context->manager->renderer : nullptr;
	}

	float Width() const {
		const float w = m_context && m_context->manager ? m_context->manager->PlayerScreenSize.x : 1280.0f;
		return std::isfinite(w) && w > 1.0f ? w : 1280.0f;
	}

	float Height() const {
		const float h = m_context && m_context->manager ? m_context->manager->PlayerScreenSize.y : 720.0f;
		return std::isfinite(h) && h > 1.0f ? h : 720.0f;
	}

	SceneContext* m_context = nullptr;
	float m_scale = 1.0f;
	float m_offsetX = 0.0f;
	float m_offsetY = 0.0f;
};

} // namespace AssemblyArena::Runtime
