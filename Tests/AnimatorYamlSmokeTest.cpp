// ISSUE-060: .animator YAML の読み書き (Round Trip)、Clip 省略形、検証メッセージ、
// SkinnedAnimation Template の .animator 4 本が読めて検証を通り Runtime を初期化できることの Smoke Test。
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test AnimatorYamlSmokeTest
//
// smoke: sources Source/GameApplication/Engine/Scene/System/Animation/AnimatorControllerYaml.cpp Source/GameApplication/Engine/Scene/System/Animation/AnimatorRuntime.cpp

#include "System/Animation/AnimatorControllerYaml.h"
#include "System/Animation/AnimatorRuntime.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace animator;

namespace {

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

bool Near(float a, float b){ return std::fabs(a - b) <= 1.0e-4f; }

const char* kSample = R"(FormatVersion: 1
Name: Sample
ApplyRootMotion: true
RootMotionBone: Hips
Parameters:
  - {Name: Speed, Type: Float, Default: 0.5}
  - {Name: Count, Type: Int, Default: 2}
  - {Name: Grounded, Type: Bool, Default: 1}
  - {Name: Jump, Type: Trigger}
  - {Name: MoveX, Type: Float}
  - {Name: MoveY, Type: Float}
Layers:
  - Name: Base Layer
    DefaultState: Move
    States:
      - Name: Idle
        Clip: idle
      - Name: Move
        Position: [120, 40]
        Speed: 1.5
        SpeedParameter: Speed
        Loop: true
        Motion:
          Type: BlendTree2DFreeformDirectional
          ParameterX: MoveX
          ParameterY: MoveY
          Children:
            - {Clip: idle, Position: [0, 0]}
            - {Clip: run, Position: [0, 1], Speed: 1.25}
            - {Clip: strafe, Position: [1, 0]}
        Events:
          - {Name: Step, Time: 0.5, Float: 2.5, Int: 3, String: left}
    Transitions:
      - From: AnyState
        To: Idle
        Conditions:
          - {Parameter: Jump, Mode: If}
          - {Parameter: Count, Mode: Greater, Threshold: 4}
        Duration: 0.1
        Interruption: DestinationThenSource
        CanTransitionToSelf: true
      - From: Move
        To: Idle
        HasExitTime: true
        ExitTime: 0.75
        Offset: 0.25
  - Name: Upper
    Weight: 0.5
    Blending: Additive
    Mask: [Spine, Neck]
    DefaultState: Wave
    States:
      - Name: Wave
        Motion:
          Type: BlendTree1D
          ParameterX: Speed
          Children:
            - {Clip: idle, Threshold: 0}
            - {Clip: run, Threshold: 1}
)";

void CheckSample(const ControllerAsset& asset){
	CHECK(asset.name == "Sample");
	CHECK(asset.applyRootMotion);
	CHECK(asset.rootMotionBone == "Hips");
	CHECK(asset.parameters.size() == 6);
	CHECK(asset.parameters[0].type == ParameterType::Float && Near(asset.parameters[0].defaultValue, 0.5f));
	CHECK(asset.parameters[1].type == ParameterType::Int && Near(asset.parameters[1].defaultValue, 2.0f));
	CHECK(asset.parameters[2].type == ParameterType::Bool && Near(asset.parameters[2].defaultValue, 1.0f));
	CHECK(asset.parameters[3].type == ParameterType::Trigger);
	CHECK(asset.layers.size() == 2);

	const Layer& base = asset.layers[0];
	CHECK(base.defaultState == "Move");
	CHECK(base.states.size() == 2);
	CHECK(base.states[0].motion.type == MotionType::Clip && base.states[0].motion.clip == "idle");
	const State& move = base.states[1];
	CHECK(Near(move.nodeX, 120.0f) && Near(move.nodeY, 40.0f));
	CHECK(Near(move.speed, 1.5f) && move.speedParameter == "Speed" && move.loop);
	CHECK(move.motion.type == MotionType::BlendTree2DFreeformDirectional);
	CHECK(move.motion.parameterX == "MoveX" && move.motion.parameterY == "MoveY");
	CHECK(move.motion.children.size() == 3);
	CHECK(move.motion.children[1].clip == "run" && Near(move.motion.children[1].positionY, 1.0f) && Near(move.motion.children[1].speed, 1.25f));
	CHECK(move.events.size() == 1);
	CHECK(move.events[0].name == "Step" && Near(move.events[0].time, 0.5f) && Near(move.events[0].floatValue, 2.5f));
	CHECK(move.events[0].intValue == 3 && move.events[0].stringValue == "left");

	CHECK(base.transitions.size() == 2);
	const Transition& any = base.transitions[0];
	CHECK(any.from.empty() && any.to == "Idle");
	CHECK(any.conditions.size() == 2);
	CHECK(any.conditions[0].mode == ConditionMode::If);
	CHECK(any.conditions[1].mode == ConditionMode::Greater && Near(any.conditions[1].threshold, 4.0f));
	CHECK(Near(any.duration, 0.1f) && any.interruption == InterruptionSource::DestinationThenSource && any.canTransitionToSelf);
	const Transition& exit = base.transitions[1];
	CHECK(exit.from == "Move" && exit.hasExitTime && Near(exit.exitTime, 0.75f) && Near(exit.offset, 0.25f));

	const Layer& upper = asset.layers[1];
	CHECK(Near(upper.weight, 0.5f) && upper.blending == LayerBlending::Additive);
	CHECK(upper.mask.size() == 2 && upper.mask[1] == "Neck");
	CHECK(upper.states[0].motion.type == MotionType::BlendTree1D && upper.states[0].motion.children.size() == 2);
}

