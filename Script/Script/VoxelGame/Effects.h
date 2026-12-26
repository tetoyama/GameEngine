#pragma once

// 見た目だけの動き: 粒と、一人称の手。Engine に依存しない。
//
//   Particles : 飛んで、弾んで、消える粒。ブロックのかけらは、そのブロックの絵の 1/16 (4 x 4 画素) を切り取った札
//   HandMotion: 持っている物が、視線に少し遅れて付いて来る。道具の重さで振り方が変わり、当たった所で一瞬止まる

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

#include "Creatures.h"

namespace craft {

struct Particle {
	Point at{}, speed{};
	float gravity = 12.0f, drag = 0.4f, bounce = 0.35f;  // bounce < 0 なら、ブロックを通り抜ける
	float size = 0.1f, grow = 0.0f;                      // grow: 1 秒で増える大きさ
	float age = 0.0f, life = 1.0f, wander = 0.0f;        // wander: ふらふらする強さ (蛍、ほこり)
	uint32_t picture = 0;
	int piece = -1;                                      // 0..15: 絵のどこを切り取るか。-1 = 全体
	bool image = false, resting = false;
	std::array<float, 3> color{1.0f, 1.0f, 1.0f};
	float glow = 0.0f, light = 1.0f;
	// 出て来る時と消える時は、小さい。
	float Size() const { const float left = life - age; return (std::max)(size + grow * age, 0.0f) * std::clamp(left / (std::min)(life * 0.3f, 0.4f), 0.0f, 1.0f); }
};

class Particles {
public:
	static constexpr std::size_t kMost = 700;
	void Add(const Particle& one){
		if(m_all.size() >= kMost){ m_all[m_oldest++ % kMost] = one; return; }
		m_all.push_back(one);
	}
	void Clear(){ m_all.clear(); }
	const std::vector<Particle>& All() const { return m_all; }

	template<typename Solid>
	void Step(float dt, Solid&& solid){
		for(Particle& one : m_all){
			one.age += dt;
			if(one.resting && std::fmod(one.age, 0.25f) >= dt) continue;                      // 止まった粒は、床があるかだけを時々見る
			one.speed[1] -= one.gravity * dt;
			const float slow = std::exp(-one.drag * dt);
			for(float& value : one.speed) value *= slow;
			if(one.wander > 0.0f){
				const float seed = static_cast<float>(one.piece & 15) + one.life * 7.0f;
				one.speed[0] += std::sin(one.age * 1.7f + seed) * one.wander * dt;
				one.speed[1] += std::sin(one.age * 2.3f + seed * 2.0f) * one.wander * 0.6f * dt;
				one.speed[2] += std::cos(one.age * 1.3f + seed * 3.0f) * one.wander * dt;
			}
			if(one.bounce < 0.0f){ for(std::size_t k = 0; k < 3; ++k) one.at[k] += one.speed[k] * dt; continue; }
			one.resting = false;
			// 軸ごとに進めて、当たった向きだけ跳ね返す。初めから埋まっている粒は、そのまま進める。
			const bool inside = solid(one.at[0], one.at[1], one.at[2]);
			for(const std::size_t k : {std::size_t{0}, std::size_t{2}, std::size_t{1}}){
				Point next = one.at;
				next[k] += one.speed[k] * dt;
				if(inside || !solid(next[0], next[1], next[2])){ one.at = next; continue; }
				one.speed[k] *= -one.bounce;
				if(k == 1){
					one.speed[0] *= 0.6f;
					one.speed[2] *= 0.6f;
					if(std::abs(one.speed[1]) < 0.7f){ one.speed = {}; one.resting = true; }
				}
			}
		}
		std::erase_if(m_all, [](const Particle& one){ return one.age >= one.life; });
	}
private:
	std::vector<Particle> m_all;
	std::size_t m_oldest = 0;
};

// 絵の 1/16 の、飛び散るかけら。
template<typename Random>
Particle Chip(uint32_t block, const Point& at, const Point& away, float force, Random&& random){
	Particle one;
	one.picture = block;
	one.piece = static_cast<int>(random() * 15.99f);
	one.at = at;
	for(std::size_t k = 0; k < 3; ++k) one.speed[k] = away[k] * force + (random() - 0.5f) * force * 1.1f;
	one.speed[1] += force * 0.45f;
	one.size = 0.07f + random() * 0.07f;
	one.life = 0.6f + random() * 0.9f;
	return one;
}

// ---------------------------------------------------------------- 一人称の手

enum class Swing { Fist, Chop, Dig, Slash, Light };       // こぶし、振り下ろす (斧・つるはし)、すくう (シャベル・くわ)、払う (剣)、軽い物
struct Feel { Swing kind = Swing::Light; float seconds = 0.25f, weight = 0.3f; };
inline Feel FeelOf(const std::string& tool, bool empty){
	if(empty) return {Swing::Fist, 0.24f, 0.0f};
	if(tool == "axe") return {Swing::Chop, 0.36f, 1.0f};
	if(tool == "pickaxe") return {Swing::Chop, 0.33f, 0.85f};
	if(tool == "shovel" || tool == "hoe") return {Swing::Dig, 0.31f, 0.6f};
	if(tool == "sword") return {Swing::Slash, 0.26f, 0.5f};
	return {};
}

class HandMotion {
public:
	struct Pose { float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f, pitch = 0.0f; };      // 右・上・前 (m) と、傾き
	static constexpr float kHit = 0.42f;                  // 振りの中で、当たる所

