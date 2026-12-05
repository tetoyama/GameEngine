#pragma once

// The authoritative vehicle data. A Blueprint is the saved design (type, cell,
// rotation); a Construct is a live instance with stable part IDs, hit points and
// a revision that advances on every structural change. Physics shapes, mass
// properties and render entities are derived from it and can be rebuilt at any
// time (Roadmap invariant 6).

#include "Game/AssemblyArena/Core/PartCatalog.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace AssemblyArena {

struct PartPlacement {
	PartType type = PartType::Frame;
	Int3 cell;
	uint8_t rotation = 0;

	bool operator==(const PartPlacement&) const = default;
};

struct Blueprint {
	std::string name = "Untitled";
	std::vector<PartPlacement> parts;

	int FindIndex(const Int3& cell) const {
		for(size_t i = 0; i < parts.size(); ++i){
			if(parts[i].cell == cell) return static_cast<int>(i);
		}
		return -1;
	}

	int CountType(PartType type) const {
		return static_cast<int>(std::count_if(parts.begin(), parts.end(),
			[type](const PartPlacement& part){ return part.type == type; }));
	}
};

struct ConstructPart {
	uint32_t id = 0;            // stable for the life of the construct, kept by split pieces
	PartType type = PartType::Frame;
	Int3 cell;
	uint8_t rotation = 0;
	float hp = 0.0f;

	const PartDefinition& Definition() const noexcept { return GetPartDefinition(type); }
	float HealthFraction() const noexcept {
		const float maxHp = Definition().maxHp;
		return maxHp > 0.0f ? std::clamp(hp / maxHp, 0.0f, 1.0f) : 0.0f;
	}
};

class Construct {
public:
	static Construct FromBlueprint(const Blueprint& blueprint) {
		Construct construct;
		construct.m_parts.reserve(blueprint.parts.size());
		for(const PartPlacement& placement : blueprint.parts){
			if(construct.IndexAt(placement.cell) >= 0) continue; // duplicate cells are dropped
			construct.AppendPart(placement);
		}
		construct.m_revision = 1;
		return construct;
	}

	// Split pieces keep the IDs, cells and hit points of the parts they inherit.
	static Construct FromParts(std::vector<ConstructPart> parts, uint32_t nextId) {
		Construct construct;
		construct.m_parts = std::move(parts);
		construct.m_nextId = nextId;
		construct.m_revision = 1;
		construct.RebuildIndex();
		return construct;
	}

	Blueprint ToBlueprint(std::string name) const {
		Blueprint blueprint;
		blueprint.name = std::move(name);
		blueprint.parts.reserve(m_parts.size());
		for(const ConstructPart& part : m_parts){
			blueprint.parts.push_back({part.type, part.cell, part.rotation});
		}
		return blueprint;
	}

	const std::vector<ConstructPart>& Parts() const noexcept { return m_parts; }
	size_t PartCount() const noexcept { return m_parts.size(); }
	bool Empty() const noexcept { return m_parts.empty(); }
	uint32_t Revision() const noexcept { return m_revision; }
	uint32_t NextId() const noexcept { return m_nextId; }

	int IndexAt(const Int3& cell) const {
		const auto found = m_cellIndex.find(CellKey(cell));
		return found == m_cellIndex.end() ? -1 : found->second;
	}

	int IndexOfId(uint32_t id) const {
		for(size_t i = 0; i < m_parts.size(); ++i){
			if(m_parts[i].id == id) return static_cast<int>(i);
		}
		return -1;
	}

	const ConstructPart* FindById(uint32_t id) const {
		const int index = IndexOfId(id);
		return index >= 0 ? &m_parts[static_cast<size_t>(index)] : nullptr;
	}

	const ConstructPart* Cockpit() const {
		for(const ConstructPart& part : m_parts){
			if(part.type == PartType::Cockpit) return &part;
		}
		return nullptr;
	}

	bool HasCockpit() const { return Cockpit() != nullptr; }

	int CountType(PartType type) const {
		return static_cast<int>(std::count_if(m_parts.begin(), m_parts.end(),
			[type](const ConstructPart& part){ return part.type == type; }));
	}

	uint32_t AddPart(const PartPlacement& placement) {
		if(IndexAt(placement.cell) >= 0) return 0;
		const uint32_t id = AppendPart(placement);
		++m_revision;
		return id;
	}

	// Damage does not change the structure; destroyed parts are removed by
	// RemoveParts once the frame's hits are collected. Returns true when the part
	// reached zero hit points with this call.
	bool ApplyDamage(uint32_t id, float amount) {
		const int index = IndexOfId(id);
		if(index < 0 || amount <= 0.0f) return false;
		ConstructPart& part = m_parts[static_cast<size_t>(index)];
		if(part.hp <= 0.0f) return false;
		part.hp = (std::max)(0.0f, part.hp - amount);
		return part.hp <= 0.0f;
	}

	// Removes the given parts and returns them (in the order they were stored).
	std::vector<ConstructPart> RemoveParts(const std::vector<uint32_t>& ids) {
		std::vector<ConstructPart> removed;
		if(ids.empty()) return removed;
		std::vector<ConstructPart> kept;
		kept.reserve(m_parts.size());
		for(ConstructPart& part : m_parts){
			if(std::find(ids.begin(), ids.end(), part.id) != ids.end()) removed.push_back(part);
			else kept.push_back(part);
		}
		if(removed.empty()) return removed;
		m_parts = std::move(kept);
		RebuildIndex();
		++m_revision;
		return removed;
	}

	void RestoreFullHealth() {
		for(ConstructPart& part : m_parts) part.hp = part.Definition().maxHp;
	}

private:
	uint32_t AppendPart(const PartPlacement& placement) {
		ConstructPart part;
		part.id = m_nextId++;
		part.type = placement.type;
		part.cell = placement.cell;
		part.rotation = static_cast<uint8_t>(placement.rotation % kRotationCount);
		part.hp = part.Definition().maxHp;
		m_cellIndex[CellKey(part.cell)] = static_cast<int>(m_parts.size());
		m_parts.push_back(part);
		return part.id;
	}

	void RebuildIndex() {
		m_cellIndex.clear();
		for(size_t i = 0; i < m_parts.size(); ++i) m_cellIndex[CellKey(m_parts[i].cell)] = static_cast<int>(i);
	}

	std::vector<ConstructPart> m_parts;
	std::unordered_map<uint64_t, int> m_cellIndex;
	uint32_t m_nextId = 1;
	uint32_t m_revision = 0;
};

} // namespace AssemblyArena
