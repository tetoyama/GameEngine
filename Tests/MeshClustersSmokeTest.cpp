// 塊の階層 (Scene/System/Render/Lod/MeshClusters.h) の単体テスト。引数に .obj を渡すと、その形で測る。
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include "Scene/System/Render/Lod/MeshClusters.h"

using namespace mesh_clusters;
using mesh_simplifier::Vertex;

namespace {

struct Mesh { std::vector<Vertex> vertices; std::vector<std::uint32_t> indices; };

// でこぼこの球。u の端の列は、位置が同じでも別の頂点 (継ぎ目)。
Mesh Bumpy(int columns, int rows){
	Mesh mesh;
	constexpr float kPi = 3.14159265f;
	for(int y = 0; y <= rows; ++y) for(int x = 0; x <= columns; ++x){
		const float a = (x == columns ? 0.0f : float(x) / columns) * kPi * 2.0f, b = float(y) / rows * kPi;
		const float r = y == 0 || y == rows ? 0.0f : std::sin(b), h = y == 0 ? 1.0f : y == rows ? -1.0f : std::cos(b);
		const std::array<float, 3> n = { std::cos(a) * r, h, std::sin(a) * r };
		const float size = 1.0f + 0.03f * std::sin(a * 12.0f) * std::sin(b * 12.0f) * r;
		mesh.vertices.push_back({ { n[0] * size, n[1] * size, n[2] * size }, n });
	}
	for(int y = 0; y < rows; ++y) for(int x = 0; x < columns; ++x){
		const std::uint32_t a = y * (columns + 1) + x, b = a + 1, c = a + columns + 1, d = c + 1;
		for(const std::uint32_t i : { a, c, b, b, c, d }) mesh.indices.push_back(i);
	}
	return mesh;
}

Mesh ReadObj(const char* path){
	Mesh mesh;
	std::FILE* file = nullptr;
	if(fopen_s(&file, path, "rb") != 0 || !file) return mesh;
	char line[512];
	while(std::fgets(line, sizeof(line), file)){
		if(line[0] == 'v' && line[1] == ' '){
			Vertex v;
			sscanf_s(line + 2, "%f %f %f", &v.position[0], &v.position[1], &v.position[2]);
			mesh.vertices.push_back(v);
		} else if(line[0] == 'f'){
			std::vector<std::uint32_t> face;
			for(char *next = nullptr, *at = strtok_s(line + 1, " \r\n", &next); at; at = strtok_s(nullptr, " \r\n", &next)){
				const long value = std::atol(at);
				face.push_back(static_cast<std::uint32_t>(value < 0 ? static_cast<long>(mesh.vertices.size()) + value : value - 1));
			}
			for(std::size_t i = 2; i < face.size(); ++i) mesh.indices.insert(mesh.indices.end(), { face[0], face[i - 1], face[i] });
		}
	}
	std::fclose(file);
	// 法線は面から作る。
	for(std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3){
		const auto &a = mesh.vertices[mesh.indices[i]].position, &b = mesh.vertices[mesh.indices[i + 1]].position, &c = mesh.vertices[mesh.indices[i + 2]].position;
		const float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
		const float n[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
		for(int k = 0; k < 3; ++k) for(int j = 0; j < 3; ++j) mesh.vertices[mesh.indices[i + k]].normal[j] += n[j];
	}
	for(Vertex& v : mesh.vertices){
		const float length = std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]);
		if(length > 0.0f) for(float& n : v.normal) n /= length;
	}
	return mesh;
}

// 平らな板。wave は法線だけの波 (形は平らなまま)。
Mesh Plate(int side, float wave){
	Mesh mesh;
	for(int y = 0; y <= side; ++y) for(int x = 0; x <= side; ++x){
		const float u = float(x) / side, v = float(y) / side, s = wave * std::sin(u * 80.0f) * std::sin(v * 80.0f);
		const float length = std::sqrt(1.0f + s * s);
		mesh.vertices.push_back({ { u, 0.0f, v }, { s / length, 1.0f / length, 0.0f } });
	}
	for(int y = 0; y < side; ++y) for(int x = 0; x < side; ++x){
		const std::uint32_t a = y * (side + 1) + x, b = a + 1, c = a + side + 1, d = c + 1;
		for(const std::uint32_t i : { a, c, b, b, c, d }) mesh.indices.push_back(i);
	}
	return mesh;
}

// 位置で見て、すべての辺を 2 枚の三角形が使う (塊の細かさの境目にも穴が無い)。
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

