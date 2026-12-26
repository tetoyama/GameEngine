// 三角形の自動削減 (Scene/System/Render/Lod/MeshSimplifier.h) の単体テスト。
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include "Scene/System/Render/Lod/MeshSimplifier.h"

using namespace mesh_simplifier;

namespace {

struct Mesh { std::vector<Vertex> vertices; std::vector<std::uint32_t> indices; std::vector<float> u; };

// (columns + 1) × (rows + 1) の頂点の網。端の列は位置が同じでも別の頂点 (UV の継ぎ目)。
template<typename Place>
Mesh Grid(int columns, int rows, Place&& place){
	Mesh mesh;
	for(int y = 0; y <= rows; ++y) for(int x = 0; x <= columns; ++x){
		mesh.vertices.push_back(place(x == columns ? 0.0f : float(x) / columns, float(x) / columns, float(y) / rows));
		mesh.u.push_back(float(x) / columns);
	}
	for(int y = 0; y < rows; ++y) for(int x = 0; x < columns; ++x){
		const std::uint32_t a = y * (columns + 1) + x, b = a + 1, c = a + columns + 1, d = c + 1;
		for(const std::uint32_t i : { a, c, b, b, c, d }) mesh.indices.push_back(i);
	}
	return mesh;
}

double Area(const Mesh& mesh, const std::vector<std::uint32_t>& indices){
	double area = 0.0;
	for(size_t i = 0; i < indices.size(); i += 3){
		detail::Vec p[3];
		for(int k = 0; k < 3; ++k) for(int c = 0; c < 3; ++c) p[k][c] = mesh.vertices[indices[i + k]].position[c];
		const detail::Vec n = detail::Cross(detail::Sub(p[1], p[0]), detail::Sub(p[2], p[0]));
		area += std::sqrt(detail::Dot(n, n)) * 0.5;
	}
	return area;
}

// 位置で見て、すべての辺を 2 枚の三角形が使う (穴が無い)。
bool Closed(const Mesh& mesh, const std::vector<std::uint32_t>& indices){
	std::map<std::pair<std::array<float, 3>, std::array<float, 3>>, int> edges;
	for(size_t i = 0; i < indices.size(); i += 3) for(int k = 0; k < 3; ++k){
		auto a = mesh.vertices[indices[i + k]].position, b = mesh.vertices[indices[i + (k + 1) % 3]].position;
		if(b < a) std::swap(a, b);
		++edges[{ a, b }];
	}
	for(const auto& [edge, count] : edges) if(count != 2) return false;
	return true;
}

} // namespace

int main(){
	constexpr float kPi = 3.14159265f;
	constexpr float kRatios[] = { 0.5f, 0.2f, 0.08f };

	const Mesh sphere = Grid(96, 64, [&](float s, float, float t){
		const float a = s * kPi * 2.0f, b = t * kPi, r = t == 0.0f || t == 1.0f ? 0.0f : std::sin(b);
		const std::array<float, 3> n = { std::cos(a) * r, t == 0.0f ? 1.0f : t == 1.0f ? -1.0f : std::cos(b), std::sin(a) * r };
		return Vertex{ n, n };
	});
	const auto start = std::chrono::steady_clock::now();
	const std::vector<Level> levels = Simplify(sphere.vertices, sphere.indices, kRatios);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	assert(levels.size() == 3);
	size_t before = sphere.indices.size();
	float error = 0.0f;
	for(const Level& level : levels){
		std::printf("sphere: %zu -> %zu triangles, error %.5f\n", sphere.indices.size() / 3, level.indices.size() / 3, level.error);
		assert(level.indices.size() < before && level.error >= error && Closed(sphere, level.indices));
		before = level.indices.size();
		error = level.error;
		double worst = 0.0;
		for(size_t i = 0; i < level.indices.size(); i += 3){
			double centre[3] = {};
			float low = 1.0f, high = 0.0f;
			for(int k = 0; k < 3; ++k){
				const std::uint32_t v = level.indices[i + k];
				assert(v < sphere.vertices.size());
				for(int c = 0; c < 3; ++c) centre[c] += sphere.vertices[v].position[c] / 3.0;
				low = std::fmin(low, sphere.u[v]);
				high = std::fmax(high, sphere.u[v]);
			}
			worst = std::fmax(worst, 1.0 - std::sqrt(centre[0] * centre[0] + centre[1] * centre[1] + centre[2] * centre[2]));
			assert(centre[1] > 0.9 || centre[1] < -0.9 || high - low < 0.5f);      // 継ぎ目をまたいで UV が混ざらない
		}
		std::printf("  worst distance %.5f\n", worst);
		assert(worst < level.error * 4.0 + 1.0e-3);
	}
	std::printf("%.1f ms\n", ms);

	// 平らな板は形を変えずに減り、縁もそのまま。
	const Mesh plane = Grid(40, 40, [](float, float x, float y){ return Vertex{ { x, 0.0f, y }, { 0.0f, 1.0f, 0.0f } }; });
	const std::vector<Level> flat = Simplify(plane.vertices, plane.indices, kRatios);
	assert(flat.size() == 3 && flat.back().error < 1.0e-4f && std::fabs(Area(plane, flat.back().indices) - 1.0) < 1.0e-4);

	// 作り直しても同じ。空と、つぶれた三角形だけの入力でも落ちない。
	assert(Simplify(sphere.vertices, sphere.indices, kRatios).back().indices == levels.back().indices);
	assert(Simplify({}, {}, kRatios).empty());
	const std::vector<std::uint32_t> broken = { 0, 0, 1, 5, 5, 5, 9999999, 1, 2 };
	assert(Simplify(plane.vertices, broken, kRatios).empty());
	std::puts("MeshSimplifierSmokeTest passed");
	return 0;
}