ClipInfoFunction FakeClips(){
	return [](const std::string& clip) -> ClipInfo {
		ClipInfo info;
		info.valid = !clip.empty();
		info.durationSeconds = info.valid ? 1.0f : 0.0f;
		return info;
	};
}

} // namespace

int main(){
	ControllerAsset parsed;
	std::string error;
	CHECK(ParseAnimatorYaml(kSample, parsed, &error));
	CheckSample(parsed);
	CHECK(ValidateAnimator(parsed).empty());
	std::puts("parse: ok");

	// 書き出し → 読み直しで同じ内容。2 回目の書き出しは 1 回目と一致する。
	const std::string written = WriteAnimatorYaml(parsed);
	ControllerAsset reparsed;
	CHECK(ParseAnimatorYaml(written, reparsed, &error));
	CheckSample(reparsed);
	CHECK(WriteAnimatorYaml(reparsed) == written);
	std::puts("round trip: ok");

	// File 経由の保存と読み込み。
	const std::filesystem::path temporary = std::filesystem::temp_directory_path() / "AnimatorYamlSmokeTest.animator";
	CHECK(SaveAnimatorFile(temporary, parsed, &error));
	ControllerAsset loaded;
	CHECK(LoadAnimatorFile(temporary, loaded, &error));
	CheckSample(loaded);
	std::filesystem::remove(temporary);
	std::puts("file save / load: ok");

	// 壊れた入力と検証メッセージ。
	ControllerAsset broken;
	CHECK(!ParseAnimatorYaml("FormatVersion: 1\nLayers: [", broken, &error));
	CHECK(!error.empty());
	ControllerAsset invalid = parsed;
	invalid.layers[0].defaultState = "Missing";
	CHECK(!ValidateAnimator(invalid).empty());
	invalid = parsed;
	invalid.layers[0].transitions[1].to = "Nowhere";
	CHECK(!ValidateAnimator(invalid).empty());
	invalid = parsed;
	invalid.layers[0].transitions[0].conditions[0].parameter = "Unknown";
	CHECK(!ValidateAnimator(invalid).empty());
	invalid = parsed;
	invalid.layers[0].states[1].motion.parameterY = "Nope";
	CHECK(!ValidateAnimator(invalid).empty());
	std::puts("validation: ok");

	// Template の .animator は全部読めて、検証を通り、Runtime を初期化できる。
	const char* templates[] = {"Locomotion", "Directional", "Layered", "RootMotion"};
	for(const char* name : templates){
		const std::filesystem::path path = std::filesystem::path("Templates/SkinnedAnimation/Asset/Animator") / (std::string(name) + ".animator");
		ControllerAsset asset;
		if(!LoadAnimatorFile(path, asset, &error)){
			std::fprintf(stderr, "%s: %s\n", path.string().c_str(), error.c_str());
			CHECK(false);
		}
		const std::string problems = ValidateAnimator(asset);
		if(!problems.empty()) std::fprintf(stderr, "%s: %s\n", name, problems.c_str());
		CHECK(problems.empty());
		Runtime runtime;
		CHECK(runtime.Initialize(asset, FakeClips(), &error));
		for(int step = 0; step < 120; ++step) runtime.Update(1.0f / 60.0f);
		std::printf("template %s: ok (layers=%zu)\n", name, asset.layers.size());
	}

	std::puts("AnimatorYamlSmokeTest: all passed");
	return 0;
}
