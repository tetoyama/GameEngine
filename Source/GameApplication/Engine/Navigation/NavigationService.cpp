// =======================================================================
//
// NavigationService.cpp
//
// =======================================================================
#include "NavigationService.h"

#include <chrono>
#include <mutex>
#include <string>

#include "DebugTools/DebugSystem.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Physic/physicSystem.h"
#include "Scene/sceneManager.h"

namespace {
NavigationService* g_navigation = nullptr;

nav::Point ToPoint(const float* value){ return { value[0], value[1], value[2] }; }
void Store(const nav::Point& point, float* out){
	out[0] = point.x;
	out[1] = point.y;
	out[2] = point.z;
}
} // namespace

// Script から呼ばれる関数。DLL 境界なので例外を外へ出さない (noexcept)。
struct NavigationScriptTable {
	static uint32_t Build(const ScriptNavBuildDesc* desc) noexcept {
		if(!g_navigation || !desc || desc->structSize < sizeof(ScriptNavBuildDesc)) return 0;
		return g_navigation->Build(*desc);
	}
	static void Clear() noexcept {
		if(!g_navigation) return;
		std::unique_lock lock(g_navigation->m_mutex);
		g_navigation->m_grid.Clear();
	}
	static uint8_t Ready() noexcept {
		if(!g_navigation) return 0;
		std::shared_lock lock(g_navigation->m_mutex);
		return g_navigation->m_grid.Ready();
	}
	static uint8_t FindPath(const float* from, const float* to, float* points, uint32_t capacity, uint32_t* count) noexcept {
		if(count) *count = 0;
		if(!g_navigation || !from || !to || (!points && capacity > 0)) return 0;
		std::vector<nav::Point> path;
		std::shared_lock lock(g_navigation->m_mutex);
		const nav::PathStatus status = g_navigation->m_grid.FindPath(ToPoint(from), ToPoint(to), path);
		if(count) *count = static_cast<uint32_t>(path.size());
		for(uint32_t i = 0; i < capacity && i < path.size(); ++i) Store(path[i], points + i * 3);
		return static_cast<uint8_t>(status);
	}
	static uint8_t Nearest(const float* position, float range, float* out) noexcept {
		if(!g_navigation || !position || !out) return 0;
		std::shared_lock lock(g_navigation->m_mutex);
		nav::Point point;
		if(!g_navigation->m_grid.Nearest(ToPoint(position), range, point)) return 0;
		Store(point, out);
		return 1;
	}
	static uint8_t WalkStraight(const float* from, const float* to, float* hit) noexcept {
		if(!g_navigation || !from || !to) return 0;
		std::shared_lock lock(g_navigation->m_mutex);
		nav::Point point;
		const bool clear = g_navigation->m_grid.WalkStraight(ToPoint(from), ToPoint(to), &point);
		if(hit) Store(point, hit);
		return clear;
	}
	static uint8_t RandomPoint(const float* center, float radius, float* out) noexcept {
		if(!g_navigation || !center || !out) return 0;
		std::unique_lock lock(g_navigation->m_mutex);
		uint32_t& state = g_navigation->m_random; // xorshift32
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		nav::Point point;
		if(!g_navigation->m_grid.RandomReachable(ToPoint(center), radius, static_cast<float>(state >> 8) / 16777216.0f, point)) return 0;
		Store(point, out);
		return 1;
	}
	static void SetBlocker(uint64_t id, const float* center, float radius, float height) noexcept {
		if(!g_navigation || !center) return;
		std::unique_lock lock(g_navigation->m_mutex);
		g_navigation->m_grid.SetBlocker(id, ToPoint(center), radius, height);
	}
	static void RemoveBlocker(uint64_t id) noexcept {
		if(!g_navigation) return;
		std::unique_lock lock(g_navigation->m_mutex);
		g_navigation->m_grid.RemoveBlocker(id);
	}
};