	// yaw, pitch: 視線。walked: 歩いた距離。fall: 下向きの速さ (m/s、空中)。item: 持っている物の番号
	void Tick(float dt, float yaw, float pitch, float walked, float speed, float fall, bool grounded, uint32_t item, const Feel& feel){
		if(dt <= 0.0f) return;
		if(!m_begun){ m_yaw = yaw; m_pitch = pitch; m_item = item; m_begun = true; }
		const float turn = std::remainder(yaw - m_yaw, 6.2831853f) / dt, nod = (pitch - m_pitch) / dt;
		m_yaw = yaw;
		m_pitch = pitch;
		// 重い物ほど、大きく遅れて、ゆっくり戻る。
		const float stiff = 150.0f - 70.0f * feel.weight, damp = 2.0f * std::sqrt(stiff) * 0.62f, lag = 0.016f + 0.016f * feel.weight;
		const std::array<float, 5> goal{std::clamp(-turn * lag, -0.13f, 0.13f), std::clamp(nod * lag, -0.1f, 0.1f) + std::clamp(fall * 0.008f, -0.05f, 0.09f), 0.0f, std::clamp(-turn * lag * 1.6f, -0.3f, 0.3f), std::clamp(nod * lag * 1.4f, -0.25f, 0.25f)};
		if(grounded && !m_grounded) m_speed[1] -= std::clamp(m_fall * 0.22f, 0.0f, 2.2f);       // 着地で沈む
		m_grounded = grounded;
		m_fall = fall;
		if(item != m_item){ m_item = item; m_raise = 1.0f; }
		m_raise = (std::max)(m_raise - dt * (5.0f - 1.8f * feel.weight), 0.0f);
		const int steps = (std::max)(static_cast<int>(std::ceil(dt / 0.012f)), 1);
		for(int n = 0; n < steps; ++n) for(std::size_t k = 0; k < goal.size(); ++k){
			m_speed[k] += ((goal[k] - m_at[k]) * stiff - m_speed[k] * damp) * dt / static_cast<float>(steps);
			m_at[k] += m_speed[k] * dt / static_cast<float>(steps);
		}
		m_walk = walked;
		m_pace += ((grounded ? std::clamp(speed / 5.0f, 0.0f, 1.3f) : 0.0f) - m_pace) * (std::min)(dt * 8.0f, 1.0f);
		m_time += dt;
		if(m_stop > 0.0f){ m_stop -= dt; return; }
		m_left = (std::max)(m_left - dt / feel.seconds, 0.0f);
	}
	void Begin(){ m_left = 1.0f; m_struck = false; }
	bool Swinging() const { return m_left > 0.0f; }
	// 当たる所まで振ったら、1 度だけ true。
	bool Struck(){ if(m_struck || m_left > 1.0f - kHit) return false; m_struck = true; return m_left > 0.0f; }
	void Stop(float seconds, float kick){ m_stop = seconds; m_speed[2] -= kick; m_speed[4] -= kick * 2.0f; }      // 手応え
	float Left() const { return m_left; }

	Pose Now(const Feel& feel) const {
		Pose pose{m_at[0], m_at[1], m_at[2], m_at[3], m_at[4]};
		const float step = m_walk * 2.4f, wave = std::sin(m_time * 1.6f) * 0.004f;
		pose.x += std::sin(step) * 0.022f * m_pace;
		pose.y += -std::abs(std::cos(step)) * 0.026f * m_pace + wave;
		pose.y -= m_raise * m_raise * 0.42f;
		pose.pitch -= m_raise * 0.8f;
		if(m_left <= 0.0f) return pose;
		// 引く → 速く振る → ゆっくり戻る。reach: -1 (引ききった所) .. 1 (当たる所) .. 0
		const float t = 1.0f - m_left;
		const auto ease = [](float v){ v = std::clamp(v, 0.0f, 1.0f); return v * v * (3.0f - 2.0f * v); };
		const float back = 0.18f, reach = t < back ? -ease(t / back) : t < kHit ? -1.0f + 2.0f * ((t - back) / (kHit - back)) * ((t - back) / (kHit - back)) : 1.0f - ease((t - kHit) / (1.0f - kHit));
		const float front = (std::max)(reach, 0.0f), draw = (std::max)(-reach, 0.0f), heavy = 0.6f + 0.6f * feel.weight;
		switch(feel.kind){
		case Swing::Fist: pose.z += front * 0.3f - draw * 0.1f; pose.x -= front * 0.14f; pose.y += front * 0.1f; pose.pitch += front * 0.15f; break;
		case Swing::Chop: pose.y += draw * 0.16f * heavy - front * 0.13f; pose.z += front * 0.16f - draw * 0.08f; pose.x -= front * 0.13f; pose.pitch += front * 1.15f * heavy - draw * 0.6f * heavy; break;
		case Swing::Dig: pose.y -= front * 0.14f - draw * 0.05f; pose.z += front * 0.24f - draw * 0.1f; pose.x -= front * 0.08f; pose.pitch += front * 0.7f - draw * 0.25f; break;
		case Swing::Slash: pose.x -= front * 0.42f - draw * 0.12f; pose.y += draw * 0.08f - front * 0.04f; pose.z += front * 0.14f; pose.yaw -= front * 1.2f - draw * 0.4f; pose.pitch += front * 0.75f; break;
		case Swing::Light: pose.x -= front * 0.12f; pose.y -= front * 0.05f; pose.z += front * 0.13f; pose.pitch += front * 0.6f - draw * 0.15f; break;
		}
		return pose;
	}

private:
	std::array<float, 5> m_at{}, m_speed{};
	float m_yaw = 0.0f, m_pitch = 0.0f, m_fall = 0.0f, m_walk = 0.0f, m_pace = 0.0f, m_time = 0.0f, m_left = 0.0f, m_stop = 0.0f, m_raise = 0.0f;
	uint32_t m_item = 0;
	bool m_begun = false, m_grounded = true, m_struck = true;
};

} // namespace craft
