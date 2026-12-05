#pragma once

// Deterministic script for hidden `--play` verification runs. The scene's
// AssemblyArenaGame component carries an `Autopilot` list; each entry is one
// operation, executed in order on the fixed step:
//
//   build-mode:  {Op: select, Part: wheel}  {Op: cursor, X: 2, Y: 1, Z: 0}
//                {Op: rotate, Rot: 1}  {Op: symmetry, On: true}  {Op: place}
//                {Op: remove}  {Op: undo}  {Op: redo}
//                {Op: save, Path: ...}  {Op: load, Path: ...}  {Op: wait, Seconds: 1}
//   mode:        {Op: play}  {Op: build}
//   driving:     {Op: drive, X: 0, Z: 40, Speed: 9, Boost: false}  {Op: stop, X: 0, Z: 56}
//                {Op: attack, Target: Bulwark, Cells: [[0,2,0]], Timeout: 10}
//                {Op: fire, Seconds: 1}
//   camera:      {Op: camera, X:.., Y:.., Z:.., TX:.., TY:.., TZ:..}  {Op: chase}
//   end:         {Op: done}

#include "Game/AssemblyArena/Core/AssemblyMath.h"
#include "Game/AssemblyArena/Runtime/VehicleDynamics.h"

#include "Backends/yaml-cpp/yaml.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace AssemblyArena::Runtime {

struct AutopilotOp {
	std::string op;
	std::string text;      // part type, target name, path
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float tx = 0.0f;
	float ty = 0.0f;
	float tz = 0.0f;
	float speed = 8.0f;
	float seconds = 0.0f;
	int rotation = 0;
	bool flag = false;
	std::vector<Int3> cells;
};

inline std::vector<AutopilotOp> ParseAutopilot(const YAML::Node& node) {
	std::vector<AutopilotOp> ops;
	if(!node || !node.IsSequence()) return ops;
	auto number = [](const YAML::Node& entry, const char* key, float fallback){
		return entry[key] ? entry[key].as<float>() : fallback;
	};
	for(const YAML::Node& entry : node){
		if(!entry.IsMap() || !entry["Op"]) continue;
		AutopilotOp op;
		op.op = entry["Op"].as<std::string>();
		if(entry["Part"]) op.text = entry["Part"].as<std::string>();
		if(entry["Target"]) op.text = entry["Target"].as<std::string>();
		if(entry["Path"]) op.text = entry["Path"].as<std::string>();
		op.x = number(entry, "X", 0.0f);
		op.y = number(entry, "Y", 0.0f);
		op.z = number(entry, "Z", 0.0f);
		op.tx = number(entry, "TX", 0.0f);
		op.ty = number(entry, "TY", 0.0f);
		op.tz = number(entry, "TZ", 0.0f);
		op.speed = number(entry, "Speed", 8.0f);
		op.seconds = number(entry, "Seconds", number(entry, "Timeout", 0.0f));
		op.rotation = entry["Rot"] ? entry["Rot"].as<int>() : 0;
		op.flag = entry["On"] ? entry["On"].as<bool>() : (entry["Boost"] ? entry["Boost"].as<bool>() : false);
		if(entry["Cells"] && entry["Cells"].IsSequence()){
			for(const YAML::Node& cell : entry["Cells"]){
				if(cell.IsSequence() && cell.size() >= 3){
					op.cells.push_back({cell[0].as<int>(), cell[1].as<int>(), cell[2].as<int>()});
				}
			}
		}
		ops.push_back(std::move(op));
	}
	return ops;
}

// Steering toward a point on the ground: proportional heading and speed control.
struct AutopilotSteering {
	static DriveInput Toward(const Vector3& position, const Vector3& forward, float forwardSpeed,
		const Vector3& target, float targetSpeed) {
		DriveInput input;
		Vector3 toTarget = target - position;
		toTarget.y = 0.0f;
		Vector3 heading(forward.x, 0.0f, forward.z);
		if(toTarget.length() < 0.01f || heading.length() < 0.01f) return input;
		toTarget = toTarget.normalize();
		heading = heading.normalize();
		// Signed angle from heading to target (positive = target to the right).
		const float cross = heading.z * toTarget.x - heading.x * toTarget.z;
		const float dot = heading.dot(toTarget);
		const float angle = std::atan2(cross, dot);
		input.steer = std::clamp(angle * 2.4f, -1.0f, 1.0f);
		// Slow down for sharp turns.
		const float turnLimit = targetSpeed * (1.0f - 0.55f * (std::min)(1.0f, std::fabs(angle) / 0.8f));
		input.throttle = std::clamp((turnLimit - forwardSpeed) * 0.45f, -1.0f, 1.0f);
		return input;
	}

	static DriveInput Brake(float forwardSpeed) {
		DriveInput input;
		input.throttle = std::clamp(-forwardSpeed * 0.5f, -1.0f, 1.0f);
		input.brake = std::fabs(forwardSpeed) < 2.0f;
		return input;
	}
};

} // namespace AssemblyArena::Runtime