const ScriptNavigationAPI* NavigationService::ScriptTable(){
	static const ScriptNavigationAPI table = {
		sizeof(ScriptNavigationAPI), &NavigationScriptTable::Build, &NavigationScriptTable::Clear, &NavigationScriptTable::Ready,
		&NavigationScriptTable::FindPath, &NavigationScriptTable::Nearest, &NavigationScriptTable::WalkStraight, &NavigationScriptTable::RandomPoint,
		&NavigationScriptTable::SetBlocker, &NavigationScriptTable::RemoveBlocker,
	};
	return &table;
}

NavigationService::NavigationService(){ g_navigation = this; }
NavigationService::~NavigationService(){ if(g_navigation == this) g_navigation = nullptr; }

void NavigationService::Shutdown(){
	std::unique_lock lock(m_mutex);
	m_grid.Clear();
	m_scenes = nullptr;
}

void NavigationService::Update(){
	if(!m_scenes || m_scenes->State != SceneManagerState::Stopped) return;
	std::unique_lock lock(m_mutex);
	if(m_grid.Ready()) m_grid.Clear();
}

uint32_t NavigationService::Build(const ScriptNavBuildDesc& desc){
	PhysicSystem* physics = m_scenes && m_scenes->GetContext()->systemRegistry
		? m_scenes->GetContext()->systemRegistry->GetSystem<PhysicSystem>() : nullptr;
	if(!physics || !physics->GetScene()) return 0;
	const auto start = std::chrono::steady_clock::now();

	nav::Settings settings;
	settings.min = ToPoint(desc.min);
	settings.max = ToPoint(desc.max);
	settings.cellSize = desc.cellSize;
	settings.agentRadius = desc.agentRadius;
	settings.agentHeight = desc.agentHeight;
	settings.maxStep = desc.maxStep;
	settings.maxSlopeDegrees = desc.maxSlopeDegrees;

	PhysicsQueryFilter filter;
	filter.Layers(desc.layerMask).StaticOnly();
	const Vector3 down(0.0f, -1.0f, 0.0f);
	std::vector<PhysicsQueryHit> hits;
	const auto surfaces = [&](float x, float z, std::vector<nav::Surface>& out){
		// 三角形メッシュは 1 回の Raycast で一番上の面しか返さないので、見つけた面の下からもう一度調べる。
		float y = settings.max.y;
		for(int floor = 0; floor < 64 && y > settings.min.y; ++floor){
			hits.clear();
			physics->RaycastAll(Vector3(x, y, z), down, y - settings.min.y, hits, filter);
			float highest = settings.min.y;
			bool found = false;
			for(const PhysicsQueryHit& hit : hits){
				if(hit.distance < 1e-3f) continue; // Collider の中から始まった
				out.push_back({ hit.point.y, hit.normal.y });
				highest = (std::max)(highest, hit.point.y);
				found = true;
			}
			if(!found) break;
			y = highest - settings.agentHeight; // 次の階との間に体が入る高さは必ずある
		}
	};
	// 足元から maxStep までは段差として登れるので、体はその上だけを見る。
	const float bodyHeight = settings.agentHeight - settings.maxStep;
	const float halfHeight = (std::max)(bodyHeight * 0.5f - settings.agentRadius, 0.01f);
	const PhysicsQueryShape body = PhysicsQueryShape::Capsule(settings.agentRadius, halfHeight);
	const auto standable = [&](const nav::Point& foot){
		return !physics->OverlapAny(body, Vector3(foot.x, foot.y + settings.maxStep + settings.agentRadius + halfHeight, foot.z), filter);
	};

	std::unique_lock lock(m_mutex);
	const bool built = m_grid.Build(settings, surfaces, standable);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	if(m_debug){
		if(built) m_debug->Info("built " + std::to_string(m_grid.NodeCount()) + " walkable cells in " + std::to_string(static_cast<int>(ms)) + " ms", "Navigation");
		else m_debug->Error("build failed: no walkable static collider in the bounds, or the settings are invalid", "Navigation");
	}
	return built ? static_cast<uint32_t>(m_grid.NodeCount()) : 0;
}
