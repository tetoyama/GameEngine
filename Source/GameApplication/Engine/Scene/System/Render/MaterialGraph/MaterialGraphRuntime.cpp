// =======================================================================
//
// MaterialGraphRuntime.cpp
//
// =======================================================================
#include "MaterialGraphRuntime.h"

#include <algorithm>
#include <cstring>

#include "DebugTools/DebugSystem.h"
#include "Graphics/graphicsContext.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Resources/Data/textureData.h"
#include "Resources/resourceService.h"
#include "Scene/MaterialGraph/MaterialGraphSource.h"
#include "Scene/MaterialGraph/MaterialGraphYaml.h"
#include "Scene/sceneManager.h"
#include "System/Render/PostGraph/PostGraphRenderer.h"

namespace {

using matgraph::Program;

constexpr UINT kConstantSlot = 11;   // CbMaterialGraph

struct Constants {
	float time = 0.0f;
	float pad[3]{};
	float values[MATERIAL_GRAPH_VALUE_MAX][4]{};
};

GeneratedShaderLibrary::Writer MakeWriter(std::shared_ptr<const Program> program, std::string base){
	return [program = std::move(program), base = std::move(base)](std::string& error){
		return matgraph::ShaderSource(*program, base, GeneratedShaderLibrary::ReadSource, error);
	};
}

std::filesystem::file_time_type WriteTime(const std::filesystem::path& file){
	std::error_code error;
	const auto time = std::filesystem::last_write_time(file, error);
	return error ? std::filesystem::file_time_type{} : time;
}

} // namespace

MaterialGraphRuntime& MaterialGraphRuntime::Instance(){
	static MaterialGraphRuntime runtime;
	return runtime;
}

void MaterialGraphRuntime::Release(){
	m_assets.clear();
	m_constants.Reset();
	for(auto& view : m_fallback) view.Reset();
	(void)m_library.Update(nullptr, nullptr);
	m_resources = nullptr;
}

void MaterialGraphRuntime::Update(SceneManagerContext& context){
	m_resources = context.resource;
	m_time = PostGraphRenderer::Instance().Time();
	if(m_library.Update(context.graphics ? context.graphics->GetDevice() : nullptr, context.debug)) ++m_generation;

	for(auto& [key, asset] : m_assets){
		if(asset->error == asset->reported) continue;
		asset->reported = asset->error;
		if(!asset->error.empty() && context.debug) context.debug->LOG_WARNING("Material graph " + asset->path + ": " + asset->error);
	}

	// 外のエディタや Git で書き換わったファイル。1 Frame に 1 つずつ、0.5 秒ほどで見て回る。
	++m_frame;
	if(m_assets.empty() || m_frame % (std::max)(1u, 30u / static_cast<std::uint32_t>(m_assets.size())) != 0) return;
	auto at = m_assets.begin();
	std::advance(at, m_frame % m_assets.size());
	MaterialGraphAsset& asset = *at->second;
	if(!asset.editing && WriteTime(asset.file) != asset.written) Reload(asset);
}

std::shared_ptr<MaterialGraphAsset> MaterialGraphRuntime::Load(const std::string& path){
	if(path.empty()) return nullptr;
	const std::string resolved = project::ResolveAssetPathWithFallback(path);
	std::shared_ptr<MaterialGraphAsset>& asset = m_assets[resolved];
	if(!asset){
		asset = std::make_shared<MaterialGraphAsset>();
		asset->path = path;
		asset->file = project::PathFromEngineString(resolved);
		Reload(*asset);
	}
	return asset;
}

void MaterialGraphRuntime::Reload(MaterialGraphAsset& asset){
	asset.written = WriteTime(asset.file);
	asset.editing = false;
	matgraph::Graph graph;
	std::string error;
	if(!matgraph::Load(asset.file, graph, error)){
		asset.error = error;
		asset.errorNode = -1;
		if(asset.graph.nodes.empty()) asset.graph = matgraph::Graph::Default();
		return;
	}
	asset.graph = std::move(graph);
	Compile(asset);
}

