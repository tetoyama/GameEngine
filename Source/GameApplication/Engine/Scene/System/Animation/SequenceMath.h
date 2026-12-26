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
enum class Ease : uint8_t { Linear, Hold, EaseIn, EaseOut, EaseInOut, Overshoot, Bounce, Smooth, Curve };
inline constexpr const char* kEaseNames[] = { "Linear", "Hold", "EaseIn", "EaseOut", "EaseInOut", "Overshoot", "Bounce", "Smooth", "Curve" };

enum class Wrap : uint8_t { Once, Loop, PingPong };
inline constexpr const char* kWrapNames[] = { "Once", "Loop", "PingPong" };

struct Key {
	float time = 0.0f;
	Value value{};
	Ease ease = Ease::EaseInOut;
	Value in{}, out{};        // この Key に入る時と出る時の傾き (毎秒)。Curve の区間だけが使う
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

// 両端の値と傾き (span あたり) を通る曲線。
inline float Hermite(float a, float slopeA, float b, float slopeB, float t){
	const float t2 = t * t, t3 = t2 * t;
	return (2 * t3 - 3 * t2 + 1) * a + (t3 - 2 * t2 + t) * slopeA + (3 * t2 - 2 * t3) * b + (t3 - t2) * slopeB;
}
inline float HermiteSlope(float a, float slopeA, float b, float slopeB, float t){
	return (6 * t * t - 6 * t) * (a - b) + (3 * t * t - 4 * t + 1) * slopeA + (3 * t * t - 2 * t) * slopeB;
}

// 前後の Key から決まる、折れない傾き (毎秒)。間隔の違う Key でも速さが急に変わらないよう、時間で割る。
inline float SmoothSlope(const std::vector<Key>& keys, size_t index, size_t channel){
	const Key& before = keys[index > 0 ? index - 1 : index];
	const Key& after = keys[index + 1 < keys.size() ? index + 1 : index];
	const float span = after.time - before.time;
	return span > 0.0f ? (after.value[channel] - before.value[channel]) / span : 0.0f;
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
		// 通る点で折れない曲線 (カメラの道など)。
		for(size_t i = 0; i < result.size(); ++i)
			result[i] = Hermite(a.value[i], SmoothSlope(keys, next - 1, i) * span, b.value[i], SmoothSlope(keys, next, i) * span, t);
		return result;
	}
	if(a.ease == Ease::Curve){
		for(size_t i = 0; i < result.size(); ++i) result[i] = Hermite(a.value[i], a.out[i] * span, b.value[i], b.in[i] * span, t);
		return result;
	}
	const float weight = ApplyEase(a.ease, t);
	for(size_t i = 0; i < result.size(); ++i) result[i] = a.value[i] + (b.value[i] - a.value[i]) * weight;
	return result;
}

// ---- 曲線の編集 ----

// index から次の Key までを、今の形のまま (Bounce などは端の傾きだけ似せて) 手で曲げられる Curve にする。
inline void MakeCurve(std::vector<Key>& keys, size_t index){
	if(index >= keys.size() || keys[index].ease == Ease::Curve) return;
	const Ease ease = keys[index].ease;
	if(index + 1 < keys.size()){
		Key& a = keys[index];
		Key& b = keys[index + 1];
		const float span = b.time - a.time;
		for(size_t i = 0; i < a.value.size(); ++i){
			const float line = span > 0.0f ? (b.value[i] - a.value[i]) / span : 0.0f;
			switch(ease){
			case Ease::Smooth: a.out[i] = SmoothSlope(keys, index, i); b.in[i] = SmoothSlope(keys, index + 1, i); break;
			case Ease::EaseIn: a.out[i] = 0.0f; b.in[i] = line * 3.0f; break;
			case Ease::EaseOut: a.out[i] = line * 3.0f; b.in[i] = 0.0f; break;
			case Ease::Overshoot: a.out[i] = line * 4.70158f; b.in[i] = 0.0f; break;
			case Ease::Linear: a.out[i] = b.in[i] = line; break;
			default: a.out[i] = b.in[i] = 0.0f; break;
			}
		}
	}
	keys[index].ease = Ease::Curve;
}

// time に Key を足し、その番号を返す。Curve の区間は形が変わらない。既に Key があればそれを返す。
inline size_t InsertKey(std::vector<Key>& keys, float time){
	const size_t next = static_cast<size_t>(std::lower_bound(keys.begin(), keys.end(), time,
		[](const Key& key, float t){ return key.time < t; }) - keys.begin());
	if(next < keys.size() && keys[next].time - time < 0.005f) return next;
	if(next > 0 && time - keys[next - 1].time < 0.005f) return next - 1;
	Key key;
	key.time = time;
	key.value = Evaluate(keys, time);
	if(!keys.empty()) key.ease = keys[next > 0 ? next - 1 : 0].ease;
	if(next > 0 && next < keys.size() && key.ease == Ease::Curve){
		const Key& a = keys[next - 1];
		const Key& b = keys[next];
		const float span = b.time - a.time;
		for(size_t i = 0; i < key.value.size(); ++i)
			key.in[i] = key.out[i] = HermiteSlope(a.value[i], a.out[i] * span, b.value[i], b.in[i] * span, (time - a.time) / span) / span;
	}
	keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(next), key);
	return next;
}

// chosen の Key をまとめて動かせる時間のうち、wanted に最も近いもの。順番は入れ替わらず、0 秒より前へも出ない。
inline float ClampMove(const std::vector<Key>& keys, const std::vector<bool>& chosen, float wanted){
	constexpr float kGap = 0.01f;
	for(size_t i = 0; i < keys.size() && i < chosen.size(); ++i){
		if(!chosen[i]) continue;
		if(i == 0) wanted = (std::max)(wanted, -keys[i].time);
		else if(!chosen[i - 1]) wanted = (std::max)(wanted, (std::min)(keys[i - 1].time + kGap - keys[i].time, 0.0f));
		if(i + 1 < keys.size() && !chosen[i + 1]) wanted = (std::min)(wanted, (std::max)(keys[i + 1].time - kGap - keys[i].time, 0.0f));
	}
	return wanted;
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
