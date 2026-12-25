// =======================================================================
//
// AnimatorRuntime.cpp
//
// =======================================================================
#include "System/Animation/AnimatorRuntime.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace animator {
namespace {

constexpr float kMinimumWeight = 1.0e-4f;
constexpr size_t kMaxFadingStates = 3;

float Fraction(float value){
	return value - std::floor(value);
}

float SignedAngle(float ax, float ay, float bx, float by){
	return std::atan2(ax * by - ay * bx, ax * bx + ay * by);
}

} // namespace

bool Runtime::Initialize(const ControllerAsset& asset, ClipInfoFunction clipInfo, std::string* error){
	m_asset = asset;
	m_clipInfo = std::move(clipInfo);
	m_values.clear();
	m_layers.clear();
	m_output.clear();
	m_events.clear();
	m_startedTransitions.clear();
	m_initialized = false;

	for(const Parameter& parameter : m_asset.parameters){
		m_values.push_back(parameter.type == ParameterType::Trigger ? 0.0f : parameter.defaultValue);
	}
	if(m_asset.layers.empty()){
		if(error) *error = "animator has no layers";
		return false;
	}
	m_layers.resize(m_asset.layers.size());
	m_output.resize(m_asset.layers.size());
	for(size_t index = 0; index < m_asset.layers.size(); ++index){
		const Layer& layer = m_asset.layers[index];
		m_layers[index].weight = index == 0 ? 1.0f : layer.weight;
		if(layer.states.empty()) continue;
		int32_t initial = layer.defaultState.empty() ? 0 : FindStateIndex(layer, layer.defaultState);
		if(initial < 0){
			if(error) *error = "layer '" + layer.name + "': default state '" + layer.defaultState + "' not found";
			initial = 0;
		}
		EnterImmediately(static_cast<int32_t>(index), initial, 0.0f);
	}
	m_startedTransitions.clear();
	m_initialized = true;
	for(int32_t layer = 0; layer < LayerCount(); ++layer) BuildOutput(layer);
	return true;
}

// ---------------------------------------------------------------- parameters

int Runtime::FindParameterIndex(std::string_view name) const {
	for(size_t index = 0; index < m_asset.parameters.size(); ++index){
		if(m_asset.parameters[index].name == name) return static_cast<int>(index);
	}
	return -1;
}

bool Runtime::SetFloat(std::string_view name, float value){
	const int index = FindParameterIndex(name);
	if(index < 0) return false;
	const ParameterType type = m_asset.parameters[index].type;
	if(type == ParameterType::Float) m_values[index] = value;
	else if(type == ParameterType::Int) m_values[index] = std::round(value);
	else return false;
	return true;
}

bool Runtime::SetInt(std::string_view name, int32_t value){
	const int index = FindParameterIndex(name);
	if(index < 0) return false;
	const ParameterType type = m_asset.parameters[index].type;
	if(type != ParameterType::Int && type != ParameterType::Float) return false;
	m_values[index] = static_cast<float>(value);
	return true;
}

bool Runtime::SetBool(std::string_view name, bool value){
	const int index = FindParameterIndex(name);
	if(index < 0) return false;
	const ParameterType type = m_asset.parameters[index].type;
	if(type != ParameterType::Bool && type != ParameterType::Trigger) return false;
	m_values[index] = value ? 1.0f : 0.0f;
	return true;
}

bool Runtime::SetTrigger(std::string_view name){
	const int index = FindParameterIndex(name);
	if(index < 0 || m_asset.parameters[index].type != ParameterType::Trigger) return false;
	m_values[index] = 1.0f;
	return true;
}

bool Runtime::ResetTrigger(std::string_view name){
	const int index = FindParameterIndex(name);
	if(index < 0 || m_asset.parameters[index].type != ParameterType::Trigger) return false;
	m_values[index] = 0.0f;
	return true;
}

float Runtime::GetFloat(std::string_view name) const {
	const int index = FindParameterIndex(name);
	return index < 0 ? 0.0f : m_values[index];
}

int32_t Runtime::GetInt(std::string_view name) const {
	return static_cast<int32_t>(std::lround(GetFloat(name)));
}

bool Runtime::GetBool(std::string_view name) const {
	return GetFloat(name) != 0.0f;
}

