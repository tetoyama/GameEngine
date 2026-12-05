#pragma once

// Build-mode editing of a Blueprint: placement / removal validation with a
// human-readable reason, left-right symmetry and an undo / redo command stack.
// The Blueprint is the only thing edited; the runtime rebuilds the garage
// construct from it whenever the revision changes.

#include "Game/AssemblyArena/Core/StructuralGraph.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace AssemblyArena {

enum class PlacementError : uint8_t {
	None,
	OutOfBounds,
	Occupied,
	PartLimit,
	CockpitLimit,
	NeedsCockpit,
	NotAttached,
	WheelOrientation,
	ClearanceBlocked,
	BlocksClearance,
	EmptyCell,
	CockpitRemoval,
	WouldDetach,
	MirrorFailed
};

struct PlacementCheck {
	bool ok = true;
	PlacementError error = PlacementError::None;
	std::string reason;   // short, lower case; shown on the HUD and logged

	static PlacementCheck Ok() { return {}; }
	static PlacementCheck Fail(PlacementError error, std::string reason) {
		return {false, error, std::move(reason)};
	}
};

struct BuildBounds {
	Int3 min{-6, 0, -8};
	Int3 max{6, 6, 8};
	int maxParts = 64;

	bool Contains(const Int3& cell) const noexcept {
		return cell.x >= min.x && cell.x <= max.x && cell.y >= min.y && cell.y <= max.y &&
			cell.z >= min.z && cell.z <= max.z;
	}
};

struct EditCommand {
	std::string label;
	std::vector<PartPlacement> added;
	std::vector<PartPlacement> removed;
};

inline PartPlacement MirrorPlacement(const PartPlacement& placement) {
	return {placement.type, MirrorCellX(placement.cell), MirrorRotationX(placement.rotation)};
}

inline PlacementCheck CheckPlacement(const Blueprint& blueprint, const PartPlacement& placement,
	const BuildBounds& bounds = {}) {
	const PartDefinition& definition = GetPartDefinition(placement.type);
	if(!bounds.Contains(placement.cell)) return PlacementCheck::Fail(PlacementError::OutOfBounds, "out of bounds");
	if(blueprint.FindIndex(placement.cell) >= 0) return PlacementCheck::Fail(PlacementError::Occupied, "occupied");
	if(static_cast<int>(blueprint.parts.size()) >= bounds.maxParts){
		return PlacementCheck::Fail(PlacementError::PartLimit, "part limit");
	}
	const bool hasCockpit = blueprint.CountType(PartType::Cockpit) > 0;
	if(placement.type == PartType::Cockpit && hasCockpit){
		return PlacementCheck::Fail(PlacementError::CockpitLimit, "cockpit limit");
	}
	if(blueprint.parts.empty()){
		if(placement.type != PartType::Cockpit){
			return PlacementCheck::Fail(PlacementError::NeedsCockpit, "place the cockpit first");
		}
		return PlacementCheck::Ok();
	}

	bool attached = false;
	for(const Int3& offset : kFaceNeighbours){
		if(blueprint.FindIndex(placement.cell + offset) >= 0){
			attached = true;
			break;
		}
	}
	if(!attached) return PlacementCheck::Fail(PlacementError::NotAttached, "not attached");

	// Wheels roll along the vehicle's forward axis, so the axle must point sideways.
	if(placement.type == PartType::Wheel && FacingDirection(placement.rotation).x == 0){
		return PlacementCheck::Fail(PlacementError::WheelOrientation, "wheel must face sideways");
	}

	Int3 clearance;
	if(TryGetClearanceCell(placement.type, placement.cell, placement.rotation, clearance) &&
		blueprint.FindIndex(clearance) >= 0){
		return PlacementCheck::Fail(PlacementError::ClearanceBlocked, std::string(definition.clearanceReason));
	}

	// The new part must not sit in the cell another part needs free.
	for(const PartPlacement& existing : blueprint.parts){
		Int3 needed;
		if(TryGetClearanceCell(existing.type, existing.cell, existing.rotation, needed) && needed == placement.cell){
			const PartDefinition& other = GetPartDefinition(existing.type);
			return PlacementCheck::Fail(PlacementError::BlocksClearance,
				"would block " + std::string(other.displayName) + " (" + std::string(other.clearanceReason) + ")");
		}
	}
	return PlacementCheck::Ok();
}

