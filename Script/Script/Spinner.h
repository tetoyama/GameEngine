#pragma once

// その場で回り、ふわふわ上下する飾り。拾える物などに付ける。

#include "Scene/Interface/IScriptComponent.h"
#include "Scene/Component/transformComponent.h"
#include "ScriptRegistry.h"

#include <cmath>

class Spinner : public IScriptComponent {

	const char* GetScriptName() const override { return "Spinner"; }

	BEGIN_SCRIPT_REFLECT(Spinner)
		SCRIPT_REFLECT_FIELD(float, turns, 0.4f, ScriptTooltip("Turns per second"))
		SCRIPT_REFLECT_FIELD(float, bob, 0.08f, ScriptTooltip("How far it floats up and down (m)"))

public:
	Spinner(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override { if(const auto* transform = GetComponent<TransformComponent>()) m_base = transform->position.y; }
	void OnUpdate(float dt) override {
		auto* transform = GetComponent<TransformComponent>();
		if(!transform) return;
		m_time += dt;
		transform->AddRotationY(turns * 6.2831853f * dt);
		transform->position.y = m_base + std::sin(m_time * 2.4f) * bob;
	}

private:
	float m_base = 0.0f, m_time = 0.0f;
};
REGISTER_SCRIPT("Spinner", Spinner)