bool Runtime::SetParameterValue(size_t index, float value){
	if(index >= m_values.size()) return false;
	const ParameterType type = m_asset.parameters[index].type;
	if(type == ParameterType::Int) value = std::round(value);
	if(type == ParameterType::Bool || type == ParameterType::Trigger) value = value != 0.0f ? 1.0f : 0.0f;
	m_values[index] = value;
	return true;
}

// ---------------------------------------------------------------- conditions

bool Runtime::EvaluateConditions(const Transition& transition) const {
	for(const Condition& condition : transition.conditions){
		const int index = FindParameterIndex(condition.parameter);
		if(index < 0) return false;
		const float value = m_values[index];
		const ParameterType type = m_asset.parameters[index].type;
		bool passed = false;
		switch(condition.mode){
		case ConditionMode::If: passed = value != 0.0f; break;
		case ConditionMode::IfNot: passed = type != ParameterType::Trigger && value == 0.0f; break;
		case ConditionMode::Greater: passed = value > condition.threshold; break;
		case ConditionMode::Less: passed = value < condition.threshold; break;
		case ConditionMode::Equals: passed = std::lround(value) == std::lround(condition.threshold); break;
		case ConditionMode::NotEqual: passed = std::lround(value) != std::lround(condition.threshold); break;
		}
		if(!passed) return false;
	}
	return true;
}

bool Runtime::CheckExitTime(const Transition& transition, const ActiveState* state, bool loop) const {
	if(!transition.hasExitTime) return true;
	if(!state) return false;
	const float exitTime = transition.exitTime;
	if(loop && exitTime < 1.0f){
		// ループ毎: prev < k + exitTime <= now となる k >= 0 があるか。
		const float k = std::floor(state->normalized - exitTime);
		if(k < 0.0f) return false;
		return k + exitTime > state->previousNormalized || (state->entered && k + exitTime >= state->previousNormalized);
	}
	// 1 以上か非ループ: 一度到達したら成立し続ける (条件が後から成立しても遷移できる)。
	return state->normalized >= exitTime;
}

void Runtime::ConsumeTriggers(const Transition& transition){
	for(const Condition& condition : transition.conditions){
		const int index = FindParameterIndex(condition.parameter);
		if(index >= 0 && m_asset.parameters[index].type == ParameterType::Trigger) m_values[index] = 0.0f;
	}
}

// ---------------------------------------------------------------- motion

ClipInfo Runtime::QueryClip(const std::string& clip) const {
	if(clip.empty() || !m_clipInfo) return {};
	ClipInfo info = m_clipInfo(clip);
	if(!(info.durationSeconds > 0.0f)) info.valid = false;
	return info;
}

void Runtime::MotionWeights(const State& state, std::vector<float>& weights) const {
	const Motion& motion = state.motion;
	weights.clear();
	switch(motion.type){
	case MotionType::Clip:
		weights.push_back(1.0f);
		return;
	case MotionType::BlendTree1D: {
		std::vector<float> thresholds;
		thresholds.reserve(motion.children.size());
		for(const BlendChild& child : motion.children) thresholds.push_back(child.threshold);
		BlendWeights1D(thresholds, GetFloat(motion.parameterX), weights);
		return;
	}
	case MotionType::BlendTree2DFreeformDirectional: {
		std::vector<std::pair<float, float>> positions;
		positions.reserve(motion.children.size());
		for(const BlendChild& child : motion.children) positions.emplace_back(child.positionX, child.positionY);
		BlendWeights2DFreeformDirectional(positions, GetFloat(motion.parameterX), GetFloat(motion.parameterY), weights);
		return;
	}
	}
}

float Runtime::MotionDuration(const State& state) const {
	if(state.motion.type == MotionType::Clip){
		const ClipInfo info = QueryClip(state.motion.clip);
		return info.valid ? info.durationSeconds : 1.0f;
	}
	std::vector<float> weights;
	MotionWeights(state, weights);
	float duration = 0.0f;
	float total = 0.0f;
	for(size_t index = 0; index < weights.size() && index < state.motion.children.size(); ++index){
		if(weights[index] <= 0.0f) continue;
		const BlendChild& child = state.motion.children[index];
		const ClipInfo info = QueryClip(child.clip);
		const float speed = child.speed > 0.0f ? child.speed : 1.0f;
		duration += weights[index] * (info.valid ? info.durationSeconds : 1.0f) / speed;
		total += weights[index];
	}
	return total > 0.0f && duration > 0.0f ? duration / total : 1.0f;
}

