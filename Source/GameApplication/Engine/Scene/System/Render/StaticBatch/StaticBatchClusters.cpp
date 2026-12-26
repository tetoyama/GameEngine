// =======================================================================
//
// StaticBatchClusters.cpp
//
// =======================================================================
#include "StaticBatchClusters.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>

#include "Project/ProjectAssetPaths.h"
#include "System/Render/Lod/MeshClusterGeometry.h"

namespace {

enum Stage : std::uint32_t { Instances, Prepare, Pages, Clusters, Offsets, Scatter };

struct Constants {
	std::uint32_t stage, occlusion, secondPhase, groupCount;
	std::uint32_t pageCapacity, clusterCapacity, drawRegion, groupCapacity;
};
static_assert(sizeof(Constants) == 32);

constexpr std::uint32_t kStateHeader = 32;
constexpr std::uint32_t kMaxPages = 1u << 21, kMaxClusters = 1u << 20;    // 1 View で 1.3 億三角形まで
constexpr UINT kFirstVertexSlot = 100;

std::vector<char> ReadShader(const char* path){
	std::ifstream file(project::ResolveAssetFsPath(path), std::ios::binary);
	return { std::istreambuf_iterator<char>(file), {} };
}

bool CreateRawView(ID3D11Device* device, const void* data, std::size_t bytes, Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = static_cast<UINT>(bytes);
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
	const D3D11_SUBRESOURCE_DATA initial{ data };
	if(bytes == 0 || bytes > 0x7fffffffu || FAILED(device->CreateBuffer(&desc, &initial, buffer.ReleaseAndGetAddressOf()))) return false;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
	viewDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
	viewDesc.BufferEx.NumElements = desc.ByteWidth / 4;
	viewDesc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
	return SUCCEEDED(device->CreateShaderResourceView(buffer.Get(), &viewDesc, view.ReleaseAndGetAddressOf()));
}

template<typename T>
bool CreateTable(ID3D11Device* device, const std::vector<T>& data, Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = static_cast<UINT>(data.size() * sizeof(T));
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	desc.StructureByteStride = sizeof(T);
	const D3D11_SUBRESOURCE_DATA initial{ data.data() };
	return !data.empty() && SUCCEEDED(device->CreateBuffer(&desc, &initial, buffer.ReleaseAndGetAddressOf()))
		&& SUCCEEDED(device->CreateShaderResourceView(buffer.Get(), nullptr, view.ReleaseAndGetAddressOf()));
}

bool CreateTarget(ID3D11Device* device, std::size_t bytes, UINT bind, UINT misc, Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& view){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = static_cast<UINT>(bytes);
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | bind;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | misc;
	if(FAILED(device->CreateBuffer(&desc, nullptr, buffer.ReleaseAndGetAddressOf()))) return false;
	D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc{};
	viewDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	viewDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	viewDesc.Buffer.NumElements = desc.ByteWidth / 4;
	viewDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	return SUCCEEDED(device->CreateUnorderedAccessView(buffer.Get(), &viewDesc, view.ReleaseAndGetAddressOf()));
}

} // namespace

bool StaticBatchClusterResources::EnsureShaders(ID3D11Device* device){
	if(m_cullShader && m_vertexShader && m_layout && m_constants) return true;
	if(m_failed) return false;
	m_failed = true;
	const std::vector<char> cull = ReadShader("Asset\\Shader\\StaticBatchClusterCullCS.cso"), vertex = ReadShader("Asset\\Shader\\StaticBatchClusterVS.cso");
	const D3D11_INPUT_ELEMENT_DESC element = { "MESHCLUSTER", 0, DXGI_FORMAT_R32G32_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 };
	D3D11_BUFFER_DESC constants{};
	constants.ByteWidth = sizeof(Constants);
	constants.Usage = D3D11_USAGE_DYNAMIC;
	constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	if(cull.empty() || vertex.empty()
		|| FAILED(device->CreateComputeShader(cull.data(), cull.size(), nullptr, &m_cullShader))
		|| FAILED(device->CreateVertexShader(vertex.data(), vertex.size(), nullptr, &m_vertexShader))
		|| FAILED(device->CreateInputLayout(&element, 1, vertex.data(), vertex.size(), &m_layout))
		|| FAILED(device->CreateBuffer(&constants, nullptr, &m_constants))){
		OutputDebugStringA("StaticBatchClusters: shaders could not be loaded; meshes are drawn without clusters.\n");
		return false;
	}
	m_failed = false;
	return true;
}

