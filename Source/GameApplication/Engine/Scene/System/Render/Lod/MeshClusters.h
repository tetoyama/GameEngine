// =======================================================================
//
// MeshClusters.h
//
// 細かい Mesh を 128 三角形ずつの塊 (Cluster) に分け、粗さの違う塊の階層を作る。
// Engine に依存しない (Tests/MeshClustersSmokeTest.cpp)。
//
//   - 隣り合う塊を 16 個ほど組にし、組の縁を動かさずに半分へ減らし、また塊に分ける。これを繰り返す
//   - 塊は、自分のずれ (error) と、次に粗い塊のずれ (parentError) を持つ。
//     「error は許せて parentError は許せない」塊だけを描くと、場所ごとに細かさが違っても隙間ができない
//   - ずれを測る球 (lod / parent) は、子の球を必ず包む。粗い方が許せるなら、細かい方も必ず許せる
//   - 頂点は足さない。塊の Index は元の頂点 Buffer を指す
//
// 選び方は Compute (StaticBatchClusterCullCS.hlsl) と Select() で同じ式を使う。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <execution>
#include <limits>
#include <numeric>
#include <span>
#include <unordered_map>
#include <vector>

#include "MeshSimplifier.h"

namespace mesh_clusters {

inline constexpr std::uint32_t kClusterTriangles = 128;
inline constexpr std::uint32_t kGroupClusters = 16;
inline constexpr std::uint32_t kPageClusters = 64;               // Compute の 1 組が見る数
inline constexpr float kNoParent = 3.0e38f;
inline constexpr double kBend = 0.2;                             // 形が合っていても、陰影の細かい模様 (うろこなど) が消えないように

struct Sphere {
	std::array<float, 3> center{};
	float radius = 0.0f;
};

// StaticBatchClusterCullCS.hlsl の MeshCluster と同じ並び。
struct Cluster {
	std::array<float, 3> center{};                               // 三角形を囲む箱
	std::uint32_t firstTriangle = 0;
	std::array<float, 3> extents{};
	std::uint32_t triangleCount = 0;
	Sphere lod, parent;
	float error = 0.0f, parentError = kNoParent;
	std::uint32_t level = 0, reserved = 0;
};
static_assert(sizeof(Cluster) == 80);

// 近い塊を 64 個まとめた物。1 回の判定でまとめて捨てる。
struct Page {
	std::array<float, 3> center{};
	std::uint32_t firstCluster = 0;
	std::array<float, 3> extents{};
	std::uint32_t clusterCount = 0;
	Sphere lod;                                                  // 中の塊の球を全部包む
	float minError = 0.0f, maxParentError = 0.0f;
	std::uint32_t reserved[2]{};
};
static_assert(sizeof(Page) == 64);

struct Hierarchy {
	std::vector<Cluster> clusters;
	std::vector<Page> pages;
	std::vector<std::uint32_t> indices;                          // 3 つで 1 三角形。Cluster::firstTriangle * 3 から
	std::uint32_t leafTriangles = 0, levels = 0;

