// 経路探索 (Navigation/NavGrid.h) と NavAgent の単体テスト。床と壁は箱の一覧で表す。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Navigation/NavGrid.h"
#include "Navigation/NavigationScriptAPI.h"

namespace {

struct Box { float x0, y0, z0, x1, y1, z1; };

nav::NavGrid Make(const std::vector<Box>& boxes, nav::Settings settings){
	nav::NavGrid grid;
	const bool built = grid.Build(settings, [&](float x, float z, std::vector<nav::Surface>& out){
		for(const Box& b : boxes) if(x >= b.x0 && x <= b.x1 && z >= b.z0 && z <= b.z1) out.push_back({ b.y1, 1.0f });
	}, [&](const nav::Point& foot){
		const float r = settings.agentRadius, low = foot.y + settings.maxStep, high = foot.y + settings.agentHeight;
		for(const Box& b : boxes){
			if(high <= b.y0 || low >= b.y1) continue;
			const float dx = (std::max)({ b.x0 - foot.x, 0.0f, foot.x - b.x1 }), dz = (std::max)({ b.z0 - foot.z, 0.0f, foot.z - b.z1 });
			if(dx * dx + dz * dz < r * r) return false;
		}
		return true;
	});
	assert(built);
	return grid;
}

float Length(nav::Point from, const std::vector<nav::Point>& path){
	float length = 0.0f;
	for(const nav::Point& p : path){
		length += std::hypot(p.x - from.x, p.y - from.y, p.z - from.z);
		from = p;
	}
	return length;
}

nav::NavGrid* g_grid = nullptr;

} // namespace

