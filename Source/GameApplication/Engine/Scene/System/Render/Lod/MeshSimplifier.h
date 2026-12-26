// =======================================================================
//
// MeshSimplifier.h
//
// 三角形の数を減らした形を作る。Engine に依存しない (Tests/MeshSimplifierSmokeTest.cpp)。
//
//   - 頂点は足さず動かさず、辺の片方の端へ寄せて消す。頂点 Buffer は元のまま共有でき、増えるのは Index だけ
//   - 誤差は面からの距離の二乗 (Quadric)。各段は、元の形からのずれ (モデルの長さの単位) を持つ
//   - 開いた縁と、UV や法線の継ぎ目は、線の上でだけ寄せる
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <queue>
#include <span>
#include <unordered_map>
#include <vector>

namespace mesh_simplifier {

struct Vertex {
	std::array<float, 3> position{}, normal{};
};

struct Level {
	std::vector<std::uint32_t> indices;
	float error = 0.0f;
};

namespace detail {

using Vec = std::array<double, 3>;
inline Vec Sub(const Vec& a, const Vec& b){ return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
inline double Dot(const Vec& a, const Vec& b){ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline Vec Cross(const Vec& a, const Vec& b){ return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] }; }

struct Quadric {
	double a[6]{}, b[3]{}, c = 0.0, weight = 0.0;

	void Plane(const Vec& n, double d, double w){
		a[0] += w * n[0] * n[0]; a[1] += w * n[1] * n[1]; a[2] += w * n[2] * n[2];
		a[3] += w * n[0] * n[1]; a[4] += w * n[0] * n[2]; a[5] += w * n[1] * n[2];
		for(int i = 0; i < 3; ++i) b[i] += w * d * n[i];
		c += w * d * d;
		weight += w;
	}
	void Add(const Quadric& q){
		for(int i = 0; i < 6; ++i) a[i] += q.a[i];
		for(int i = 0; i < 3; ++i) b[i] += q.b[i];
		c += q.c;
		weight += q.weight;
	}
	// 面からの距離の二乗の、重み付き平均。
	double Error(const Vec& p) const {
		const double value = a[0] * p[0] * p[0] + a[1] * p[1] * p[1] + a[2] * p[2] * p[2]
			+ 2.0 * (a[3] * p[0] * p[1] + a[4] * p[0] * p[2] + a[5] * p[1] * p[2]) + 2.0 * (b[0] * p[0] + b[1] * p[1] + b[2] * p[2]) + c;
		return weight > 0.0 ? (std::max)(value / weight, 0.0) : 0.0;
	}
};

// 三角形の上で法線が直線で変わるとして、その頂点の法線がどれだけ外れるか (差の二乗の、面積の重み付き平均)。
struct NormalQuadric {
	double a[6]{}, b[3]{}, c = 0.0, gradient[3][3]{}, offset[3]{}, weight = 0.0;