float Runtime::StateSpeed(const State& state) const {
	float speed = state.speed;
	if(!state.speedParameter.empty()) speed *= GetFloat(state.speedParameter);
	return (std::max)(0.0f, speed);
}

void Runtime::BlendWeights1D(const std::vector<float>& thresholds, float value, std::vector<float>& out){
	out.assign(thresholds.size(), 0.0f);
	if(thresholds.empty()) return;
	std::vector<size_t> order(thresholds.size());
	std::iota(order.begin(), order.end(), size_t{0});
	std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b){ return thresholds[a] < thresholds[b]; });
	if(value <= thresholds[order.front()]){ out[order.front()] = 1.0f; return; }
	if(value >= thresholds[order.back()]){ out[order.back()] = 1.0f; return; }
	for(size_t index = 0; index + 1 < order.size(); ++index){
		const float low = thresholds[order[index]];
		const float high = thresholds[order[index + 1]];
		if(value >= low && value <= high){
			const float span = high - low;
			const float t = span > 0.0f ? (value - low) / span : 0.0f;
			out[order[index]] = 1.0f - t;
			out[order[index + 1]] = t;
			return;
		}
	}
}

void Runtime::BlendWeights2DFreeformDirectional(
	const std::vector<std::pair<float, float>>& positions, float x, float y, std::vector<float>& out){
	// Gradient Band Interpolation in polar space (R. S. Johansen, 2009)。
	// 2 サンプル i, j の組ごとに「i から j へ向かう帯」の中での p の位置から影響度 h を出し、i の重みは全 j での最小値。
	// 極座標: 半径差を平均半径で割ったものと、角度差 × kAngularWeight。原点のサンプルは角度を持たない
	// (相手の方向に合わせる) ので、中心からの放射方向にだけ減衰する。
	constexpr float kAngularWeight = 2.0f;
	constexpr float kEpsilon = 1.0e-5f;
	const size_t count = positions.size();
	out.assign(count, 0.0f);
	if(count == 0) return;
	if(count == 1){ out[0] = 1.0f; return; }

	for(size_t index = 0; index < count; ++index){
		const float dx = positions[index].first - x;
		const float dy = positions[index].second - y;
		if(dx * dx + dy * dy < kEpsilon * kEpsilon){ out[index] = 1.0f; return; }
	}

	const float pm = std::sqrt(x * x + y * y);
	float total = 0.0f;
	for(size_t i = 0; i < count; ++i){
		const float ix = positions[i].first;
		const float iy = positions[i].second;
		const float im = std::sqrt(ix * ix + iy * iy);
		float influence = 1.0f;
		for(size_t j = 0; j < count && influence > 0.0f; ++j){
			if(i == j) continue;
			const float jx = positions[j].first;
			const float jy = positions[j].second;
			const float jm = std::sqrt(jx * jx + jy * jy);
			const float averageMagnitude = (im + jm) * 0.5f;
			if(averageMagnitude < kEpsilon) continue;
			float angleIJ = 0.0f;
			float angleIP = 0.0f;
			if(im > kEpsilon && jm > kEpsilon){
				angleIJ = SignedAngle(ix, iy, jx, jy);
				angleIP = pm > kEpsilon ? SignedAngle(ix, iy, x, y) : 0.0f;
			} else if(im > kEpsilon){
				// j が原点: 角度方向は i 基準で p を測る (帯の向きは放射方向だけ)。
				angleIP = pm > kEpsilon ? SignedAngle(ix, iy, x, y) : 0.0f;
			} else if(jm > kEpsilon){
				// i が原点: j の方向に合わせる。
				angleIP = pm > kEpsilon ? SignedAngle(jx, jy, x, y) : 0.0f;
			}
			const float ijX = (jm - im) / averageMagnitude;
			const float ijY = angleIJ * kAngularWeight;
			const float ipX = (pm - im) / averageMagnitude;
			const float ipY = angleIP * kAngularWeight;
			const float lengthSquared = ijX * ijX + ijY * ijY;
			if(lengthSquared < kEpsilon) continue;
			const float h = 1.0f - (ipX * ijX + ipY * ijY) / lengthSquared;
			influence = (std::min)(influence, h);
		}
		influence = (std::max)(0.0f, influence);
		out[i] = influence;
		total += influence;
	}
	if(total > kEpsilon){
		for(float& weight : out) weight /= total;
		return;
	}
	// どの帯にも入らない (外側の隙間): 一番近いサンプル。
	size_t nearest = 0;
	float best = 1.0e30f;
	for(size_t index = 0; index < count; ++index){
		const float dx = positions[index].first - x;
		const float dy = positions[index].second - y;
		const float distance = dx * dx + dy * dy;
		if(distance < best){ best = distance; nearest = index; }
	}
	std::fill(out.begin(), out.end(), 0.0f);
	out[nearest] = 1.0f;
}