inline PlacementCheck CheckRemoval(const Blueprint& blueprint, const Int3& cell) {
	const int index = blueprint.FindIndex(cell);
	if(index < 0) return PlacementCheck::Fail(PlacementError::EmptyCell, "empty cell");
	if(blueprint.parts[static_cast<size_t>(index)].type == PartType::Cockpit){
		return PlacementCheck::Fail(PlacementError::CockpitRemoval, "cockpit cannot be removed");
	}
	const int detached = CountDetachedIfRemoved(blueprint.parts, static_cast<size_t>(index));
	if(detached > 0){
		return PlacementCheck::Fail(PlacementError::WouldDetach,
			"would detach " + std::to_string(detached) + (detached == 1 ? " part" : " parts"));
	}
	return PlacementCheck::Ok();
}

// Re-applies the build rules in passes until no more parts can be accepted, so
// the stored order does not matter as long as the design is valid.
inline Blueprint ValidateBlueprint(const Blueprint& input, std::vector<std::string>* warnings = nullptr,
	const BuildBounds& bounds = {}) {
	Blueprint accepted;
	accepted.name = input.name;
	std::vector<PartPlacement> pending;
	for(const PartPlacement& part : input.parts){
		if(part.type == PartType::Cockpit && accepted.parts.empty()){
			accepted.parts.push_back(part);
		} else {
			pending.push_back(part);
		}
	}
	bool progress = true;
	while(progress && !pending.empty()){
		progress = false;
		std::vector<PartPlacement> next;
		for(const PartPlacement& part : pending){
			if(CheckPlacement(accepted, part, bounds).ok){
				accepted.parts.push_back(part);
				progress = true;
			} else {
				next.push_back(part);
			}
		}
		pending = std::move(next);
	}
	if(warnings){
		for(const PartPlacement& part : pending){
			const PlacementCheck check = CheckPlacement(accepted, part, bounds);
			warnings->push_back(std::string(GetPartDefinition(part.type).id) + " at (" +
				std::to_string(part.cell.x) + "," + std::to_string(part.cell.y) + "," +
				std::to_string(part.cell.z) + "): " + check.reason);
		}
	}
	return accepted;
}

class BuildEditor {
public:
	BuildEditor() = default;
	explicit BuildEditor(Blueprint blueprint, BuildBounds bounds = {})
		: m_blueprint(std::move(blueprint)), m_bounds(bounds) {}

	const Blueprint& GetBlueprint() const noexcept { return m_blueprint; }
	const BuildBounds& Bounds() const noexcept { return m_bounds; }
	uint32_t Revision() const noexcept { return m_revision; }
	size_t UndoDepth() const noexcept { return m_undo.size(); }
	size_t RedoDepth() const noexcept { return m_redo.size(); }

	void Reset(Blueprint blueprint) {
		m_blueprint = std::move(blueprint);
		m_undo.clear();
		m_redo.clear();
		++m_revision;
	}

	void SetName(std::string name) { m_blueprint.name = std::move(name); }

	// The placements a Place() call would add (one, or two with symmetry).
	std::vector<PartPlacement> PlannedPlacements(const PartPlacement& placement, bool symmetry) const {
		std::vector<PartPlacement> result{placement};
		if(symmetry){
			const PartPlacement mirror = MirrorPlacement(placement);
			if(!(mirror.cell == placement.cell)) result.push_back(mirror);
		}
		return result;
	}

