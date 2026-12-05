#pragma once

// Structural connectivity: two parts are connected when they share a face.
// After damage the construct keeps the component that holds the cockpit; every
// other component becomes its own construct (debris).

#include "Game/AssemblyArena/Core/Construct.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace AssemblyArena {

// Connected components over a list of cells (indices into `cells`). Components
// are ordered by their lowest index and list indices in BFS order, so the result
// is the same on every run.
inline std::vector<std::vector<int>> ComputeComponents(const std::vector<Int3>& cells) {
	std::unordered_map<uint64_t, int> index;
	index.reserve(cells.size() * 2);
	for(size_t i = 0; i < cells.size(); ++i) index[CellKey(cells[i])] = static_cast<int>(i);

	std::vector<std::vector<int>> components;
	std::vector<char> visited(cells.size(), 0);
	std::vector<int> queue;
	for(size_t start = 0; start < cells.size(); ++start){
		if(visited[start]) continue;
		std::vector<int> component;
		queue.clear();
		queue.push_back(static_cast<int>(start));
		visited[start] = 1;
		for(size_t head = 0; head < queue.size(); ++head){
			const int current = queue[head];
			component.push_back(current);
			for(const Int3& offset : kFaceNeighbours){
				const auto found = index.find(CellKey(cells[static_cast<size_t>(current)] + offset));
				if(found == index.end()) continue;
				const size_t next = static_cast<size_t>(found->second);
				if(visited[next]) continue;
				visited[next] = 1;
				queue.push_back(found->second);
			}
		}
		components.push_back(std::move(component));
	}
	return components;
}

inline std::vector<Int3> CellsOf(const std::vector<ConstructPart>& parts) {
	std::vector<Int3> cells;
	cells.reserve(parts.size());
	for(const ConstructPart& part : parts) cells.push_back(part.cell);
	return cells;
}

inline std::vector<Int3> CellsOf(const std::vector<PartPlacement>& parts) {
	std::vector<Int3> cells;
	cells.reserve(parts.size());
	for(const PartPlacement& part : parts) cells.push_back(part.cell);
	return cells;
}

struct SplitPlan {
	// Part IDs that stay with the construct (the cockpit's component, or the
	// largest component when there is no cockpit).
	std::vector<uint32_t> kept;
	// One entry per piece that breaks away.
	std::vector<std::vector<uint32_t>> detached;

	bool HasSplit() const noexcept { return !detached.empty(); }
};

inline SplitPlan PlanSplit(const Construct& construct) {
	SplitPlan plan;
	const std::vector<ConstructPart>& parts = construct.Parts();
	if(parts.empty()) return plan;
	const std::vector<std::vector<int>> components = ComputeComponents(CellsOf(parts));

	size_t root = 0;
	bool rootHasCockpit = false;
	for(size_t c = 0; c < components.size(); ++c){
		bool hasCockpit = false;
		for(int index : components[c]){
			if(parts[static_cast<size_t>(index)].type == PartType::Cockpit) hasCockpit = true;
		}
		if(hasCockpit && !rootHasCockpit){
			root = c;
			rootHasCockpit = true;
		} else if(!rootHasCockpit && components[c].size() > components[root].size()){
			root = c;
		}
	}

	for(size_t c = 0; c < components.size(); ++c){
		std::vector<uint32_t> ids;
		ids.reserve(components[c].size());
		for(int index : components[c]) ids.push_back(parts[static_cast<size_t>(index)].id);
		if(c == root) plan.kept = std::move(ids);
		else plan.detached.push_back(std::move(ids));
	}
	return plan;
}

// How many parts would lose their connection to the cockpit if the part at
// `removeIndex` were removed (build-mode removal check).
inline int CountDetachedIfRemoved(const std::vector<PartPlacement>& parts, size_t removeIndex) {
	std::vector<Int3> cells;
	std::vector<PartType> types;
	cells.reserve(parts.size());
	for(size_t i = 0; i < parts.size(); ++i){
		if(i == removeIndex) continue;
		cells.push_back(parts[i].cell);
		types.push_back(parts[i].type);
	}
	if(cells.empty()) return 0;
	const std::vector<std::vector<int>> components = ComputeComponents(cells);
	int connected = 0;
	bool foundCockpit = false;
	for(const std::vector<int>& component : components){
		for(int index : component){
			if(types[static_cast<size_t>(index)] == PartType::Cockpit){
				connected = static_cast<int>(component.size());
				foundCockpit = true;
				break;
			}
		}
		if(foundCockpit) break;
	}
	if(!foundCockpit){
		// No cockpit: keep the largest piece, count the rest as detached.
		for(const std::vector<int>& component : components){
			connected = (std::max)(connected, static_cast<int>(component.size()));
		}
	}
	return static_cast<int>(cells.size()) - connected;
}

} // namespace AssemblyArena
