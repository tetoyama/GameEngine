#pragma once

// The two designs that ship with the template. The YAML copies in
// Templates/AssemblyArena/Asset/Blueprint/ are what the game loads; these are the
// in-code fallback and the reference the core smoke test checks the rules with.

#include "Game/AssemblyArena/Core/Construct.h"

namespace AssemblyArena {

// Rotation values: 0 = +Z (forward), 1 = +X (right), 2 = -Z, 3 = -X (left).
inline Blueprint MakeScoutBlueprint() {
	Blueprint blueprint;
	blueprint.name = "Scout";
	auto add = [&](PartType type, int x, int y, int z, uint8_t rotation = 0){
		blueprint.parts.push_back({type, {x, y, z}, rotation});
	};
	add(PartType::Cockpit, 0, 1, 0);
	for(int z = -3; z <= 3; ++z){
		for(int x = -1; x <= 1; ++x){
			if(x == 0 && z == 0) continue;
			add(PartType::Frame, x, 1, z);
		}
	}
	for(int x = -1; x <= 1; ++x) add(PartType::Armor, x, 1, 4);            // front bumper
	add(PartType::Wheel, -2, 1, 2, 3);
	add(PartType::Wheel, 2, 1, 2, 1);
	add(PartType::Wheel, -2, 1, -2, 3);
	add(PartType::Wheel, 2, 1, -2, 1);
	add(PartType::Cannon, -1, 2, 1, 0);
	add(PartType::Cannon, 1, 2, 1, 0);
	add(PartType::Thruster, -1, 2, -3, 0);
	add(PartType::Thruster, 1, 2, -3, 0);
	return blueprint;
}

// Target dummy: a wheeled base, a three-cell "neck" and an armoured pod on top.
// The pod is held only by the neck, so destroying the neck splits it off.
inline Blueprint MakeBulwarkBlueprint() {
	Blueprint blueprint;
	blueprint.name = "Bulwark";
	auto add = [&](PartType type, int x, int y, int z, uint8_t rotation = 0){
		blueprint.parts.push_back({type, {x, y, z}, rotation});
	};
	add(PartType::Cockpit, 0, 1, 1);
	for(int z = 0; z <= 1; ++z){
		for(int x = -2; x <= 2; ++x){
			if(x == 0 && z == 1) continue;
			add(PartType::Frame, x, 1, z);
		}
	}
	add(PartType::Wheel, -3, 1, 0, 3);
	add(PartType::Wheel, 3, 1, 0, 1);
	add(PartType::Wheel, -3, 1, 1, 3);
	add(PartType::Wheel, 3, 1, 1, 1);
	for(int x = -1; x <= 1; ++x) add(PartType::Frame, x, 2, 0);             // neck
	for(int z = 0; z <= 1; ++z){
		for(int x = -2; x <= 2; ++x) add(PartType::Armor, x, 3, z);          // pod
	}
	return blueprint;
}

} // namespace AssemblyArena