std::vector<std::uint32_t> Draw(const Hierarchy& h, const std::array<float, 3>& camera, float perDistance, std::size_t* tested = nullptr, std::uint32_t* levels = nullptr){
	std::vector<std::uint32_t> out;
	std::uint32_t seen = 0;
	for(const Page& page : h.pages){
		const float distance = detail::Distance(page.lod.center, camera);
		const bool skip = page.maxParentError <= (std::max)(distance - page.lod.radius, 0.0f) * perDistance || page.minError > (distance + page.lod.radius) * perDistance;
		if(!skip && tested) *tested += page.clusterCount;
		for(std::uint32_t i = 0; i < page.clusterCount; ++i){
			const Cluster& c = h.clusters[page.firstCluster + i];
			if(!Selected(c, camera, perDistance)) continue;
			assert(!skip);                                       // まとめて捨てた中に、描くべき物が無い
			seen |= 1u << c.level;
			out.insert(out.end(), h.indices.begin() + c.firstTriangle * 3, h.indices.begin() + (c.firstTriangle + c.triangleCount) * 3);
		}
	}
	if(levels) *levels = seen;
	return out;
}

} // namespace

int main(int argc, char** argv){
	const bool given = argc > 1;
	const Mesh mesh = given ? ReadObj(argv[1]) : Bumpy(160, 96);
	assert(!mesh.indices.empty());
	const auto start = std::chrono::steady_clock::now();
	const Hierarchy h = Build(mesh.vertices, mesh.indices);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	std::printf("%zu triangles -> %zu clusters, %zu pages, %u levels, %.2fx indices, %.0f ms\n",
		mesh.indices.size() / 3, h.clusters.size(), h.pages.size(), h.levels, double(h.indices.size()) / mesh.indices.size(), ms);
	std::map<std::uint32_t, std::array<std::size_t, 2>> perLevel;
	for(const Cluster& c : h.clusters){ ++perLevel[c.level][0]; perLevel[c.level][1] += c.triangleCount; }
	for(const auto& [level, n] : perLevel) std::printf("  level %u: %zu clusters, %zu triangles\n", level, n[0], n[1]);

	std::size_t top = 0;
	detail::Box box;
	for(const Cluster& c : h.clusters){
		assert(c.triangleCount > 0 && c.triangleCount <= kClusterTriangles && c.error < c.parentError);
		if(c.parentError < kNoParent) assert(detail::Distance(c.lod.center, c.parent.center) + c.lod.radius <= c.parent.radius * 1.0001f);
		else top += c.triangleCount;
		box.Add(c.center);
	}
	std::printf("coarsest: %zu triangles\n", top);
	if(!given) assert(top <= 1024 && h.indices.size() < mesh.indices.size() * 5 / 2);

	const auto e = box.Extents(), m = box.Center();
	const float size = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
	std::size_t before = h.leafTriangles + 1;
	bool mixed = false;
	for(const float far : { 1.02f, 1.5f, 3.0f, 10.0f, 40.0f, 400.0f }){
		std::size_t tested = 0;
		std::uint32_t levels = 0;
		const auto drawn = Draw(h, { m[0] + size * far * 0.6f, m[1] + size * far * 0.5f, m[2] + size * far * 0.62f }, 0.5f / 1080.0f, &tested, &levels);
		std::printf("distance %.2f: %zu triangles, tested %zu of %zu, levels %x\n", far, drawn.size() / 3, tested, h.clusters.size(), levels);
		mixed |= (levels & (levels - 1)) != 0;
		if(!given){
			assert(Closed(mesh, drawn));
			assert(drawn.size() / 3 <= before);
			before = drawn.size() / 3;
		}
	}
	if(!given) assert(mixed && before <= 2048);

	for(const float ratio : { 0.5f, 0.2f, 0.08f }){
		const auto flat = Flatten(h, static_cast<std::size_t>(h.leafTriangles * ratio));
		std::printf("flat %.2f: %zu triangles, error %g of the size\n", ratio, flat.indices.size() / 3, flat.error / size);
		if(!given) assert(Closed(mesh, flat.indices) && flat.indices.size() / 3 <= h.leafTriangles * ratio);
	}

	// 何度作っても同じ。空と、つぶれた三角形だけでも落ちない。
	if(!given){
		assert(Build(mesh.vertices, mesh.indices).indices == h.indices);
		assert(Build({}, {}).Empty());
		// 形が平らでも、法線の模様 (うろこなど) がある所は細かいまま残る。
		std::size_t drawn[2]{};
		for(const int waved : { 0, 1 }){
			const Mesh plate = Plate(96, waved ? 0.4f : 0.0f);
			drawn[waved] = Draw(Build(plate.vertices, plate.indices), { 0.5f, 2.0f, 0.5f }, 0.5f / 1080.0f).size() / 3;
		}
		std::printf("plate: %zu triangles, with waving normals %zu\n", drawn[0], drawn[1]);
		assert(drawn[1] > drawn[0] * 4);
		const std::vector<std::uint32_t> broken = { 0, 0, 1, 5, 5, 5, 99999999, 1, 2 };
		assert(Build(mesh.vertices, broken).Empty());
	}
	std::puts("MeshClustersSmokeTest passed");
	return 0;
}