void MaterialGraphRuntime::Edit(MaterialGraphAsset& asset, const matgraph::Graph& graph){
	if(asset.graph == graph) return;
	asset.graph = graph;
	asset.editing = true;
	Compile(asset);
}

bool MaterialGraphRuntime::Save(MaterialGraphAsset& asset){
	std::string error;
	if(!matgraph::Save(asset.file, asset.graph, error)){
		asset.error = error;
		return false;
	}
	asset.written = WriteTime(asset.file);
	asset.editing = false;
	return true;
}

void MaterialGraphRuntime::Compile(MaterialGraphAsset& asset){
	++asset.revision;
	auto program = std::make_shared<Program>(matgraph::Compile(asset.graph));
	asset.error = program->error;
	asset.errorNode = program->errorNode;
	// 間違ったつなぎ方の間は、前の絵のまま。
	if(program->Ok()) asset.program = std::move(program);
}

std::shared_ptr<TextureData> MaterialGraphRuntime::LoadImageFile(const std::string& path){
	return m_resources && !path.empty() ? m_resources->Load<TextureData>(path) : nullptr;
}

void MaterialGraphRuntime::RefreshValues(MaterialGraphAsset& asset, MaterialGraphAsset::Variant& variant){
	variant.revision = asset.revision;
	variant.values.clear();
	for(const Program::Value& value : variant.program->values){
		const matgraph::Node* node = asset.graph.Find(value.node);
		variant.values.push_back(node && value.input < static_cast<int>(node->values.size()) ? node->values[value.input] : std::array<float, 4>{});
	}
	variant.images.clear();
	for(const Program::Image& image : variant.program->images) variant.images.push_back(LoadImageFile(image.path));
}

MaterialGraphAsset::Variant* MaterialGraphRuntime::Prepare(MaterialGraphAsset& asset, const std::string& base){
	if(!asset.program || !m_library.Ready()) return nullptr;
	MaterialGraphAsset::Variant& variant = asset.variants[base];
	if(variant.revision == asset.revision && variant.generation == m_generation) return variant.shader ? &variant : nullptr;
	const std::string key = matgraph::ShaderKey(*asset.program, base);
	if(key != variant.key || !variant.shader || variant.generation != m_generation){
		const bool wait = !variant.shader;
		const bool moves = (asset.program->outputs & matgraph::WritesOffset) != 0 && base != materialgraphbase::StaticBatch;
		const std::string vertexKey = moves ? matgraph::ShaderKey(*asset.program, materialgraphbase::Vertex) : std::string{};
		auto shader = m_library.Find(key, MakeWriter(asset.program, base), wait);
		auto vertex = moves ? m_library.FindVertex(vertexKey, MakeWriter(asset.program, materialgraphbase::Vertex), wait) : nullptr;
		if(moves && m_library.Failed(vertexKey)){
			asset.error = m_library.Error(vertexKey);
			asset.errorNode = -1;
		}
		else if(shader && (vertex || !moves)){
			variant.shader = std::move(shader);
			variant.vertex = std::move(vertex);
			variant.key = key;
			variant.program = asset.program;
			if(asset.program->Ok() && asset.errorNode < 0) asset.error.clear();
		}
		else if(m_library.Failed(key)){
			asset.error = m_library.Error(key);
			asset.errorNode = -1;
		}
	}
	else variant.program = asset.program;   // 値や画像だけが変わった
	variant.generation = m_generation;
	if(variant.program) RefreshValues(asset, variant);
	variant.revision = asset.revision;
	return variant.shader ? &variant : nullptr;
}

