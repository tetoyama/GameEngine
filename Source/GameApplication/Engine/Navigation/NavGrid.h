// =======================================================================
//
// NavGrid.h
//
// 経路探索。歩ける面を XZ の格子で表す (1 つの格子点に高さの違う面をいくつでも持てるので、橋や 2 階も扱える)。
//
//   作る  : Build(settings, 面の一覧を返す関数, 立てるかを返す関数)。Engine では当たり判定への Raycast / Overlap
//   探す  : FindPath = A* + 見通しで間引き (格子のギザギザを残さない)。届かなければ一番近い所まで (Partial)
//   動く物: SetBlocker / RemoveBlocker (扉や置いた塔など、円柱で塞ぐ)。作り直しは要らない
//
// OS / Engine Service に依存しない (Tests/NavigationSmokeTest.cpp が単体で使う)。
// FindPath などの const 関数は、Build / SetBlocker と同時でなければ複数スレッドから呼べる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <utility>
#include <vector>

namespace nav {

struct Point { float x = 0.0f, y = 0.0f, z = 0.0f; };

struct Settings {
	Point min;                    // 範囲 (y は探す高さの下端と上端)
	Point max;
	float cellSize = 0.4f;
	float agentRadius = 0.4f;
	float agentHeight = 1.8f;
	float maxStep = 0.4f;         // 登れる段差
	float maxSlopeDegrees = 45.0f;
};

struct Surface { float height = 0.0f; float normalY = 1.0f; };
enum class PathStatus : uint8_t { None, Partial, Complete };

class NavGrid {
public:
	static constexpr size_t kMaxColumns = 4u * 1024u * 1024u;

