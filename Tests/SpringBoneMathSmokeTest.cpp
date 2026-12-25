// 髪や服の骨を揺らす計算 (Scene/System/Animation/SpringBoneMath.h) の単体テスト。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Scene/System/Animation/SpringBoneMath.h"

using namespace springbone;
using footik::Length;

namespace {
const std::vector<Capsule> kNone;
bool Near(V3 a, V3 b, float e){ return Length(a - b) < e; }

// 付け根を speed (m/s) で 1 秒動かした後の、付け根から見た先の位置。
V3 Run(float rate, float speed, const Settings& settings){
	Joint joint;
	V3 tip;
	const int frames = static_cast<int>(rate);
	for(int i = 0; i <= frames; ++i){
		const V3 head{ 0, 1, speed * static_cast<float>(i) / rate };
		tip = Step(joint, head, head + V3{ 0, -0.2f, 0 }, i ? 1.0f / rate : 0.0f, settings, kNone) - head;
		assert(std::fabs(Length(tip) - 0.2f) < 1.0e-4f);   // 骨は伸び縮みしない
	}
	return tip;
}
}

int main(){
	const V3 head{ 0, 1, 0 }, goal{ 0.2f, 1, 0 };
	Settings settings;
	// 動かなければ、元の姿勢のまま。
	Joint joint;
	for(int i = 0; i < 120; ++i) assert(Near(Step(joint, head, goal, 1.0f / 60.0f, settings, kNone), goal, 1.0e-4f));
	// 付け根が急に動くと遅れ、やがて戻る。
	V3 tip = Step(joint, head + V3{ 0, 0, 0.1f }, goal + V3{ 0, 0, 0.1f }, 1.0f / 60.0f, settings, kNone);
	tip = Step(joint, head + V3{ 0, 0, 0.1f }, goal + V3{ 0, 0, 0.1f }, 1.0f / 60.0f, settings, kNone);
	assert(Length(tip - goal - V3{ 0, 0, 0.1f }) > 0.005f);
	for(int i = 0; i < 240; ++i) tip = Step(joint, head + V3{ 0, 0, 0.1f }, goal + V3{ 0, 0, 0.1f }, 1.0f / 60.0f, settings, kNone);
	assert(Near(tip, goal + V3{ 0, 0, 0.1f }, 1.0e-3f));
	// 止めている間 (deltaTime 0) は、体に付いて動くだけ。
	assert(Near(Step(joint, head, goal, 0.0f, settings, kNone), goal, 1.0e-3f));
	// 瞬間移動では揺れない。
	assert(Near(Step(joint, head + V3{ 50, 0, 0 }, goal + V3{ 50, 0, 0 }, 1.0f / 60.0f, settings, kNone), goal + V3{ 50, 0, 0 }, 1.0e-4f));

	// 重力で下がり、角度の限りで止まる。
	settings.gravity = 200.0f;
	settings.maxAngle = 30.0f;
	joint = {};
	for(int i = 0; i < 300; ++i) tip = Step(joint, head, goal, 1.0f / 60.0f, settings, kNone);
	assert(std::fabs(footik::Dot(footik::Unit(tip - head), { 1, 0, 0 }) - std::cos(30.0f * 0.01745329f)) < 2.0e-3f && tip.y < head.y);

	// 空気: 速いほど後ろへなびく。等速で空気が無ければ、なびかない。
	settings = {};
	assert(Near(Run(60, 10, settings), { 0, -0.2f, 0 }, 2.0e-3f));
	settings.drag = 1.0f;
	const float slow = Run(60, 4, settings).z, fast = Run(60, 16, settings).z;
	assert(slow < -0.005f && fast < slow * 1.5f);
	// フレームレートで変わらない。
	assert(Near(Run(30, 10, settings), Run(144, 10, settings), 0.01f));

	// 当たり: 先は球の外。
	settings = {};
	settings.gravity = 60.0f;
	settings.radius = 0.02f;
	const std::vector<Capsule> ball{ { { 0.15f, 0.9f, -1 }, { 0.15f, 0.9f, 1 }, 0.06f } };
	joint = {};
	for(int i = 0; i < 300; ++i) tip = Step(joint, head, goal, 1.0f / 60.0f, settings, ball);
	const float away = std::hypot(tip.x - 0.15f, tip.y - 0.9f);
	assert(away > 0.075f && std::fabs(Length(tip - head) - 0.2f) < 1.0e-4f);
	std::puts("SpringBoneMathSmokeTest passed");
}
