#pragma once

// Mass, centre of mass and inertia tensor of a construct, from its parts. Each
// part is a solid cube of one cell with the catalog mass. The tensor is about the
// centre of mass in construct-local axes; the physics bridge diagonalises it.

#include "Game/AssemblyArena/Core/Construct.h"

#include <vector>

namespace AssemblyArena {

struct MassProperties {
	float mass = 0.0f;
	Float3 centerOfMass;           // construct-local
	float inertia[3][3] = {};      // about centerOfMass, construct-local axes

	bool IsValid() const noexcept { return mass > 0.0f; }
};

template<typename PartList, typename CellOf, typename TypeOf>
MassProperties ComputeMassPropertiesGeneric(const PartList& parts, CellOf cellOf, TypeOf typeOf) {
	MassProperties result;
	double total = 0.0;
	double cx = 0.0, cy = 0.0, cz = 0.0;
	for(const auto& part : parts){
		const double mass = GetPartDefinition(typeOf(part)).mass;
		const Float3 center = CellCenter(cellOf(part));
		total += mass;
		cx += mass * center.x;
		cy += mass * center.y;
		cz += mass * center.z;
	}
	if(total <= 0.0) return result;
	cx /= total;
	cy /= total;
	cz /= total;

	double tensor[3][3] = {};
	const double side = kCellSize;
	for(const auto& part : parts){
		const double mass = GetPartDefinition(typeOf(part)).mass;
		const Float3 center = CellCenter(cellOf(part));
		const double d[3] = {center.x - cx, center.y - cy, center.z - cz};
		const double own = mass * side * side / 6.0;
		const double squared = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
		for(int i = 0; i < 3; ++i){
			for(int j = 0; j < 3; ++j){
				tensor[i][j] += mass * ((i == j ? squared : 0.0) - d[i] * d[j]);
			}
			tensor[i][i] += own;
		}
	}

	result.mass = static_cast<float>(total);
	result.centerOfMass = {static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(cz)};
	for(int i = 0; i < 3; ++i){
		for(int j = 0; j < 3; ++j) result.inertia[i][j] = static_cast<float>(tensor[i][j]);
	}
	return result;
}

inline MassProperties ComputeMassProperties(const std::vector<ConstructPart>& parts) {
	return ComputeMassPropertiesGeneric(parts,
		[](const ConstructPart& part){ return part.cell; },
		[](const ConstructPart& part){ return part.type; });
}

inline MassProperties ComputeMassProperties(const std::vector<PartPlacement>& parts) {
	return ComputeMassPropertiesGeneric(parts,
		[](const PartPlacement& part){ return part.cell; },
		[](const PartPlacement& part){ return part.type; });
}

} // namespace AssemblyArena