bool StaticBatchClusterResources::BuildTables(ID3D11Device* device, std::span<const GroupInput> groups){
	std::vector<Mesh> meshes;
	std::vector<int> groupMeshes(groups.size(), -1);
	std::vector<std::uint32_t> groupInstances(groups.size(), 0);
	std::vector<mesh_clusters::Page> pages;
	std::vector<mesh_clusters::Cluster> clusters;
	std::vector<std::array<std::uint32_t, 4>> table((std::max)(groups.size(), std::size_t{ 1 }));
	std::uint64_t allPages = 0, allClusters = 0;
	for(std::size_t g = 0; g < groups.size(); ++g){
		const GroupInput& group = groups[g];
		if(!group.keep || group.keep->hierarchy.Empty() || group.instanceCount == 0) continue;
		const mesh_clusters::Hierarchy& h = group.keep->hierarchy;
		auto mesh = std::find_if(meshes.begin(), meshes.end(), [&](const Mesh& m){ return m.source == group.keep; });
		if(mesh == meshes.end()){
			// 前から有る Mesh は、GPU に置いた物をそのまま使う。
			const auto known = std::find_if(m_meshes.begin(), m_meshes.end(), [&](const Mesh& m){ return m.source == group.keep; });
			Mesh made;
			if(known != m_meshes.end()) made = *known;
			else{
				made.source = group.keep;
				if(!CreateRawView(device, group.keep->vertices.data(), group.keep->vertices.size() * sizeof(MeshClusterVertex), made.vertices, made.verticesView)
					|| !CreateRawView(device, h.indices.data(), h.indices.size() * sizeof(std::uint32_t), made.indices, made.indicesView)) continue;
			}
			made.firstPage = static_cast<std::uint32_t>(pages.size());
			for(mesh_clusters::Page page : h.pages){
				page.firstCluster += static_cast<std::uint32_t>(clusters.size());
				pages.push_back(page);
			}
			clusters.insert(clusters.end(), h.clusters.begin(), h.clusters.end());
			meshes.push_back(std::move(made));
			mesh = meshes.end() - 1;
		}
		groupMeshes[g] = static_cast<int>(mesh - meshes.begin());
		groupInstances[g] = group.instanceCount;
		table[g] = { mesh->firstPage, static_cast<std::uint32_t>(h.pages.size()), 0, 0 };
		allPages += h.pages.size() * std::uint64_t{ group.instanceCount };
		allClusters += (h.leafTriangles / mesh_clusters::kClusterTriangles + 64) * std::uint64_t{ group.instanceCount } * 2;
	}
	m_meshes = std::move(meshes);
	m_groupMeshes = std::move(groupMeshes);
	m_groupInstances = std::move(groupInstances);
	if(m_meshes.empty()) return false;

	const auto capacity = [](std::uint64_t wanted, std::uint32_t now, std::uint32_t limit){
		std::uint32_t size = (std::max)(now, 1024u);
		while(size < wanted && size < limit) size *= 2;
		return size;
	};
	const std::uint32_t pageCapacity = capacity(allPages, m_pageCapacity, kMaxPages), clusterCapacity = capacity(allClusters, m_clusterCapacity, kMaxClusters);
	const std::uint32_t groupCapacity = capacity(groups.size(), m_groupCapacity, 1u << 20);
	if(!CreateTable(device, table, m_groups, m_groupsView) || !CreateTable(device, pages, m_pages, m_pagesView) || !CreateTable(device, clusters, m_clusters, m_clustersView)) return false;
	if(pageCapacity != m_pageCapacity && !CreateTarget(device, pageCapacity * 16ull, 0, 0, m_pageList.buffer, m_pageList.view)) return false;
	if(clusterCapacity != m_clusterCapacity && (!CreateTarget(device, clusterCapacity * 16ull, 0, 0, m_clusterList.buffer, m_clusterList.view)
		|| !CreateTarget(device, clusterCapacity * 16ull, D3D11_BIND_VERTEX_BUFFER, 0, m_output.buffer, m_output.view))) return false;
	if(groupCapacity != m_groupCapacity && (!CreateTarget(device, kStateHeader + groupCapacity * 8ull, 0, 0, m_state.buffer, m_state.view)
		|| !CreateTarget(device, groupCapacity * 32ull, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, m_drawArgs.buffer, m_drawArgs.view))) return false;
	if(!m_dispatchArgs.buffer && !CreateTarget(device, 64, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, m_dispatchArgs.buffer, m_dispatchArgs.view)) return false;
	m_pageCapacity = pageCapacity;
	m_clusterCapacity = clusterCapacity;
	m_groupCapacity = groupCapacity;
	return true;
}