	bool Empty() const { return clusters.empty(); }
};

namespace detail {

using Float3 = std::array<float, 3>;
inline float Distance(const Float3& a, const Float3& b){
	const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
	return std::sqrt(x * x + y * y + z * z);
}

struct Box {
	Float3 low{ 3e38f, 3e38f, 3e38f }, high{ -3e38f, -3e38f, -3e38f };
	void Add(const Float3& p){ for(int i = 0; i < 3; ++i){ low[i] = (std::min)(low[i], p[i]); high[i] = (std::max)(high[i], p[i]); } }
	Float3 Center() const { return { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f }; }
	Float3 Extents() const { return { (high[0] - low[0]) * 0.5f, (high[1] - low[1]) * 0.5f, (high[2] - low[2]) * 0.5f }; }
};

// 全部を包む球 (最小ではない)。丸めで中の球がはみ出さないよう、わずかに広げる。
inline Sphere Enclose(std::span<const Sphere> spheres){
	Box box;
	for(const Sphere& s : spheres) for(const float side : { -1.0f, 1.0f }) box.Add({ s.center[0] + side * s.radius, s.center[1] + side * s.radius, s.center[2] + side * s.radius });
	Sphere out{ box.Center(), 0.0f };
	for(const Sphere& s : spheres) out.radius = (std::max)(out.radius, Distance(out.center, s.center) + s.radius);
	out.radius *= 1.00001f;
	return out;
}

// 段ごとに向きを変えた軸。同じ面で切り続けると、縁の頂点がいつまでも減らせない。
inline std::array<Float3, 3> Axes(std::uint32_t turn){
	if(turn == 0) return { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };
	const float a = turn * 2.399963f, z = 1.0f - 2.0f * std::fmod(turn * 0.618034f, 1.0f), r = std::sqrt((std::max)(0.0f, 1.0f - z * z));
	const Float3 x{ r * std::cos(a), r * std::sin(a), z };
	const Float3 help = std::fabs(x[2]) < 0.9f ? Float3{ 0, 0, 1 } : Float3{ 1, 0, 0 };
	const auto cross = [](const Float3& u, const Float3& v){ return Float3{ u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] }; };
	Float3 y = cross(help, x);
	const float length = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
	for(float& v : y) v /= length;
	return { x, y, cross(x, y) };
}

// 点を、近い物どうし limit 個以下の組に分ける。order を並べ替え、組の [始まり, 終わり) を返す。
class Splitter {
public:
	Splitter(std::span<const Float3> points, std::uint32_t limit, std::uint32_t turn) : m_limit(limit), m_points(points.begin(), points.end()) {
		const std::array<Float3, 3> axes = Axes(turn);
		if(turn != 0) for(Float3& p : m_points){
			const Float3 q = p;
			for(int i = 0; i < 3; ++i) p[i] = q[0] * axes[i][0] + q[1] * axes[i][1] + q[2] * axes[i][2];
		}
		order.resize(points.size());
		std::iota(order.begin(), order.end(), 0u);
		if(!order.empty()) Split(0, static_cast<std::uint32_t>(order.size()));
	}
	std::vector<std::uint32_t> order;
	std::vector<std::array<std::uint32_t, 2>> ranges;

private:
	void Split(std::uint32_t begin, std::uint32_t end){
		const std::uint32_t count = end - begin, parts = (count + m_limit - 1) / m_limit;
		if(parts <= 1){ ranges.push_back({ begin, end }); return; }
		Box box;
		for(std::uint32_t i = begin; i < end; ++i) box.Add(m_points[order[i]]);
		const Float3 size = box.Extents();
		const int axis = size[0] >= size[1] && size[0] >= size[2] ? 0 : size[1] >= size[2] ? 1 : 2;
		const std::uint32_t middle = begin + static_cast<std::uint32_t>(static_cast<std::uint64_t>(count) * (parts / 2) / parts);
		std::nth_element(order.begin() + begin, order.begin() + middle, order.begin() + end, [&](std::uint32_t a, std::uint32_t b){
			return m_points[a][axis] != m_points[b][axis] ? m_points[a][axis] < m_points[b][axis] : a < b;
		});
		Split(begin, middle);
		Split(middle, end);
	}
	std::uint32_t m_limit;
	std::vector<Float3> m_points;
};

struct Piece {
	std::vector<std::uint32_t> indices;
	Box box;
	Sphere lod, parent;
	float error = 0.0f, parentError = kNoParent;
	std::uint32_t level = 0;
};

inline std::vector<Piece> Cut(std::span<const mesh_simplifier::Vertex> vertices, std::span<const std::uint32_t> indices, std::uint32_t turn){
	std::vector<Float3> centers(indices.size() / 3);
	for(std::size_t t = 0; t < centers.size(); ++t) for(int i = 0; i < 3; ++i){
		centers[t][i] = (vertices[indices[t * 3]].position[i] + vertices[indices[t * 3 + 1]].position[i] + vertices[indices[t * 3 + 2]].position[i]) / 3.0f;
	}
	const Splitter split(centers, kClusterTriangles, turn);
	std::vector<Piece> out(split.ranges.size());
	for(std::size_t r = 0; r < out.size(); ++r){
		const auto [begin, end] = split.ranges[r];
		out[r].indices.reserve((end - begin) * 3);
		for(std::uint32_t i = begin; i < end; ++i) for(int c = 0; c < 3; ++c){
			const std::uint32_t v = indices[split.order[i] * 3 + c];
			out[r].indices.push_back(v);
			out[r].box.Add(vertices[v].position);
		}
	}
	return out;
}

} // namespace detail

