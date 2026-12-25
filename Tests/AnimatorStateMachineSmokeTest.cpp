// ISSUE-060: Animator の State Machine / Blend Tree / Event / Layer 出力 (AnimatorRuntime) の Smoke Test。
// AnimatorRuntime.cpp を直接 include して単体 TU でビルドする (CI の cl 1 行ビルドと同じ条件、Assimp / yaml 不要)。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "Engine/Scene/System/Animation/AnimatorRuntime.cpp"

using namespace animator;

namespace {

constexpr float kDt = 0.0625f;  // 1/16 s (2 進で正確)

bool Near(float a, float b, float epsilon = 1.0e-4f){
	return std::fabs(a - b) <= epsilon;
}

ClipInfo Clips(const std::string& clip){
	if(clip == "idle") return {1.0f, true};
	if(clip == "run") return {0.5f, true};
	if(clip == "jump") return {0.8f, true};
	return {};
}

State ClipState(const char* name, const char* clip, bool loop = true){
	State state;
	state.name = name;
	state.motion.type = MotionType::Clip;
	state.motion.clip = clip;
	state.loop = loop;
	return state;
}

Transition MakeTransition(const char* from, const char* to, float duration){
	Transition transition;
	transition.from = from;
	transition.to = to;
	transition.duration = duration;
	return transition;
}

Condition MakeCondition(const char* parameter, ConditionMode mode, float threshold = 0.0f){
	Condition condition;
	condition.parameter = parameter;
	condition.mode = mode;
	condition.threshold = threshold;
	return condition;
}

float OutputWeight(const Runtime& runtime, int layer, const char* clip){
	float weight = 0.0f;
	for(const ClipSample& sample : runtime.Output()[layer].clips) if(sample.clip == clip) weight += sample.weight;
	return weight;
}

float OutputTotal(const Runtime& runtime, int layer){
	float weight = 0.0f;
	for(const ClipSample& sample : runtime.Output()[layer].clips) weight += sample.weight;
	return weight;
}

int CountEvents(const Runtime& runtime, const char* name){
	int count = 0;
	for(const FiredEvent& event : runtime.Events()) if(event.event.name == name) ++count;
	return count;
}

void TestBlendWeights1D(){
	std::vector<float> weights;
	Runtime::BlendWeights1D({0.0f, 1.0f}, 0.25f, weights);
	assert(Near(weights[0], 0.75f) && Near(weights[1], 0.25f));
	// 並びが任意でも閾値順に補間する。
	Runtime::BlendWeights1D({1.0f, 0.0f, 0.5f}, 0.75f, weights);
	assert(Near(weights[0], 0.5f) && Near(weights[1], 0.0f) && Near(weights[2], 0.5f));
	// 範囲外は端に張り付く。
	Runtime::BlendWeights1D({0.0f, 1.0f}, -3.0f, weights);
	assert(Near(weights[0], 1.0f) && Near(weights[1], 0.0f));
	Runtime::BlendWeights1D({0.0f, 1.0f}, 5.0f, weights);
	assert(Near(weights[0], 0.0f) && Near(weights[1], 1.0f));
	std::puts("blend 1D: ok");
}

void TestBlendWeights2D(){
	// 中心 / 前 / 右 / 左 / 後ろ。
	const std::vector<std::pair<float, float>> samples{{0, 0}, {0, 1}, {1, 0}, {-1, 0}, {0, -1}};
	std::vector<float> weights;
	auto sum = [&]{ float s = 0.0f; for(float w : weights) s += w; return s; };

	Runtime::BlendWeights2DFreeformDirectional(samples, 0.0f, 1.0f, weights);
	assert(Near(weights[1], 1.0f) && Near(sum(), 1.0f));

	Runtime::BlendWeights2DFreeformDirectional(samples, 0.0f, 0.0f, weights);
	assert(Near(weights[0], 1.0f));

	// 中心と前の中間: 半々、横は 0。
	Runtime::BlendWeights2DFreeformDirectional(samples, 0.0f, 0.5f, weights);
	assert(Near(weights[0], 0.5f, 1.0e-3f) && Near(weights[1], 0.5f, 1.0e-3f));
	assert(Near(weights[2], 0.0f, 1.0e-3f) && Near(weights[3], 0.0f, 1.0e-3f) && Near(weights[4], 0.0f, 1.0e-3f));

	// 同じ半径で前と右の間 (45 度): 前と右が半々 (方向で補間)。
	const float diagonal = std::sqrt(0.5f);
	Runtime::BlendWeights2DFreeformDirectional(samples, diagonal, diagonal, weights);
	assert(Near(weights[1], 0.5f, 1.0e-3f) && Near(weights[2], 0.5f, 1.0e-3f) && Near(weights[0], 0.0f, 1.0e-3f));
	assert(Near(sum(), 1.0f));

	// 外側: 一番近い方向のサンプルへ。
	Runtime::BlendWeights2DFreeformDirectional(samples, 0.0f, 2.0f, weights);
	assert(weights[1] > 0.99f && Near(sum(), 1.0f));

	// 任意の点で重みは非負、合計 1。
	for(float x = -1.5f; x <= 1.5f; x += 0.25f){
		for(float y = -1.5f; y <= 1.5f; y += 0.25f){
			Runtime::BlendWeights2DFreeformDirectional(samples, x, y, weights);
			for(float w : weights) assert(w >= 0.0f);
			assert(Near(sum(), 1.0f, 1.0e-3f));
		}
	}
	std::puts("blend 2D freeform directional: ok");
}

ControllerAsset LocomotionAsset(){
	ControllerAsset asset;
	asset.parameters.push_back({"Speed", ParameterType::Float, 0.0f});
	asset.parameters.push_back({"Jump", ParameterType::Trigger, 0.0f});
	Layer layer;
	layer.states.push_back(ClipState("Idle", "idle"));
	layer.states.push_back(ClipState("Run", "run"));
	State jump = ClipState("Jump", "jump", false);
	jump.events.push_back({"Apex", 0.5f, 2.0f, 7, "top"});
	layer.states.push_back(jump);
	layer.defaultState = "Idle";

	Transition idleToRun = MakeTransition("Idle", "Run", 0.25f);
	idleToRun.conditions.push_back(MakeCondition("Speed", ConditionMode::Greater, 0.5f));
	Transition runToIdle = MakeTransition("Run", "Idle", 0.25f);
	runToIdle.conditions.push_back(MakeCondition("Speed", ConditionMode::Less, 0.5f));
	Transition anyToJump = MakeTransition("", "Jump", 0.125f);
	anyToJump.conditions.push_back(MakeCondition("Jump", ConditionMode::If));
	Transition jumpToIdle = MakeTransition("Jump", "Idle", 0.25f);
	jumpToIdle.hasExitTime = true;
	jumpToIdle.exitTime = 1.0f;
	layer.transitions = {idleToRun, runToIdle, anyToJump, jumpToIdle};
	asset.layers.push_back(layer);
	return asset;
}

void TestTransitions(){
	Runtime runtime;
	assert(runtime.Initialize(LocomotionAsset(), &Clips));
	assert(runtime.CurrentStateName(0) == "Idle");
	assert(!runtime.IsInTransition(0));
	assert(Near(OutputWeight(runtime, 0, "idle"), 1.0f));

	runtime.Update(kDt);
	assert(runtime.StartedTransitions().empty());

	// 条件成立 → Crossfade 開始 (この Update で進捗 0)。
	runtime.SetFloat("Speed", 1.0f);
	runtime.Update(kDt);
	assert(runtime.StartedTransitions().size() == 1);
	assert(runtime.StartedTransitions()[0].from == "Idle" && runtime.StartedTransitions()[0].to == "Run");
	assert(runtime.IsInTransition(0) && runtime.CurrentStateName(0) == "Run");
	assert(runtime.TransitionSourceName(0) == "Idle");
	assert(runtime.ActiveTransitionIndex(0) == 0);
	assert(Near(runtime.TransitionProgress(0), 0.0f));

	// 次の Update: 進捗 0.0625 / 0.25 = 0.25。重みは Idle 0.75 / Run 0.25。
	runtime.Update(kDt);
	assert(Near(runtime.TransitionProgress(0), 0.25f));
	assert(Near(OutputWeight(runtime, 0, "idle"), 0.75f) && Near(OutputWeight(runtime, 0, "run"), 0.25f));
	assert(Near(OutputTotal(runtime, 0), 1.0f));
	runtime.Update(kDt);
	runtime.Update(kDt);
	assert(Near(runtime.TransitionProgress(0), 0.75f));
	runtime.Update(kDt);
	assert(!runtime.IsInTransition(0));
	assert(Near(OutputWeight(runtime, 0, "run"), 1.0f) && Near(OutputWeight(runtime, 0, "idle"), 0.0f));

	// Any State → Jump。Trigger は消費される。
	runtime.SetTrigger("Jump");
	assert(runtime.GetBool("Jump"));
	runtime.Update(kDt);
	assert(runtime.StartedTransitions().size() == 1 && runtime.StartedTransitions()[0].fromAnyState);
	assert(runtime.CurrentStateName(0) == "Jump");
	assert(!runtime.GetBool("Jump"));

	// Jump (0.8 s, 非ループ) の Apex (0.5) はちょうど 1 回、Exit Time 1.0 で Idle へ (Speed > 0.5 だが Idle→Run は次の Update)。
	int apex = 0;
	int steps = 0;
	bool backToIdle = false;
	while(steps < 40 && !backToIdle){
		runtime.Update(kDt);
		++steps;
		apex += CountEvents(runtime, "Apex");
		for(const FiredEvent& event : runtime.Events()){
			if(event.event.name == "Apex"){
				assert(event.state == "Jump" && event.layer == 0);
				assert(Near(event.event.floatValue, 2.0f) && event.event.intValue == 7 && event.event.stringValue == "top");
			}
		}
		for(const TransitionRecord& record : runtime.StartedTransitions()){
			if(record.from == "Jump" && record.to == "Idle") backToIdle = true;
		}
	}
	assert(apex == 1);
	assert(backToIdle);
	// 0.8 s / 0.0625 = 12.8 → 13 Update 目に正規化時間 1 を越える。
	assert(steps == 13);
	// Speed は 1 のまま: Crossfade 完了後に Idle → Run が起きる。
	for(int i = 0; i < 4; ++i) runtime.Update(kDt);
	assert(!runtime.IsInTransition(0) || runtime.CurrentStateName(0) == "Run");
	std::puts("transitions / triggers / exit time / events: ok");
}

ControllerAsset InterruptAsset(InterruptionSource source){
	ControllerAsset asset;
	asset.parameters.push_back({"Go", ParameterType::Bool, 0.0f});
	asset.parameters.push_back({"Alt", ParameterType::Bool, 0.0f});
	Layer layer;
	layer.states.push_back(ClipState("A", "idle"));
	layer.states.push_back(ClipState("B", "run"));
	layer.states.push_back(ClipState("C", "jump"));
	Transition toB = MakeTransition("A", "B", 1.0f);
	toB.conditions.push_back(MakeCondition("Go", ConditionMode::If));
	toB.interruption = source;
	Transition toC = MakeTransition("A", "C", 0.5f);
	toC.conditions.push_back(MakeCondition("Alt", ConditionMode::If));
	layer.transitions = {toB, toC};
	asset.layers.push_back(layer);
	return asset;
}

void TestInterruption(){
	{
		Runtime runtime;
		assert(runtime.Initialize(InterruptAsset(InterruptionSource::Source), &Clips));
		runtime.SetBool("Go", true);
		runtime.Update(kDt);
		assert(runtime.CurrentStateName(0) == "B");
		runtime.Update(kDt);
		runtime.Update(kDt);
		const float weightB = runtime.StateWeight(0, 1);
		assert(Near(weightB, 0.125f));
		// 遷移元 A から出る Transition が割り込む。
		runtime.SetBool("Alt", true);
		runtime.Update(kDt);
		assert(runtime.StartedTransitions().size() == 1);
		assert(runtime.StartedTransitions()[0].interrupted);
		assert(runtime.StartedTransitions()[0].from == "B" && runtime.StartedTransitions()[0].to == "C");
		assert(runtime.CurrentStateName(0) == "C");
		// 割り込みの瞬間は直前の見た目の重みを固定する (B 0.1875 = 3 Step 分、A 0.8125、C 0)。Pose が飛ばない。
		assert(Near(runtime.StateWeight(0, 1), 0.1875f));
		assert(Near(runtime.StateWeight(0, 0), 0.8125f));
		assert(Near(runtime.StateWeight(0, 2), 0.0f));
		assert(Near(OutputTotal(runtime, 0), 1.0f));
		runtime.Update(kDt);
		assert(Near(runtime.StateWeight(0, 2), 0.125f));
		assert(Near(runtime.StateWeight(0, 1), 0.1875f * 0.875f));
		for(int i = 0; i < 8; ++i) runtime.Update(kDt);
		assert(!runtime.IsInTransition(0) && Near(runtime.StateWeight(0, 2), 1.0f));
	}
	{
		Runtime runtime;
		assert(runtime.Initialize(InterruptAsset(InterruptionSource::None), &Clips));
		runtime.SetBool("Go", true);
		runtime.Update(kDt);
		runtime.SetBool("Alt", true);
		runtime.Update(kDt);
		// None: 遷移中は割り込まない。
		assert(runtime.StartedTransitions().empty());
		assert(runtime.CurrentStateName(0) == "B");
	}
	std::puts("interruption: ok");
}

void TestLoopEventsAndExitTime(){
	ControllerAsset asset;
	Layer layer;
	State idle = ClipState("Idle", "idle");
	idle.events.push_back({"Start", 0.0f});
	idle.events.push_back({"Step", 0.25f});
	layer.states.push_back(idle);
	layer.states.push_back(ClipState("Other", "run"));
	Transition exit = MakeTransition("Idle", "Other", 0.0f);
	exit.hasExitTime = true;
	exit.exitTime = 2.5f;  // 1 以上: 2.5 周目で 1 回
	layer.transitions.push_back(exit);
	asset.layers.push_back(layer);

	Runtime runtime;
	assert(runtime.Initialize(asset, &Clips));
	int start = 0;
	int step = 0;
	int updates = 0;
	while(runtime.CurrentStateName(0) == "Idle" && updates < 100){
		runtime.Update(kDt);
		++updates;
		start += CountEvents(runtime, "Start");
		step += CountEvents(runtime, "Step");
	}
	// 0, 1, 2 周目の頭と 0.25 / 1.25 / 2.25。Exit Time 2.5 は 40 Update 目 (2.5 s)。
	assert(updates == 40);
	assert(start == 3);
	assert(step == 3);
	// Duration 0 の遷移は即時。
	assert(!runtime.IsInTransition(0) && runtime.CurrentStateName(0) == "Other");

	// ループ毎の Exit Time (0.5): 毎周の 0.5 で成立。
	ControllerAsset loopAsset;
	Layer loopLayer;
	loopLayer.states.push_back(ClipState("A", "idle"));
	loopLayer.states.push_back(ClipState("B", "idle"));
	Transition aToB = MakeTransition("A", "B", 0.0f);
	aToB.hasExitTime = true;
	aToB.exitTime = 0.5f;
	Transition bToA = aToB;
	bToA.from = "B";
	bToA.to = "A";
	loopLayer.transitions = {aToB, bToA};
	loopAsset.layers.push_back(loopLayer);
	Runtime loop;
	assert(loop.Initialize(loopAsset, &Clips));
	int transitions = 0;
	for(int i = 0; i < 32; ++i){
		loop.Update(kDt);
		transitions += static_cast<int>(loop.StartedTransitions().size());
	}
	// A は 0.5 で B へ (8 Update)、B は 0 から始まり 0.5 で A へ … 32 Update で 4 回。
	assert(transitions == 4);
	std::puts("loop events / exit time: ok");
}

void TestBlendTreeTimeSync(){
	ControllerAsset asset;
	asset.parameters.push_back({"Speed", ParameterType::Float, 0.5f});
	Layer layer;
	State move;
	move.name = "Move";
	move.motion.type = MotionType::BlendTree1D;
	move.motion.parameterX = "Speed";
	move.motion.children.push_back({"idle", 0.0f});
	move.motion.children.push_back({"run", 1.0f});
	layer.states.push_back(move);
	asset.layers.push_back(layer);
	Runtime runtime;
	assert(runtime.Initialize(asset, &Clips));
	// 長さは重み付き平均 0.5 * 1 + 0.5 * 0.5 = 0.75 s。0.375 s で正規化時間 0.5。
	for(int i = 0; i < 6; ++i) runtime.Update(kDt);
	assert(Near(runtime.CurrentNormalizedTime(0), 0.5f));
	for(const ClipSample& sample : runtime.Output()[0].clips){
		if(sample.clip == "idle") assert(Near(sample.time, 0.5f) && Near(sample.weight, 0.5f));
		if(sample.clip == "run") assert(Near(sample.time, 0.25f) && Near(sample.weight, 0.5f));
	}
	std::puts("blend tree time sync: ok");
}

void TestLayersAndApi(){
	ControllerAsset asset;
	asset.parameters.push_back({"Wave", ParameterType::Bool, 0.0f});
	Layer base;
	base.states.push_back(ClipState("Idle", "idle"));
	asset.layers.push_back(base);
	Layer upper;
	upper.name = "Upper";
	upper.weight = 0.0f;
	upper.blending = LayerBlending::Additive;
	upper.mask = {"Spine"};
	upper.states.push_back(ClipState("Rest", "idle"));
	upper.states.push_back(ClipState("Arms", "jump"));
	Transition wave = MakeTransition("Rest", "Arms", 0.25f);
	wave.conditions.push_back(MakeCondition("Wave", ConditionMode::If));
	upper.transitions.push_back(wave);
	asset.layers.push_back(upper);

	Runtime runtime;
	assert(runtime.Initialize(asset, &Clips));
	assert(runtime.LayerCount() == 2);
	assert(runtime.Output()[1].blending == LayerBlending::Additive);
	assert(Near(runtime.Output()[1].weight, 0.0f));
	assert(runtime.SetLayerWeight(1, 0.75f));
	assert(!runtime.SetLayerWeight(0, 0.5f));  // Base Layer は常に 1
	runtime.SetBool("Wave", true);
	runtime.Update(kDt);
	assert(Near(runtime.Output()[1].weight, 0.75f));
	assert(runtime.CurrentStateName(1) == "Arms" && runtime.CurrentStateName(0) == "Idle");
	assert(runtime.StartedTransitions().size() == 1 && runtime.StartedTransitions()[0].layer == 1);

	// 型違い・未知の Parameter は失敗。
	assert(!runtime.SetTrigger("Wave"));
	assert(!runtime.SetFloat("Missing", 1.0f));
	// Play / CrossFade。
	assert(runtime.CrossFade("Rest", 0.5f, 1));
	assert(runtime.IsInTransition(1) && runtime.ActiveTransitionIndex(1) == -1);
	assert(runtime.Play("Arms", 1, 0.25f));
	assert(!runtime.IsInTransition(1) && Near(runtime.CurrentNormalizedTime(1), 0.25f));
	assert(!runtime.Play("Nope", 1));
	std::puts("layers / api: ok");
}

// 再生位置を Parameter で決める State: 時間では進まず、抜けていく間は最後の姿勢で止まり、1 周しても足音は 1 回ずつ。
void TestTimeParameter(){
	ControllerAsset asset;
	Parameter phase;
	phase.name = "Phase";
	phase.type = ParameterType::Float;
	Parameter go;
	go.name = "Go";
	go.type = ParameterType::Trigger;
	asset.parameters = {phase, go};
	Layer layer;
	State climb = ClipState("Climb", "idle");
	climb.timeParameter = "Phase";
	Event step;
	step.name = "Step";
	step.time = 0.1f;
	climb.events = {step};
	State jump = ClipState("Jump", "jump", false);
	jump.timeParameter = "Phase";
	layer.states = {climb, jump};
	Transition leave = MakeTransition("Climb", "Jump", 4 * kDt);
	leave.conditions = {MakeCondition("Go", ConditionMode::If)};
	layer.transitions = {leave};
	asset.layers = {layer};
	Runtime runtime;
	assert(runtime.Initialize(asset, &Clips));
	runtime.SetFloat("Phase", 0.5f);
	for(int i = 0; i < 5; ++i) runtime.Update(kDt);
	assert(Near(runtime.Output()[0].clips[0].time, 0.5f));
	int steps = 0;
	for(int i = 1; i <= 20; ++i){            // 2 周する
		runtime.SetFloat("Phase", std::fmod(0.5f + 0.1f * static_cast<float>(i), 1.0f));
		runtime.Update(kDt);
		steps += CountEvents(runtime, "Step");
	}
	assert(steps == 2);
	runtime.SetFloat("Phase", 0.7f);
	runtime.Update(kDt);
	runtime.SetTrigger("Go");
	runtime.SetFloat("Phase", 0.0f);
	runtime.Update(kDt);
	runtime.SetFloat("Phase", 0.25f);
	runtime.Update(kDt);
	for(const ClipSample& sample : runtime.Output()[0].clips) assert(Near(sample.time / sample.duration, sample.clip == "jump" ? 0.25f : 0.7f));

	// 次の State が使わない Parameter なら、抜けていく間も値に従って動き続ける。
	asset.layers[0].states[1].timeParameter.clear();
	Runtime moving;
	assert(moving.Initialize(asset, &Clips));
	moving.SetFloat("Phase", 0.4f);
	moving.Update(kDt);
	moving.SetTrigger("Go");
	moving.Update(kDt);
	moving.SetFloat("Phase", 0.5f);
	moving.Update(kDt);
	bool seen = false;
	for(const ClipSample& sample : moving.Output()[0].clips) if(sample.clip == "idle"){ seen = true; assert(Near(sample.time / sample.duration, 0.5f)); }
	assert(seen);
	std::puts("time parameter: ok");
}

void TestDeterminism(){
	auto trace = []{
		Runtime runtime;
		runtime.Initialize(LocomotionAsset(), &Clips);
		std::vector<float> values;
		for(int i = 0; i < 120; ++i){
			if(i == 10) runtime.SetFloat("Speed", 0.8f);
			if(i == 30) runtime.SetTrigger("Jump");
			if(i == 70) runtime.SetFloat("Speed", 0.1f);
			runtime.Update(1.0f / 60.0f);
			for(const ClipSample& sample : runtime.Output()[0].clips){
				values.push_back(sample.weight);
				values.push_back(sample.time);
			}
			values.push_back(static_cast<float>(runtime.Events().size()));
			values.push_back(static_cast<float>(runtime.CurrentStateIndex(0)));
		}
		return values;
	};
	assert(trace() == trace());
	std::puts("determinism: ok");
}

} // namespace

int main(){
	TestBlendWeights1D();
	TestBlendWeights2D();
	TestTransitions();
	TestInterruption();
	TestLoopEventsAndExitTime();
	TestBlendTreeTimeSync();
	TestLayersAndApi();
	TestTimeParameter();
	TestDeterminism();
	std::puts("AnimatorStateMachineSmokeTest: all passed");
	return 0;
}
