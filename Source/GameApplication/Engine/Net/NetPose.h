// =======================================================================
//
// NetPose.h
//
// 届いた姿勢を、滑らかな動きに直す。小包は間隔がそろわず、抜けることもあるので、少し前の時刻を見せる。
//
//   poses.Add(送った側の時刻, 姿勢);
//   poses.Sample(今の共通の時刻 - poses.Delay(), 姿勢);
//
// Engine に依存しない (Tests/NetSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>

#include "NetBytes.h"

namespace net {

struct Pose {
	float position[3]{};
	float rotation[4]{ 0.0f, 0.0f, 0.0f, 1.0f };                 // x, y, z, w
};

inline float Distance(const Pose& a, const Pose& b){ return std::hypot(a.position[0] - b.position[0], a.position[1] - b.position[1], a.position[2] - b.position[2]); }
// 2 つの向きの差 (ラジアン)
inline float Turn(const Pose& a, const Pose& b){
	float dot = 0.0f;
	for(int i = 0; i < 4; ++i) dot += a.rotation[i] * b.rotation[i];
	return 2.0f * std::acos((std::min)(std::fabs(dot), 1.0f));
}
inline Pose Mix(const Pose& a, const Pose& b, float t){
	Pose out;
	for(int i = 0; i < 3; ++i) out.position[i] = a.position[i] + (b.position[i] - a.position[i]) * t;
	float dot = 0.0f, length = 0.0f;
	for(int i = 0; i < 4; ++i) dot += a.rotation[i] * b.rotation[i];
	for(int i = 0; i < 4; ++i){
		out.rotation[i] = a.rotation[i] + ((dot < 0.0f ? -b.rotation[i] : b.rotation[i]) - a.rotation[i]) * t;
		length += out.rotation[i] * out.rotation[i];
	}
	length = std::sqrt(length);
	for(int i = 0; i < 4; ++i) out.rotation[i] = length > 1.0e-6f ? out.rotation[i] / length : b.rotation[i];
	return out;
}

// 向きを 4 バイトに縮める: 一番大きい成分を省き、残り 3 つを 10 bit ずつ (誤差は 0.2 度ほど)。
inline uint32_t PackRotation(const float (&q)[4]){
	int largest = 0;
	for(int i = 1; i < 4; ++i) if(std::fabs(q[i]) > std::fabs(q[largest])) largest = i;
	const float sign = q[largest] < 0.0f ? -1.0f : 1.0f;
	uint32_t packed = static_cast<uint32_t>(largest);
	for(int i = 0; i < 4; ++i) if(i != largest)
		packed = packed << 10 | static_cast<uint32_t>(std::lround(std::clamp(q[i] * sign * 1.41421356f * 0.5f + 0.5f, 0.0f, 1.0f) * 1023.0f));
	return packed;
}
inline void UnpackRotation(uint32_t packed, float (&q)[4]){
	const int largest = static_cast<int>(packed >> 30);
	float rest = 1.0f;
	int shift = 20;
	for(int i = 0; i < 4; ++i) if(i != largest){
		q[i] = (static_cast<float>(packed >> shift & 1023u) / 1023.0f - 0.5f) * 1.41421356f;
		rest -= q[i] * q[i];
		shift -= 10;
	}
	q[largest] = std::sqrt((std::max)(rest, 0.0f));
}
inline void Write(Writer& out, const Pose& pose){
	for(const float v : pose.position) out.F32(v);
	out.U32(PackRotation(pose.rotation));
}
inline Pose ReadPose(Reader& in){
	Pose pose;
	for(float& v : pose.position) v = in.F32();
	UnpackRotation(in.U32(), pose.rotation);
	return pose;
}

class PoseBuffer {
public:
	void Clear(){ m_samples.clear(); }
	bool Empty() const { return m_samples.empty(); }
	const Pose& Newest() const { return m_samples.back().pose; }

	// jump: 前の姿勢からつながない (瞬間移動)。
	void Add(double time, const Pose& pose, bool jump = false){
		if(!m_samples.empty()){
			if(time <= m_samples.back().time) return;      // 遅れて来た古い物
			// 間隔の実際の揺れから、どれだけ前を見せるか決める。
			const double gap = time - m_samples.back().time;
			if(gap < 0.5) m_gap += ((std::max)(gap, m_gap * 0.98) - m_gap) * 0.2;
		}
		m_samples.push_back({ time, pose, jump });
		while(m_samples.size() > 64) m_samples.pop_front();
	}
	double Delay() const { return std::clamp(m_gap * 2.0, 0.05, 0.4); }

	bool Sample(double time, Pose& out){
		if(m_samples.empty()) return false;
		while(m_samples.size() > 2 && m_samples[1].time <= time) m_samples.pop_front();
		const Entry& a = m_samples.front();
		if(m_samples.size() == 1 || time <= a.time){ out = a.pose; return true; }
		const Entry& b = m_samples[1];
		if(b.jump){ out = time >= b.time ? b.pose : a.pose; return true; }
		const double span = b.time - a.time;
		// 次が来ない時は、少しだけ同じ勢いで進めてから止まる。
		const double ahead = (std::min)(time - a.time, span + 0.1);
		// 長く止まっていた後の動き出しは、直前の短い間に動いた物とみなす。
		const double from = (std::max)(span - 0.25, 0.0);
		const float t = static_cast<float>((std::max)(ahead - from, 0.0) / (std::max)(span - from, 1.0e-4));
		if(t <= 1.0f){ out = Mix(a.pose, b.pose, t); return true; }
		out = b.pose;
		if(!m_settled) for(int i = 0; i < 3; ++i) out.position[i] += (b.pose.position[i] - a.pose.position[i]) * (t - 1.0f);
		return true;
	}
	// 送る側が止まったと知らせて来た。行き過ぎの予測をしない。
	void Settle(bool settled){ m_settled = settled; }

private:
	struct Entry { double time; Pose pose; bool jump; };
	std::deque<Entry> m_samples;
	double m_gap = 0.05;
	bool m_settled = false;
};

} // namespace net
