#include "modelLods.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "modelData.h"
#include "Diagnostics/StartupTimeline.h"
#include "Project/ProjectPaths.h"
#include "Scene/System/Render/Lod/MeshClusterGeometry.h"
#include "Scene/System/Render/Lod/MeshSimplifier.h"

namespace {

namespace fs = std::filesystem;

// 減らし方か、ファイルの形を変えたら進める。
constexpr std::uint64_t kVersion = 9;
constexpr float kRatios[MeshLodLevels] = { 0.5f, 0.2f, 0.08f };
// 塊でも描ける Mesh の段は、塊を使えない所 (動く物、跳ね返り光) だけで使う。遠くや粗い所で軽くなるよう、広く取る。
constexpr float kClusteredRatios[MeshLodLevels] = { 0.25f, 0.05f, 0.005f };

struct Hasher {
	std::uint64_t value = 0xCBF29CE484222325ull ^ kVersion;
	void Add(const void* data, std::size_t bytes){
		const auto* p = static_cast<const unsigned char*>(data);
		std::uint64_t word = 0;
		for(; bytes >= 8; bytes -= 8, p += 8){ std::memcpy(&word, p, 8); Mix(word); }
		word = bytes;
		std::memcpy(&word, p, bytes);
		Mix(word);
	}
	void Mix(std::uint64_t word){
		value = (value ^ word) * 0x9E3779B97F4A7C15ull;
		value ^= value >> 32;
	}
};

bool Eligible(const ModelMeshGeometryCpuData& mesh){
	return mesh.IsValid() && mesh.indices.size() / 3 >= MeshLodMinTriangles;
}

bool Clustered(const ModelMeshGeometryCpuData& mesh){
	return mesh.IsValid() && !mesh.skinned && mesh.indices.size() / 3 >= MeshClusterMinTriangles;
}

// 1 つの Mesh の、減らした形。
struct MeshShapes {
	std::vector<mesh_simplifier::Level> levels;
	mesh_clusters::Hierarchy clusters;
};

void Attach(ModelMeshGeometryCpuData& mesh, MeshShapes&& shapes){
	if(!shapes.clusters.Empty()){
		auto geometry = std::make_shared<MeshClusterGeometry>();
		geometry->hierarchy = std::move(shapes.clusters);
		geometry->vertices.reserve(mesh.vertices.size());
		for(const VERTEX_3D& v : mesh.vertices){
			geometry->vertices.push_back({ { v.Position.x, v.Position.y, v.Position.z }, PackDirection(v.Normal.x, v.Normal.y, v.Normal.z),
				PackDirection(v.Tangent.x, v.Tangent.y, v.Tangent.z), PackColor(v.Diffuse.x, v.Diffuse.y, v.Diffuse.z, v.Diffuse.w), { v.TexCoord.x, v.TexCoord.y } });
		}
		mesh.lods.clusters = std::move(geometry);
	}
	const std::vector<mesh_simplifier::Level>& levels = shapes.levels;
	if(levels.empty()) return;
	mesh.bufferIndices = mesh.indices;
	for(const mesh_simplifier::Level& level : levels){
		if(mesh.lods.count >= MeshLodLevels) break;
		mesh.lods.levels[mesh.lods.count++] = { static_cast<std::uint32_t>(mesh.bufferIndices.size()), static_cast<std::uint32_t>(level.indices.size()), level.error };
		mesh.bufferIndices.insert(mesh.bufferIndices.end(), level.indices.begin(), level.indices.end());
	}
	DirectX::XMFLOAT3 low = mesh.vertices.front().Position, high = low;
	for(const VERTEX_3D& vertex : mesh.vertices){
		const DirectX::XMFLOAT3& p = vertex.Position;
		low = { (std::min)(low.x, p.x), (std::min)(low.y, p.y), (std::min)(low.z, p.z) };
		high = { (std::max)(high.x, p.x), (std::max)(high.y, p.y), (std::max)(high.z, p.z) };
	}
	mesh.lods.center = { (low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f, (low.z + high.z) * 0.5f };
	const float x = high.x - low.x, y = high.y - low.y, z = high.z - low.z;
	mesh.lods.radius = std::sqrt(x * x + y * y + z * z) * 0.5f;
}

using ModelLevels = std::vector<MeshShapes>;

template<typename T> bool Read(std::ifstream& file, T* out, std::size_t count){
	return static_cast<bool>(file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(sizeof(T) * count)));
}
template<typename T> void Write(std::ofstream& file, const T* data, std::size_t count){
	file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(sizeof(T) * count));
}

