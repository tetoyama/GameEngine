#pragma once

// ParkourCharacter と ParkourMoves だけで使う、向きと折れ線の計算。

#include "Backends/myVector3.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace parkour {

constexpr float kRadian = 3.14159265f / 180.0f;
constexpr float kHighVault = 1.5f;       // これより高い縁は、掴まって引き上げる (m)
constexpr float kPoleStride = 0.8f;      // 棒を登る手足の 1 周で進む距離 (m)
constexpr float kRadius = 0.25f, kHeight = 1.7f, kLow = 0.5f;    // 体の太さと高さ、滑っている時の高さ
constexpr float kForever = 1.0e6f;
constexpr float kRollSeconds = 0.55f, kHardLandingSeconds = 0.3f, kClimbSeconds = 0.65f, kSpinSeconds = 0.45f;
constexpr float kWalkable = 0.7071f;                              // 45 度まで立てる
const Vector3 kUp(0.0f, 1.0f, 0.0f);

inline float Dot(const Vector3& a, const Vector3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vector3 Flat(const Vector3& v){ return Vector3(v.x, 0.0f, v.z); }
inline float Planar(const Vector3& v){ return std::hypot(v.x, v.z); }
inline Vector3 Unit(const Vector3& v, const Vector3& fallback = Vector3(0.0f, 0.0f, 0.0f)){
	const float length = std::sqrt(Dot(v, v));
	return length > 1.0e-5f ? v * (1.0f / length) : fallback;
}
inline Vector3 Along(const Vector3& v, const Vector3& normal){ return v - normal * Dot(v, normal); }      // 面に沿った分
inline Vector3 Right(const Vector3& forward){ return Vector3(forward.z, 0.0f, -forward.x); }
inline float Approach(float value, float target, float step){ return value < target ? (std::min)(value + step, target) : (std::max)(value - step, target); }
inline float Smooth(float t){ t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline float Ease(float rate, float dt){ return 1.0f - std::exp(-rate * dt); }
// 水平な向きを、回る角度を限って target へ向ける。
inline Vector3 Turn(const Vector3& from, const Vector3& target, float limit){
	const float now = std::atan2(from.x, from.z), change = std::remainder(std::atan2(target.x, target.z) - now, 360.0f * kRadian), yaw = now + std::clamp(change, -limit, limit);
	return Vector3(std::sin(yaw), 0.0f, std::cos(yaw));
}

inline float Length(const std::vector<Vector3>& line){
	float length = 0.0f;
	for(size_t i = 1; i < line.size(); ++i) length += (line[i] - line[i - 1]).length();
	return length;
}
// 折れ線の、始めから s m 進んだ所と向き。
inline Vector3 PointAt(const std::vector<Vector3>& line, float s, Vector3& direction){
	for(size_t i = 1; i < line.size(); ++i){
		const Vector3 part = line[i] - line[i - 1];
		const float length = part.length();
		if(s <= length || i + 1 == line.size()){
			direction = Unit(part, Vector3(0.0f, 0.0f, 1.0f));
			return line[i - 1] + direction * std::clamp(s, 0.0f, length);
		}
		s -= length;
	}
	return line.empty() ? Vector3() : line.front();
}
// 折れ線で point に一番近い所までの、始めからの長さ。
inline float ClosestTo(const std::vector<Vector3>& line, const Vector3& point){
	float best = 1.0e30f, found = 0.0f, passed = 0.0f;
	for(size_t i = 1; i < line.size(); ++i){
		const Vector3 part = line[i] - line[i - 1];
		const float length = part.length(), s = length > 1.0e-5f ? std::clamp(Dot(point - line[i - 1], part) / length, 0.0f, length) : 0.0f;
		const float gap = (point - line[i - 1] - part * (length > 1.0e-5f ? s / length : 0.0f)).length();
		if(gap < best){ best = gap; found = passed + s; }
		passed += length;
	}
	return found;
}

} // namespace parkour