inline Hierarchy Build(std::span<const mesh_simplifier::Vertex> vertices, std::span<const std::uint32_t> source){
	using namespace detail;
	Hierarchy out;
	std::vector<std::uint32_t> clean;
	clean.reserve(source.size());
	for(std::size_t i = 0; i + 2 < source.size(); i += 3){
		if(source[i] >= vertices.size() || source[i + 1] >= vertices.size() || source[i + 2] >= vertices.size()) continue;
		const Float3 &a = vertices[source[i]].position, &b = vertices[source[i + 1]].position, &c = vertices[source[i + 2]].position;
		if(a == b || b == c || c == a) continue;
		clean.insert(clean.end(), { source[i], source[i + 1], source[i + 2] });
	}
	if(clean.empty()) return out;
	out.leafTriangles = static_cast<std::uint32_t>(clean.size() / 3);

	// 同じ位置の頂点は 1 つとして、組の縁かどうかを見る。
	std::vector<std::uint32_t> place(vertices.size());
	std::uint32_t places = 0;
	{
		struct Hash { std::size_t operator()(const Float3& k) const {
			std::uint32_t b[3];
			for(int i = 0; i < 3; ++i){ const float v = k[i] + 0.0f; std::memcpy(&b[i], &v, 4); }
			std::uint64_t h = b[0] * 0x9E3779B97F4A7C15ull ^ b[1] * 0xC2B2AE3D27D4EB4Full ^ b[2] * 0x165667B19E3779F9ull;
			return static_cast<std::size_t>(h ^ (h >> 29));
		} };
		std::unordered_map<Float3, std::uint32_t, Hash> seen;
		seen.reserve(vertices.size());
		for(std::size_t v = 0; v < vertices.size(); ++v){
			const auto [at, added] = seen.emplace(vertices[v].position, places);
			places += added;
			place[v] = at->second;
		}
	}

	std::vector<Piece> done, pool = Cut(vertices, clean, 0);
	for(Piece& p : pool){
		p.lod.center = p.box.Center();
		const Float3 e = p.box.Extents();
		p.lod.radius = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
	}

	constexpr std::uint32_t kFree = 0xffffffffu, kShared = 0xfffffffeu;
	std::vector<std::uint32_t> owner(places);
	int stuck = 0;
	for(std::uint32_t turn = 1; pool.size() > 1 && turn < 64; ++turn){
		std::vector<Float3> centers(pool.size());
		for(std::size_t i = 0; i < pool.size(); ++i) centers[i] = pool[i].box.Center();
		const Splitter groups(centers, kGroupClusters, turn);
		std::fill(owner.begin(), owner.end(), kFree);
		for(std::uint32_t g = 0; g < groups.ranges.size(); ++g) for(std::uint32_t i = groups.ranges[g][0]; i < groups.ranges[g][1]; ++i){
			for(const std::uint32_t v : pool[groups.order[i]].indices){
				std::uint32_t& mine = owner[place[v]];
				if(mine == kFree) mine = g;
				else if(mine != g) mine = kShared;
			}
		}

		std::vector<std::vector<Piece>> made(groups.ranges.size());
		std::vector<std::uint32_t> each(groups.ranges.size());
		std::iota(each.begin(), each.end(), 0u);
		std::for_each(std::execution::par, each.begin(), each.end(), [&](std::uint32_t g){
			std::vector<std::uint32_t> local, back;
			std::unordered_map<std::uint32_t, std::uint32_t> seen;
			std::vector<Sphere> spheres;
			float error = 0.0f;
			std::uint32_t level = 0;
			for(std::uint32_t i = groups.ranges[g][0]; i < groups.ranges[g][1]; ++i){
				const Piece& piece = pool[groups.order[i]];
				spheres.push_back(piece.lod);
				error = (std::max)(error, piece.error);
				level = (std::max)(level, piece.level);
				for(const std::uint32_t v : piece.indices){
					const auto [at, added] = seen.emplace(v, static_cast<std::uint32_t>(back.size()));
					if(added) back.push_back(v);
					local.push_back(at->second);
				}
			}
			std::vector<mesh_simplifier::Vertex> corners(back.size());
			std::vector<bool> locked(back.size());
			for(std::size_t v = 0; v < back.size(); ++v){
				corners[v] = vertices[back[v]];
				locked[v] = owner[place[back[v]]] == kShared;
			}
			const std::size_t before = local.size() / 3;
			mesh_simplifier::detail::Work work(corners, local, locked, kBend);
			work.Reduce(before / 2);
			if(work.TriangleCount() == 0 || work.TriangleCount() * 20 > before * 17) return;      // 15 % も減らない組は、次の段で別の組み方を試す
			std::vector<std::uint32_t> indices = work.Indices();
			for(std::uint32_t& v : indices) v = back[v];
			made[g] = Cut(vertices, indices, turn);
			const Sphere around = Enclose(spheres);
			// 段ごとのずれは積み重なる。
			error += (std::max)(work.Error(), error * 1e-4f + 1e-12f);
			for(Piece& p : made[g]){ p.lod = around; p.error = error; p.level = level + 1; }
			for(std::uint32_t i = groups.ranges[g][0]; i < groups.ranges[g][1]; ++i){
				Piece& piece = pool[groups.order[i]];
				piece.parent = around;
				piece.parentError = error;
			}
		});

		std::vector<Piece> next;
		bool any = false;
		for(std::uint32_t g = 0; g < groups.ranges.size(); ++g){
			const bool success = !made[g].empty();
			any |= success;
			for(std::uint32_t i = groups.ranges[g][0]; i < groups.ranges[g][1]; ++i) (success ? done : next).push_back(std::move(pool[groups.order[i]]));
			for(Piece& p : made[g]) next.push_back(std::move(p));
		}
		pool = std::move(next);
		stuck = any ? 0 : stuck + 1;
		if(stuck >= 3) break;
	}
	for(Piece& p : pool){
		p.parent = p.lod;
		done.push_back(std::move(p));
	}

	// 同じ細かさの物を続けて置く。段の中では、作った順 (近い物どうし) を保つ。
	std::stable_sort(done.begin(), done.end(), [](const Piece& a, const Piece& b){ return a.level < b.level; });
	for(const Piece& p : done){
		Cluster c;
		c.center = p.box.Center();
		c.extents = p.box.Extents();
		c.firstTriangle = static_cast<std::uint32_t>(out.indices.size() / 3);
		c.triangleCount = static_cast<std::uint32_t>(p.indices.size() / 3);
		c.lod = p.lod;
		c.parent = p.parent;
		c.error = p.error;
		c.parentError = p.parentError;
		c.level = p.level;
		out.levels = (std::max)(out.levels, p.level + 1);
		out.indices.insert(out.indices.end(), p.indices.begin(), p.indices.end());
		if(out.pages.empty() || out.pages.back().clusterCount == kPageClusters || out.clusters.back().level != p.level){
			Page page;
			page.firstCluster = static_cast<std::uint32_t>(out.clusters.size());
			out.pages.push_back(page);
		}
		++out.pages.back().clusterCount;
		out.clusters.push_back(c);
	}
	for(Page& page : out.pages){
		Box box;
		std::vector<Sphere> spheres;
		page.minError = kNoParent;
		for(std::uint32_t i = 0; i < page.clusterCount; ++i){
			const Cluster& c = out.clusters[page.firstCluster + i];
			for(const float side : { -1.0f, 1.0f }) box.Add({ c.center[0] + side * c.extents[0], c.center[1] + side * c.extents[1], c.center[2] + side * c.extents[2] });
			spheres.push_back(c.lod);
			spheres.push_back(c.parent);
			page.minError = (std::min)(page.minError, c.error);
			page.maxParentError = (std::max)(page.maxParentError, c.parentError);
		}
		page.center = box.Center();
		page.extents = box.Extents();
		page.lod = Enclose(spheres);
	}
	return out;
}