	// surfaces: (x, z) の真下にある上向きの面をすべて追加する (順不同、重複可)。
	// standable: 足元がその点のとき、体が何にも重ならないか。
	bool Build(const Settings& settings, const std::function<void(float x, float z, std::vector<Surface>&)>& surfaces,
		const std::function<bool(const Point& foot)>& standable){
		Clear();
		const auto finite = [](const Point& p){ return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
		if(!finite(settings.min) || !finite(settings.max) || !(settings.cellSize >= 0.05f) || !(settings.agentRadius > 0.0f) || !(settings.agentHeight > 0.0f) ||
			!(settings.maxStep >= 0.0f) || !(settings.max.x > settings.min.x) || !(settings.max.y > settings.min.y) || !(settings.max.z > settings.min.z)) return false;
		m_settings = settings;
		// 体の半径より粗い格子では、格子点の間の薄い壁を見落とす。
		m_settings.cellSize = (std::min)(settings.cellSize, settings.agentRadius * 1.5f);
		const double width = std::floor((settings.max.x - settings.min.x) / m_settings.cellSize) + 1.0;
		const double depth = std::floor((settings.max.z - settings.min.z) / m_settings.cellSize) + 1.0;
		if(width * depth > static_cast<double>(kMaxColumns)) return false;
		m_width = static_cast<int>(width);
		m_depth = static_cast<int>(depth);

		const float minNormal = std::cos((std::clamp)(m_settings.maxSlopeDegrees, 0.0f, 89.0f) * 3.14159265f / 180.0f) - 1e-4f;
		std::vector<Surface> found;
		m_columns.reserve(static_cast<size_t>(m_width) * m_depth + 1);
		for(int z = 0; z < m_depth; ++z){
			for(int x = 0; x < m_width; ++x){
				m_columns.push_back(static_cast<uint32_t>(m_nodes.size()));
				found.clear();
				const Point center = { m_settings.min.x + x * m_settings.cellSize, 0.0f, m_settings.min.z + z * m_settings.cellSize };
				surfaces(center.x, center.z, found);
				std::sort(found.begin(), found.end(), [](const Surface& a, const Surface& b){ return a.height > b.height; });
				float previous = std::numeric_limits<float>::infinity();
				for(const Surface& surface : found){
					if(surface.normalY < minNormal || surface.height < m_settings.min.y || surface.height > m_settings.max.y || previous - surface.height < 0.02f) continue;
					const Point foot = { center.x, surface.height, center.z };
					if(!standable(foot)) continue;
					previous = surface.height;
					Node node;
					node.height = surface.height;
					node.x = x;
					node.z = z;
					m_nodes.push_back(node);
				}
			}
		}
		m_columns.push_back(static_cast<uint32_t>(m_nodes.size()));

		// 斜面では 1 格子ぶんの高さの差も許す。
		const float climb = (std::max)(m_settings.maxStep, m_settings.cellSize * std::tan((std::clamp)(m_settings.maxSlopeDegrees, 0.0f, 80.0f) * 3.14159265f / 180.0f));
		for(uint32_t i = 0; i < m_nodes.size(); ++i){
			for(int direction = 0; direction < 4; ++direction) m_nodes[i].links[direction] = Closest(m_nodes[i].x + kX[direction], m_nodes[i].z + kZ[direction], m_nodes[i].height, climb);
		}
		return !m_nodes.empty();
	}

	void Clear(){
		m_columns.clear();
		m_nodes.clear();
		m_blockers.clear();
		m_width = m_depth = 0;
	}

	bool Ready() const { return !m_nodes.empty(); }
	size_t NodeCount() const { return m_nodes.size(); }
	const Settings& GetSettings() const { return m_settings; }

	// 半径 radius (+ 体の半径) の円柱で塞ぐ。同じ id なら動かす。
	void SetBlocker(uint64_t id, const Point& center, float radius, float height){
		RemoveBlocker(id);
		if(!Ready() || !std::isfinite(center.x + center.y + center.z + radius + height)) return;
		const float reach = (std::max)(radius, 0.0f) + m_settings.agentRadius;
		std::vector<uint32_t>& covered = m_blockers[id];
		ForEachNode(center, reach, [&](uint32_t index, float){
			const float y = m_nodes[index].height;
			if(y + m_settings.agentHeight < center.y || y > center.y + height) return;
			++m_nodes[index].blocked;
			covered.push_back(index);
		});
	}
	void RemoveBlocker(uint64_t id){
		const auto found = m_blockers.find(id);
		if(found == m_blockers.end()) return;
		for(const uint32_t index : found->second) --m_nodes[index].blocked;
		m_blockers.erase(found);
	}

	// 一番近い歩ける点 (range 以内)。高さの差は水平の 2 倍に数える (下の階へ吸い付かないように)。
	bool Nearest(const Point& position, float range, Point& out) const {
		const int64_t index = NearestNode(position, range);
		if(index < 0) return false;
		out = At(static_cast<uint32_t>(index));
		return true;
	}

	// from から to へまっすぐ歩けるか。歩けなければ hit に最後に立てた点。
	bool WalkStraight(const Point& from, const Point& to, Point* hit = nullptr) const {
		const int64_t start = NearestNode(from, m_settings.agentRadius * 2.0f + m_settings.cellSize);
		if(start < 0){
			if(hit) *hit = from;
			return false;
		}
		uint32_t last = static_cast<uint32_t>(start);
		const bool arrived = Trace(last, from, to);
		if(hit) *hit = arrived ? Point{ to.x, m_nodes[last].height, to.z } : At(last);
		return arrived && std::abs(m_nodes[last].height - to.y) <= m_settings.agentHeight;
	}

	// path は from の次の点から to まで (Partial なら届く所まで)。
	PathStatus FindPath(const Point& from, const Point& to, std::vector<Point>& path, float snapRange = 2.0f) const {
		path.clear();
		const int64_t startIndex = NearestNode(from, snapRange);
		if(startIndex < 0 || !std::isfinite(to.x + to.y + to.z)) return PathStatus::None;
		const int64_t goalIndex = NearestNode(to, snapRange);
		const uint32_t start = static_cast<uint32_t>(startIndex);
		const Point target = goalIndex >= 0 ? At(static_cast<uint32_t>(goalIndex)) : to;

		struct Open { float f; uint32_t index; bool operator<(const Open& other) const { return f > other.f; } };
		constexpr float kInfinity = std::numeric_limits<float>::infinity();
		std::vector<float> cost(m_nodes.size(), kInfinity);
		std::vector<uint32_t> parent(m_nodes.size(), UINT32_MAX);
		std::priority_queue<Open> open;
		const auto estimate = [&](uint32_t index){
			const Point p = At(index);
			const float dx = std::abs(p.x - target.x), dz = std::abs(p.z - target.z);
			return (std::max)(dx, dz) + 0.41421356f * (std::min)(dx, dz);
		};
		cost[start] = 0.0f;
		open.push({ estimate(start), start });
		uint32_t best = start;
		float bestDistance = Distance(At(start), target);
		bool reached = false;
		while(!open.empty()){
			const Open current = open.top();
			open.pop();
			const uint32_t index = current.index;
			if(current.f > cost[index] + estimate(index) + 1e-3f) continue; // 後で安い道が見つかった古い項目
			const float distance = Distance(At(index), target);
			if(distance < bestDistance){
				bestDistance = distance;
				best = index;
			}
			if(static_cast<int64_t>(index) == goalIndex){
				best = index;
				reached = true;
				break;
			}
			for(int direction = 0; direction < 8; ++direction){
				const uint32_t next = Step(index, direction);
				if(next == UINT32_MAX) continue;
				const float length = m_settings.cellSize * (direction < 4 ? 1.0f : 1.41421356f) + std::abs(m_nodes[next].height - m_nodes[index].height) * 0.5f;
				if(cost[index] + length >= cost[next] - 1e-5f) continue;
				cost[next] = cost[index] + length;
				parent[next] = index;
				open.push({ cost[next] + estimate(next), next });
			}
		}

		std::vector<uint32_t> cells;
		for(uint32_t index = best; index != UINT32_MAX; index = parent[index]) cells.push_back(index);
		std::reverse(cells.begin(), cells.end());

		// 見通しで間引く。cells[anchor] からまっすぐ歩ける一番先の点まで飛ばす (倍々で伸ばしてから詰める)。
		size_t anchor = 0;
		while(anchor + 1 < cells.size()){
			const auto visible = [&](size_t end){
				uint32_t last = cells[anchor];
				return Trace(last, At(cells[anchor]), At(cells[end])) && last == cells[end];
			};
			size_t good = anchor + 1, step = 1;
			while(good + step < cells.size() && visible(good + step)){
				good += step;
				step *= 2;
			}
			for(; step > 0; step /= 2) while(good + step < cells.size() && visible(good + step)) good += step;
			path.push_back(At(cells[good]));
			anchor = good;
		}
		if(path.empty()) path.push_back(At(best));
		if(reached){
			// 最後は格子点ではなく、指定された場所 (そこへ直接歩けるとき)。
			uint32_t last = best;
			if(Trace(last, At(best), to) && m_nodes[last].blocked == 0) path.back() = { to.x, m_nodes[last].height, to.z };
			// 指定された場所が歩ける所から離れていれば、行ける所までの道。
			if(std::hypot(to.x - target.x, to.z - target.z) > m_settings.cellSize * 1.5f) return PathStatus::Partial;
			return PathStatus::Complete;
		}
		return PathStatus::Partial;
	}

	// center から歩いて行ける radius 以内の点を 1 つ (徘徊用)。random は 0 以上 1 未満。
	bool RandomReachable(const Point& center, float radius, float random, Point& out) const {
		const int64_t start = NearestNode(center, 2.0f);
		if(start < 0) return false;
		std::vector<uint32_t> reachable{ static_cast<uint32_t>(start) };
		std::vector<bool> seen(m_nodes.size());
		seen[static_cast<size_t>(start)] = true;
		for(size_t i = 0; i < reachable.size() && reachable.size() < 65536; ++i){
			for(int direction = 0; direction < 4; ++direction){
				const uint32_t next = Step(reachable[i], direction);
				if(next == UINT32_MAX || seen[next]) continue;
				const Point p = At(next);
				if(std::hypot(p.x - center.x, p.z - center.z) > radius) continue;
				seen[next] = true;
				reachable.push_back(next);
			}
		}
		const size_t pick = static_cast<size_t>((std::clamp)(random, 0.0f, 0.999999f) * static_cast<float>(reachable.size()));
		out = At(reachable[(std::min)(pick, reachable.size() - 1)]);
		return true;
	}

private:
	struct Node {
		float height = 0.0f;
		int x = 0, z = 0;
		std::array<uint32_t, 4> links{ UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
		uint16_t blocked = 0;
	};
	static constexpr int kX[4] = { 1, 0, -1, 0 };
	static constexpr int kZ[4] = { 0, 1, 0, -1 };

	static float Distance(const Point& a, const Point& b){
		const float dx = a.x - b.x, dy = (a.y - b.y) * 2.0f, dz = a.z - b.z;
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}
	Point At(uint32_t index) const {
		const Node& node = m_nodes[index];
		return { m_settings.min.x + node.x * m_settings.cellSize, node.height, m_settings.min.z + node.z * m_settings.cellSize };
	}
	uint32_t Closest(int x, int z, float height, float limit) const {
		if(x < 0 || z < 0 || x >= m_width || z >= m_depth) return UINT32_MAX;
		uint32_t best = UINT32_MAX;
		const size_t column = static_cast<size_t>(z) * m_width + x;
		for(uint32_t i = m_columns[column]; i < m_columns[column + 1]; ++i){
			const float difference = std::abs(m_nodes[i].height - height);
			if(difference <= limit + 1e-3f){
				limit = difference;
				best = i;
			}
		}
		return best;
	}
	// 0-3 は隣、4-7 は斜め (両側の隣を通っても同じ所へ着くときだけ = 角を削らない)。
	uint32_t Step(uint32_t index, int direction) const {
		const auto walk = [this](uint32_t from, int d){
			const uint32_t next = m_nodes[from].links[d];
			return next != UINT32_MAX && m_nodes[next].blocked == 0 ? next : UINT32_MAX;
		};
		if(direction < 4) return walk(index, direction);
		const int a = direction - 4, b = (a + 1) % 4;
		const uint32_t first = walk(index, a), second = walk(index, b);
		if(first == UINT32_MAX || second == UINT32_MAX) return UINT32_MAX;
		const uint32_t end = walk(first, b);
		return end != UINT32_MAX && end == walk(second, a) ? end : UINT32_MAX;
	}
	template<class Visit>
	void ForEachNode(const Point& center, float radius, const Visit& visit) const {
		const float inverse = 1.0f / m_settings.cellSize;
		const auto cell = [](float value, int limit){ return static_cast<int>((std::clamp)(value, -1.0f, static_cast<float>(limit))); };
		const int x0 = (std::max)(0, cell(std::ceil((center.x - radius - m_settings.min.x) * inverse), m_width));
		const int x1 = (std::min)(m_width - 1, cell(std::floor((center.x + radius - m_settings.min.x) * inverse), m_width));
		const int z0 = (std::max)(0, cell(std::ceil((center.z - radius - m_settings.min.z) * inverse), m_depth));
		const int z1 = (std::min)(m_depth - 1, cell(std::floor((center.z + radius - m_settings.min.z) * inverse), m_depth));
		for(int z = z0; z <= z1; ++z){
			for(int x = x0; x <= x1; ++x){
				const float distance = std::hypot(m_settings.min.x + x * m_settings.cellSize - center.x, m_settings.min.z + z * m_settings.cellSize - center.z);
				if(distance > radius) continue;
				const size_t column = static_cast<size_t>(z) * m_width + x;
				for(uint32_t i = m_columns[column]; i < m_columns[column + 1]; ++i) visit(i, distance);
			}
		}
	}
	int64_t NearestNode(const Point& position, float range) const {
		if(!Ready() || !std::isfinite(position.x + position.y + position.z)) return -1;
		int64_t best = -1;
		float bestDistance = std::numeric_limits<float>::infinity();
		// まず近くだけを見て、無ければ range まで広げる。
		for(const float radius : { (std::min)(m_settings.cellSize * 1.5f, range), range }){
			ForEachNode(position, radius, [&](uint32_t index, float){
				if(m_nodes[index].blocked) return;
				const float distance = Distance(At(index), position);
				if(distance < bestDistance && std::abs(m_nodes[index].height - position.y) <= (std::max)(range, m_settings.agentHeight)){
					bestDistance = distance;
					best = index;
				}
			});
			if(best >= 0) break;
		}
		return best;
	}
	// node (from のある格子) から to のある格子まで、線が通る格子を順にたどる。止まった所が node に残る。
	bool Trace(uint32_t& node, const Point& from, const Point& to) const {
		const float inverse = 1.0f / m_settings.cellSize;
		const float limit = static_cast<float>((std::max)(m_width, m_depth)) + 2.0f;
		const float tx = (to.x - m_settings.min.x) * inverse + 0.5f, tz = (to.z - m_settings.min.z) * inverse + 0.5f;
		if(!(std::abs(tx) < limit) || !(std::abs(tz) < limit)) return false;
		const float fx = (from.x - m_settings.min.x) * inverse + 0.5f, fz = (from.z - m_settings.min.z) * inverse + 0.5f;
		const int goalX = static_cast<int>(std::floor(tx)), goalZ = static_cast<int>(std::floor(tz));
		const float dx = tx - fx, dz = tz - fz;
		int guard = 2 * (std::abs(goalX - m_nodes[node].x) + std::abs(goalZ - m_nodes[node].z)) + 4;
		while((m_nodes[node].x != goalX || m_nodes[node].z != goalZ) && guard-- > 0){
			const int x = m_nodes[node].x, z = m_nodes[node].z;
			constexpr float kNever = std::numeric_limits<float>::infinity();
			const float crossX = x == goalX || dx == 0.0f ? kNever : ((dx > 0.0f ? x + 1.0f : static_cast<float>(x)) - fx) / dx;
			const float crossZ = z == goalZ || dz == 0.0f ? kNever : ((dz > 0.0f ? z + 1.0f : static_cast<float>(z)) - fz) / dz;
			const int directionX = dx > 0.0f ? 0 : 2, directionZ = dz > 0.0f ? 1 : 3;
			int direction;
			if(std::abs(crossX - crossZ) < 1e-4f) direction = directionX == 0 ? (directionZ == 1 ? 4 : 7) : (directionZ == 1 ? 5 : 6); // 格子の角
			else direction = crossX < crossZ ? directionX : directionZ;
			const uint32_t next = Step(node, direction);
			if(next == UINT32_MAX) return false;
			node = next;
		}
		return m_nodes[node].x == goalX && m_nodes[node].z == goalZ;
	}

	Settings m_settings;
	int m_width = 0, m_depth = 0;
	std::vector<uint32_t> m_columns; // 格子点 → m_nodes の先頭。末尾に番兵
	std::vector<Node> m_nodes;
	std::map<uint64_t, std::vector<uint32_t>> m_blockers;
};

} // namespace nav