// ---------------------------------------------------------------- state machine

const Runtime::ActiveState* Runtime::FindActive(const LayerRuntime& runtime, int32_t state) const {
	for(auto it = runtime.active.rbegin(); it != runtime.active.rend(); ++it){
		if(it->state == state) return &*it;
	}
	return nullptr;
}

float Runtime::EffectiveWeight(const LayerRuntime& runtime, size_t activeIndex) const {
	if(activeIndex >= runtime.active.size()) return 0.0f;
	const bool primary = activeIndex + 1 == runtime.active.size();
	if(!runtime.transitioning) return primary ? 1.0f : 0.0f;
	const float progress = runtime.duration > 0.0f ? std::clamp(runtime.elapsed / runtime.duration, 0.0f, 1.0f) : 1.0f;
	return primary ? progress : runtime.active[activeIndex].fade * (1.0f - progress);
}

void Runtime::EnterImmediately(int32_t layerIndex, int32_t state, float normalizedTime){
	LayerRuntime& runtime = m_layers[layerIndex];
	runtime.active.clear();
	ActiveState entry;
	entry.state = state;
	entry.normalized = normalizedTime;
	entry.previousNormalized = normalizedTime;
	entry.fade = 1.0f;
	entry.entered = true;
	runtime.active.push_back(entry);
	runtime.transitioning = false;
	runtime.transition = -1;
	runtime.elapsed = 0.0f;
	runtime.duration = 0.0f;
	runtime.sourceState = -1;
}

void Runtime::StartTransition(int32_t layerIndex, int32_t destination, float duration, float offset,
	int32_t transitionIndex, bool fromAnyState){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	TransitionRecord record;
	record.layer = layerIndex;
	record.interrupted = runtime.transitioning;
	record.fromAnyState = fromAnyState;
	const int32_t previous = runtime.active.empty() ? -1 : runtime.active.back().state;
	if(previous >= 0) record.from = layer.states[previous].name;
	record.to = layer.states[destination].name;
	m_startedTransitions.push_back(record);

	if(!(duration > 0.0f) || runtime.active.empty()){
		EnterImmediately(layerIndex, destination, offset);
		return;
	}

	// 今の見た目の重みを固定する。
	std::vector<ActiveState> kept;
	float total = 0.0f;
	for(size_t index = 0; index < runtime.active.size(); ++index){
		ActiveState entry = runtime.active[index];
		entry.fade = EffectiveWeight(runtime, index);
		entry.entered = false;
		if(entry.fade > kMinimumWeight){
			kept.push_back(entry);
			total += entry.fade;
		}
	}
	if(kept.empty()){
		ActiveState entry = runtime.active.back();
		entry.fade = 1.0f;
		entry.entered = false;
		kept.push_back(entry);
		total = 1.0f;
	}
	while(kept.size() > kMaxFadingStates){
		auto smallest = std::min_element(kept.begin(), kept.end(),
			[](const ActiveState& a, const ActiveState& b){ return a.fade < b.fade; });
		total -= smallest->fade;
		kept.erase(smallest);
	}
	for(ActiveState& entry : kept) entry.fade = total > 0.0f ? entry.fade / total : 0.0f;

	ActiveState next;
	next.state = destination;
	next.normalized = offset;
	next.previousNormalized = offset;
	next.fade = 0.0f;
	next.entered = true;
	kept.push_back(next);
	runtime.active = std::move(kept);
	runtime.transitioning = true;
	runtime.transition = transitionIndex;
	runtime.elapsed = 0.0f;
	runtime.duration = duration;
	runtime.sourceState = previous;
}

