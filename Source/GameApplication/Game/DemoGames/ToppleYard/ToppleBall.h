#pragma once

// TOPPLE YARD: script on each cannon ball. Queues the strongest contact of the step for ToppleYardGame
// (dust burst + impact sound scaled by the impulse).

#include "Game/DemoGames/Common/DemoGameKit.h"

class ToppleBall : public CustomScriptComponent {
public:
	ToppleBall() : CustomScriptComponent("ToppleBall") {}

	float pendingImpulse = 0.0f;
	Vector3 pendingPoint;
	int contacts = 0;

	YAML::Node encode() override { return YAML::Node(YAML::NodeType::Map); }
	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		(void)node;
		return true;
	}
	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("ToppleBall contacts=%d", contacts);
	}

	void OnCollisionEnter(const HitInfo& hit) override {
		++contacts;
		const float impulse = hit.impulse.length();
		if(impulse > pendingImpulse) {
			pendingImpulse = impulse;
			pendingPoint = hit.point;
		}
	}
};