bool StaticBatchClusterResources::Synchronize(ID3D11Device* device, std::span<const GroupInput> groups){
	m_active = false;
	const bool any = std::any_of(groups.begin(), groups.end(), [](const GroupInput& g){ return g.keep != nullptr; });
	if(!any){
		m_meshes.clear();
		m_groupMeshes.clear();
		return false;
	}
	if(!EnsureShaders(device)) return false;
	if(!BuildTables(device, groups)){
		m_meshes.clear();
		m_groupMeshes.clear();
		m_pageCapacity = m_clusterCapacity = m_groupCapacity = 0;
		return false;
	}
	m_active = true;
	return true;
}

void StaticBatchClusterResources::Run(ID3D11DeviceContext* context, std::uint32_t stage, const StaticBatchClusterCullDesc& desc, std::uint32_t groupsX, std::uint32_t groupsY, int indirectOffset){
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context->Map(m_constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
	const Constants constants = { stage, desc.occlusion ? 1u : 0u, desc.secondPhase ? 1u : 0u, static_cast<std::uint32_t>(m_groupMeshes.size()),
		m_pageCapacity, m_clusterCapacity, desc.region, m_groupCapacity };
	std::memcpy(mapped.pData, &constants, sizeof(constants));
	context->Unmap(m_constants.Get(), 0);

	// 引数の Buffer は、書き込み用に結んだままでは読めない。
	ID3D11UnorderedAccessView* targets[6] = { m_pageList.view.Get(), m_clusterList.view.Get(), m_state.view.Get(),
		indirectOffset >= 0 ? nullptr : m_dispatchArgs.view.Get(), m_drawArgs.view.Get(), m_output.view.Get() };
	context->CSSetUnorderedAccessViews(0, 6, targets, nullptr);
	if(indirectOffset >= 0) context->DispatchIndirect(m_dispatchArgs.buffer.Get(), static_cast<UINT>(indirectOffset));
	else context->Dispatch(groupsX, groupsY, 1);
}

void StaticBatchClusterResources::Cull(ID3D11DeviceContext* context, const StaticBatchClusterCullDesc& desc){
	if(!m_active || desc.instanceCount == 0) return;
	ID3D11Buffer* none = nullptr;
	const UINT zero = 0;
	context->IASetVertexBuffers(1, 1, &none, &zero, &zero);

	ID3D11Buffer* constants[2] = { desc.viewConstants, m_constants.Get() };
	ID3D11ShaderResourceView* inputs[6] = { desc.cullData, desc.sourceInstances, desc.hzb, m_groupsView.Get(), m_pagesView.Get(), m_clustersView.Get() };
	context->CSSetShader(m_cullShader.Get(), nullptr, 0);
	context->CSSetConstantBuffers(0, 2, constants);
	context->CSSetShaderResources(0, 6, inputs);
	if(!desc.secondPhase){
		const UINT clear[4] = {};
		context->ClearUnorderedAccessViewUint(m_state.view.Get(), clear);
		Run(context, Instances, desc, (std::min)(desc.instanceCount, 1024u), (desc.instanceCount + 1023) / 1024);
	}
	Run(context, Prepare, desc, 1, 1);
	Run(context, Pages, desc, 0, 0, 0);
	if(desc.secondPhase) Run(context, Clusters, desc, 0, 0, 12);
	Run(context, Offsets, desc, 1, 1);
	Run(context, Scatter, desc, 0, 0, 24);

	ID3D11ShaderResourceView* noInputs[6] = {};
	ID3D11UnorderedAccessView* noTargets[6] = {};
	context->CSSetShaderResources(0, 6, noInputs);
	context->CSSetUnorderedAccessViews(0, 6, noTargets, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
}

void StaticBatchClusterResources::Draw(ID3D11DeviceContext* context, std::size_t group, std::uint32_t region, ID3D11ShaderResourceView* sourceInstances){
	if(!HasGroup(group)) return;
	const Mesh& mesh = m_meshes[m_groupMeshes[group]];
	Com<ID3D11VertexShader> shader;
	Com<ID3D11InputLayout> layout;
	D3D11_PRIMITIVE_TOPOLOGY topology{};
	context->VSGetShader(&shader, nullptr, nullptr);
	context->IAGetInputLayout(&layout);
	context->IAGetPrimitiveTopology(&topology);

	ID3D11Buffer* stream = m_output.buffer.Get();
	const UINT stride = 8, offset = 0;
	ID3D11ShaderResourceView* inputs[4] = { mesh.verticesView.Get(), mesh.indicesView.Get(), sourceInstances, m_clustersView.Get() };
	context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
	context->IASetInputLayout(m_layout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->IASetVertexBuffers(1, 1, &stream, &stride, &offset);
	context->VSSetShaderResources(kFirstVertexSlot, 4, inputs);
	context->DrawInstancedIndirect(m_drawArgs.buffer.Get(), static_cast<UINT>((region * m_groupCapacity + group) * 16));

	ID3D11ShaderResourceView* noInputs[4] = {};
	ID3D11Buffer* none = nullptr;
	context->VSSetShaderResources(kFirstVertexSlot, 4, noInputs);
	context->IASetVertexBuffers(1, 1, &none, &offset, &offset);
	context->VSSetShader(shader.Get(), nullptr, 0);
	context->IASetInputLayout(layout.Get());
	context->IASetPrimitiveTopology(topology);
}

void StaticBatchClusterResources::ReadCounters(ID3D11DeviceContext* context){
	if(!m_active) return;
	for(std::size_t i = 0; i < m_readback.size(); ++i){
		if(!m_readbackPending[i]) continue;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		const HRESULT result = context->Map(m_readback[i].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if(result == DXGI_ERROR_WAS_STILL_DRAWING) continue;
		if(SUCCEEDED(result)){
			std::uint32_t values[8];
			std::memcpy(values, mapped.pData, sizeof(values));
			context->Unmap(m_readback[i].Get(), 0);
			m_counters = { values[0], values[6], values[5], values[3], values[0] > m_pageCapacity || values[1] > m_pageCapacity || values[3] > m_clusterCapacity || values[6] > m_clusterCapacity };
		}
		m_readbackPending[i] = false;
	}
	if(m_readbackPending[m_readbackNext]) return;
	Com<ID3D11Buffer>& buffer = m_readback[m_readbackNext];
	if(!buffer){
		Com<ID3D11Device> device;
		context->GetDevice(&device);
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = kStateHeader;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device->CreateBuffer(&desc, nullptr, &buffer))) return;
	}
	const D3D11_BOX box = { 0, 0, 0, kStateHeader, 1, 1 };
	context->CopySubresourceRegion(buffer.Get(), 0, 0, 0, 0, m_state.buffer.Get(), 0, &box);
	m_readbackPending[m_readbackNext] = true;
	m_readbackNext = (m_readbackNext + 1) % m_readback.size();
}
