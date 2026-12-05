#pragma once

// Part definitions: the only place that knows part masses, hit points, the
// function a part adds to a vehicle and its placement clearance rule.

#include "Game/AssemblyArena/Core/AssemblyMath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace AssemblyArena {

enum class PartType : uint8_t {
	Cockpit = 0,
	Frame,
	Armor,
	Wheel,
	Hover,
	Thruster,
	Cannon,
	Count
};

inline constexpr size_t kPartTypeCount = static_cast<size_t>(PartType::Count);

// Which neighbour cell must stay empty for the part to work.
enum class ClearanceRule : uint8_t {
	None,
	Forward,   // the cell the part faces (wheel axle side, cannon muzzle)
	Backward,  // the cell behind the part (thruster exhaust)
	Down       // the cell below (hover pad underside)
};

struct PartDefinition {
	PartType type = PartType::Frame;
	std::string_view id;            // blueprint / log name ("cannon")
	std::string_view displayName;   // HUD name ("Pulse Cannon")
	float mass = 10.0f;             // kg
	float maxHp = 50.0f;
	ClearanceRule clearance = ClearanceRule::None;
	std::string_view clearanceReason; // "muzzle blocked"
	std::array<float, 3> color{};     // linear base colour
	std::array<float, 3> glow{};      // emissive accent colour (0 = none)
	float glowIntensity = 0.0f;
};

inline constexpr std::array<PartDefinition, kPartTypeCount> kPartDefinitions = {{
	{PartType::Cockpit, "cockpit", "Cockpit", 60.0f, 260.0f, ClearanceRule::None, "",
		{0.86f, 0.89f, 0.93f}, {0.15f, 0.85f, 1.0f}, 2.2f},
	{PartType::Frame, "frame", "Frame", 12.0f, 70.0f, ClearanceRule::None, "",
		{0.30f, 0.32f, 0.36f}, {0.0f, 0.0f, 0.0f}, 0.0f},
	{PartType::Armor, "armor", "Armor", 40.0f, 220.0f, ClearanceRule::None, "",
		{0.10f, 0.14f, 0.30f}, {0.25f, 0.35f, 1.0f}, 0.25f},
	{PartType::Wheel, "wheel", "Wheel", 25.0f, 90.0f, ClearanceRule::Forward, "axle blocked",
		{0.05f, 0.05f, 0.06f}, {0.1f, 1.0f, 0.75f}, 1.6f},
	{PartType::Hover, "hover", "Hover Pad", 20.0f, 70.0f, ClearanceRule::Down, "underside blocked",
		{0.22f, 0.20f, 0.28f}, {0.75f, 0.3f, 1.0f}, 2.0f},
	{PartType::Thruster, "thruster", "Thruster", 18.0f, 80.0f, ClearanceRule::Backward, "exhaust blocked",
		{0.42f, 0.40f, 0.38f}, {1.0f, 0.55f, 0.12f}, 1.4f},
	{PartType::Cannon, "cannon", "Pulse Cannon", 22.0f, 90.0f, ClearanceRule::Forward, "muzzle blocked",
		{0.55f, 0.10f, 0.12f}, {1.0f, 0.15f, 0.25f}, 1.8f},
}};

constexpr const PartDefinition& GetPartDefinition(PartType type) noexcept {
	const size_t index = static_cast<size_t>(type);
	return kPartDefinitions[index < kPartTypeCount ? index : static_cast<size_t>(PartType::Frame)];
}

constexpr bool TryParsePartType(std::string_view text, PartType& out) noexcept {
	for(const PartDefinition& definition : kPartDefinitions){
		if(definition.id == text){
			out = definition.type;
			return true;
		}
	}
	return false;
}

constexpr bool IsFunctional(PartType type) noexcept {
	return type == PartType::Wheel || type == PartType::Hover ||
		type == PartType::Thruster || type == PartType::Cannon || type == PartType::Cockpit;
}

// The neighbour cell that the clearance rule keeps free, if any.
constexpr bool TryGetClearanceCell(PartType type, const Int3& cell, uint8_t rotation, Int3& out) noexcept {
	switch(GetPartDefinition(type).clearance){
		case ClearanceRule::Forward: out = cell + FacingDirection(rotation); return true;
		case ClearanceRule::Backward: out = cell - FacingDirection(rotation); return true;
		case ClearanceRule::Down: out = cell + Int3{0, -1, 0}; return true;
		case ClearanceRule::None: break;
	}
	return false;
}

// Vehicle function tuning shared by the capability estimate (core) and the
// runtime dynamics, so the build-mode numbers match what the vehicle does.
struct VehicleTuning {
	static constexpr float Gravity = 9.0f;               // PhysicSystem::Gravity magnitude
	static constexpr float WheelRadius = 0.32f;
	static constexpr float SuspensionTravel = 0.33f;     // suspension ray = radius + travel below the wheel cell centre
	static constexpr float SuspensionStiffness = 9000.0f;
	static constexpr float SuspensionDamping = 1100.0f;
	static constexpr float WheelDriveForce = 1100.0f;    // per wheel, full throttle
	static constexpr float WheelGrip = 1.2f;             // friction coefficient (x normal load)
	static constexpr float BrakeGrip = 0.9f;
	static constexpr float MaxSteerRadians = 0.48f;
	static constexpr float HoverHeight = 0.8f;
	static constexpr float HoverStiffness = 6000.0f;
	static constexpr float HoverDamping = 900.0f;
	static constexpr float HoverDriveForce = 520.0f;
	static constexpr float ThrusterForce = 2600.0f;
	static constexpr float DragCoefficient = 17.0f;      // N per (m/s)^2
	static constexpr float CannonDamage = 34.0f;
	static constexpr float CannonSplashDamage = 12.0f;
	static constexpr float CannonSplashRadius = 0.8f;
	static constexpr float CannonCooldown = 0.32f;
	static constexpr float ProjectileSpeed = 70.0f;
	static constexpr float ProjectileLifetime = 1.6f;
	static constexpr float ProjectileRadius = 0.12f;
};

} // namespace AssemblyArena
