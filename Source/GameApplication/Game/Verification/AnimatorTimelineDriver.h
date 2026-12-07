#pragma once

#include "Scene/Schema/ComponentSchema.h"

// =======================================================================
//
// AnimatorTimelineDriver.h
//
// 検証用 (ISSUE-060, Templates/SkinnedAnimation の animator ケース): 同じ Entity の AnimatorComponent の
// Parameter を固定のタイムラインで操作し、受け取った Animation Event と State のスナップショットをログに出す。
// --play の lockstep (1 Frame = 1 Fixed Step) では、同じ Step に同じ操作が入るので結果が決まる。
//
//   - Component: AnimatorTimelineDriver
//     LogEvents: true
//     Timeline:
//       - {Time: 0.5, Op: SetFloat, Parameter: Speed, Value: 1}
//       - {Time: 1.5, Op: SetTrigger, Parameter: Jump}
//       - {Time: 2.0, Op: Snapshot}
//   Op: SetFloat / SetInt / SetBool / SetTrigger / ResetTrigger / SetLayerWeight (Layer, Value) / CrossFade (State, Layer, Value=秒) / Snapshot
//
// =======================================================================

#include "Engine/Scene/Component/AnimatorComponent.h"
#include "Engine/Scene/Component/CustomScriptComponent.h"
#include "Engine/Scene/Component/entityNameComponent.h"
#include "DebugTools/DebugSystem.h"

#include <cstdio>
#include <string>
#include <vector>

class AnimatorTimelineDriver : public CustomScriptComponent {
	BEGIN_REFLECT(AnimatorTimelineDriver)
		REFLECT_FIELD(bool, LogEvents, true)

public:
	struct Key {
		float time = 0.0f;
		std::string op;
		std::string parameter;
		std::string state;
		int layer = 0;
		float value = 0.0f;
	};

	YAML::Node encode() override {
		YAML::Node node;
		ENCODE_FIELDS(node);
		for(const Key& key : timeline){
			YAML::Node item;
			item["Time"] = key.time;
			item["Op"] = key.op;
			if(!key.parameter.empty()) item["Parameter"] = key.parameter;
			if(!key.state.empty()) item["State"] = key.state;
			if(key.layer != 0) item["Layer"] = key.layer;
			item["Value"] = key.value;
			node["Timeline"].push_back(item);
		}
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override {
		DECODE_FIELDS(node);
		timeline.clear();
		if(node["Timeline"] && node["Timeline"].IsSequence()){
			for(const YAML::Node& item : node["Timeline"]){
				Key key;
				if(item["Time"]) key.time = item["Time"].as<float>();
				if(item["Op"]) key.op = item["Op"].as<std::string>();
				if(item["Parameter"]) key.parameter = item["Parameter"].as<std::string>();
				if(item["State"]) key.state = item["State"].as<std::string>();
				if(item["Layer"]) key.layer = item["Layer"].as<int>();
				if(item["Value"]) key.value = item["Value"].as<float>();
				timeline.push_back(key);
			}
		}
		return true;
	}

	void inspector(SceneContext*) override {
		ImGui::Text("Animator Timeline Driver (%d keys)", static_cast<int>(timeline.size()));
		INSPECTOR_FIELDS();
	}

	void OnStart() override {
		animator = GetComponentRef<AnimatorComponent>();
		steps = 0;
		next = 0;
	}

	void OnFixedUpdate(float dt) override {
		++steps;
		const float now = static_cast<float>(steps) * dt;
		AnimatorComponent* target = animator.TryGet();
		if(!target) return;
		while(next < timeline.size() && timeline[next].time <= now + 1.0e-4f){
			Apply(*target, timeline[next], now);
			++next;
		}
	}

	void OnAnimationEvent(const AnimationEventInfo& event) override {
		if(!LogEvents) return;
		char line[256];
		std::snprintf(line, sizeof(line), " t=%.2f received %s state=%s layer=%d float=%.2f int=%d seq=%llu",
			Now(), event.name.c_str(), event.state.c_str(), event.layer, event.floatValue, event.intValue,
			static_cast<unsigned long long>(event.sequence));
		Log("[animator-driver] " + Label() + line);
	}

private:
	void Apply(AnimatorComponent& target, const Key& key, float now) {
		bool ok = true;
		if(key.op == "SetFloat") ok = target.SetFloat(key.parameter, key.value);
		else if(key.op == "SetInt") ok = target.SetInt(key.parameter, static_cast<int32_t>(key.value));
		else if(key.op == "SetBool") ok = target.SetBool(key.parameter, key.value != 0.0f);
		else if(key.op == "SetTrigger") ok = target.SetTrigger(key.parameter);
		else if(key.op == "ResetTrigger") ok = target.ResetTrigger(key.parameter);
		else if(key.op == "SetLayerWeight") ok = target.SetLayerWeight(key.layer, key.value);
		else if(key.op == "CrossFade") ok = target.CrossFade(key.state, key.value, key.layer);
		else if(key.op == "Snapshot") {
			std::string text;
			const int layers = target.IsReady() ? target.GetRuntime().LayerCount() : 0;
			for(int layer = 0; layer < layers; ++layer) {
				char part[160];
				std::snprintf(part, sizeof(part), " layer%d=%s transition=%d progress=%.2f",
					layer, std::string(target.GetCurrentStateName(layer)).c_str(), target.IsInTransition(layer) ? 1 : 0,
					target.GetTransitionProgress(layer));
				text += part;
			}
			char line[96];
			std::snprintf(line, sizeof(line), " t=%.2f snapshot", now);
			Log("[animator-driver] " + Label() + line + text);
			return;
		}
		else ok = false;
		if(LogEvents) {
			char line[160];
			std::snprintf(line, sizeof(line), " t=%.2f %s %s value=%.2f%s", now, key.op.c_str(),
				key.parameter.empty() ? key.state.c_str() : key.parameter.c_str(), key.value, ok ? "" : " FAILED");
			Log("[animator-driver] " + Label() + line);
		}
	}

	float Now() const {
		return animator.IsValid() && animator.TryGet() ? animator.TryGet()->GetTime() : 0.0f;
	}

	std::string Label() const {
		SceneContext* context = m_ref.GetScene();
		if(context && context->component) {
			if(const NameComponent* name = context->component->GetComponent<NameComponent>(m_ref.GetEntityID())) {
				return "'" + name->name + "'";
			}
		}
		return "entity";
	}

	void Log(const std::string& message) const {
		SceneContext* context = m_ref.GetScene();
		if(!context || !context->manager || !context->manager->debug) return;
		context->manager->debug->LOG_INFO(message);
	}

	std::vector<Key> timeline;
	ComponentRef<AnimatorComponent> animator;
	size_t steps = 0;
	size_t next = 0;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<AnimatorTimelineDriver>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.description = "Verification: drives an Animator from a timeline of parameter operations.";
	desc.Add(sc::Array("Timeline", sc::ItemObject({
		sc::Float("Time").Units("s"),
		sc::NameEnum("Op", { "SetFloat", "SetInt", "SetBool", "SetTrigger", "ResetTrigger", "SetLayerWeight", "CrossFade", "Snapshot" }),
		sc::String("Parameter").Conditional(),
		sc::String("State").Conditional(),
		sc::Int("Layer").Conditional(),
		sc::Float("Value"),
	}), "Operations in time order.").Conditional());
}