	void Triangle(const std::array<Vec, 3>& p, const std::array<const Vertex*, 3>& v){
		const Vec u = Sub(p[1], p[0]), w = Sub(p[2], p[0]);
		const double uu = Dot(u, u), uw = Dot(u, w), ww = Dot(w, w), square = uu * ww - uw * uw;
		if(square <= 1e-6 * uu * ww || square <= 0.0) return;
		const double area = std::sqrt(square);
		weight += area;
		for(int k = 0; k < 3; ++k){
			const double s0 = v[0]->normal[k], su = v[1]->normal[k] - s0, sw = v[2]->normal[k] - s0;
			const double x = (su * ww - sw * uw) / square, y = (sw * uu - su * uw) / square;
			const Vec g = { x * u[0] + y * w[0], x * u[1] + y * w[1], x * u[2] + y * w[2] };
			const double d = s0 - Dot(g, p[0]);
			a[0] += area * g[0] * g[0]; a[1] += area * g[1] * g[1]; a[2] += area * g[2] * g[2];
			a[3] += area * g[0] * g[1]; a[4] += area * g[0] * g[2]; a[5] += area * g[1] * g[2];
			for(int i = 0; i < 3; ++i){ b[i] += area * d * g[i]; gradient[k][i] += area * g[i]; }
			c += area * d * d;
			offset[k] += area * d;
		}
	}
	void Add(const NormalQuadric& q){
		for(int i = 0; i < 6; ++i) a[i] += q.a[i];
		for(int i = 0; i < 3; ++i){ b[i] += q.b[i]; offset[i] += q.offset[i]; for(int k = 0; k < 3; ++k) gradient[k][i] += q.gradient[k][i]; }
		c += q.c;
		weight += q.weight;
	}
	double Sum(const Vec& p, const std::array<float, 3>& n) const {
		double value = a[0] * p[0] * p[0] + a[1] * p[1] * p[1] + a[2] * p[2] * p[2]
			+ 2.0 * (a[3] * p[0] * p[1] + a[4] * p[0] * p[2] + a[5] * p[1] * p[2]) + 2.0 * (b[0] * p[0] + b[1] * p[1] + b[2] * p[2]) + c;
		for(int k = 0; k < 3; ++k) value += n[k] * (n[k] * weight - 2.0 * (gradient[k][0] * p[0] + gradient[k][1] * p[1] + gradient[k][2] * p[2] + offset[k]));
		return (std::max)(value, 0.0);
	}
};

struct Collapse {
	double cost;
	std::uint32_t from, to, fromVersion, toVersion;
	// 同じ値なら番号順。いつ作っても同じ形になる。
	bool operator<(const Collapse& o) const {
		if(cost != o.cost) return cost > o.cost;
		return from != o.from ? from > o.from : to > o.to;
	}
};

class Work {
public:
	// locked: 頂点ごとに、動かしてはいけない物 (空なら無し)。
	// bend: 0 より大きければ、面の上での法線のずれを、その倍率で形のずれとして数える。0 なら頂点どうしの違いだけを軽く見る。
	Work(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices, const std::vector<bool>& locked = {}, double bend = 0.0) : m_vertices(vertices), m_bend(bend){
		Weld();
		m_locked.assign(m_points.size(), false);
		for(std::size_t v = 0; v < locked.size(); ++v) if(locked[v]) m_locked[m_group[v]] = true;
		for(std::size_t i = 0; i + 2 < indices.size(); i += 3){
			const std::array<std::uint32_t, 3> t = { indices[i], indices[i + 1], indices[i + 2] };
			if(t[0] >= vertices.size() || t[1] >= vertices.size() || t[2] >= vertices.size()) continue;
			if(m_group[t[0]] == m_group[t[1]] || m_group[t[1]] == m_group[t[2]] || m_group[t[2]] == m_group[t[0]]) continue;
			for(const std::uint32_t v : t) m_around[m_group[v]].push_back(static_cast<std::uint32_t>(m_triangles.size()));
			m_triangles.push_back(t);
		}
		m_alive.assign(m_triangles.size(), true);
		m_left = m_triangles.size();
		BuildQuadrics();
		for(std::uint32_t g = 0; g < m_points.size(); ++g) PushEdges(g, true);
	}

	std::size_t TriangleCount() const { return m_left; }
	float Error() const { return static_cast<float>(std::sqrt(m_error)); }

	void Reduce(std::size_t target){
		while(m_left > target && !m_queue.empty()){
			const Collapse next = m_queue.top();
			m_queue.pop();
			if(m_version[next.from] != next.fromVersion || m_version[next.to] != next.toVersion) continue;
			if(Apply(next.from, next.to)) m_error = (std::max)(m_error, next.cost);
		}
	}

	std::vector<std::uint32_t> Indices() const {
		std::vector<std::uint32_t> out;
		out.reserve(m_left * 3);
		for(std::size_t t = 0; t < m_triangles.size(); ++t) if(m_alive[t]) out.insert(out.end(), m_triangles[t].begin(), m_triangles[t].end());
		return out;
	}

private:
	static constexpr std::uint32_t kNone = 0xffffffffu;

