// =======================================================================
//
// CullingVisibilityBuilder.h
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "CullingMath.h"
#include "CullingVisibilitySet.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Registry/componentRegistry.h"

namespace CullingVisibilityBuilder {

// CullingComponentを持つEntityだけをView単位で判定する。
// CullingComponentなしEntityは常時描画候補であり、この集合へは登録しない。
inline void BuildView(
	CullingVisibilitySet& visibility,
	CullingViewKey view,
	const CullingFrustum& frustum,
	ComponentRegistry& components,
	size_t visibleReserve,
	bool allowRuntimeGrowth = true
){
	visibility.BeginView(view, allowRuntimeGrowth);
	visibility.ReserveView(view, visibleReserve);

	const auto entities =
		components.FindEntitiesWithComponent<CullingComponent>();
	for(Entity entity : entities){
		if(components.HasComponent<DisabledComponent>(entity)) continue;
		if(components.HasComponent<HiddenComponent>(entity)) continue;

		const CullingComponent* culling =
			components.GetComponent<CullingComponent>(entity);
		if(!culling) continue;

		// Bounds未生成時は安全側へ倒し、可視候補として残す。
		if(!culling->boundsValid ||
			CullingMath::IntersectsFrustum(culling->worldBounds, frustum)){
			if(!visibility.SetVisible(view, entity) &&
				visibility.IsViewOverflowed(view)){
				// 部分的な可視集合は誤Cullingを起こすため破棄し、
				// HasView=falseの全描画Fallbackへ戻す。
				break;
			}
		}
	}
}

// View間で共有する1 Frame分のCulling候補（Entity + World Bounds）。
// BuildViewはView毎にComponentRegistryを走査する（Debugでは1 View数十ms）。Shadowは
// Light / Cascade毎にViewを作るため、候補抽出をFrame（Packet Generation）単位で1回にし、
// 各ViewはFrustum判定だけを行う。判定結果はBuildViewと同一。
struct CullingCandidate {
	Entity entity{};
	EntityAABB worldBounds{};
	bool boundsValid = false;
};

struct CullingCandidateList {
	const ComponentRegistry* registry = nullptr;
	std::uint64_t serial = 0;
	// CullingBoundsIncremental::ContentRevision (0 = 追跡なし。毎Frame作り直す)。
	std::uint64_t contentRevision = 0;
	bool valid = false;
	std::vector<CullingCandidate> items;
};

inline void BuildCandidates(
	CullingCandidateList& list,
	ComponentRegistry& components,
	std::uint64_t serial
){
	list.registry = &components;
	list.serial = serial;
	list.valid = true;
	list.items.clear();
	const auto entities =
		components.FindEntitiesWithComponent<CullingComponent>();
	list.items.reserve(entities.size());
	for(Entity entity : entities){
		if(components.HasComponent<DisabledComponent>(entity)) continue;
		if(components.HasComponent<HiddenComponent>(entity)) continue;
		const CullingComponent* culling =
			components.GetComponent<CullingComponent>(entity);
		if(!culling) continue;
		list.items.push_back({entity, culling->worldBounds, culling->boundsValid});
	}
}

// BuildViewと同じ判定を、事前抽出した候補に対して行う。
inline void BuildViewFromCandidates(
	CullingVisibilitySet& visibility,
	CullingViewKey view,
	const CullingFrustum& frustum,
	const CullingCandidateList& candidates,
	size_t visibleReserve,
	bool allowRuntimeGrowth = true
){
	visibility.BeginView(view, allowRuntimeGrowth);
	visibility.ReserveView(view, visibleReserve);
	for(const CullingCandidate& candidate : candidates.items){
		if(!candidate.boundsValid ||
			CullingMath::IntersectsFrustum(candidate.worldBounds, frustum)){
			if(!visibility.SetVisible(view, candidate.entity) &&
				visibility.IsViewOverflowed(view)){
				break;
			}
		}
	}
}

// Visibility Viewがまだ構築されていない場合も安全側へ倒す。
inline bool ShouldRender(
	const CullingVisibilitySet& visibility,
	CullingViewKey view,
	Entity entity,
	const ComponentRegistry& components
){
	if(!components.HasComponent<CullingComponent>(entity)) return true;
	if(!visibility.HasView(view)) return true;
	return visibility.IsVisible(view, entity);
}

} // namespace CullingVisibilityBuilder
