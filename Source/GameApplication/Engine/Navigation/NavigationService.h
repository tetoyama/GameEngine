// =======================================================================
//
// NavigationService.h
//
// 今の Scene の経路探索 (Module "engine.navigation")。床と壁は動かない Collider から PhysicSystem の Raycast / Overlap で調べる。
// Scene ごとに Script が build を呼ぶ (Scene を切り替えたら作り直す)。再生を止めると消える。
//
// 複数の Script が並列に動いても使えるよう、探すのは共有ロック、作る / 塞ぐのは排他ロック。
//
// =======================================================================
#pragma once

#include <shared_mutex>

#include "Navigation/NavGrid.h"
#include "Navigation/NavigationScriptAPI.h"
#include "Service/IService.h"

class DebugLogService;
class SceneManager;

class NavigationService final : public IService {
public:
	NavigationService();
	~NavigationService() override;

	void Initialize(SceneManager* scenes, DebugLogService* debug){ m_scenes = scenes; m_debug = debug; }
	void Update();
	void Shutdown() override;

	uint32_t Build(const ScriptNavBuildDesc& desc);

	static const ScriptNavigationAPI* ScriptTable();

private:
	friend struct NavigationScriptTable;
	SceneManager* m_scenes = nullptr;
	DebugLogService* m_debug = nullptr;
	mutable std::shared_mutex m_mutex;
	nav::NavGrid m_grid;
	uint32_t m_random = 0x9E3779B9u;
};
