// =======================================================================
//
// SequenceMath.h
//
// タイムライン (SequenceComponent) の時間と値の計算。Engine に依存しない (Tests/SequenceMathSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sequence {

using Value = std::array<float, 4>;

// Key から次の Key までの変わり方。
enum class Ease : uint8_t { Linear, Hold, EaseIn, EaseOut, EaseInOut, Overshoot, Bounce, Smooth };
inline constexpr const char* kEaseNames[] = { "Linear", "Hold", "EaseIn", "EaseOut", "EaseInOut", "Overshoot", "Bounce", "Smooth" };

enum class Wrap : uint8_t { Once, Loop, PingPong };
inline constexpr const char* kWrapNames[] = { "Once", "Loop", "PingPong" };

struct Key {
	float time = 0.0f;
	Value value{};
	Ease ease = Ease::EaseInOut;
};

inline float ApplyEase(Ease ease, float t){
	switch(ease){
	case Ease::Hold: return t >= 1.0f ? 1.0f : 0.0f;
	case Ease::EaseIn: return t * t * t;
	case Ease::EaseOut: { const float u = 1.0f - t; return 1.0f - u * u * u; }
	case Ease::EaseInOut: return t * t * (3.0f - 2.0f * t);
	case Ease::Overshoot: { const float u = t - 1.0f; return 1.0f + u * u * (2.70158f * u + 1.70158f); }
	case Ease::Bounce: {
		constexpr float n = 7.5625f;
		if(t < 1.0f / 2.75f) return n * t * t;
		if(t < 2.0f / 2.75f){ t -= 1.5f / 2.75f; return n * t * t + 0.75f; }
		if(t < 2.5f / 2.75f){ t -= 2.25f / 2.75f; return n * t * t + 0.9375f; }
		t -= 2.625f / 2.75f;
		return n * t * t + 0.984375f;
	}
	default: return t;
	}
}

// keys は time の昇順。最初の Key より前と最後の Key より後は、その Key の値のまま。
inline Value Evaluate(const std::vector<Key>& keys, float time){
	if(keys.empty()) return {};
	if(time <= keys.front().time) return keys.front().value;
	if(time >= keys.back().time) return keys.back().value;
	const size_t next = static_cast<size_t>(std::upper_bound(keys.begin(), keys.end(), time,
		[](float t, const Key& key){ return t < key.time; }) - keys.begin());
	const Key& a = keys[next - 1];
	const Key& b = keys[next];
	const float span = b.time - a.time;
	const float t = span > 0.0f ? (time - a.time) / span : 1.0f;
	Value result;
	if(a.ease == Ease::Smooth){
		// 通る点で折れない曲線 (カメラの道など)。間隔の違う Key でも速さが急に変わらないよう、時間で割った傾きを使う。
		const Key& before = next >= 2 ? keys[next - 2] : a;
		const Key& after = next + 1 < keys.size() ? keys[next + 1] : b;
		const float t2 = t * t, t3 = t2 * t;
		const float spanA = b.time - before.time, spanB = after.time - a.time;
		for(size_t i = 0; i < result.size(); ++i){
			const float slopeA = spanA > 0.0f ? (b.value[i] - before.value[i]) / spanA * span : 0.0f;
			const float slopeB = spanB > 0.0f ? (after.value[i] - a.value[i]) / spanB * span : 0.0f;
			result[i] = (2 * t3 - 3 * t2 + 1) * a.value[i] + (t3 - 2 * t2 + t) * slopeA + (3 * t2 - 2 * t3) * b.value[i] + (t3 - t2) * slopeB;
		}
		return result;
	}
	const float weight = ApplyEase(a.ease, t);
	for(size_t i = 0; i < result.size(); ++i) result[i] = a.value[i] + (b.value[i] - a.value[i]) * weight;
	return result;
}

struct Clock {
	float time = 0.0f;
	float direction = 1.0f;   // -1 = 逆向き
	bool playing = false;
	bool fresh = true;        // time ちょうどの合図をまだ出していない
};

// 時計を dt 進める。前向きに通り過ぎた合図の番号を passed(index) へ渡す。逆向きでは合図を出さない。
template<typename EventTimes, typename Passed>
void Advance(Clock& clock, float dt, float length, Wrap wrap, const EventTimes& eventTimes, Passed&& passed){
	if(!clock.playing) return;
	const auto emit = [&](float from, float to){
		for(size_t i = 0; i < eventTimes.size(); ++i){
			const float at = (std::min)(eventTimes[i], length);
			if((at > from || (clock.fresh && at >= from)) && at <= to) passed(i);
		}
		clock.fresh = false;
	};
	if(length <= 0.0f){
		clock.time = 0.0f;
		if(clock.direction > 0.0f) emit(0.0f, 0.0f);
		clock.playing = false;
		return;
	}
	float left = (std::max)(dt, 0.0f);
	// 1 回で何周もするほど短いものは、周回の途中を飛ばす。
	if(left > length * 16.0f) left = std::fmod(left, length * 2.0f);
	for(;;){
		const float from = clock.time;
		if(clock.direction > 0.0f){
			const float room = (std::max)(length - from, 0.0f);
			clock.time = left < room ? from + left : length;
			emit(from, clock.time);
			if(left < room) return;
			left -= room;
			if(wrap == Wrap::Once){ clock.playing = false; return; }
			if(wrap == Wrap::Loop){ clock.time = 0.0f; clock.fresh = true; }
			else clock.direction = -1.0f;
		} else{
			const float room = (std::max)(from, 0.0f);
			clock.time = left < room ? from - left : 0.0f;
			if(left < room) return;
			left -= room;
			if(wrap == Wrap::Once){ clock.playing = false; clock.fresh = true; return; }
			if(wrap == Wrap::Loop) clock.time = length;
			else{ clock.direction = 1.0f; clock.fresh = true; }
		}
		if(left <= 0.0f) return;
	}
}

} // namespace sequence