void Runtime::AdvanceLayer(int32_t layerIndex, float deltaSeconds){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	for(ActiveState& entry : runtime.active){
		if(entry.state < 0 || entry.state >= static_cast<int32_t>(layer.states.size())) continue;
		const State& state = layer.states[entry.state];
		const float duration = MotionDuration(state);
		entry.previousNormalized = entry.normalized;
		if(!state.timeParameter.empty()) continue;      // FollowTimeParameter が決める
		entry.normalized += deltaSeconds * StateSpeed(state) / (duration > 0.0f ? duration : 1.0f);
	}
	if(runtime.transitioning){
		runtime.elapsed += deltaSeconds;
		if(runtime.elapsed >= runtime.duration){
			ActiveState primary = runtime.active.back();
			runtime.active.clear();
			runtime.active.push_back(primary);
			runtime.transitioning = false;
			runtime.transition = -1;
			runtime.elapsed = 0.0f;
			runtime.duration = 0.0f;
			runtime.sourceState = -1;
		}
	}
}

void Runtime::FollowTimeParameter(int32_t layerIndex){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	const auto parameterOf = [&](const ActiveState& entry) -> const std::string* {
		if(entry.state < 0 || entry.state >= static_cast<int32_t>(layer.states.size())) return nullptr;
		const std::string& name = layer.states[entry.state].timeParameter;
		return name.empty() ? nullptr : &name;
	};
	for(size_t index = 0; index < runtime.active.size(); ++index){
		ActiveState& entry = runtime.active[index];
		const std::string* name = parameterOf(entry);
		if(!name) continue;
		// 抜けていく State は、後から入った State が同じ Parameter を使うなら、最後の姿勢で止める。値はもう次の動きのもの。
		bool taken = false;
		for(size_t later = index + 1; later < runtime.active.size() && !taken; ++later){
			const std::string* other = parameterOf(runtime.active[later]);
			taken = other && *other == *name;
		}
		if(taken) continue;
		const bool loop = layer.states[entry.state].loop;
		const float at = GetFloat(*name);
		if(entry.entered){ entry.normalized = entry.previousNormalized = loop ? Fraction(at) : at; continue; }
		if(!loop){ entry.normalized = at; continue; }
		// 1 周して 1 → 0 に戻った時も、近い方へ進んだことにする (足音などの Event のため)。
		const float base = std::floor(entry.normalized);
		float next = base + Fraction(at);
		if(next < entry.normalized - 0.5f) next += 1.0f;
		else if(next > entry.normalized + 0.5f && next >= 1.0f) next -= 1.0f;
		entry.normalized = next;
	}
}

void Runtime::EvaluateTransitions(int32_t layerIndex){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	if(runtime.active.empty()) return;
	const int32_t primary = runtime.active.back().state;

	// 候補の State (from) を優先順に並べる。
	std::vector<int32_t> fromStates;
	if(!runtime.transitioning){
		fromStates.push_back(primary);
	} else {
		InterruptionSource interruption = InterruptionSource::None;
		if(runtime.transition >= 0 && runtime.transition < static_cast<int32_t>(layer.transitions.size())){
			interruption = layer.transitions[runtime.transition].interruption;
		}
		switch(interruption){
		case InterruptionSource::None: break;
		case InterruptionSource::Source: fromStates.push_back(runtime.sourceState); break;
		case InterruptionSource::Destination: fromStates.push_back(primary); break;
		case InterruptionSource::SourceThenDestination:
			fromStates.push_back(runtime.sourceState);
			fromStates.push_back(primary);
			break;
		case InterruptionSource::DestinationThenSource:
			fromStates.push_back(primary);
			fromStates.push_back(runtime.sourceState);
			break;
		}
	}

	auto tryTransition = [&](int32_t transitionIndex, int32_t fromState) -> bool {
		const Transition& transition = layer.transitions[transitionIndex];
		if(runtime.transitioning && transitionIndex == runtime.transition) return false;
		const int32_t destination = FindStateIndex(layer, transition.to);
		if(destination < 0) return false;
		const bool fromAny = transition.from.empty();
		if(fromAny && destination == primary && !transition.canTransitionToSelf) return false;
		const ActiveState* source = FindActive(runtime, fromAny ? primary : fromState);
		const bool sourceLoops = source && source->state >= 0 && layer.states[source->state].loop;
		if(!CheckExitTime(transition, source, sourceLoops)) return false;
		if(!EvaluateConditions(transition)) return false;
		if(transition.conditions.empty() && !transition.hasExitTime) return false;
		ConsumeTriggers(transition);
		StartTransition(layerIndex, destination, transition.duration, transition.offset, transitionIndex, fromAny);
		return true;
	};

	for(int32_t index = 0; index < static_cast<int32_t>(layer.transitions.size()); ++index){
		if(layer.transitions[index].from.empty() && tryTransition(index, primary)) return;
	}
	for(const int32_t fromState : fromStates){
		if(fromState < 0) continue;
		const std::string& fromName = layer.states[fromState].name;
		for(int32_t index = 0; index < static_cast<int32_t>(layer.transitions.size()); ++index){
			const Transition& transition = layer.transitions[index];
			if(transition.from.empty() || transition.from != fromName) continue;
			if(tryTransition(index, fromState)) return;
		}
	}
}

