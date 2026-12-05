#pragma once

// SHARDFALL debris: the shards thrown out by a line clear. Standard library only.
// The launch parameters are shared by both presentation paths:
//  - Physics: the engine teleports a pooled PhysX body to the cell and gives it Launch()'s velocities;
//    this field then only tracks lifetime and glow.
//  - CPU (no PhysX, e.g. the web Player): Step(dt, true) integrates the shards itself (gravity, a bounce
//    on the stage floor with friction and spin damping) and the engine copies the poses to the cubes.

#include "Game/DemoGames/Shardfall/ShardfallRules.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace DemoGames::Shardfall {

struct Vec3f {
	float x = 0.0f, y = 0.0f, z = 0.0f;
};

struct Shard {
	Vec3f position;
	Vec3f velocity;
	Vec3f euler;      // pitch, yaw, roll (radians), CPU path only
	Vec3f spin;       // angular velocity (rad/s)
	Piece kind = Piece::None;
	float life = 0.0f;   // seconds left; <= 0 = parked
	float glow = 0.0f;   // 1 at launch, fades out
	bool expired = false; // set for one Step() when the shard runs out
};

class DebrisField {
public:
	static constexpr float kHalfSize = 0.44f;
	float floorY = -0.5f;     // top of the stage
	float gravity = 9.81f;
	float restitution = 0.35f;
	float friction = 0.75f;   // horizontal velocity kept per bounce

	void Resize(size_t count) {
		m_shards.assign(count, Shard{});
		m_next = 0;
	}
	size_t Size() const { return m_shards.size(); }
	const Shard& At(size_t i) const { return m_shards[i]; }
	void Seed(uint32_t seed) { m_rng = seed ? seed : 0xD3B1u; }

	// Launch velocities for a cell at board x (0..9), stronger with more lines.
	void Launch(float boardX, int lines, Vec3f& velocity, Vec3f& spin) {
		const float side = boardX >= 4.5f ? 1.0f : -1.0f;
		const float power = 1.0f + 0.25f * static_cast<float>(lines);
		velocity = Vec3f{side * Range(1.5f, 6.0f) * power, Range(3.0f, 8.0f) * power, -Range(1.5f, 5.5f)};
		spin = Vec3f{Range(-9.0f, 9.0f), Range(-9.0f, 9.0f), Range(-9.0f, 9.0f)};
	}

	// Takes the next pooled shard (round robin) and launches it. Returns its index (-1 if the pool is empty).
	int Spawn(const Vec3f& position, float boardX, Piece kind, int lines) {
		if(m_shards.empty()) return -1;
		const size_t index = m_next % m_shards.size();
		++m_next;
		Shard& s = m_shards[index];
		s.position = position;
		Launch(boardX, lines, s.velocity, s.spin);
		s.euler = Vec3f{Range(-0.2f, 0.2f), Range(-0.2f, 0.2f), 0.0f};
		s.kind = kind;
		s.life = 2.6f + Range(0.0f, 0.6f);
		s.glow = 1.0f;
		s.expired = false;
		return static_cast<int>(index);
	}

	// Advances lifetimes; with simulate == true also integrates the motion (CPU path).
	void Step(float dt, bool simulate) {
		for(Shard& s : m_shards) {
			s.expired = false;
			if(s.life <= 0.0f) continue;
			s.life -= dt;
			s.glow = s.glow > dt * 0.9f ? s.glow - dt * 0.9f : 0.0f;
			if(s.life <= 0.0f) {
				s.life = 0.0f;
				s.expired = true;
				continue;
			}
			if(!simulate) continue;
			s.velocity.y -= gravity * dt;
			s.position.x += s.velocity.x * dt;
			s.position.y += s.velocity.y * dt;
			s.position.z += s.velocity.z * dt;
			s.euler.x += s.spin.x * dt;
			s.euler.y += s.spin.y * dt;
			s.euler.z += s.spin.z * dt;
			const float bottom = floorY + kHalfSize;
			if(s.position.y < bottom) {
				s.position.y = bottom;
				if(s.velocity.y < 0.0f) {
					s.velocity.y = -s.velocity.y * restitution;
					if(s.velocity.y < 0.6f) s.velocity.y = 0.0f;
					s.velocity.x *= friction;
					s.velocity.z *= friction;
					s.spin.x *= 0.6f;
					s.spin.y *= 0.6f;
					s.spin.z *= 0.6f;
				}
				// resting: ground friction
				if(s.velocity.y == 0.0f) {
					const float keep = std::exp(-4.0f * dt);
					s.velocity.x *= keep;
					s.velocity.z *= keep;
					s.spin.x *= keep;
					s.spin.y *= keep;
					s.spin.z *= keep;
				}
			}
		}
	}

	// Fresh round: everything parked.
	void Clear() {
		for(Shard& s : m_shards) s = Shard{};
	}

private:
	float Next01() {
		uint32_t x = m_rng;
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		m_rng = x;
		return static_cast<float>(x >> 8) * (1.0f / 16777216.0f);
	}
	float Range(float lo, float hi) { return lo + (hi - lo) * Next01(); }

	std::vector<Shard> m_shards;
	size_t m_next = 0;
	uint32_t m_rng = 0xD3B1u;
};

} // namespace DemoGames::Shardfall