	PlacementCheck CheckPlace(const PartPlacement& placement, bool symmetry) const {
		Blueprint working = m_blueprint;
		const std::vector<PartPlacement> planned = PlannedPlacements(placement, symmetry);
		for(size_t i = 0; i < planned.size(); ++i){
			PlacementCheck check = CheckPlacement(working, planned[i], m_bounds);
			if(!check.ok){
				if(i > 0) check = PlacementCheck::Fail(PlacementError::MirrorFailed, "mirror: " + check.reason);
				return check;
			}
			working.parts.push_back(planned[i]);
		}
		return PlacementCheck::Ok();
	}

	PlacementCheck Place(const PartPlacement& placement, bool symmetry) {
		const PlacementCheck check = CheckPlace(placement, symmetry);
		if(!check.ok) return check;
		EditCommand command;
		command.label = "place " + std::string(GetPartDefinition(placement.type).id);
		command.added = PlannedPlacements(placement, symmetry);
		Apply(command, false);
		m_undo.push_back(std::move(command));
		m_redo.clear();
		return check;
	}

	PlacementCheck CheckRemove(const Int3& cell, bool symmetry) const {
		PlacementCheck check = CheckRemoval(m_blueprint, cell);
		if(!check.ok || !symmetry) return check;
		const Int3 mirrorCell = MirrorCellX(cell);
		const int mirrorIndex = m_blueprint.FindIndex(mirrorCell);
		if(mirrorCell == cell || mirrorIndex < 0) return check;
		Blueprint working = m_blueprint;
		working.parts.erase(working.parts.begin() + working.FindIndex(cell));
		check = CheckRemoval(working, mirrorCell);
		if(!check.ok) return PlacementCheck::Fail(PlacementError::MirrorFailed, "mirror: " + check.reason);
		return check;
	}

	PlacementCheck Remove(const Int3& cell, bool symmetry) {
		const PlacementCheck check = CheckRemove(cell, symmetry);
		if(!check.ok) return check;
		EditCommand command;
		const PartPlacement primary = m_blueprint.parts[static_cast<size_t>(m_blueprint.FindIndex(cell))];
		command.label = "remove " + std::string(GetPartDefinition(primary.type).id);
		command.removed.push_back(primary);
		if(symmetry){
			const Int3 mirrorCell = MirrorCellX(cell);
			const int mirrorIndex = m_blueprint.FindIndex(mirrorCell);
			if(!(mirrorCell == cell) && mirrorIndex >= 0){
				command.removed.push_back(m_blueprint.parts[static_cast<size_t>(mirrorIndex)]);
			}
		}
		Apply(command, false);
		m_undo.push_back(std::move(command));
		m_redo.clear();
		return check;
	}

	// Returns the label of the undone command, or empty when there is nothing to undo.
	std::string Undo() {
		if(m_undo.empty()) return {};
		EditCommand command = std::move(m_undo.back());
		m_undo.pop_back();
		Apply(command, true);
		std::string label = command.label;
		m_redo.push_back(std::move(command));
		return label;
	}

	std::string Redo() {
		if(m_redo.empty()) return {};
		EditCommand command = std::move(m_redo.back());
		m_redo.pop_back();
		Apply(command, false);
		std::string label = command.label;
		m_undo.push_back(std::move(command));
		return label;
	}

private:
	void Apply(const EditCommand& command, bool reverse) {
		const std::vector<PartPlacement>& toRemove = reverse ? command.added : command.removed;
		const std::vector<PartPlacement>& toAdd = reverse ? command.removed : command.added;
		for(const PartPlacement& part : toRemove){
			const int index = m_blueprint.FindIndex(part.cell);
			if(index >= 0) m_blueprint.parts.erase(m_blueprint.parts.begin() + index);
		}
		for(const PartPlacement& part : toAdd){
			if(m_blueprint.FindIndex(part.cell) < 0) m_blueprint.parts.push_back(part);
		}
		++m_revision;
	}

	Blueprint m_blueprint;
	BuildBounds m_bounds;
	std::vector<EditCommand> m_undo;
	std::vector<EditCommand> m_redo;
	uint32_t m_revision = 1;
};

} // namespace AssemblyArena
