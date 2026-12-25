// 草の生える場所 (Features/Grass/GrassScatter.h) の単体テスト。
#include <cassert>
#include <cmath>
#include <cstdio>

#include "Scene/System/Render/Features/Grass/GrassScatter.h"

namespace {

using grass::Field;
using grass::Point;

template<typename Add>
void Box(const Point& low, const Point& high, Add&& add){
	const Point p[8] = { { low.x, low.y, low.z }, { high.x, low.y, low.z }, { low.x, high.y, low.z }, { high.x, high.y, low.z },
		{ low.x, low.y, high.z }, { high.x, low.y, high.z }, { low.x, high.y, high.z }, { high.x, high.y, high.z } };
	static const int faces[6][4] = { { 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 0, 1, 4, 5 }, { 2, 3, 6, 7 }, { 0, 2, 4, 6 }, { 1, 3, 5, 7 } };
	for(const auto& f : faces){
		add(p[f[0]], p[f[1]], p[f[2]]);
		add(p[f[1]], p[f[3]], p[f[2]]);
	}
}
void Ground(Field& field, Point low, Point high){ Box(low, high, [&](Point a, Point b, Point c){ field.AddGround(a, b, c); }); }
void Block(Field& field, Point low, Point high){
	Box(low, high, [&](Point a, Point b, Point c){ field.AddBlocker(a, b, c); });
	field.EndBlocker(0.5f);
}
int Inside(const std::vector<grass::Blade>& blades, float x0, float z0, float x1, float z1){
	int count = 0;
	for(const grass::Blade& b : blades) count += b.position.x > x0 && b.position.x < x1 && b.position.z > z0 && b.position.z < z1;
	return count;
}

} // namespace

int main(){
	// 平らな地面: 全面に同じ密さ、同じ並び。
	Field flat(-8, 0, 8, 80);
	Ground(flat, { -200, -1, -200 }, { 200, 0, 200 });
	const auto all = flat.Scatter(40, 0.7f, 1);
	assert(all.size() == 2560 && all.front().position.y == 0.0f);
	const auto again = flat.Scatter(40, 0.7f, 1);
	assert(again.size() == all.size() && again[100].position.x == all[100].position.x && again[100].look == all[100].look);
	assert(flat.Scatter(40, 0.7f, 2)[100].position.x != all[100].position.x);
	for(int quarter = 0; quarter < 4; ++quarter){
		const float x = -8.0f + 4.0f * (quarter & 1), z = 4.0f * (quarter >> 1);
		assert(std::abs(Inside(all, x, z, x + 4, z + 4) - 640) < 64);
		// 先頭の 1 割だけでも偏らない
		assert(std::abs(Inside({ all.begin(), all.begin() + 256 }, x, z, x + 4, z + 4) - 64) < 20);
	}

	// 薄い道・埋まった柱・高い枝・地面の下の物。
	Field field(0, 0, 8, 80);
	Ground(field, { -200, -1, -200 }, { 200, 0, 200 });
	Block(field, { 1, -0.02f, -5 }, { 2, 0.04f, 20 });
	Block(field, { 4, -0.5f, 4 }, { 5, 2.5f, 5 });
	Block(field, { 5.5f, 2, 0 }, { 7.5f, 3, 8 });
	Block(field, { 0, -0.9f, 6 }, { 1, -0.1f, 7 });
	const auto blades = field.Scatter(60, 0.7f, 3);
	assert(Inside(blades, 1, 0, 2, 8) == 0 && Inside(blades, 4, 4, 5, 5) == 0);
	assert(Inside(blades, 5.5f, 0, 7.5f, 8) > 800);
	assert(Inside(blades, 0, 6, 0.85f, 7) > 30);

	// 坂: 面に沿った高さ、急なら生えない。地面の無い所にも生えない。
	Field hill(0, 0, 8, 80);
	hill.AddGround({ 0, 0, 0 }, { 6, 3, 0 }, { 0, 0, 8 });
	hill.AddGround({ 6, 3, 0 }, { 6, 3, 8 }, { 0, 0, 8 });
	const auto sloped = hill.Scatter(40, 0.7f, 1);
	assert(!sloped.empty() && Inside(sloped, 6.1f, 0, 8, 8) == 0);
	for(const grass::Blade& b : sloped) assert(std::fabs(b.position.y - b.position.x * 0.5f) < 1e-3f);
	assert(hill.Scatter(40, 0.95f, 1).empty());
	assert(hill.LowestGround() < 0.1f && hill.HighestGround() > 2.9f);
	assert(Field(0, 0, 8, 80).Scatter(40, 0.7f, 1).empty());
	std::puts("GrassScatterSmokeTest PASS");
	return 0;
}
