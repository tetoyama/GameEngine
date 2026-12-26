// 足を地面に合わせる計算 (Scene/System/Animation/FootIKMath.h) の単体テスト。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

#include "Scene/System/Animation/FootIKMath.h"

using namespace footik;

namespace {
bool Near(float a, float b, float e = 1.0e-3f){ return std::fabs(a - b) < e; }
bool Near(V3 a, V3 b, float e = 1.0e-3f){ return Length(a - b) < e; }

// 回転だけで関節の位置が再現でき、骨の長さが変わらないこと。
void Check(const Leg& leg, const LegResult& r){
	const float a = Length(leg.knee - leg.hip), b = Length(leg.ankle - leg.knee);
	assert(Near(Length(r.knee - leg.hip), a) && Near(Length(r.ankle - r.knee), b));
	assert(Near(leg.hip + Rotate(r.thigh, leg.knee - leg.hip), r.knee));
	assert(Near(r.knee + Rotate(r.shin, leg.ankle - leg.knee), r.ankle));
}
}

int main(){
	assert(Near(Rotate(Arc({ 1, 0, 0 }, { 0, 0, 2 }), { 1, 0, 0 }), { 0, 0, 1 }));
	assert(Near(Rotate(Arc({ 0, 1, 0 }, { 0, -1, 0 }), { 0, 1, 0 }), { 0, -1, 0 }));
	const Q turn = Arc({ 1, 0, 0 }, { 0, 1, 0 }), tip = Arc({ 0, 1, 0 }, { 0, 0, 1 });
	assert(Near(Rotate(tip * turn, { 1, 0, 0 }), Rotate(tip, Rotate(turn, { 1, 0, 0 }))));

	const Leg leg{ { 0, 0.9f, 0 }, { 0, 0.5f, 0.08f }, { 0, 0.1f, 0 } };
	const V3 forward{ 0, 0, 1 };
	// 動かさなければ、そのまま。伸び切った脚でも同じ。
	LegResult same = SolveLeg(leg, leg.ankle, forward);
	Check(leg, same);
	assert(Near(same.knee, leg.knee) && Near(same.ankle, leg.ankle));
	const Leg straight{ { 0, 0.9f, 0 }, { 0, 0.5f, 0 }, { 0, 0.1f, 0 } };
	same = SolveLeg(straight, straight.ankle, forward);
	Check(straight, same);
	assert(Near(same.knee, straight.knee) && Near(same.ankle, straight.ankle));
	// 持ち上げると膝は前へ曲がる。
	const LegResult up = SolveLeg(straight, { 0, 0.35f, 0 }, forward);
	Check(straight, up);
	assert(Near(up.ankle, { 0, 0.35f, 0 }) && up.knee.z > 0.1f);
	// ほとんど伸びた脚がわずかに逆へ反っていても、縮めた時に膝が後ろへ折れない。深く曲がった脚はそのまま。
	const Leg bowed{ { 0, 0.9f, 0 }, { 0, 0.5f, -0.05f }, { 0, 0.1f, 0 } };
	assert(SolveLeg(bowed, { 0, 0.3f, 0 }, forward).knee.z < -0.1f);
	const LegResult front = SolveLeg(bowed, { 0, 0.3f, 0 }, forward, {}, 0.0f, true);
	Check(bowed, front);
	assert(front.knee.z > 0.1f);
	const LegResult kept = SolveLeg(leg, { 0, 0.3f, 0 }, forward, {}, 0.0f, true);
	assert(Near(kept.knee, SolveLeg(leg, { 0, 0.3f, 0 }, forward).knee));
	// 届かない所へは、その向きへ伸びるだけ。
	const LegResult far = SolveLeg(leg, { 0, -3, 0 }, forward);
	Check(leg, far);
	assert(far.ankle.y > 0.05f && far.ankle.y < 0.1f && Near(far.ankle.x, 0) && std::fabs(far.ankle.z) < 1.0e-3f);
	std::mt19937 random(7);
	std::uniform_real_distribution<float> range(-0.6f, 0.6f);
	for(int i = 0; i < 2000; ++i){
		const Leg any{ { 0, 0.9f, 0 }, { range(random), 0.5f + range(random), range(random) }, { range(random), range(random), range(random) } };
		Check(any, SolveLeg(any, { range(random), range(random), range(random) }, forward));
	}
	assert(Near(LimitTilt({ 0.1f, 1, 0 }, 40), Unit({ 0.1f, 1, 0 })));
	const V3 steep = LimitTilt({ 1, 0.2f, 0 }, 40);
	assert(Near(Length(steep), 1) && Near(steep.y, std::cos(40 * 0.01745329f)) && steep.x > 0);
	assert(Follow(10, 0) == 0.0f && Near((1 - Follow(10, 0.05f)) * (1 - Follow(10, 0.05f)), 1 - Follow(10, 0.1f)));
	std::puts("FootIKMathSmokeTest passed");
	return 0;
}
