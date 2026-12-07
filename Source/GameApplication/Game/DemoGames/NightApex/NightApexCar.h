#pragma once

#include "Scene/Schema/ComponentSchema.h"

// NIGHT APEX: per-car script. It only receives PhysX trigger / contact callbacks for its chassis and
// queues them; NightApexRace owns the simulation loop so every car steps in a fixed order.

#include "Game/DemoGames/Common/DemoGameKit.h"

#include <cstdlib>
#include <string>
#include <vector>

class NightApexCar : public CustomScriptComponent {
public:
	NightApexCar() : CustomScriptComponent("NightApexCar") {}

	std::string driver = "ai"; // "player" or "ai"
	float skill = 1.0f;        // AI corner-speed scale
	float lane = 0.0f;         // AI preferred lateral offset (m, + = right)

	// Queued by the physics callbacks, consumed by NightApexRace.
	std::vector<int> pendingCheckpoints;
	float pendingImpact = 0.0f;
	Vector3 pendingImpactPoint;

	YAML::Node encode() override {
		YAML::Node node;
		node["Driver"] = driver;
		node["Skill"] = skill;
		node["Lane"] = lane;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Driver"]) driver = node["Driver"].as<std::string>();
		if(node["Skill"]) skill = node["Skill"].as<float>();
		if(node["Lane"]) lane = node["Lane"].as<float>();
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("NightApexCar driver=%s skill=%.2f lane=%.1f", driver.c_str(), skill, lane);
	}

	bool IsPlayer() const { return driver == "player"; }

	void OnTriggerEnter(const HitInfo& hit) override {
		const NameComponent* name = ComponentRef<NameComponent>(hit.other).TryGet();
		if(!name) return;
		static constexpr char prefix[] = "Checkpoint ";
		if(name->name.rfind(prefix, 0) != 0) return;
		const int index = std::atoi(name->name.c_str() + sizeof(prefix) - 1);
		pendingCheckpoints.push_back(index);
	}

	void OnCollisionEnter(const HitInfo& hit) override {
		const float impulse = hit.impulse.length();
		if(impulse > pendingImpact) {
			pendingImpact = impulse;
			pendingImpactPoint = hit.point;
		}
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<NightApexCar>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Night Apex race car.";
	desc.Add({
		sc::NameEnum("Driver", { "ai", "player" }),
		sc::Float("Skill", "AI corner-speed scale."),
		sc::Float("Lane", "AI preferred lateral offset (+ = right).").Units("m"),
	});
}
