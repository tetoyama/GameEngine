// =======================================================================
//
// LodRuntime.h
//
// ISSUE-064: LODGroupComponent を描画判定用の表へ変換し、View ごとの LOD 判定を提供する。
//
//   ・Synchronize (RenderSystem::Draw の先頭、Main Thread) で全 Active Scene の LOD Group を走査し、
//     Member Entity → (Group, Level Mask) の表と Group ごとの選択入力を作る。
//   ・描画側は View (LodViewParams) を渡して Member の可否を問い合わせる。Packet は変更しない。
//   ・Revision は表の内容 (Member 集合・閾値・中心・サイズ) が変わったときだけ進む。
//     GPU Culling の Instance データ (StaticBatchGpuCullingResources) はこれを見て作り直す。
//
//   描画 Thread からの問い合わせは Synchronize の後に読むだけ (書き込みは統計の atomic のみ)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>

#include "Scene/Entity/Entity.h"
#include "LodSelection.h"

class SceneManager;

namespace LodRuntime {

struct GroupRecord {
	LodGroupParams params;
	std::uint32_t sceneContextID = 0;
	Entity owner{};
	// Editor Gizmo 用の Group Bounds (World AABB、自動サイズ時のみ有効)。
	float boundsMin[3] = {0.0f, 0.0f, 0.0f};
	float boundsMax[3] = {0.0f, 0.0f, 0.0f};
	bool boundsValid = false;
};

struct MemberRecord {
	std::uint32_t groupIndex = 0;
	std::uint32_t levelMask = 0;
};

struct Statistics {
	std::uint32_t groupCount = 0;
	std::uint32_t memberCount = 0;
	std::uint64_t revision = 0;
};

// Frame 統計 (Perf Counter 用)。
struct FrameCounters {
	std::atomic<std::uint32_t> lodCulled{0};
	std::atomic<std::uint32_t> fading{0};
	std::atomic<std::uint32_t> drawn{0};
};

// 問い合わせは Smoke Test 等 Engine 外からも使えるよう header-only (inline の関数内 static = 1 実体)。
// Synchronize だけが Scene 型に依存するため LodRuntime.cpp に置く。
struct State {
	LodGlobalParams settings;
	std::vector<GroupRecord> groups;
	std::unordered_map<std::uint64_t, MemberRecord> members;
	std::uint64_t contentHash = 0;
	std::uint64_t revision = 1;
	LodViewParams mainView;
	FrameCounters counters;
};

inline State& Instance(){
	static State state;
	return state;
}

inline std::uint64_t MemberKey(std::uint32_t sceneContextID, Entity entity) noexcept {
	return (entity.GetPackedValue() * 0x9e3779b97f4a7c15ull) ^ sceneContextID;
}

// --lod on|off|force=N、Editor UI。
inline LodGlobalParams& Settings(){ return Instance().settings; }

// 1 Frame に 1 回 (描画前、Main Thread)。LodRuntime.cpp。
void Synchronize(SceneManager& sceneManager);

// 表を空にする。
inline void Reset(){
	State& state = Instance();
	state.groups.clear();
	state.members.clear();
	if(state.contentHash != 0){
		state.contentHash = 0;
		++state.revision;
	}
}

// Test / Tool 用: Group を直接登録する (Synchronize と同じ表を作る)。
inline std::uint32_t RegisterGroupForTest(const LodGroupParams& params, std::uint32_t sceneContextID){
	State& state = Instance();
	GroupRecord record;
	record.params = params;
	record.sceneContextID = sceneContextID;
	state.groups.push_back(record);
	++state.revision;
	return static_cast<std::uint32_t>(state.groups.size() - 1);
}
inline void RegisterMemberForTest(std::uint32_t sceneContextID, Entity entity, std::uint32_t groupIndex, std::uint32_t levelMask){
	MemberRecord& member = Instance().members[MemberKey(sceneContextID, entity)];
	member.groupIndex = groupIndex;
	member.levelMask |= levelMask;
}

inline std::uint64_t Revision(){ return Instance().revision; }
inline bool HasGroups(){ return !Instance().groups.empty(); }

inline Statistics GetStatistics(){
	const State& state = Instance();
	Statistics statistics;
	statistics.groupCount = static_cast<std::uint32_t>(state.groups.size());
	statistics.memberCount = static_cast<std::uint32_t>(state.members.size());
	statistics.revision = state.revision;
	return statistics;
}

inline const GroupRecord* FindGroup(std::uint32_t groupIndex){
	const State& state = Instance();
	return groupIndex < state.groups.size() ? &state.groups[groupIndex] : nullptr;
}

inline const std::vector<GroupRecord>& Groups(){ return Instance().groups; }

inline const MemberRecord* FindMember(std::uint32_t sceneContextID, Entity entity){
	const State& state = Instance();
	if(state.members.empty()) return nullptr;
	const auto it = state.members.find(MemberKey(sceneContextID, entity));
	return it != state.members.end() ? &it->second : nullptr;
}

// 非 Member は {visible=true, dominant=true, fadeCode=0}。
inline LodMath::MemberDraw Evaluate(std::uint32_t sceneContextID, Entity entity, const LodViewParams& view){
	LodMath::MemberDraw draw;
	draw.visible = true;
	draw.dominant = true;
	const State& state = Instance();
	const MemberRecord* member = FindMember(sceneContextID, entity);
	if(!member || member->groupIndex >= state.groups.size()) return draw;
	const LodGroupParams& params = state.groups[member->groupIndex].params;
	const LodSelection selection = LodMath::Select(params, view, state.settings);
	return LodMath::EvaluateMember(selection, params.levelCount, member->levelMask);
}

// Dither を使えない経路用 (Hard switch)。
inline bool IsDominantVisible(std::uint32_t sceneContextID, Entity entity, const LodViewParams& view){
	if(!HasGroups()) return true;
	return Evaluate(sceneContextID, entity, view).dominant;
}

// 投影行列 (行ベクトル規約の XMMATRIX) と Camera 位置から View の LOD 入力を作る。
inline LodViewParams MakeView(const DirectX::XMFLOAT4& cameraPosition, const DirectX::XMMATRIX& projection){
	DirectX::XMFLOAT4X4 p{};
	DirectX::XMStoreFloat4x4(&p, projection);
	// 行ベクトル規約: 透視は _34 = 1 / _44 = 0、平行は _34 = 0 / _44 = 1。
	const bool orthographic = std::fabs(p._34) < 1.0e-6f && std::fabs(p._44 - 1.0f) < 1.0e-6f;
	return LodMath::MakeViewParams(cameraPosition.x, cameraPosition.y, cameraPosition.z, p._22, orthographic);
}

// 主 Camera の View。Editor の表示 (LODGroupComponent::debug*) に使う。
inline void SetMainView(const LodViewParams& view){ Instance().mainView = view; }
inline LodViewParams MainView(){ return Instance().mainView; }

// GPU Culling 用: Member の Hard switch 範囲 [minHeight, maxHeight) とグループ中心・サイズ。
struct GpuMemberRange {
	float center[3] = {0.0f, 0.0f, 0.0f};
	float size = 0.0f;
	float minHeight = -1.0f;
	float maxHeight = 3.0e38f;
	std::uint32_t levelMask = 0;
	std::uint32_t levelCount = 0;
};

// 非 Member なら false。
inline bool ResolveGpuMember(std::uint32_t sceneContextID, Entity entity, GpuMemberRange& range){
	const State& state = Instance();
	const MemberRecord* member = FindMember(sceneContextID, entity);
	if(!member || member->groupIndex >= state.groups.size()) return false;
	const LodGroupParams& params = state.groups[member->groupIndex].params;
	for(int axis = 0; axis < 3; ++axis) range.center[axis] = params.center[axis];
	range.size = params.size;
	range.levelMask = member->levelMask;
	range.levelCount = params.levelCount;
	if(params.forcedLevel >= 0){
		// Group の Preview: 選ばれた Level の Member だけ常に表示。
		const std::uint32_t level = (std::min)(static_cast<std::uint32_t>(params.forcedLevel), params.levelCount - 1);
		const bool visible = ((member->levelMask >> level) & 1u) != 0;
		range.minHeight = visible ? -1.0f : 3.0e38f;
		range.maxHeight = 3.0e38f;
		return true;
	}
	// Member が属する Level 範囲の和 (連続しない Mask は外側の範囲で近似。通常の LOD 構成では連続)。
	float minimum = 3.0e38f;
	float maximum = -1.0f;
	for(std::uint32_t level = 0; level < params.levelCount; ++level){
		if(((member->levelMask >> level) & 1u) == 0) continue;
		float levelMin = 0.0f, levelMax = 0.0f;
		LodMath::HardRange(params, level, levelMin, levelMax);
		minimum = (std::min)(minimum, levelMin);
		maximum = (std::max)(maximum, levelMax);
	}
	range.minHeight = minimum;
	range.maxHeight = maximum;
	return true;
}

inline FrameCounters& Counters(){ return Instance().counters; }

} // namespace LodRuntime
