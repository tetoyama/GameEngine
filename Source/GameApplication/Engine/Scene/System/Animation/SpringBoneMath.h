// =======================================================================
//
// SpringBoneMath.h
//
// 髪や服の骨を、ばねで揺らす計算 (SpringBone.cpp)。Engine に依存しない (Tests/SpringBoneMathSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include "Scene/System/Animation/FootIKMath.h"

namespace springbone {

using footik::Q;
using footik::V3;

struct Settings {
	float frequency = 3.0f;      // 元の姿勢へ戻る速さ (1 秒に揺れる回数)
	float damping = 0.35f;       // 揺れの収まり方。1 で揺れ戻さない
	float gravity = 0.0f;        // 下へ引く強さ (m/s²)
	float drag = 0.0f;           // 空気に引かれる強さ (1/s)。速く動くほど後ろへなびく
	float maxAngle = 60.0f;      // 元の向きから離れてよい角度 (度)
	float radius = 0.0f;         // 骨の先の太さ (m)
	V3 wind;                     // 風の速さ (m/s)
};
// 太さのある線分 (from == to なら球)。中へ入れない。
struct Capsule { V3 from, to; float radius = 0.0f; };

struct Joint {
	V3 tip, velocity;            // 骨の先の位置と速さ (World)
	V3 head, goal;               // 前回の付け根と、揺れが無い時の先
	bool started = false;
};

inline V3 Mix(V3 a, V3 b, float t){ return a + (b - a) * t; }

// head から length の所へ。元の向き (rest) からの角度も収める。
inline V3 Hold(V3 tip, V3 head, V3 rest, float length, float maxAngle){
	V3 way = footik::Unit(tip - head, rest);
	const float limit = std::cos((std::clamp)(maxAngle, 0.0f, 180.0f) * 0.01745329f), along = footik::Dot(way, rest);
	if(along < limit){
		const V3 side = footik::Unit(way - rest * along, { 0, 0, 0 });
		way = footik::Length(side) < 0.5f ? rest : rest * limit + side * std::sqrt((std::max)(0.0f, 1.0f - limit * limit));
	}
	return head + way * length;
}

inline V3 PushOut(V3 tip, float radius, const Capsule& capsule){
	const V3 line = capsule.to - capsule.from;
	const float size = footik::Dot(line, line);
	const float at = size > 1.0e-10f ? (std::clamp)(footik::Dot(tip - capsule.from, line) / size, 0.0f, 1.0f) : 0.0f;
	const V3 nearest = capsule.from + line * at, out = tip - nearest;
	const float distance = footik::Length(out), wanted = capsule.radius + radius;
	return distance >= wanted || distance < 1.0e-6f ? tip : nearest + out * (wanted / distance);
}

// head: 今の付け根、goal: 揺れが無い時の先。戻り値は揺れた先の位置。
// 刻みを細かく固定するので、フレームレートが変わっても同じように揺れる。
template<class Capsules>
V3 Step(Joint& joint, V3 head, V3 goal, float deltaTime, const Settings& settings, const Capsules& capsules){
	const float length = footik::Length(goal - head);
	// 瞬間移動 (と最初) は、揺れを引き継がない。
	if(!joint.started || footik::Length(head - joint.head) > 1.0f + 80.0f * deltaTime){
		joint = { goal, {}, head, goal, true };
		return goal;
	}
	if(length < 1.0e-5f) return goal;
	if(deltaTime > 0.0f){
		const float time = (std::min)(deltaTime, 0.1f);
		const int steps = (std::max)(1, static_cast<int>(std::ceil(time * 120.0f - 0.001f)));
		const float h = time / static_cast<float>(steps), omega = 6.2831853f * (std::clamp)(settings.frequency, 0.0f, 15.0f);
		const V3 carried = (goal - joint.goal) * (1.0f / time);      // 体と一緒に動く速さ。揺れはこれとの差だけを抑える
		const float keep = std::exp(-2.0f * settings.damping * omega * h), air = std::exp(-(std::max)(0.0f, settings.drag) * h);
		for(int i = 1; i <= steps; ++i){
			const float t = static_cast<float>(i) / static_cast<float>(steps);
			const V3 root = Mix(joint.head, head, t), target = Mix(joint.goal, goal, t), before = joint.tip;
			const V3 left = Mix(joint.goal, goal, t - 1.0f / static_cast<float>(steps)) - joint.tip;
			joint.velocity = joint.velocity + left * (omega * omega * h) + V3{ 0, -settings.gravity * h, 0 };
			joint.velocity = carried + (joint.velocity - carried) * keep;
			joint.velocity = settings.wind + (joint.velocity - settings.wind) * air;
			const V3 rest = footik::Unit(target - root);
			V3 tip = Hold(joint.tip + joint.velocity * h, root, rest, length, settings.maxAngle);
			for(const Capsule& capsule : capsules) tip = PushOut(tip, settings.radius, capsule);
			joint.tip = Hold(tip, root, rest, length, 180.0f);
			joint.velocity = (joint.tip - before) * (1.0f / h);
		}
	}
	else joint.tip = Hold(joint.tip + (goal - joint.goal), head, footik::Unit(goal - head), length, settings.maxAngle);
	joint.head = head;
	joint.goal = goal;
	return joint.tip;
}

} // namespace springbone
