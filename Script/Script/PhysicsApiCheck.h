#pragma once

// 検証用: PhysicsAPI の関数を実際のシーンで呼び、結果を "[physics-api] ..." とログに出す (CharacterPhysics の script-api)。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>

class PhysicsApiCheck : public IScriptComponent {

	const char* GetScriptName() const override { return "PhysicsApiCheck"; }

protected:
	void OnFixedUpdate(float dt) override;

private:
	void Check(const char* what, bool passed, const std::string& detail);

	int m_step = 0, m_passed = 0, m_failed = 0;
	int m_enters = 0, m_exits = 0;
	float m_enterNormal = 0.0f;
};
REGISTER_SCRIPT("PhysicsApiCheck", PhysicsApiCheck)
