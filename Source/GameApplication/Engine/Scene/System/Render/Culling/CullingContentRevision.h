// =======================================================================
//
// CullingContentRevision.h
//
// ISSUE-052: CullingComponent の内容 (Bounds / boundsValid) と対象集合の Revision。
// CullingBoundsIncremental (Bounds.Update) が進め、View Culling の候補一覧
// (RenderPacketViewCulling::CullingCandidateCache) が作り直しの判定に使う。
// Component headerに依存しないよう、Registry attachmentだけをここに置く。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>

#include "Scene/ChangeTracking/ChangeTrackingSettings.h"
#include "Scene/Registry/componentRegistry.h"

namespace CullingContentRevision {

struct State {
	bool valid = false;
	std::uint64_t registryStructureVersion = 0;
	std::uint64_t entityStructureVersion = 0;
	std::uint64_t revision = 0;
};

// 全Registryで一意な値 (Scene再読込で同じアドレスのRegistryが作られても衝突しない)。
inline std::uint64_t Next() noexcept {
	static std::atomic<std::uint64_t> counter{0};
	return ++counter;
}

// Bounds.Updateが今の構造に対して内容を更新した後に呼ぶ。
inline void Publish(ComponentRegistry& components, bool contentChanged){
	State& state = components.GetOrCreateAttachment<State>();
	const std::uint64_t registryVersion = components.GetRegistryStructureVersion();
	const std::uint64_t entityVersion = components.GetEntityStructureVersion();
	if(!state.valid || contentChanged ||
		state.registryStructureVersion != registryVersion ||
		state.entityStructureVersion != entityVersion){
		state.revision = Next();
	}
	state.registryStructureVersion = registryVersion;
	state.entityStructureVersion = entityVersion;
	state.valid = true;
}

inline void Invalidate(ComponentRegistry& components){
	components.GetOrCreateAttachment<State>().valid = false;
}

// 差分更新が有効で、Boundsが今の構造に対して更新済みなら内容Revision (0以外)。
// 0なら利用側は従来どおり毎Frame作り直す。
inline std::uint64_t Get(ComponentRegistry& components){
	if(!ChangeTracking::Enabled()) return 0;
	const State& state = components.GetOrCreateAttachment<State>();
	if(!state.valid ||
		state.registryStructureVersion != components.GetRegistryStructureVersion() ||
		state.entityStructureVersion != components.GetEntityStructureVersion()){
		return 0;
	}
	return state.revision;
}

} // namespace CullingContentRevision
