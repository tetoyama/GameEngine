// =======================================================================
//
// PhysicsProbe.h
//
// Verification script (ISSUE-062): logs its entity's position, distance to a
// reference point, joint state and OnJointBreak events as
//   [probe] <label> t=1.50 pos=(x,y,z) dist=2.000 joint=active
//   [probe] <label> OnJointBreak type=Fixed owner=12 connected=11 step=63
//   [probe] <label> t=6.00 done pos=(...) dist=... joint=broken
// so Template ExpectLog patterns can check joints and pushed bodies in a
// deterministic --play run (1 frame = 1 fixed step, see Tools/Verify/README.md).
//
// =======================================================================
#pragma once

#include <cstdio>
#include <string>

#include "Component/CustomScriptComponent.h"
#include "Component/transformComponent.h"
#include "Component/PhysicsJointComponent.h"
#include "DebugTools/DebugSystem.h"

class PhysicsProbe : public CustomScriptComponent {
	BEGIN_REFLECT(PhysicsProbe)
		REFLECT_FIELD(std::string, label, std::string("probe"))
		REFLECT_FIELD(Vector3, reference, Vector3(0.0f, 0.0f, 0.0f))
		REFLECT_FIELD(float, logInterval, 1.0f)   // seconds of FixedUpdate time between lines (<= 0: none)
		REFLECT_FIELD(float, duration, 6.0f)      // "done" line at this time

public:
	YAML::Node encode() override {
		YAML::Node node;
		ENCODE_FIELDS(node);
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override {
		DECODE_FIELDS(node);
		return true;
	}

	void inspector(SceneContext*) override {
		ImGui::Text("Physics Probe");
		INSPECTOR_FIELDS();
		ImGui::Text("t = %.2f  breaks = %d", time, breaks);
	}

	void OnStart() override {
		time = 0.0f;
		breaks = 0;
		done = false;
	}

	void OnFixedUpdate(float dt) override {
		if(dt <= 0.0f || done) return;
		const float previous = time;
		time += dt;
		if(logInterval > 0.0f &&
			static_cast<int>(previous / logInterval) != static_cast<int>(time / logInterval)){
			Log("");
		}
		if(time >= duration){
			done = true;
			Log("done ");
		}
	}

	void OnJointBreak(const JointBreakInfo& info) override {
		++breaks;
		char line[192];
		std::snprintf(line, sizeof(line), "[probe] %s OnJointBreak type=%s owner=%u connected=%u step=%llu",
			label.c_str(), PhysicsJointTypeName(info.type), info.jointOwner.GetEntityID().GetIndex(),
			info.connected.IsValid() ? info.connected.GetEntityID().GetIndex() : 0u,
			static_cast<unsigned long long>(info.step));
		Write(line);
	}

private:
	void Log(const char* prefix) {
		const TransformComponent* pose = GetComponent<TransformComponent>();
		if(!pose) return;
		const PhysicsJointComponent* joint = GetComponent<PhysicsJointComponent>();
		const char* jointState = !joint ? "none" : joint->broken ? "broken" : joint->pxJoint ? "active" : "pending";
		const Vector3 p = pose->position;
		char line[224];
		std::snprintf(line, sizeof(line), "[probe] %s t=%.2f %spos=(%.2f,%.2f,%.2f) dist=%.3f joint=%s",
			label.c_str(), time, prefix, p.x, p.y, p.z, (p - reference).length(), jointState);
		Write(line);
	}

	void Write(const char* line) {
		SceneContext* context = m_ref.GetScene();
		if(!context || !context->manager || !context->manager->debug) return;
		context->manager->debug->LOG_INFO(line);
	}

	float time = 0.0f;
	int breaks = 0;
	bool done = false;
};
