// =======================================================================
//
// TilemapSystem.h
//
// 2D: 変わったタイルマップのメッシュを作り直し (TilemapComponent)、
// 遊んでいる間はコマ送りアニメーションを進める (SpriteAnimatorComponent)。
//
// =======================================================================
#pragma once

#include "Interface/ISystem.h"

struct SceneManagerContext;

class TilemapSystem : public ISystem {
public:
	explicit TilemapSystem(SceneManagerContext* context) : m_context(context) {}
	const char* GetSystemName() const override { return "TilemapSystem"; }
	void RegisterTasks(SystemScheduleBuilder& builder) override;

private:
	void BuildMeshes();
	void Animate(float deltaTime);
	SceneManagerContext* m_context;
};
