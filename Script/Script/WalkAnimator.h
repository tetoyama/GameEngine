#pragma once

// 動いた速さを Animator の Speed (0 = 立ち、1 = 走り) へ渡し、進む向きへ体を回す。
// 何が動かしているか (操作 / 経路探索 / 物理) は問わない。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

class WalkAnimator : public IScriptComponent {

	const char* GetScriptName() const override { return "WalkAnimator"; }

	BEGIN_SCRIPT_REFLECT(WalkAnimator)
		SCRIPT_REFLECT_FIELD(float, runSpeed, 4.6f, ScriptRange(0.1f, 20.0f), ScriptTooltip("Speed (m/s) that plays the full run"))
		SCRIPT_REFLECT_FIELD(float, turnRate, 12.0f, ScriptRange(0.1f, 60.0f))

public:
	WalkAnimator(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;

private:
	Vector3 m_last;
	float m_speed = 0.0f;
};
REGISTER_SCRIPT("WalkAnimator", WalkAnimator)