// 長さが先に付いた配列。limit を超える長さは壊れたファイル。
template<typename T> bool ReadArray(std::ifstream& file, std::vector<T>& out, std::size_t limit){
	std::uint32_t count = 0;
	if(!Read(file, &count, 1) || count > limit) return false;
	out.resize(count);
	return count == 0 || Read(file, out.data(), count);
}
template<typename T> void WriteArray(std::ofstream& file, const std::vector<T>& data){
	const std::uint32_t count = static_cast<std::uint32_t>(data.size());
	Write(file, &count, 1);
	Write(file, data.data(), count);
}

bool Valid(const mesh_clusters::Hierarchy& h, std::size_t vertices){
	for(const std::uint32_t index : h.indices) if(index >= vertices) return false;
	for(const mesh_clusters::Cluster& c : h.clusters){
		if(c.triangleCount > mesh_clusters::kClusterTriangles || (std::uint64_t{ c.firstTriangle } + c.triangleCount) * 3 > h.indices.size()) return false;
	}
	for(const mesh_clusters::Page& p : h.pages){
		if(p.clusterCount > mesh_clusters::kPageClusters || std::uint64_t{ p.firstCluster } + p.clusterCount > h.clusters.size()) return false;
	}
	return true;
}

// ファイル = Mesh ごとに [段の数] { [ずれ][Index の数][Index] }、細かい Mesh は続けて塊の階層。最後に鍵 (書き途中の物を見分ける)。
bool Load(const fs::path& path, std::uint64_t key, const std::vector<ModelMeshGeometryCpuData>& meshes, ModelLevels& out){
	std::ifstream file(path, std::ios::binary);
	if(!file) return false;
	out.assign(meshes.size(), {});
	for(std::size_t m = 0; m < meshes.size(); ++m){
		if(!Eligible(meshes[m])) continue;
		std::uint32_t count = 0;
		if(!Read(file, &count, 1) || count > MeshLodLevels) return false;
		out[m].levels.resize(count);
		for(mesh_simplifier::Level& level : out[m].levels){
			std::uint32_t indices = 0;
			if(!Read(file, &level.error, 1) || !Read(file, &indices, 1) || indices > meshes[m].indices.size()) return false;
			level.indices.resize(indices);
			if(!Read(file, level.indices.data(), indices)) return false;
			for(const std::uint32_t index : level.indices) if(index >= meshes[m].vertices.size()) return false;
		}
		if(!Clustered(meshes[m])) continue;
		mesh_clusters::Hierarchy& h = out[m].clusters;
		const std::size_t limit = meshes[m].indices.size() * 4 + 1024;
		if(!Read(file, &h.leafTriangles, 1) || !Read(file, &h.levels, 1) || !ReadArray(file, h.clusters, limit) || !ReadArray(file, h.pages, limit) || !ReadArray(file, h.indices, limit)) return false;
		if(!Valid(h, meshes[m].vertices.size())) return false;
	}
	std::uint64_t end = 0;
	return Read(file, &end, 1) && end == key;
}