// 許せるずれが距離に比例する時 (allowed = distance * perDistance)、camera から見て描く塊。
inline bool Within(const Sphere& sphere, float error, const std::array<float, 3>& camera, float perDistance){
	return error <= (std::max)(detail::Distance(sphere.center, camera) - sphere.radius, 0.0f) * perDistance;
}
inline bool Selected(const Cluster& c, const std::array<float, 3>& camera, float perDistance){
	return (c.error <= 0.0f || Within(c.lod, c.error, camera, perDistance)) && !(c.parentError < kNoParent && Within(c.parent, c.parentError, camera, perDistance));
}

// どこでも同じずれで切った形 (塊に分けて描けない所で使う)。ずれが小さい順に試し、三角形が target 以下になった所を返す。
inline mesh_simplifier::Level Flatten(const Hierarchy& h, std::size_t target){
	std::vector<float> errors;
	for(const Cluster& c : h.clusters) errors.push_back(c.error);
	std::sort(errors.begin(), errors.end());
	errors.erase(std::unique(errors.begin(), errors.end()), errors.end());
	const auto count = [&](float e){
		std::size_t triangles = 0;
		for(const Cluster& c : h.clusters) if(c.error <= e && c.parentError > e) triangles += c.triangleCount;
		return triangles;
	};
	mesh_simplifier::Level out;
	if(errors.empty()) return out;
	std::size_t low = 0, high = errors.size() - 1;               // 三角形の数は、ずれに対して減る一方
	while(low < high){
		const std::size_t middle = (low + high) / 2;
		if(count(errors[middle]) <= target) high = middle;
		else low = middle + 1;
	}
	out.error = errors[low];
	for(const Cluster& c : h.clusters) if(c.error <= out.error && c.parentError > out.error){
		out.indices.insert(out.indices.end(), h.indices.begin() + c.firstTriangle * 3ull, h.indices.begin() + (c.firstTriangle + c.triangleCount) * 3ull);
	}
	return out;
}

} // namespace mesh_clusters
