#pragma once

// What a construct can still do, computed from the parts it has right now.
// Build mode shows these numbers; the runtime uses the same counts, so losing a
// wheel or a cannon changes behaviour exactly as the HUD says.

#include "Game/AssemblyArena/Core/MassProperties.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace AssemblyArena {

struct Capabilities {
	int parts = 0;
	int wheels = 0;
	int hovers = 0;
	int thrusters = 0;
	int cannons = 0;
	bool hasCockpit = false;
	float mass = 0.0f;
	float driveForce = 0.0f;     // N, all wheels and pads at full throttle
	float thrustForce = 0.0f;    // N, all thrusters
	float liftCapacity = 0.0f;   // N, hover pads at half their stiffness range
	float topSpeed = 0.0f;       // m/s, drive force against aerodynamic drag
	float boostTopSpeed = 0.0f;  // m/s, drive + thrust against drag
	float thrustToWeight = 0.0f;

	bool CanDrive() const noexcept { return hasCockpit && (wheels > 0 || hovers > 0); }
	bool CanFire() const noexcept { return hasCockpit && cannons > 0; }

	std::string Summary() const {
		char text[192];
		std::snprintf(text, sizeof(text),
			"parts=%d wheels=%d hovers=%d thrusters=%d weapons=%d mass=%.1f topSpeed=%.1f",
			parts, wheels, hovers, thrusters, cannons, mass, topSpeed);
		return text;
	}
};

template<typename PartList, typename TypeOf>
Capabilities ComputeCapabilitiesGeneric(const PartList& parts, float mass, TypeOf typeOf) {
	Capabilities caps;
	caps.mass = mass;
	for(const auto& part : parts){
		++caps.parts;
		switch(typeOf(part)){
			case PartType::Cockpit: caps.hasCockpit = true; break;
			case PartType::Wheel: ++caps.wheels; break;
			case PartType::Hover: ++caps.hovers; break;
			case PartType::Thruster: ++caps.thrusters; break;
			case PartType::Cannon: ++caps.cannons; break;
			default: break;
		}
	}
	if(!caps.hasCockpit){
		// Without a cockpit nothing is driven; the parts are just mass.
		return caps;
	}
	caps.driveForce = static_cast<float>(caps.wheels) * VehicleTuning::WheelDriveForce +
		static_cast<float>(caps.hovers) * VehicleTuning::HoverDriveForce;
	caps.thrustForce = static_cast<float>(caps.thrusters) * VehicleTuning::ThrusterForce;
	caps.liftCapacity = static_cast<float>(caps.hovers) * VehicleTuning::HoverStiffness * VehicleTuning::HoverHeight * 0.5f;
	caps.topSpeed = std::sqrt(caps.driveForce / VehicleTuning::DragCoefficient);
	caps.boostTopSpeed = std::sqrt((caps.driveForce + caps.thrustForce) / VehicleTuning::DragCoefficient);
	const float weight = mass * VehicleTuning::Gravity;
	caps.thrustToWeight = weight > 0.0f ? caps.thrustForce / weight : 0.0f;
	return caps;
}

inline Capabilities ComputeCapabilities(const Construct& construct, const MassProperties& mass) {
	return ComputeCapabilitiesGeneric(construct.Parts(), mass.mass,
		[](const ConstructPart& part){ return part.type; });
}

inline Capabilities ComputeCapabilities(const Blueprint& blueprint) {
	const MassProperties mass = ComputeMassProperties(blueprint.parts);
	return ComputeCapabilitiesGeneric(blueprint.parts, mass.mass,
		[](const PartPlacement& part){ return part.type; });
}

} // namespace AssemblyArena
