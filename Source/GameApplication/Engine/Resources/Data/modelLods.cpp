#include "modelLods.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "modelData.h"
#include "Diagnostics/StartupTimeline.h"
#include "Project/ProjectPaths.h"
#include "Scene/System/Render/Lod/MeshSimplifier.h"

namespace {

namespace fs = std::filesystem;

// 減らし方か、ファイルの形を変えたら進める。
constexpr std::uint64_t kVersion = 1;
constexpr float kRatios[MeshLodLevels] = { 0.5f, 0.2f, 0.08f };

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

void Attach(ModelMeshGeometryCpuData& mesh, const std::vector<mesh_simplifier::Level>& levels){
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

using ModelLevels = std::vector<std::vector<mesh_simplifier::Level>>;

template<typename T> bool Read(std::ifstream& file, T* out, std::size_t count){
	return static_cast<bool>(file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(sizeof(T) * count)));
}
template<typename T> void Write(std::ofstream& file, const T* data, std::size_t count){
	file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(sizeof(T) * count));
}

// ファイル = Mesh ごとに [段の数] { [ずれ][Index の数][Index] }。最後に鍵 (書き途中の物を見分ける)。
bool Load(const fs::path& path, std::uint64_t key, const std::vector<ModelMeshGeometryCpuData>& meshes, ModelLevels& out){
	std::ifstream file(path, std::ios::binary);
	if(!file) return false;
	out.assign(meshes.size(), {});
	for(std::size_t m = 0; m < meshes.size(); ++m){
		if(!Eligible(meshes[m])) continue;
		std::uint32_t count = 0;
		if(!Read(file, &count, 1) || count > MeshLodLevels) return false;
		out[m].resize(count);
		for(mesh_simplifier::Level& level : out[m]){
			std::uint32_t indices = 0;
			if(!Read(file, &level.error, 1) || !Read(file, &indices, 1) || indices > meshes[m].indices.size()) return false;
			level.indices.resize(indices);
			if(!Read(file, level.indices.data(), indices)) return false;
			for(const std::uint32_t index : level.indices) if(index >= meshes[m].vertices.size()) return false;
		}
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
			const std::uint32_t count = static_cast<std::uint32_t>(levels[m].size());
			Write(file, &count, 1);
			for(const mesh_simplifier::Level& level : levels[m]){
				const std::uint32_t indices = static_cast<std::uint32_t>(level.indices.size());
				Write(file, &level.error, 1);
				Write(file, &indices, 1);
				Write(file, level.indices.data(), indices);
			}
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
		hash.Mix(mesh.vertices.size());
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
			levels[m] = mesh_simplifier::Simplify(vertices, meshes[m].indices, kRatios);
		}
		Save(path, hash.value, meshes, levels);
		diagnostics::startup::AddValue("importCache.meshLod.cooked", 1.0);
	}
	for(std::size_t m = 0; m < meshes.size(); ++m) Attach(meshes[m], levels[m]);
}