ID3D11ShaderResourceView* MaterialGraphRuntime::Fallback(ID3D11Device& device, bool normal){
	auto& view = m_fallback[normal ? 1 : 0];
	if(!view){
		const std::uint8_t pixel[4] = {static_cast<std::uint8_t>(normal ? 128 : 255), static_cast<std::uint8_t>(normal ? 128 : 255), 255, 255};
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		const D3D11_SUBRESOURCE_DATA data{pixel, 4, 4};
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		if(SUCCEEDED(device.CreateTexture2D(&desc, &data, texture.GetAddressOf()))){
			device.CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf());
		}
	}
	return view.Get();
}

bool MaterialGraphRuntime::Upload(ID3D11Device& device, ID3D11DeviceContext& context, const MaterialGraphAsset::Variant& variant, const MaterialGraphSettings& settings){
	if(!m_constants){
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = sizeof(Constants);
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if(FAILED(device.CreateBuffer(&desc, nullptr, m_constants.GetAddressOf()))) return false;
	}
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context.Map(m_constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
	Constants& constants = *static_cast<Constants*>(mapped.pData);
	constants.time = m_time;
	for(std::size_t index = 0; index < variant.values.size(); ++index){
		const std::array<float, 4>* value = &variant.values[index];
		if(const std::string& name = variant.program->values[index].parameter; !name.empty()){
			if(const auto found = settings.values.find(name); found != settings.values.end()) value = &found->second;
		}
		std::memcpy(constants.values[index], value->data(), sizeof(float) * 4);
	}
	context.Unmap(m_constants.Get(), 0);
	return true;
}

bool MaterialGraphRuntime::Bind(GraphicsContext& graphics, MaterialGraphSettings& settings, const std::string& base){
	if(!settings.Used()) return false;
	if(!settings.asset) settings.asset = Load(settings.path);
	if(!settings.asset) return false;
	settings.changesShape = settings.asset->program && (settings.asset->program->outputs & (matgraph::WritesOpacity | matgraph::WritesOffset)) != 0;
	settings.readsScene = settings.asset->program && settings.asset->program->readsScene;
	const MaterialGraphAsset::Variant* variant = Prepare(*settings.asset, base);
	if(!variant || !variant->program) return false;
	ID3D11Device& device = *graphics.GetDevice();
	ID3D11DeviceContext& context = *graphics.GetDeviceContext();
	if(!Upload(device, context, *variant, settings)) return false;

	ID3D11ShaderResourceView* views[MATERIAL_GRAPH_TEXTURE_MAX]{};
	const std::size_t count = variant->images.size();
	for(std::size_t index = 0; index < count; ++index){
		const Program::Image& image = variant->program->images[index];
		std::shared_ptr<TextureData> texture = variant->images[index];
		if(!image.parameter.empty()){
			if(const auto found = settings.images.find(image.parameter); found != settings.images.end() && !found->second.empty()){
				std::shared_ptr<TextureData>& own = settings.loadedImages[found->second];
				if(!own) own = LoadImageFile(found->second);
				if(own) texture = own;
			}
		}
		views[index] = texture && texture->pTexture ? texture->pTexture.Get() : Fallback(device, image.normal);
	}
	if(count > 0) context.PSSetShaderResources(TextureSlot_MaterialGraph, static_cast<UINT>(count), views);
	context.PSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
	context.PSSetShader(variant->shader.Get(), nullptr, 0);
	if(variant->vertex){
		if(!m_vertexReplaced){
			context.VSGetShader(m_previousVertex.ReleaseAndGetAddressOf(), nullptr, nullptr);
			m_vertexReplaced = true;
		}
		Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
		context.PSGetSamplers(0, 1, sampler.GetAddressOf());
		context.VSSetSamplers(0, 1, sampler.GetAddressOf());
		if(count > 0) context.VSSetShaderResources(TextureSlot_MaterialGraph, static_cast<UINT>(count), views);
		context.VSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
		context.VSSetShader(variant->vertex.Get(), nullptr, 0);
	}
	return true;
}

void MaterialGraphRuntime::Unbind(ID3D11DeviceContext& context){
	if(!m_vertexReplaced) return;
	context.VSSetShader(m_previousVertex.Get(), nullptr, 0);
	m_previousVertex.Reset();
	m_vertexReplaced = false;
}


std::string MaterialGraphRuntime::Source(const MaterialGraphAsset& asset, const std::string& base) const {
	if(!asset.program) return "// " + asset.error;
	std::string error;
	std::string text = matgraph::ShaderSource(*asset.program, base, GeneratedShaderLibrary::ReadSource, error);
	return text.empty() ? "// " + error : text;
}

void SceneColorCopy::Bind(GraphicsContext& graphics, ID3D11ShaderResourceView* scene){
	if(m_taken || !scene) return;
	ID3D11Device& device = *graphics.GetDevice();
	ID3D11DeviceContext& context = *graphics.GetDeviceContext();
	Microsoft::WRL::ComPtr<ID3D11Resource> resource;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
	scene->GetResource(resource.GetAddressOf());
	if(FAILED(resource.As(&source))) return;
	D3D11_TEXTURE2D_DESC wanted{};
	source->GetDesc(&wanted);
	D3D11_TEXTURE2D_DESC desc{};
	if(m_texture) m_texture->GetDesc(&desc);
	if(!m_texture || desc.Width != wanted.Width || desc.Height != wanted.Height || desc.Format != wanted.Format){
		Release();
		wanted.MipLevels = 0;
		wanted.ArraySize = 1;
		wanted.Usage = D3D11_USAGE_DEFAULT;
		wanted.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;   // GenerateMips に両方要る
		wanted.CPUAccessFlags = 0;
		wanted.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		if(FAILED(device.CreateTexture2D(&wanted, nullptr, m_texture.GetAddressOf())) ||
			FAILED(device.CreateShaderResourceView(m_texture.Get(), nullptr, m_view.GetAddressOf()))){
			Release();
			return;
		}
	}
	context.CopySubresourceRegion(m_texture.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);
	context.GenerateMips(m_view.Get());
	context.PSSetShaderResources(TextureSlot_SceneColorCopy, 1, m_view.GetAddressOf());
	m_taken = true;
}

void SceneColorCopy::End(ID3D11DeviceContext& context){
	if(!m_taken) return;
	ID3D11ShaderResourceView* none = nullptr;
	context.PSSetShaderResources(TextureSlot_SceneColorCopy, 1, &none);
	m_taken = false;
}

MaterialGraphExportResult ExportMaterialGraphShaders(const std::vector<std::filesystem::path>& files, const std::filesystem::path& cache){
	MaterialGraphExportResult result;
	std::vector<std::string> bases = {materialgraphbase::GBuffer, materialgraphbase::StaticBatch, materialgraphbase::Shadow};
	std::string text;
	for(int id = 0; GeneratedShaderLibrary::ReadSource(materialgraphbase::Forward + std::to_string(id) + ".hlsl", text); ++id){
		bases.push_back(materialgraphbase::Forward + std::to_string(id));
	}
	for(const std::filesystem::path& file : files){
		if(file.extension() != matgraph::kExtension) continue;
		++result.graphs;
		const std::string name = project::PathToUtf8(file.filename());
		matgraph::Graph graph;
		std::string error;
		if(!matgraph::Load(file, graph, error)){
			result.errors.push_back(name + ": " + error);
			continue;
		}
		const auto program = std::make_shared<Program>(matgraph::Compile(graph));
		if(!program->Ok()){
			result.errors.push_back(name + ": " + program->error);
			continue;
		}
		std::vector<std::string> wanted = bases;
		if((program->outputs & matgraph::WritesOffset) != 0) wanted.push_back(materialgraphbase::Vertex);
		for(const std::string& base : wanted){
			std::vector<std::string> errors;
			if(GeneratedShaderLibrary::Precompile(matgraph::ShaderKey(*program, base), MakeWriter(program, base), cache, errors, matgraph::IsVertexBase(base))) ++result.shaders;
			for(const std::string& message : errors) result.errors.push_back(name + " (" + base + "): " + message);
		}
	}
	return result;
}
