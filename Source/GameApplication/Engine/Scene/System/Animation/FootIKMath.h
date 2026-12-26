// =======================================================================
//
// FootIKMath.h
//
// 足を地面に合わせる計算 (FootIKSystem)。Engine に依存しない (Tests/FootIKMathSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>

namespace footik {

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b){ return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b){ return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 v, float s){ return { v.x * s, v.y * s, v.z * s }; }
inline float Dot(V3 a, V3 b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b){ return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float Length(V3 v){ return std::sqrt(Dot(v, v)); }
inline V3 Unit(V3 v, V3 fallback = { 0, 1, 0 }){ const float l = Length(v); return l > 1.0e-6f ? v * (1.0f / l) : fallback; }

struct Q { float x = 0, y = 0, z = 0, w = 1; };
inline Q operator*(Q a, Q b){   // b を掛けてから a
	return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
inline V3 Rotate(Q q, V3 v){
	const V3 u{ q.x, q.y, q.z }, t = Cross(u, v) * 2.0f;
	return v + t * q.w + Cross(u, t);
}
// from の向きを to の向きへ回す、最短の回転。
inline Q Arc(V3 from, V3 to){
	from = Unit(from);
	to = Unit(to);
	const float d = Dot(from, to);
	if(d < -0.99999f){
		const V3 axis = Unit(std::fabs(from.x) < 0.9f ? Cross(from, { 1, 0, 0 }) : Cross(from, { 0, 1, 0 }));
		return { axis.x, axis.y, axis.z, 0 };
	}
	const V3 c = Cross(from, to);
	const float w = 1.0f + d, l = std::sqrt(Dot(c, c) + w * w);
	return { c.x / l, c.y / l, c.z / l, w / l };
}
// up から maxDegrees までに収めた法線。
inline V3 LimitTilt(V3 normal, float maxDegrees){
	normal = Unit(normal);
	const float limit = std::cos(maxDegrees * 0.01745329f);
	if(normal.y >= limit) return normal;
	const V3 side = Unit({ normal.x, 0, normal.z }, { 1, 0, 0 });
	return side * std::sqrt((std::max)(0.0f, 1.0f - limit * limit)) + V3{ 0, limit, 0 };
}

struct Leg { V3 hip, knee, ankle; };
struct LegResult {
	Q thigh, shin;      // 元の向きに掛ける World 回転 (付け根はそれぞれ hip, knee)
	V3 knee, ankle;     // 動かした後の位置
};
// 足首を target へ。膝は今曲がっている向きのまま。届かない時は伸び切る少し手前で止める。
// bend を渡すと、膝を bendWeight の割合でその向きへ出す。
// kneeForward: ほとんど伸びた脚が動きの混ぜ合わせで逆へ反っていたら、膝を forward (つま先) の側へ直す。そのまま縮めると逆に折れる。
inline LegResult SolveLeg(const Leg& leg, V3 target, V3 forward, V3 bend = {}, float bendWeight = 0.0f, bool kneeForward = false){
	const V3 thigh = leg.knee - leg.hip, shin = leg.ankle - leg.knee;
	const float a = Length(thigh), b = Length(shin);
	LegResult out;
	out.knee = leg.knee;
	out.ankle = leg.ankle;
	if(a < 1.0e-5f || b < 1.0e-5f) return out;
	const V3 before = Unit(leg.ankle - leg.hip, { 0, -1, 0 }), after = Unit(target - leg.hip, before);
	const float current = Length(leg.ankle - leg.hip);
	// 元の姿勢が伸び切っていたら、それ以上は縮めない (何もしない足が動かないように)。
	const float reach = (std::max)((a + b) * 0.998f, (std::min)(current, a + b));
	const float d = std::clamp(Length(target - leg.hip), std::fabs(a - b) * 1.001f + 1.0e-5f, reach);
	V3 pole = thigh - before * Dot(thigh, before);
	if(Length(pole) < a * 0.02f) pole = forward - before * Dot(forward, before);
	else if(kneeForward && Length(pole) < a * 0.35f){
		const V3 front = forward - before * Dot(forward, before);
		if(const float size = Length(front); size > 0.3f){
			const V3 toes = front * (1.0f / size);
			if(const float back = Dot(pole, toes); back < 0.0f) pole = pole - toes * (2.0f * back);
		}
	}
	pole = Rotate(Arc(before, after), pole);
	pole = Unit(pole - after * Dot(pole, after), { 0, 0, 1 });
	if(bendWeight > 0.0f && Length(bend) > 1.0e-4f){
		const V3 wanted = Unit(bend - after * Dot(bend, after), pole);
		V3 mixed = pole * (1.0f - bendWeight) + wanted * bendWeight;
		pole = Length(mixed) > 0.05f ? Unit(mixed, wanted) : wanted;
	}
	const float c = std::clamp((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f);
	out.knee = leg.hip + after * (a * c) + pole * (a * std::sqrt((std::max)(0.0f, 1.0f - c * c)));
	out.ankle = leg.hip + after * d;
	out.thigh = Arc(thigh, out.knee - leg.hip);
	out.shin = Arc(Rotate(out.thigh, shin), out.ankle - out.knee) * out.thigh;
	return out;
}

// 目標へ指数的に近づく割合。speed は 1 秒あたり、Frame の刻みによらない。
inline float Follow(float speed, float deltaTime){ return 1.0f - std::exp(-(std::max)(0.0f, speed) * (std::max)(0.0f, deltaTime)); }

} // namespace footik
