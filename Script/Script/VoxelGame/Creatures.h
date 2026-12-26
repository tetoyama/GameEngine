// 箱でできた生き物。歩き、跳び、落ち、逃げ、追う。世界は「固体か」を返す関数として受け取る。
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "Area.h"

namespace craft {

using Point = std::array<float, 3>;
enum class Beast { Sheep, Boar, Shade };              // Shade: 暗い所に出て、人を追う

struct Creature {
	Beast kind = Beast::Sheep;
	Point at{}, speed{};
	float yaw = 0, health = 8, hurt = 0, think = 0, step = 0, wait = 0, flee = 0, age = 0;      // hurt: 赤くなっている秒、step: 足の動き
	bool grounded = false, walking = false;

	float Width() const { return kind == Beast::Shade ? 0.3f : 0.42f; }
	float Height() const { return kind == Beast::Shade ? 1.85f : 1.1f; }
	bool Hostile() const { return kind == Beast::Shade; }
};
inline Creature Born(Beast kind, const Point& at){ Creature one; one.kind = kind; one.at = at; one.health = kind == Beast::Shade ? 20.0f : kind == Beast::Boar ? 10.0f : 8.0f; return one; }

template<typename Solid>
bool Blocked(const Creature& one, const Point& at, Solid&& solid){
	const float w = one.Width();
	for(int y = static_cast<int>(std::floor(at[1] + 1.0e-4f)); y <= static_cast<int>(std::floor(at[1] + one.Height())); ++y)
		for(int z = static_cast<int>(std::floor(at[2] - w)); z <= static_cast<int>(std::floor(at[2] + w)); ++z)
			for(int x = static_cast<int>(std::floor(at[0] - w)); x <= static_cast<int>(std::floor(at[0] + w)); ++x) if(solid(Place{x, y, z})) return true;
	return false;
}

// 1 歩進める。target: 人の足元。戻り値: 人をたたいたら、その強さ。
template<typename Solid, typename Random>
float Live(Creature& one, float dt, const Point& target, bool chase, Solid&& solid, Random&& random){
	dt = (std::min)(dt, 0.05f);
	one.age += dt;
	one.hurt = (std::max)(one.hurt - dt, 0.0f);
	one.wait = (std::max)(one.wait - dt, 0.0f);
	one.flee = (std::max)(one.flee - dt, 0.0f);
	const float dx = target[0] - one.at[0], dy = target[1] - one.at[1], dz = target[2] - one.at[2], distance = std::hypot(dx, dz);
	const auto turn = [&](float to, float rate){ one.yaw += std::remainder(to - one.yaw, 6.2831853f) * (std::min)(dt * rate, 1.0f); };
	float pace = 0, hit = 0;
	if(one.Hostile() && chase && distance < 18.0f){
		turn(std::atan2(dx, dz), 8);
		pace = distance > 0.9f ? 3.0f : 0.0f;
		if(distance < 1.3f && std::abs(dy) < 1.6f && one.wait <= 0){ one.wait = 1.0f; hit = 3.0f; }
	}
	else if(one.flee > 0){ turn(std::atan2(-dx, -dz), 6); pace = 3.4f; }
	else{
		if((one.think -= dt) <= 0){ one.think = 2 + random() * 5; one.walking = random() < 0.45f; if(one.walking) one.yaw += (random() - 0.5f) * 4; }
		pace = one.walking ? 1.1f : 0.0f;
	}
	const float ease = (std::min)(dt * (one.grounded ? 10.0f : 3.0f), 1.0f);
	one.speed[0] += (std::sin(one.yaw) * pace - one.speed[0]) * ease;
	one.speed[2] += (std::cos(one.yaw) * pace - one.speed[2]) * ease;
	one.speed[1] = (std::max)(one.speed[1] - 22.0f * dt, -30.0f);
	bool wall = false;
	for(const std::size_t axis : {std::size_t{0}, std::size_t{2}}){
		Point next = one.at;
		next[axis] += one.speed[axis] * dt;
		if(!Blocked(one, next, solid)) one.at = next;
		else { wall = true; one.speed[axis] = 0; }
	}
	Point next = one.at;
	next[1] += one.speed[1] * dt;
	one.grounded = false;
	if(!Blocked(one, next, solid)) one.at = next;
	else{
		if(one.speed[1] < 0){ one.grounded = true; one.at[1] = std::floor(one.at[1] + 1.0e-3f); if(Blocked(one, one.at, solid)) one.at[1] += 1.0f; }
		one.speed[1] = 0;
	}
	if(wall && one.grounded && pace > 0){
		Point above = one.at;
		above[1] += 1.05f;
		if(!Blocked(one, above, solid)) one.speed[1] = 7.4f;
		else if(!one.Hostile()) one.yaw += 1.6f;
	}
	one.step += std::hypot(one.speed[0], one.speed[2]) * dt * 3.2f;
	return hit;
}

// 体を作る箱。色と大きさだけの、見た目の決まり。
struct Part { Point at, size; float pitch = 0; std::array<float, 3> color{}; float glow = 0; };      // at: 足元からの位置 (yaw を掛ける前)
inline std::vector<Part> PartsOf(const Creature& one){
	const float swing = std::sin(one.step) * (std::min)(std::hypot(one.speed[0], one.speed[2]) * 0.4f, 0.7f);
	std::vector<Part> parts;
	const auto legs = [&](float x, float z, float height, float width, std::array<float, 3> color){
		for(int n = 0; n < 4; ++n) parts.push_back({{n % 2 ? x : -x, height * 0.5f, n / 2 ? z : -z}, {width, height, width}, (n % 2) == (n / 2) ? swing : -swing, color});
	};
	switch(one.kind){
	case Beast::Sheep:
		legs(0.18f, 0.32f, 0.5f, 0.17f, {0.55f, 0.47f, 0.4f});
		parts.push_back({{0, 0.8f, 0}, {0.72f, 0.66f, 1.1f}, 0, {0.86f, 0.84f, 0.79f}});
		parts.push_back({{0, 1.05f, 0.66f}, {0.38f, 0.4f, 0.42f}, 0, {0.55f, 0.47f, 0.4f}});
		parts.push_back({{0, 1.2f, 0.55f}, {0.44f, 0.24f, 0.32f}, 0, {0.86f, 0.84f, 0.79f}});
		break;
	case Beast::Boar:
		legs(0.17f, 0.3f, 0.38f, 0.17f, {0.16f, 0.1f, 0.07f});
		parts.push_back({{0, 0.62f, -0.05f}, {0.56f, 0.55f, 1.05f}, 0, {0.3f, 0.18f, 0.11f}});
		parts.push_back({{0, 0.68f, 0.58f}, {0.42f, 0.42f, 0.36f}, 0, {0.26f, 0.15f, 0.1f}});
		parts.push_back({{0, 0.6f, 0.8f}, {0.22f, 0.18f, 0.12f}, 0, {0.5f, 0.32f, 0.26f}});
		for(const float x : {-0.15f, 0.15f}) parts.push_back({{x, 0.6f, 0.82f}, {0.05f, 0.16f, 0.05f}, 0, {0.85f, 0.82f, 0.7f}});
		break;
	case Beast::Shade:
		for(const float side : {-1.0f, 1.0f}){
			parts.push_back({{side * 0.12f, 0.38f, 0}, {0.2f, 0.76f, 0.2f}, side * swing, {0.05f, 0.06f, 0.09f}});
			parts.push_back({{side * 0.33f, 1.2f, 0.22f}, {0.15f, 0.16f, 0.62f}, side * swing * 0.3f, {0.07f, 0.08f, 0.12f}});
			parts.push_back({{side * 0.1f, 1.66f, 0.235f}, {0.09f, 0.05f, 0.03f}, 0, {0.45f, 1.0f, 0.85f}, 3});
		}
		parts.push_back({{0, 1.08f, 0}, {0.48f, 0.66f, 0.26f}, 0, {0.06f, 0.07f, 0.11f}});
		parts.push_back({{0, 1.63f, 0}, {0.44f, 0.44f, 0.44f}, 0, {0.07f, 0.08f, 0.12f}});
		break;
	}
	return parts;
}

} // namespace craft