	void Weld(){
		struct Hash {
			std::size_t operator()(const std::array<std::uint32_t, 3>& k) const {
				return (k[0] * 73856093ull) ^ (k[1] * 19349663ull) ^ (k[2] * 83492791ull);
			}
		};
		std::unordered_map<std::array<std::uint32_t, 3>, std::uint32_t, Hash> seen;
		seen.reserve(m_vertices.size());
		m_group.resize(m_vertices.size());
		for(std::size_t v = 0; v < m_vertices.size(); ++v){
			std::array<std::uint32_t, 3> key;
			for(int i = 0; i < 3; ++i){
				const float value = m_vertices[v].position[i] + 0.0f;      // -0 と 0 を同じにする
				std::memcpy(&key[i], &value, sizeof(value));
			}
			const auto [found, added] = seen.emplace(key, static_cast<std::uint32_t>(m_points.size()));
			if(added) m_points.push_back({ m_vertices[v].position[0], m_vertices[v].position[1], m_vertices[v].position[2] });
			m_group[v] = found->second;
		}
		m_around.resize(m_points.size());
		m_version.assign(m_points.size(), 0);
		m_quadrics.resize(m_points.size());
	}

	void BuildQuadrics(){
		if(m_bend > 0.0){
			// 原点から遠い小さな面でも桁が落ちないよう、真ん中を原点にして数える。
			for(const Vec& p : m_points) for(int i = 0; i < 3; ++i) m_middle[i] += p[i] / static_cast<double>(m_points.size());
			m_normals.resize(m_vertices.size());
			for(const auto& t : m_triangles){
				NormalQuadric q;
				q.Triangle({ Sub(m_points[m_group[t[0]]], m_middle), Sub(m_points[m_group[t[1]]], m_middle), Sub(m_points[m_group[t[2]]], m_middle) }, { &m_vertices[t[0]], &m_vertices[t[1]], &m_vertices[t[2]] });
				for(const std::uint32_t v : t) m_normals[v].Add(q);
			}
		}
		for(const auto& t : m_triangles){
			const Vec& p = m_points[m_group[t[0]]];
			Vec n = Cross(Sub(m_points[m_group[t[1]]], p), Sub(m_points[m_group[t[2]]], p));
			const double length = std::sqrt(Dot(n, n));
			if(length <= 0.0) continue;
			for(double& x : n) x /= length;
			for(const std::uint32_t v : t) m_quadrics[m_group[v]].Plane(n, -Dot(n, p), length);
			// 縁と継ぎ目は、辺に立てた面からも離れにくくする。
			for(int e = 0; e < 3; ++e){
				const std::uint32_t a = t[e], b = t[(e + 1) % 3];
				const EdgeInfo edge = Edge(m_group[a], m_group[b]);
				if(edge.triangles == 2 && !edge.seam) continue;
				const Vec along = Sub(m_points[m_group[b]], m_points[m_group[a]]);
				Vec side = Cross(along, n);
				const double size = std::sqrt(Dot(side, side));
				if(size <= 0.0) continue;
				for(double& x : side) x /= size;
				const double weight = Dot(along, along) * (edge.triangles == 1 ? 10.0 : 1.0);
				for(const std::uint32_t v : { a, b }) m_quadrics[m_group[v]].Plane(side, -Dot(side, m_points[m_group[a]]), weight);
			}
		}
	}

	struct EdgeInfo { int triangles = 0; bool seam = false; };
	EdgeInfo Edge(std::uint32_t a, std::uint32_t b) const {
		EdgeInfo info;
		std::uint32_t wedgeA = kNone, wedgeB = kNone;
		for(const std::uint32_t t : m_around[a]){
			if(!m_triangles[t].size() || (!m_alive.empty() && !m_alive[t])) continue;
			const std::uint32_t atA = Corner(t, a), atB = Corner(t, b);
			if(atB == kNone) continue;
			++info.triangles;
			if(wedgeA != kNone && (wedgeA != atA || wedgeB != atB)) info.seam = true;
			wedgeA = atA;
			wedgeB = atB;
		}
		return info;
	}