void Runtime::FireEvents(int32_t layerIndex){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	for(size_t activeIndex = 0; activeIndex < runtime.active.size(); ++activeIndex){
		ActiveState& entry = runtime.active[activeIndex];
		const bool primary = activeIndex + 1 == runtime.active.size();
		const bool fire = primary || EffectiveWeight(runtime, activeIndex) > 0.0f;
		if(fire && entry.state >= 0 && entry.state < static_cast<int32_t>(layer.states.size())){
			const State& state = layer.states[entry.state];
			for(const Event& event : state.events){
				const float time = std::clamp(event.time, 0.0f, 1.0f);
				int crossings = 0;
				if(state.loop){
					// prev < k + time <= now (入った直後は prev <= k + time) となる k >= 0 の数。
					// 候補は広めに取り、同じ式 (k + time) だけで比べる。式が違うと、丸め誤差で前後どちらの Frame からも漏れる。
					const float first = std::floor(entry.previousNormalized - time);
					const float last = std::ceil(entry.normalized - time);
					for(float k = (std::max)(0.0f, first); k <= last; k += 1.0f){
						const float at = k + time;
						if(at > entry.normalized) break;
						if(at > entry.previousNormalized || (entry.entered && at >= entry.previousNormalized)) ++crossings;
						if(crossings > 16) break;
					}
				} else {
					if((time > entry.previousNormalized || (entry.entered && time >= entry.previousNormalized)) &&
						time <= entry.normalized){
						crossings = 1;
					}
				}
				for(int i = 0; i < crossings; ++i){
					FiredEvent fired;
					fired.sequence = ++m_eventSequence;
					fired.layer = layerIndex;
					fired.state = state.name;
					fired.event = event;
					fired.normalizedTime = entry.normalized;
					m_events.push_back(std::move(fired));
				}
			}
		}
		entry.entered = false;
	}
}

void Runtime::BuildOutput(int32_t layerIndex){
	LayerRuntime& runtime = m_layers[layerIndex];
	const Layer& layer = m_asset.layers[layerIndex];
	LayerOutput& output = m_output[layerIndex];
	output.weight = layerIndex == 0 ? 1.0f : runtime.weight;
	output.blending = layerIndex == 0 ? LayerBlending::Override : layer.blending;
	output.clips.clear();
	std::vector<float> weights;
	for(size_t activeIndex = 0; activeIndex < runtime.active.size(); ++activeIndex){
		const ActiveState& entry = runtime.active[activeIndex];
		if(entry.state < 0 || entry.state >= static_cast<int32_t>(layer.states.size())) continue;
		const float stateWeight = EffectiveWeight(runtime, activeIndex);
		if(stateWeight <= kMinimumWeight) continue;
		const State& state = layer.states[entry.state];
		MotionWeights(state, weights);
		for(size_t child = 0; child < weights.size(); ++child){
			if(weights[child] <= kMinimumWeight) continue;
			const std::string& clip = state.motion.type == MotionType::Clip
				? state.motion.clip
				: state.motion.children[child].clip;
			const ClipInfo info = QueryClip(clip);
			ClipSample sample;
			sample.clip = clip;
			sample.weight = stateWeight * weights[child];
			sample.valid = info.valid;
			sample.duration = info.valid ? info.durationSeconds : 0.0f;
			if(state.loop){
				sample.time = Fraction(entry.normalized) * sample.duration;
				sample.previousTime = Fraction(entry.previousNormalized) * sample.duration;
				sample.wraps = static_cast<int32_t>(std::floor(entry.normalized) - std::floor(entry.previousNormalized));
				if(sample.wraps < 0) sample.wraps = 0;
			} else {
				sample.time = std::clamp(entry.normalized, 0.0f, 1.0f) * sample.duration;
				sample.previousTime = std::clamp(entry.previousNormalized, 0.0f, 1.0f) * sample.duration;
			}
			if(entry.entered) sample.previousTime = sample.time;
			output.clips.push_back(std::move(sample));
		}
	}
}

