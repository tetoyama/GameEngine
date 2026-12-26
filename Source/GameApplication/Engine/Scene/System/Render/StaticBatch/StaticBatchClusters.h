// =======================================================================
//
// StaticBatchClusters.h
//
// 塊に分けた Mesh (Lod/MeshClusters.h) を、GPU で選んで描く。StaticBatchGpuCullingResources が持つ。
//
//   Synchronize : Group の Mesh を GPU へ置く (塊の表は全 Mesh で 1 つ、頂点と Index は Mesh ごと)
//   Cull        : StaticBatchClusterCullCS.hlsl の各段を順に流す
//   Draw        : Group 1 つを DrawInstancedIndirect 1 回で描く (塊 = 1 Instance)
//
// 考え方は Docs/Architecture/Rendering.md「塊に分けた Mesh」。
//
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "System/Render/Lod/MeshLod.h"

struct MeshClusterGeometry;

struct StaticBatchClusterCullDesc {
	bool occlusion = false;                                      // hzb で隠れている物を外す
	bool secondPhase = false;
	std::uint32_t region = 0;                                    // 描画の引数の置き場所 (0 / 1)
	std::uint32_t instanceCount = 0;
	ID3D11Buffer* viewConstants = nullptr;                       // StaticBatchCullConstants
	ID3D11ShaderResourceView* cullData = nullptr;
	ID3D11ShaderResourceView* sourceInstances = nullptr;
	ID3D11ShaderResourceView* hzb = nullptr;
};

struct StaticBatchClusterCounters {
	std::uint32_t pages = 0, clusters = 0, triangles = 0, hiddenClusters = 0;
	bool overflowed = false;
};

class StaticBatchClusterResources {
public:
	// groups: Group ごとの Mesh と Instance の数。塊に分けた Mesh が 1 つも無ければ false。
	struct GroupInput {
		std::shared_ptr<const MeshClusterGeometry> keep;
		std::uint32_t instanceCount = 0;
	};
	bool Synchronize(ID3D11Device* device, std::span<const GroupInput> groups);

	bool Active() const noexcept { return m_active; }
	bool HasGroup(std::size_t group) const noexcept { return m_active && group < m_groupMeshes.size() && m_groupMeshes[group] >= 0; }

	void Cull(ID3D11DeviceContext* context, const StaticBatchClusterCullDesc& desc);
	// Pixel Shader や他の状態は、StaticBatch の Pipeline を結んだ後のまま使う。頂点側の状態は戻す。
	void Draw(ID3D11DeviceContext* context, std::size_t group, std::uint32_t region, ID3D11ShaderResourceView* sourceInstances);

	// 数 Frame 遅れて届く (--static-batch-stats と編集画面の表示用)。
	void ReadCounters(ID3D11DeviceContext* context);
	const StaticBatchClusterCounters& Counters() const noexcept { return m_counters; }

	void Release() noexcept { *this = {}; }

private:
	template<typename T> using Com = Microsoft::WRL::ComPtr<T>;
	struct Mesh {
		std::shared_ptr<const MeshClusterGeometry> source;
		Com<ID3D11Buffer> vertices, indices;
		Com<ID3D11ShaderResourceView> verticesView, indicesView;
		std::uint32_t firstPage = 0;
	};
	struct Target {
		Com<ID3D11Buffer> buffer;
		Com<ID3D11UnorderedAccessView> view;
	};
	bool EnsureShaders(ID3D11Device* device);
	bool BuildTables(ID3D11Device* device, std::span<const GroupInput> groups);
	void Run(ID3D11DeviceContext* context, std::uint32_t stage, const StaticBatchClusterCullDesc& desc, std::uint32_t groupsX, std::uint32_t groupsY, int indirectOffset = -1);

	Com<ID3D11ComputeShader> m_cullShader;
	Com<ID3D11VertexShader> m_vertexShader;
	Com<ID3D11InputLayout> m_layout;
	Com<ID3D11Buffer> m_constants, m_groups, m_pages, m_clusters;
	Com<ID3D11ShaderResourceView> m_groupsView, m_pagesView, m_clustersView;
	Target m_pageList, m_clusterList, m_state, m_dispatchArgs, m_drawArgs, m_output;
	std::vector<Mesh> m_meshes;
	std::vector<int> m_groupMeshes;
	std::vector<std::uint32_t> m_groupInstances;
	std::uint32_t m_pageCapacity = 0, m_clusterCapacity = 0, m_groupCapacity = 0;
	bool m_active = false, m_failed = false;

	std::array<Com<ID3D11Buffer>, 3> m_readback;
	std::array<bool, 3> m_readbackPending{};
	std::size_t m_readbackNext = 0;
	StaticBatchClusterCounters m_counters;
};