	std::uint32_t Corner(std::uint32_t triangle, std::uint32_t group) const {
		for(const std::uint32_t v : m_triangles[triangle]) if(m_group[v] == group) return v;
		return kNone;
	}

	void Neighbours(std::uint32_t group, std::vector<std::uint32_t>& out) const {
		out.clear();
		for(const std::uint32_t t : m_around[group]) if(m_alive[t]) for(const std::uint32_t v : m_triangles[t]) if(m_group[v] != group) out.push_back(m_group[v]);
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
	}

	double Cost(std::uint32_t from, std::uint32_t to) const {
		Quadric sum = m_quadrics[from];
		sum.Add(m_quadrics[to]);
		if(m_bend > 0.0){
			double off = 0.0, weight = 0.0;
			std::array<std::uint32_t, 4> done;
			std::size_t count = 0;
			for(const std::uint32_t t : m_around[from]){
				if(!m_alive[t]) continue;
				const std::uint32_t a = Corner(t, from), b = Corner(t, to);
				if(b == kNone || std::find(done.begin(), done.begin() + count, a) != done.begin() + count) continue;
				if(count < done.size()) done[count++] = a;
				NormalQuadric q = m_normals[a];
				q.Add(m_normals[b]);
				off += q.Sum(Sub(m_points[to], m_middle), m_vertices[b].normal);
				weight += q.weight;
			}
			const Vec edge = Sub(m_points[from], m_points[to]);
			return sum.Error(m_points[to]) + (weight > 0.0 ? off / weight : 0.0) * Dot(edge, edge) * m_bend;
		}
		// 法線の違いは、その傾きで辺の長さだけずれたのと同じくらいに見る。
		double bend = 0.0;
		for(const std::uint32_t t : m_around[from]){
			if(!m_alive[t]) continue;
			const std::uint32_t a = Corner(t, from), b = Corner(t, to);
			if(b == kNone) continue;
			double difference = 0.0;
			for(int i = 0; i < 3; ++i){ const double d = m_vertices[a].normal[i] - m_vertices[b].normal[i]; difference += d * d; }
			bend = (std::max)(bend, difference);
		}
		const Vec edge = Sub(m_points[from], m_points[to]);
		return sum.Error(m_points[to]) + bend * Dot(edge, edge) * 0.01;
	}

	void PushEdges(std::uint32_t group, bool onlyLarger = false){
		std::vector<std::uint32_t> around;
		Neighbours(group, around);
		for(const std::uint32_t other : around){
			if(onlyLarger && other < group) continue;
			if(!m_locked[group]) m_queue.push({ Cost(group, other), group, other, m_version[group], m_version[other] });
			if(!m_locked[other]) m_queue.push({ Cost(other, group), other, group, m_version[other], m_version[group] });
		}
	}