int main(){
	nav::Settings settings;
	settings.min = { -10, -1, -10 };
	settings.max = { 10, 10, 10 };
	const Box floor{ -10, -1, -10, 10, 0, 10 };
	std::vector<nav::Point> path;

	// 何も無い床: まっすぐ 1 点。指定した場所ちょうどに着く。
	{
		const nav::NavGrid grid = Make({ floor }, settings);
		assert(grid.FindPath({ -8, 0, -7 }, { 7.13f, 0, 5.21f }, path) == nav::PathStatus::Complete);
		assert(path.size() == 1 && path[0].x == 7.13f && path[0].z == 5.21f);
		assert(grid.WalkStraight({ -8, 0, -7 }, { 7, 0, 5 }));
		// 範囲の外と NaN。
		assert(grid.FindPath({ 100, 0, 0 }, { 0, 0, 0 }, path) == nav::PathStatus::None);
		assert(grid.FindPath({ 0, 0, 0 }, { 100, 0, 0 }, path) == nav::PathStatus::Partial && path.back().x > 9.0f);
		assert(grid.FindPath({ NAN, 0, 0 }, { 0, 0, 0 }, path) == nav::PathStatus::None);
		assert(grid.FindPath({ 0, 0, 0 }, { INFINITY, 0, 0 }, path) == nav::PathStatus::None);
	}
	// 片側だけ空いた薄い壁 (5 cm)。角を体の半径より近く通らない。
	{
		const Box wall{ -0.025f, 0, -10, 0.025f, 3, 6 };
		nav::NavGrid grid = Make({ floor, wall }, settings);
		assert(!grid.WalkStraight({ -5, 0, 0 }, { 5, 0, 0 }));
		const nav::Point from{ -5, 0, 0 };
		assert(grid.FindPath(from, { 5, 0, 0 }, path) == nav::PathStatus::Complete);
		assert(path.size() >= 2 && path.size() <= 5);
		const float ideal = 2.0f * std::hypot(5.0f, 6.4f);
		assert(Length(from, path) > ideal - 0.5f && Length(from, path) < ideal * 1.12f);
		nav::Point previous = from;
		for(const nav::Point& p : path){
			for(int i = 0; i <= 100; ++i){
				const float t = i / 100.0f, x = previous.x + (p.x - previous.x) * t, z = previous.z + (p.z - previous.z) * t;
				assert(std::hypot((std::max)(0.0f, std::abs(x) - 0.025f), (std::max)(0.0f, z - 6.0f)) > settings.agentRadius * 0.6f);
			}
			previous = p;
		}
		// 隙間を塞ぐと途中まで、どけると通れる。
		grid.SetBlocker(7, { 0, 0, 8 }, 2.5f, 2.0f);
		assert(grid.FindPath(from, { 5, 0, 0 }, path) == nav::PathStatus::Partial && path.back().x < 0.0f);
		grid.SetBlocker(7, { 0, 0, -8 }, 1.0f, 2.0f);
		assert(grid.FindPath(from, { 5, 0, 0 }, path) == nav::PathStatus::Complete);
		grid.RemoveBlocker(7);
		grid.RemoveBlocker(7);

		// NavAgent が壁を回って着く。
		g_grid = &grid;
		ScriptNavigationAPI api{};
		api.structSize = sizeof(api);
		api.ready = []() -> uint8_t { return 1; };
		api.findPath = [](const float* a, const float* b, float* points, uint32_t capacity, uint32_t* count) -> uint8_t {
			std::vector<nav::Point> found;
			const auto status = g_grid->FindPath({ a[0], a[1], a[2] }, { b[0], b[1], b[2] }, found);
			*count = static_cast<uint32_t>(found.size());
			for(uint32_t i = 0; i < (std::min)(capacity, *count); ++i){ points[i * 3] = found[i].x; points[i * 3 + 1] = found[i].y; points[i * 3 + 2] = found[i].z; }
			return static_cast<uint8_t>(status);
		};
		NavAgent agent;
		float x = -5, z = 0, seconds = 0;
		agent.SetTarget(5, 0, 0);
		bool arrived = false;
		while(!arrived && seconds < 20.0f){
			agent.SetTarget(5, 0, seconds < 1.0f ? 0.0f : 1.0f); // 途中で目的地が動く
			const NavAgent::Move move = agent.Update(&api, x, 0, z, 4.0f, 1.0f / 60.0f);
			assert(std::hypot(move.x, move.z) <= 4.001f);
			x += move.x / 60.0f;
			z += move.z / 60.0f;
			seconds += 1.0f / 60.0f;
			arrived = move.arrived;
		}
		assert(arrived && agent.Reachable() && std::hypot(x - 5.0f, z - 1.0f) <= agent.stopDistance + 0.01f && seconds < 6.0f);
	}
	// 階段で 2 階へ。2 階の下も歩ける (同じ XZ に 2 つの面)。飛び降りはしない。
	{
		std::vector<Box> boxes = { floor, { 0, 2.8f, -10, 10, 3, 10 } };
		for(int i = 0; i < 10; ++i) boxes.push_back({ -6.0f + i * 0.6f, 0, -10, -5.4f + i * 0.6f, 0.3f * (i + 1), -7 });
		const nav::NavGrid grid = Make(boxes, settings);
		const nav::Point below{ 5, 0, 5 }, above{ 5, 3, 5 };
		assert(grid.FindPath({ -5, 0, 5 }, below, path) == nav::PathStatus::Complete && std::abs(path.back().y) < 0.01f);
		assert(grid.FindPath(below, above, path) == nav::PathStatus::Complete && path.back().y == 3.0f);
		bool stairs = false;
		for(const nav::Point& p : path) stairs = stairs || p.z < -6.5f;
		assert(stairs);
		nav::Point nearest;
		assert(grid.Nearest({ 5, 2.6f, 5 }, 1.0f, nearest) && nearest.y == 3.0f);
		assert(!grid.WalkStraight(below, above));
	}
	// 徘徊先は壁の向こうにならない。
	{
		const nav::NavGrid grid = Make({ floor, { -0.1f, 0, -10, 0.1f, 3, 10 } }, settings);
		for(int i = 0; i < 50; ++i){
			nav::Point p;
			assert(grid.RandomReachable({ -5, 0, 0 }, 8.0f, i / 50.0f, p) && p.x < 0.0f && std::hypot(p.x + 5.0f, p.z) <= 8.0f);
		}
		assert(grid.FindPath({ -5, 0, 0 }, { 5, 0, 0 }, path) == nav::PathStatus::Partial);
	}
	// 設定の誤り。
	{
		nav::NavGrid grid;
		nav::Settings bad = settings;
		bad.max.x = -20;
		const auto none = [](float, float, std::vector<nav::Surface>&){};
		const auto yes = [](const nav::Point&){ return true; };
		assert(!grid.Build(bad, none, yes));
		bad = settings;
		bad.cellSize = 0.0f;
		assert(!grid.Build(bad, none, yes));
		bad = settings;
		bad.max.x = bad.max.z = 1e7f;
		assert(!grid.Build(bad, none, yes));
		assert(!grid.Build(settings, none, yes) && !grid.Ready());
		assert(grid.FindPath({}, {}, path) == nav::PathStatus::None);
	}
	std::puts("NavigationSmokeTest passed");
	return 0;
}