void Runtime::Update(float deltaSeconds){
	m_events.clear();
	m_startedTransitions.clear();
	if(!m_initialized) return;
	const float dt = (std::max)(0.0f, deltaSeconds);
	for(int32_t layer = 0; layer < LayerCount(); ++layer){
		if(m_layers[layer].active.empty()) continue;
		AdvanceLayer(layer, dt);
		// 先に遷移を決める。この Frame の Parameter は遷移先のもので、抜けていく State に使うと姿勢が飛ぶ。
		EvaluateTransitions(layer);
		FollowTimeParameter(layer);
		// Root Motion 用: このUpdateで入った State は差分 0 で出力したいので、BuildOutput を FireEvents の前に行う。
		BuildOutput(layer);
		FireEvents(layer);
	}
}

bool Runtime::Play(std::string_view state, int32_t layer, float normalizedTime){
	if(layer < 0 || layer >= LayerCount()) return false;
	const int32_t index = FindStateIndex(m_asset.layers[layer], state);
	if(index < 0) return false;
	StartTransition(layer, index, 0.0f, normalizedTime, -1, false);
	BuildOutput(layer);
	return true;
}

bool Runtime::CrossFade(std::string_view state, float durationSeconds, int32_t layer, float normalizedTime){
	if(layer < 0 || layer >= LayerCount()) return false;
	const int32_t index = FindStateIndex(m_asset.layers[layer], state);
	if(index < 0) return false;
	StartTransition(layer, index, durationSeconds, normalizedTime, -1, false);
	BuildOutput(layer);
	return true;
}

bool Runtime::SetLayerWeight(int32_t layer, float weight){
	if(layer <= 0 || layer >= LayerCount()) return false;
	m_layers[layer].weight = std::clamp(weight, 0.0f, 1.0f);
	m_output[layer].weight = m_layers[layer].weight;
	return true;
}

float Runtime::GetLayerWeight(int32_t layer) const {
	if(layer < 0 || layer >= LayerCount()) return 0.0f;
	return layer == 0 ? 1.0f : m_layers[layer].weight;
}

// ---------------------------------------------------------------- queries

int32_t Runtime::CurrentStateIndex(int32_t layer) const {
	if(layer < 0 || layer >= LayerCount() || m_layers[layer].active.empty()) return -1;
	return m_layers[layer].active.back().state;
}

std::string_view Runtime::CurrentStateName(int32_t layer) const {
	const int32_t state = CurrentStateIndex(layer);
	if(state < 0) return {};
	return m_asset.layers[layer].states[state].name;
}

std::string_view Runtime::TransitionSourceName(int32_t layer) const {
	if(!IsInTransition(layer)) return {};
	const int32_t source = m_layers[layer].sourceState;
	if(source < 0) return {};
	return m_asset.layers[layer].states[source].name;
}

bool Runtime::IsInTransition(int32_t layer) const {
	return layer >= 0 && layer < LayerCount() && m_layers[layer].transitioning;
}

float Runtime::TransitionProgress(int32_t layer) const {
	if(!IsInTransition(layer)) return 0.0f;
	const LayerRuntime& runtime = m_layers[layer];
	return runtime.duration > 0.0f ? std::clamp(runtime.elapsed / runtime.duration, 0.0f, 1.0f) : 1.0f;
}

int32_t Runtime::ActiveTransitionIndex(int32_t layer) const {
	return IsInTransition(layer) ? m_layers[layer].transition : -1;
}

float Runtime::CurrentNormalizedTime(int32_t layer) const {
	if(layer < 0 || layer >= LayerCount() || m_layers[layer].active.empty()) return 0.0f;
	return m_layers[layer].active.back().normalized;
}

float Runtime::StateWeight(int32_t layer, int32_t state) const {
	if(layer < 0 || layer >= LayerCount()) return 0.0f;
	const LayerRuntime& runtime = m_layers[layer];
	float weight = 0.0f;
	for(size_t index = 0; index < runtime.active.size(); ++index){
		if(runtime.active[index].state == state) weight += EffectiveWeight(runtime, index);
	}
	return weight;
}

} // namespace animator