void Save(const fs::path& path, std::uint64_t key, const std::vector<ModelMeshGeometryCpuData>& meshes, const ModelLevels& levels){
	std::error_code ec;
	fs::create_directories(path.parent_path(), ec);
	fs::path temporary = path;
	temporary += ".tmp" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId());
	{
		std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
		if(!file) return;
		for(std::size_t m = 0; m < meshes.size(); ++m){
			if(!Eligible(meshes[m])) continue;
			const std::uint32_t count = static_cast<std::uint32_t>(levels[m].levels.size());
			Write(file, &count, 1);
			for(const mesh_simplifier::Level& level : levels[m].levels){
				const std::uint32_t indices = static_cast<std::uint32_t>(level.indices.size());
				Write(file, &level.error, 1);
				Write(file, &indices, 1);
				Write(file, level.indices.data(), indices);
			}
			if(!Clustered(meshes[m])) continue;
			const mesh_clusters::Hierarchy& h = levels[m].clusters;
			Write(file, &h.leafTriangles, 1);
			Write(file, &h.levels, 1);
			WriteArray(file, h.clusters);
			WriteArray(file, h.pages);
			WriteArray(file, h.indices);
		}
		Write(file, &key, 1);
		if(!file){
			file.close();
			fs::remove(temporary, ec);
			return;
		}
	}
	fs::rename(temporary, path, ec);
	if(ec) fs::remove(temporary, ec);
}

} // namespace

void BuildModelLods(std::vector<ModelMeshGeometryCpuData>& meshes){
	Hasher hash;
	bool any = false;
	for(const ModelMeshGeometryCpuData& mesh : meshes){
		if(!Eligible(mesh)) continue;
		any = true;
		hash.Mix(mesh.vertices.size() * 2 + (Clustered(mesh) ? 1 : 0));
		for(const VERTEX_3D& vertex : mesh.vertices){
			hash.Add(&vertex.Position, sizeof(vertex.Position));
			hash.Add(&vertex.Normal, sizeof(vertex.Normal));
		}
		hash.Add(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
	}
	if(!any) return;

	char name[24];
	std::snprintf(name, sizeof(name), "%016llx.lod", static_cast<unsigned long long>(hash.value));
	std::error_code ec;
	const fs::path root = project::ProjectRoot().empty() ? fs::current_path(ec) : project::ProjectRoot();
	const fs::path path = root / "Library" / "ImportCache" / "MeshLods" / name;
	ModelLevels levels;
	if(!Load(path, hash.value, meshes, levels)){
		levels.assign(meshes.size(), {});
		std::vector<mesh_simplifier::Vertex> vertices;
		for(std::size_t m = 0; m < meshes.size(); ++m){
			if(!Eligible(meshes[m])) continue;
			vertices.resize(meshes[m].vertices.size());
			for(std::size_t v = 0; v < vertices.size(); ++v){
				const VERTEX_3D& from = meshes[m].vertices[v];
				vertices[v] = { { from.Position.x, from.Position.y, from.Position.z }, { from.Normal.x, from.Normal.y, from.Normal.z } };
			}
			if(!Clustered(meshes[m])){
				levels[m].levels = mesh_simplifier::Simplify(vertices, meshes[m].indices, kRatios);
				continue;
			}
			// 細かい Mesh は、塊の階層を同じずれで切った形を段にする (全体を一度に減らすよりずっと速い)。
			levels[m].clusters = mesh_clusters::Build(vertices, meshes[m].indices);
			for(const float ratio : kClusteredRatios){
				mesh_simplifier::Level level = mesh_clusters::Flatten(levels[m].clusters, static_cast<std::size_t>(levels[m].clusters.leafTriangles * ratio));
				if(!level.indices.empty() && level.error > 0.0f && level.indices.size() <= meshes[m].indices.size()) levels[m].levels.push_back(std::move(level));
			}
		}
		Save(path, hash.value, meshes, levels);
		diagnostics::startup::AddValue("importCache.meshLod.cooked", 1.0);
	}
	for(std::size_t m = 0; m < meshes.size(); ++m) Attach(meshes[m], std::move(levels[m]));
}
