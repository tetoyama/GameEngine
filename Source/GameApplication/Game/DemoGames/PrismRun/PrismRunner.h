#pragma once

// PRISM RUN: script on the player sphere. It only queues PhysX trigger / contact callbacks;
// PrismRunGame consumes them in its fixed step.

#include "Game/DemoGames/Common/DemoGameKit.h"

#include <string>
#include <vector>

class PrismRunner : public CustomScriptComponent {
public:
	PrismRunner() : CustomScriptComponent("PrismRunner") {}

	struct TouchEvent {
		std::string name;
		EntityRef entity;
	};
	std::vector<TouchEvent> pendingTriggers;
	float pendingImpact = 0.0f;
	Vector3 pendingImpactPoint;

	YAML::Node encode() override { return YAML::Node(YAML::NodeType::Map); }
	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		(void)node;
		return true;
	}
	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("PrismRunner pending=%d", static_cast<int>(pendingTriggers.size()));
	}

	void OnTriggerEnter(const HitInfo& hit) override {
		const NameComponent* name = ComponentRef<NameComponent>(hit.other).TryGet();
		if(!name) return;
		pendingTriggers.push_back({name->name, hit.other});
	}

	void OnCollisionEnter(const HitInfo& hit) override {
		const float impulse = hit.impulse.length();
		if(impulse > pendingImpact) {
			pendingImpact = impulse;
			pendingImpactPoint = hit.point;
		}
	}
};
