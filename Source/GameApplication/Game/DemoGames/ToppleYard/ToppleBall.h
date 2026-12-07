#pragma once

#include "Scene/Schema/ComponentSchema.h"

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

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<ToppleBall>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Topple Yard ball marker.";
}