	bool Apply(std::uint32_t from, std::uint32_t to){
		const EdgeInfo edge = Edge(from, to);
		if(edge.triangles == 0 || edge.triangles > 2) return false;
		std::vector<std::uint32_t> mine, theirs;
		Neighbours(from, mine);
		Neighbours(to, theirs);
		// 縁の頂点は、縁の辺に沿ってだけ動かす。
		int borders = 0;
		for(const std::uint32_t other : mine){
			const int triangles = Edge(from, other).triangles;
			if(triangles > 2) return false;
			borders += triangles == 1;
		}
		if(borders != 0 && (borders != 2 || edge.triangles != 1)) return false;
		// 共通の隣が、この辺の三角形の分だけであること (つぶすと面が重なる形を避ける)。
		std::vector<std::uint32_t> shared;
		std::set_intersection(mine.begin(), mine.end(), theirs.begin(), theirs.end(), std::back_inserter(shared));
		if(static_cast<int>(shared.size()) != edge.triangles) return false;

		// 継ぎ目の両側それぞれで、行き先の頂点が 1 つに決まること。
		std::vector<std::array<std::uint32_t, 2>> moves;
		for(const std::uint32_t t : m_around[from]){
			if(!m_alive[t]) continue;
			const std::uint32_t a = Corner(t, from), b = Corner(t, to);
			if(b == kNone) continue;
			const auto known = std::find_if(moves.begin(), moves.end(), [&](const auto& m){ return m[0] == a; });
			if(known == moves.end()) moves.push_back({ a, b });
			else if((*known)[1] != b) return false;
		}
		const auto destination = [&](std::uint32_t wedge){
			for(const auto& m : moves) if(m[0] == wedge) return m[1];
			return kNone;
		};
		for(const std::uint32_t t : m_around[from]){
			if(!m_alive[t]) continue;
			if(destination(Corner(t, from)) == kNone) return false;
			if(Corner(t, to) != kNone) continue;
			std::array<Vec, 3> before, after;
			for(int i = 0; i < 3; ++i){
				const std::uint32_t g = m_group[m_triangles[t][i]];
				before[i] = m_points[g];
				after[i] = m_points[g == from ? to : g];
			}
			const Vec was = Cross(Sub(before[1], before[0]), Sub(before[2], before[0])), is = Cross(Sub(after[1], after[0]), Sub(after[2], after[0]));
			if(Dot(was, is) <= 0.25 * std::sqrt(Dot(was, was) * Dot(is, is))) return false;      // 裏返り、大きな傾き、つぶれ
		}

		for(const std::uint32_t t : m_around[from]){
			if(!m_alive[t]) continue;
			if(Corner(t, to) != kNone){ m_alive[t] = false; --m_left; continue; }
			for(std::uint32_t& v : m_triangles[t]) if(m_group[v] == from) v = destination(v);
			m_around[to].push_back(t);
		}
		m_around[from].clear();
		std::erase_if(m_around[to], [&](std::uint32_t t){ return !m_alive[t]; });
		m_quadrics[to].Add(m_quadrics[from]);
		if(m_bend > 0.0) for(const auto& m : moves){
			const NormalQuadric moved = m_normals[m[0]];
			m_normals[m[1]].Add(moved);
		}
		++m_version[from];
		++m_version[to];
		PushEdges(to);
		return true;
	}

	std::span<const Vertex> m_vertices;
	std::vector<std::uint32_t> m_group;                          // 頂点 → 同じ位置の組
	std::vector<Vec> m_points;
	std::vector<std::vector<std::uint32_t>> m_around;
	std::vector<std::array<std::uint32_t, 3>> m_triangles;
	std::vector<bool> m_alive, m_locked;
	std::vector<std::uint32_t> m_version;
	std::vector<Quadric> m_quadrics;
	std::priority_queue<Collapse> m_queue;
	std::size_t m_left = 0;
	double m_error = 0.0, m_bend;
	std::vector<NormalQuadric> m_normals;                        // 頂点 (継ぎ目の両側は別) ごと。m_bend > 0 の時だけ
	Vec m_middle{};
};

} // namespace detail

// ratios (元の三角形の数に対する割合、大きい順) の段を作る。前の段からあまり減らない段は作らない。
inline std::vector<Level> Simplify(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices, std::span<const float> ratios){
	std::vector<Level> levels;
	if(vertices.empty() || indices.size() < 3) return levels;
	detail::Work work(vertices, indices);
	const std::size_t original = indices.size() / 3;
	std::size_t previous = original;
	for(const float ratio : ratios){
		work.Reduce(static_cast<std::size_t>(static_cast<double>(original) * ratio));
		if(work.TriangleCount() == 0 || work.TriangleCount() * 5 > previous * 4) continue;
		previous = work.TriangleCount();
		levels.push_back({ work.Indices(), work.Error() });
	}
	return levels;
}

} // namespace mesh_simplifier
