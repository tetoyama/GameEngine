// =======================================================================
//
// FootIKSystem.h
//
// FootIKComponent: 計算済みの骨の姿勢 (evaluatedBones) を、GPU へ送る前に地面へ合わせて直す。
//
// =======================================================================
#pragma once

#include "Interface/ISystem.h"

struct SceneManagerContext;

class FootIKSystem : public ISystem {
public:
	explicit FootIKSystem(SceneManagerContext* context) : m_context(context) {}
	const char* GetSystemName() const override { return "FootIKSystem"; }
	void RegisterTasks(SystemScheduleBuilder& builder) override;

private:
	void Solve(float deltaTime);
	SceneManagerContext* m_context;
};
