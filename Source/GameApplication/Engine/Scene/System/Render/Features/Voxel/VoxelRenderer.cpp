#include "VoxelRenderer.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <numeric>
#include <thread>
#include <unordered_map>

#include <objbase.h>

#include "Graphics/graphicsContext.h"
#include "Project/ProjectAssetPaths.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Loader/textureImage.h"
#include "Resources/resourceService.h"
#include "Scene/Component/voxelWorldComponent.h"
#include "Scene/sceneManager.h"
#include "Shader/commonDefine.h"
#include "System/Render/PostGraph/PostGraphRenderer.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferExtension.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/RenderQuality.h"
#include "Voxel/VoxelWeather.h"

using namespace DirectX;
using voxel::kChunk;

namespace {

constexpr UINT kViewSlot = 8, kChunkSlot = 9, kBodySlot = 12;            // Voxel.hlsli
constexpr UINT kMaxProps = 1400, kRainDrops = 9000, kLeafDrops = 700, kRainSide = 64;     // VoxelRainVS.hlsl と同じ
constexpr UINT kBladeTiles = 4096, kBlades = 112;        // 1 つの輪に入る草の面の数、1 マスの葉の本数
constexpr float kDarkDistance = 160.0f;                  // 日の届かない面を描く距離
constexpr UINT kMaskSize = 256;

struct ChunkConstants { XMFLOAT4 origin, grass[4], foliage[4]; };
constexpr int kWideMetres = voxel::kBatchWide * kChunk, kTallMetres = voxel::kBatchTall * kChunk;
constexpr std::size_t kBatchesPerFrame = 6, kCubesPerFrame = 256;       // 遊んでいる間に 1 Frame で送る量

voxel::CubeKey BatchOf(const voxel::CubeKey& cube){ return {voxel::FloorDiv(cube.x, voxel::kBatchWide), voxel::FloorDiv(cube.y, voxel::kBatchTall), voxel::FloorDiv(cube.z, voxel::kBatchWide)}; }
struct Surface { XMFLOAT3 color; float layer, tile, light; std::uint32_t tint; float turn; std::uint32_t connect; float edge, spill, vein, veinLight, blade; };
constexpr std::size_t kSides = 6;      // 1 ブロックの Surface: 横, 上, 下, 接続の下, 途中 (枠), 上。Voxel.hlsli の SURFACES と同じ
static_assert(sizeof(VoxelRenderer::Prop) == 64 && sizeof(Surface) == 56 && sizeof(voxel::Quad) == 12 && sizeof(voxel::FarVertex) == 20 && sizeof(voxel::FarTree) == 20 && sizeof(VoxelRenderer::BladeTile) == 32 && sizeof(voxel::FarTreeShape) == 32);

template<typename Box>
bool Outside(const Box& box, FXMMATRIX matrix, bool ignoreNear = false){
	int out[5]{};
	for(int corner = 0; corner < 8; ++corner){
		XMFLOAT4 clip;
		XMStoreFloat4(&clip, XMVector4Transform(XMVectorSet(corner & 1 ? box.high.x : box.low.x, corner & 2 ? box.high.y : box.low.y, corner & 4 ? box.high.z : box.low.z, 1.0f), matrix));
		out[0] += clip.x < -clip.w;
		out[1] += clip.x > clip.w;
		out[2] += clip.y < -clip.w;
		out[3] += clip.y > clip.w;
		out[4] += !ignoreNear && clip.z < 0.0f;
	}
	return std::any_of(std::begin(out), std::end(out), [](int count){ return count == 8; });
}

template<typename Box>
float Distance(const Box& box, const XMFLOAT4& camera){
	const float x = (std::max)({box.low.x - camera.x, 0.0f, camera.x - box.high.x}), y = (std::max)({box.low.y - camera.y, 0.0f, camera.y - box.high.y}), z = (std::max)({box.low.z - camera.z, 0.0f, camera.z - box.high.z});
	return std::sqrt(x * x + y * y + z * z);
}

template<typename T>
bool CreateStructured(ID3D11Device* device, const T* data, UINT count, Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view){
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = count * sizeof(T);
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	desc.StructureByteStride = sizeof(T);
	const D3D11_SUBRESOURCE_DATA initial{data, 0, 0};
	return SUCCEEDED(device->CreateBuffer(&desc, &initial, buffer.ReleaseAndGetAddressOf())) && SUCCEEDED(device->CreateShaderResourceView(buffer.Get(), nullptr, view.ReleaseAndGetAddressOf()));
}

void CreateConstants(ID3D11Device* device, const ChunkConstants& constants, Microsoft::WRL::ComPtr<ID3D11Buffer>& buffer){
	const D3D11_BUFFER_DESC desc{sizeof(constants), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
	const D3D11_SUBRESOURCE_DATA initial{&constants, 0, 0};
	device->CreateBuffer(&desc, &initial, buffer.ReleaseAndGetAddressOf());
}

// kTexture x kTexture の RGBA にそろえて読む。
bool ReadImage(const std::filesystem::path& path, ScratchImage& result, std::size_t kTexture){
	textureimage::Image image;
	if(!textureimage::Load(path, image)) return false;
	const Image* source = image.pixels.GetImage(0, 0, 0);
	ScratchImage converted, resized;
	if(source->format != DXGI_FORMAT_R8G8B8A8_UNORM){
		if(FAILED(Convert(*source, DXGI_FORMAT_R8G8B8A8_UNORM, TEX_FILTER_DEFAULT, TEX_THRESHOLD_DEFAULT, converted))) return false;
		source = converted.GetImage(0, 0, 0);
	}
	if(source->width != kTexture || source->height != kTexture){
		if(FAILED(Resize(*source, kTexture, kTexture, TEX_FILTER_BOX, resized))) return false;
		source = resized.GetImage(0, 0, 0);
	}
	return SUCCEEDED(result.InitializeFromImage(*source));
}

} // namespace

struct VoxelRenderer::Pixels {
	std::unordered_map<std::string, int> layers;
	std::vector<ScratchImage> colors, details;
	std::vector<std::string> missing;
	std::size_t size = 512, mips = 10;
};

VoxelRenderer::VoxelRenderer(SceneManagerContext* context, const voxel::Rules& rules) : m_context(context), m_rules(rules), m_maskPixels(kMaskSize * kMaskSize, 0){
	// 使っている画像だけを、並べて読む。
	auto pixels = std::make_unique<Pixels>();
	std::vector<std::filesystem::path> paths;
	for(const voxel::Block& block : rules.blocks) for(const std::string* name : {&block.side, &block.top, &block.bottom, &block.connect.bottom, &block.connect.middle, &block.connect.top, &block.vein}){
		if(name->empty() || pixels->layers.contains(*name)) continue;
		const auto found = rules.textures.find(*name);
		pixels->layers.emplace(*name, static_cast<int>(paths.size()));
		paths.push_back(found == rules.textures.end() ? std::filesystem::path{} : project::ResolveAssetFsPath(found->second));
	}
	// 持ち物やひびのように、ブロックが使わない画像。
	std::vector<std::string> extra;
	for(const auto& [name, path] : rules.textures) if(name.starts_with("Item") && !pixels->layers.contains(name)) extra.push_back(name);
	std::sort(extra.begin(), extra.end());
	for(const std::string& name : extra){
		pixels->layers.emplace(name, static_cast<int>(paths.size()));
		paths.push_back(project::ResolveAssetFsPath(rules.textures.at(name)));
	}
	m_layers = pixels->layers;
	pixels->size = static_cast<std::size_t>(rules.texels);
	pixels->mips = static_cast<std::size_t>(std::bit_width(static_cast<unsigned>(rules.texels)));
	m_loading = std::async(std::launch::async, [pixels = std::move(pixels), paths = std::move(paths)]() mutable {
		const std::size_t kTexture = pixels->size, kTextureMips = pixels->mips;
		const auto ReadImage = [kTexture](const std::filesystem::path& file, ScratchImage& image){ return ::ReadImage(file, image, kTexture); };
		pixels->colors.resize((std::max)(paths.size(), std::size_t{1}));
		pixels->details.resize(pixels->colors.size());
		std::atomic<std::size_t> next{0};
		std::vector<std::uint8_t> failed(pixels->colors.size(), 0);
		const auto work = [&]{
			const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			for(std::size_t index = next++; index < pixels->colors.size(); index = next++){
				ScratchImage color, normal, orm, emissive;
				const std::filesystem::path path = index < paths.size() ? paths[index] : std::filesystem::path{};
				const auto beside = [&](const char* suffix){ std::filesystem::path other = path; other.replace_filename(path.stem().wstring() + std::filesystem::path(suffix).wstring() + path.extension().wstring()); return other; };
				if(path.empty() || !ReadImage(path, color)){
					failed[index] = 1;
					color.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, kTexture, kTexture, 1, 1);
					for(std::size_t y = 0; y < kTexture; ++y) for(std::size_t x = 0; x < kTexture; ++x){
						std::uint8_t* at = color.GetPixels() + y * color.GetImage(0, 0, 0)->rowPitch + x * 4;
						at[0] = at[2] = (x * 8 / kTexture + y * 8 / kTexture) & 1 ? 255 : 20;
						at[1] = 0;
						at[3] = 255;
					}
				}
				const bool hasNormal = !path.empty() && ReadImage(beside("_normal"), normal), hasOrm = !path.empty() && ReadImage(beside("_orm"), orm);
				std::error_code error;
				const bool hasEmissive = !path.empty() && std::filesystem::exists(beside("_emissive"), error) && ReadImage(beside("_emissive"), emissive);
				ScratchImage detail;
				detail.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, kTexture, kTexture, 1, 1);
				for(std::size_t y = 0; y < kTexture; ++y){
					const auto row = [&](const ScratchImage& image){ return image.GetPixels() + y * image.GetImage(0, 0, 0)->rowPitch; };
					std::uint8_t* to = row(detail);
					const std::uint8_t* n = hasNormal ? row(normal) : nullptr;
					const std::uint8_t* o = hasOrm ? row(orm) : nullptr;
					const std::uint8_t* e = hasEmissive ? row(emissive) : nullptr;
					for(std::size_t x = 0; x < kTexture; ++x){
						to[x * 4] = n ? n[x * 4] : 128;
						to[x * 4 + 1] = n ? n[x * 4 + 1] : 128;
						to[x * 4 + 2] = o ? o[x * 4 + 1] : 220;
						to[x * 4 + 3] = e ? (std::max)({e[x * 4], e[x * 4 + 1], e[x * 4 + 2]}) : 255;
					}
				}
				// 透けた所の色が縁ににじまないよう、色と不透明度は別々に縮める。
				GenerateMipMaps(*color.GetImage(0, 0, 0), static_cast<TEX_FILTER_FLAGS>(TEX_FILTER_BOX | TEX_FILTER_SEPARATE_ALPHA), kTextureMips, pixels->colors[index]);
				GenerateMipMaps(*detail.GetImage(0, 0, 0), static_cast<TEX_FILTER_FLAGS>(TEX_FILTER_BOX | TEX_FILTER_SEPARATE_ALPHA), kTextureMips, pixels->details[index]);
			}
			if(SUCCEEDED(com)) CoUninitialize();
		};
		std::vector<std::thread> threads;
		for(unsigned n = 0; n < (std::max)(std::thread::hardware_concurrency() / 2, 2u); ++n) threads.emplace_back(work);
		for(std::thread& thread : threads) thread.join();
		for(const auto& [name, layer] : pixels->layers) if(failed[static_cast<std::size_t>(layer)]) pixels->missing.push_back(name);
		return std::move(pixels);
	});
}

VoxelRenderer::~VoxelRenderer(){ if(m_loading.valid()) m_loading.wait(); }

bool VoxelRenderer::CreateTextures(Pixels& pixels){
	ID3D11Device* device = m_context->graphics->GetDevice();
	const std::size_t kTexture = pixels.size, kTextureMips = pixels.mips;
	const auto create = [&](std::vector<ScratchImage>& images, ComPtr<ID3D11ShaderResourceView>& view){
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = desc.Height = static_cast<UINT>(kTexture);
		desc.MipLevels = static_cast<UINT>(kTextureMips);
		desc.ArraySize = static_cast<UINT>(images.size());
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		std::vector<D3D11_SUBRESOURCE_DATA> data;
		for(const ScratchImage& image : images) for(std::size_t mip = 0; mip < kTextureMips; ++mip){
			const Image* level = image.GetImage(mip, 0, 0);
			if(!level) return false;
			data.push_back({level->pixels, static_cast<UINT>(level->rowPitch), 0});
		}
		ComPtr<ID3D11Texture2D> texture;
		if(FAILED(device->CreateTexture2D(&desc, data.data(), texture.GetAddressOf()))) return false;
		const CD3D11_SHADER_RESOURCE_VIEW_DESC viewDesc(D3D11_SRV_DIMENSION_TEXTURE2DARRAY, desc.Format, 0, desc.MipLevels, 0, desc.ArraySize);
		return SUCCEEDED(device->CreateShaderResourceView(texture.Get(), &viewDesc, view.ReleaseAndGetAddressOf()));
	};
	if(!create(pixels.colors, m_colors) || !create(pixels.details, m_details)) return false;

	std::vector<Surface> surfaces(256 * kSides);
	for(std::size_t id = 0; id < m_rules.blocks.size(); ++id){
		const voxel::Block& block = m_rules.blocks[id];
		const std::string* const names[kSides] = {&block.side, &block.top, &block.bottom, &block.connect.bottom, &block.connect.middle, &block.connect.top};
		const auto vein = pixels.layers.find(block.vein);
		for(std::size_t side = 0; side < kSides; ++side){
			const auto found = pixels.layers.find(*names[side]);
			std::uint32_t tint = 0;
			if(block.tint == voxel::BlockTint::Foliage) tint = 2;
			else if(block.tint == voxel::BlockTint::Grass) tint = block.shape != voxel::BlockShape::Cube || side == 1 ? 1 : side == 0 ? 3 : 0;
			surfaces[id * kSides + side] = {{block.color[0], block.color[1], block.color[2]}, static_cast<float>(found == pixels.layers.end() ? 0 : found->second),
				side == 0 || side > 2 ? block.sideTile : block.tile, block.vein.empty() ? block.light : 0.0f, tint, block.turn ? 1.0f : 0.0f, static_cast<std::uint32_t>(block.connect.type), block.connect.width, block.spill.width,
				block.vein.empty() || vein == pixels.layers.end() ? -1.0f : static_cast<float>(vein->second), block.light, block.blades};
		}
	}
	ComPtr<ID3D11Buffer> buffer;
	std::vector<voxel::FarTreeShape> shapes;
	for(const voxel::Pattern& pattern : m_rules.patterns) shapes.push_back(voxel::MakeFarTreeShape(m_rules, pattern));
	shapes.resize((std::max)(shapes.size(), std::size_t{1}));
	ComPtr<ID3D11Buffer> shapeBuffer;
	return CreateStructured(device, surfaces.data(), static_cast<UINT>(surfaces.size()), buffer, m_surfaces) &&
		CreateStructured(device, shapes.data(), static_cast<UINT>(shapes.size()), shapeBuffer, m_treeShapes);
}

bool VoxelRenderer::EnsureResources(){
	if(m_ready) return true;
	if(m_failed || !m_context || !m_context->graphics || !m_context->resource) return false;
	m_failed = true;
	ID3D11Device* device = m_context->graphics->GetDevice();
	for(const char* name : {"VoxelVS", "VoxelCardVS", "VoxelFarVS", "VoxelWaterVS", "VoxelFarWaterVS", "VoxelScreenVS", "VoxelFarTreeVS", "VoxelItemVS", "VoxelRainVS", "VoxelBladeVS"}){
		m_vertexShaders.push_back(m_context->resource->Load<VertexShaderData>(std::string("Asset\\Shader\\") + name + ".cso"));
		if(!m_vertexShaders.back() || !m_vertexShaders.back()->m_VertexShader) return false;
	}
	for(const char* name : {"VoxelPS", "VoxelLeafPS", "VoxelCardPS", "VoxelFarPS", "VoxelWaterPS", "VoxelUnderwaterPS", "VoxelShadowPS", "VoxelFarTreePS", "VoxelItemPS", "VoxelRainPS", "VoxelBladePS", "VoxelCloudPS", "VoxelCloudMapPS"}){
		m_pixelShaders.push_back(m_context->resource->Load<PixelShaderData>(std::string("Asset\\Shader\\") + name + ".cso"));
		if(!m_pixelShaders.back() || !m_pixelShaders.back()->m_PixelShader) return false;
	}
	const std::unique_ptr<Pixels> pixels = m_loading.get();
	if(m_context->debug) for(const std::string& name : pixels->missing) m_context->debug->LOG_ERROR("[Voxel] texture '" + name + "' cannot be read");
	if(!CreateTextures(*pixels)) return false;

	D3D11_BUFFER_DESC constants{sizeof(ViewConstants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
	if(FAILED(device->CreateBuffer(&constants, nullptr, m_viewBuffer.GetAddressOf()))) return false;

	// 雲の地図。大きさは VoxelCloud.hlsli の CLOUD_MAP。
	const CD3D11_TEXTURE2D_DESC map(DXGI_FORMAT_R8_UNORM, 512, 512, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
	ComPtr<ID3D11Texture2D> cloud;
	if(FAILED(device->CreateTexture2D(&map, nullptr, cloud.GetAddressOf())) || FAILED(device->CreateRenderTargetView(cloud.Get(), nullptr, m_cloudTarget.GetAddressOf())) ||
		FAILED(device->CreateShaderResourceView(cloud.Get(), nullptr, m_cloudMap.GetAddressOf()))) return false;

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_ANISOTROPIC;
	sampler.MaxAnisotropy = 8;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	if(FAILED(device->CreateSamplerState(&sampler, m_sampler.GetAddressOf()))) return false;
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	if(FAILED(device->CreateSamplerState(&sampler, m_wrap.GetAddressOf()))) return false;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	if(FAILED(device->CreateSamplerState(&sampler, m_clamp.GetAddressOf()))) return false;

	D3D11_DEPTH_STENCIL_DESC depth{};
	depth.DepthEnable = TRUE;
	depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
	depth.StencilEnable = TRUE;
	depth.StencilReadMask = depth.StencilWriteMask = 0xff;
	depth.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
	depth.BackFace = depth.FrontFace;
	if(FAILED(device->CreateDepthStencilState(&depth, m_depthWrite.GetAddressOf()))) return false;
	depth.StencilEnable = FALSE;
	depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	if(FAILED(device->CreateDepthStencilState(&depth, m_depthRead.GetAddressOf()))) return false;
	depth.DepthEnable = depth.StencilEnable = FALSE;
	if(FAILED(device->CreateDepthStencilState(&depth, m_depthOff.GetAddressOf()))) return false;

	D3D11_RASTERIZER_DESC rasterizer{};
	rasterizer.FillMode = D3D11_FILL_SOLID;
	rasterizer.CullMode = D3D11_CULL_BACK;
	rasterizer.DepthClipEnable = TRUE;
	if(FAILED(device->CreateRasterizerState(&rasterizer, m_cull.GetAddressOf()))) return false;
	rasterizer.CullMode = D3D11_CULL_NONE;
	if(FAILED(device->CreateRasterizerState(&rasterizer, m_twoSided.GetAddressOf()))) return false;

	D3D11_BLEND_DESC blend{};
	blend.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
	if(FAILED(device->CreateBlendState(&blend, m_overlay.GetAddressOf()))) return false;

	const CD3D11_TEXTURE2D_DESC mask(DXGI_FORMAT_R8_UNORM, kMaskSize, kMaskSize, 1, 1);
	if(FAILED(device->CreateTexture2D(&mask, nullptr, m_maskTexture.GetAddressOf())) || FAILED(device->CreateShaderResourceView(m_maskTexture.Get(), nullptr, m_mask.GetAddressOf()))) return false;

	const CD3D11_TEXTURE2D_DESC rain(DXGI_FORMAT_R32G32_FLOAT, kRainSide, kRainSide, 1, 1);
	if(FAILED(device->CreateTexture2D(&rain, nullptr, m_rainTexture.GetAddressOf())) || FAILED(device->CreateShaderResourceView(m_rainTexture.Get(), nullptr, m_rainFloor.GetAddressOf()))) return false;
	m_rainHeights.assign(kRainSide * kRainSide * 2, 1.0e6f);
	for(BladeRing& ring : m_blades){
		const CD3D11_BUFFER_DESC desc(kBladeTiles * sizeof(BladeTile), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(BladeTile));
		if(FAILED(device->CreateBuffer(&desc, nullptr, ring.buffer.GetAddressOf())) || FAILED(device->CreateShaderResourceView(ring.buffer.Get(), nullptr, ring.view.GetAddressOf()))) return false;
	}
	const CD3D11_BUFFER_DESC bodyDesc(sizeof(Pose), D3D11_BIND_CONSTANT_BUFFER);
	if(FAILED(device->CreateBuffer(&bodyDesc, nullptr, m_bodyBuffer.ReleaseAndGetAddressOf()))) return false;
	const CD3D11_BUFFER_DESC propDesc(kMaxProps * sizeof(Prop), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Prop));
	if(FAILED(device->CreateBuffer(&propDesc, nullptr, m_propBuffer.GetAddressOf())) || FAILED(device->CreateShaderResourceView(m_propBuffer.Get(), nullptr, m_propView.GetAddressOf()))) return false;

	// 遠景の格子は、どれも同じ並び。
	std::vector<std::uint16_t> indices;
	for(int z = 0; z + 1 < voxel::kFarSide; ++z) for(int x = 0; x + 1 < voxel::kFarSide; ++x){
		const int at = z * voxel::kFarSide + x;
		for(const int n : {at, at + voxel::kFarSide, at + 1, at + 1, at + voxel::kFarSide, at + voxel::kFarSide + 1}) indices.push_back(static_cast<std::uint16_t>(n));
	}
	m_farIndexCount = static_cast<UINT>(indices.size());
	const D3D11_BUFFER_DESC indexDesc{static_cast<UINT>(indices.size() * sizeof(std::uint16_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
	const D3D11_SUBRESOURCE_DATA initial{indices.data(), 0, 0};
	if(FAILED(device->CreateBuffer(&indexDesc, &initial, m_farIndices.GetAddressOf()))) return false;
	EnsureIndices(16384);
	m_failed = false;
	m_ready = true;
	return true;
}

void VoxelRenderer::EnsureIndices(UINT quads){
	if(quads <= m_indexQuads) return;
	quads = (std::max)(quads, m_indexQuads * 2);
	std::vector<std::uint32_t> indices;
	indices.reserve(static_cast<std::size_t>(quads) * 6);
	for(UINT quad = 0; quad < quads; ++quad) for(const UINT corner : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(quad * 4 + corner);
	const D3D11_BUFFER_DESC desc{static_cast<UINT>(indices.size() * sizeof(std::uint32_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
	const D3D11_SUBRESOURCE_DATA initial{indices.data(), 0, 0};
	if(SUCCEEDED(m_context->graphics->GetDevice()->CreateBuffer(&desc, &initial, m_indices.ReleaseAndGetAddressOf()))) m_indexQuads = quads;
}

void VoxelRenderer::WriteBatchConstants(const voxel::CubeKey& key, Batch& batch){
	ChunkConstants constants{};
	constants.origin = {static_cast<float>(key.x * kWideMetres + m_originX), static_cast<float>(key.y * kTallMetres + m_originY), static_cast<float>(key.z * kWideMetres + m_originZ), 1.0f};
	for(std::size_t n = 0; n < 4; ++n){
		constants.grass[n] = {batch.grass[n][0], batch.grass[n][1], batch.grass[n][2], batch.climate[n][0]};
		constants.foliage[n] = {batch.foliage[n][0], batch.foliage[n][1], batch.foliage[n][2], batch.climate[n][1]};
	}
	CreateConstants(m_context->graphics->GetDevice(), constants, batch.constants);
	// 葉のはみ出しと風の揺れの分だけ広げる。
	const auto grow = [&](Box& box, const voxel::CubeKey& cube, int low, int high){
		const float x = static_cast<float>(cube.x * kChunk + m_originX), y = static_cast<float>(cube.y * kChunk + m_originY), z = static_cast<float>(cube.z * kChunk + m_originZ);
		box.low = {(std::min)(box.low.x, x - 1.0f), (std::min)(box.low.y, y + static_cast<float>(low) - 1.0f), (std::min)(box.low.z, z - 1.0f)};
		box.high = {(std::max)(box.high.x, x + kChunk + 1.0f), (std::max)(box.high.y, y + static_cast<float>(high) + 2.0f), (std::max)(box.high.z, z + kChunk + 1.0f)};
	};
	constexpr float far_ = 1.0e9f;
	batch.lit = batch.all = {{far_, far_, far_}, {-far_, -far_, -far_}};
	for(const auto& [cube, mesh] : batch.cubes){
		grow(batch.all, cube, 0, kChunk);
		if(mesh->low < mesh->high) grow(batch.lit, cube, mesh->low, mesh->high);
	}
}

void VoxelRenderer::BuildBatch(const voxel::CubeKey& key, Batch& batch){
	std::vector<voxel::Quad> quads;
	// 立方体の中の位置を、まとまりの中の位置へ (x は bit 0、y は bit 5、z は bit 15 から)。
	const auto add = [&](std::vector<voxel::Quad> voxel::ChunkMesh::* list){
		Range range{static_cast<UINT>(quads.size()), 0};
		for(const auto& [cube, mesh] : batch.cubes){
			const std::uint32_t shift = static_cast<std::uint32_t>((cube.x - key.x * voxel::kBatchWide) * kChunk) | static_cast<std::uint32_t>((cube.y - key.y * voxel::kBatchTall) * kChunk) << 5 |
				static_cast<std::uint32_t>((cube.z - key.z * voxel::kBatchWide) * kChunk) << 15;
			for(voxel::Quad quad : (*mesh).*list){
				quad.a += shift;
				quads.push_back(quad);
			}
		}
		range.count = static_cast<UINT>(quads.size()) - range.start;
		return range;
	};
	batch.opaque = add(&voxel::ChunkMesh::opaque);
	batch.leaves = add(&voxel::ChunkMesh::leaves);
	batch.cards = add(&voxel::ChunkMesh::cards);
	batch.water = add(&voxel::ChunkMesh::water);
	batch.dark = add(&voxel::ChunkMesh::dark);
	batch.buffer.Reset();
	batch.view.Reset();
	if(quads.empty() || !CreateStructured(m_context->graphics->GetDevice(), quads.data(), static_cast<UINT>(quads.size()), batch.buffer, batch.view)){
		batch.opaque = batch.leaves = batch.cards = batch.water = batch.dark = {};
		return;
	}
	// 草の葉を生やす上の面を、1 m ごとに分ける。半分の幅の面 (階段) には生やさない。
	batch.blades.clear();
	for(UINT n = 0; n < batch.opaque.count; ++n){
		const voxel::Quad& quad = quads[batch.opaque.start + n];
		const voxel::Block& block = m_rules.blocks[quad.b & 255];
		if(((quad.a >> 20) & 7) != 2 || block.blades <= 0.0f || (quad.b >> 24 & 3) != 0 || (quad.b & (voxel::kQuadThinU | voxel::kQuadThinV | voxel::kQuadHalfU | voxel::kQuadHalfV))) continue;
		const int wide = static_cast<int>(quad.a >> 23 & 15) + 1, deep = static_cast<int>(quad.a >> 27 & 15) + 1;
		const auto corner = [&](std::uint32_t shift, float u, float v){
			const auto at = [&](std::uint32_t k){ return static_cast<float>(quad.c >> (shift + k * 4) & 15); };
			return static_cast<std::uint32_t>(std::lerp(std::lerp(at(0), at(1), u), std::lerp(at(2), at(3), u), v) + 0.5f);
		};
		for(int z = 0; z < deep; ++z) for(int x = 0; x < wide; ++x){
			const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(wide), v = (static_cast<float>(z) + 0.5f) / static_cast<float>(deep);
			BladeTile tile{};
			tile.at = {static_cast<float>((quad.a & 31) + x), static_cast<float>(quad.a >> 5 & 1023) + (quad.b & voxel::kQuadMiddle ? 0.5f : 1.0f), static_cast<float>((quad.a >> 15 & 31) + z)};
			tile.info = (quad.b & 255) | corner(0, u, v) << 8 | corner(16, u, v) << 12 | (quad.b >> 16 & 255) << 16;
			const float s = tile.at.x / static_cast<float>(kWideMetres), t = tile.at.z / static_cast<float>(kWideMetres);
			std::array<float, 3> tint;
			for(std::size_t k = 0; k < 3; ++k) tint[k] = std::lerp(std::lerp(batch.grass[0][k], batch.grass[1][k], s), std::lerp(batch.grass[2][k], batch.grass[3][k], s), t);
			tile.tint = voxel::PackTint(tint);
			tile.temperature = std::lerp(std::lerp(batch.climate[0][0], batch.climate[1][0], s), std::lerp(batch.climate[2][0], batch.climate[3][0], s), t);
			batch.blades.push_back(tile);
		}
	}
	EnsureIndices((std::max)(static_cast<UINT>(quads.size()), (batch.cards.start + batch.cards.count) * 2));
	WriteBatchConstants(key, batch);
}

void VoxelRenderer::SetBody(std::uint32_t id, std::vector<std::pair<voxel::CubeKey, std::shared_ptr<const voxel::ChunkMesh>>> meshes, const voxel::Streamer& streamer){
	if(!m_ready) return;
	Body& body = m_bodies[id];
	body.parts.clear();
	for(auto& [key, mesh] : meshes) body.parts[BatchOf(key)].cubes[key] = std::move(mesh);
	for(auto& [key, batch] : body.parts){
		voxel::CubeResult tint;
		streamer.Tint(key, tint);
		batch.grass = tint.grass;
		batch.foliage = tint.foliage;
		batch.climate = tint.climate;
		BuildBatch(key, batch);
	}
	MoveBody(id, body.pose);
}

void VoxelRenderer::MoveBody(std::uint32_t id, const Pose& pose){
	const auto found = m_bodies.find(id);
	if(found == m_bodies.end()) return;
	Body& body = found->second;
	body.pose = pose;
	body.box = {{1.0e9f, 1.0e9f, 1.0e9f}, {-1.0e9f, -1.0e9f, -1.0e9f}};
	for(const auto& [key, batch] : body.parts) for(int n = 0; n < 8; ++n){
		const float x = (n & 1 ? batch.all.high.x : batch.all.low.x) - pose.pivot.x, y = (n & 2 ? batch.all.high.y : batch.all.low.y) - pose.pivot.y, z = (n & 4 ? batch.all.high.z : batch.all.low.z) - pose.pivot.z;
		const auto turned = [&](std::size_t row, float at){ return pose.turn[row].x * x + pose.turn[row].y * y + pose.turn[row].z * z + at; };
		const XMFLOAT3 p{turned(0, pose.at.x), turned(1, pose.at.y), turned(2, pose.at.z)};
		body.box.low = {(std::min)(body.box.low.x, p.x), (std::min)(body.box.low.y, p.y), (std::min)(body.box.low.z, p.z)};
		body.box.high = {(std::max)(body.box.high.x, p.x), (std::max)(body.box.high.y, p.y), (std::max)(body.box.high.z, p.z)};
	}
}

void VoxelRenderer::UseBody(ID3D11DeviceContext* dc, const Pose* pose){
	const Pose still;
	dc->UpdateSubresource(m_bodyBuffer.Get(), 0, nullptr, pose ? pose : &still, 0, 0);
	dc->VSSetConstantBuffers(kBodySlot, 1, m_bodyBuffer.GetAddressOf());
	dc->PSSetConstantBuffers(kBodySlot, 1, m_bodyBuffer.GetAddressOf());
}

void VoxelRenderer::WriteFarConstants(const voxel::FarKey& key, Far& tile){
	const float size = static_cast<float>(key.step * voxel::kFarCells);
	ChunkConstants constants{};
	constants.origin = {key.x * size + static_cast<float>(m_originX), static_cast<float>(m_originY), key.z * size + static_cast<float>(m_originZ), static_cast<float>(key.step)};
	CreateConstants(m_context->graphics->GetDevice(), constants, tile.constants);
	tile.box.low.x = constants.origin.x;
	tile.box.low.z = constants.origin.z;
	tile.box.high.x = constants.origin.x + size;
	tile.box.high.z = constants.origin.z + size;
}

void VoxelRenderer::UploadFar(voxel::FarResult&& result){
	Far tile;
	// Shader は Scene の高さで読む。
	for(voxel::FarVertex& point : result.points){
		point.height += static_cast<float>(m_originY);
		point.water += static_cast<float>(m_originY);
	}
	if(!CreateStructured(m_context->graphics->GetDevice(), result.points.data(), static_cast<UINT>(result.points.size()), tile.buffer, tile.view)) return;
	tile.box = {{0.0f, result.low + static_cast<float>(m_originY) - result.key.step * 3.0f, 0.0f}, {0.0f, result.high + static_cast<float>(m_originY), 0.0f}};
	tile.water = result.water;
	tile.step = result.key.step;
	if(!result.trees.empty()){
		for(voxel::FarTree& tree : result.trees) tree.y += static_cast<float>(m_originY);
		if(CreateStructured(m_context->graphics->GetDevice(), result.trees.data(), static_cast<UINT>(result.trees.size()), tile.treeBuffer, tile.trees)) tile.treeCount = static_cast<UINT>(result.trees.size());
		tile.box.high.y += 28.0f;
	}
	WriteFarConstants(result.key, tile);
	m_far[result.key] = std::move(tile);
}

void VoxelRenderer::Upload(voxel::Streamer& streamer, int originX, int originY, int originZ, bool all){
	if(m_originChanged && (originX != m_originX || originY != m_originY || originZ != m_originZ)){
		const float dy = static_cast<float>(originY - m_originY);
		m_originX = originX;
		m_originY = originY;
		m_originZ = originZ;
		for(auto& [key, batch] : m_batches) WriteBatchConstants(key, batch);
		if(dy != 0.0f) m_far.clear();      // 高さを中に持っているので、作り直しを待つ
		for(auto& [key, tile] : m_far) WriteFarConstants(key, tile);
		m_maskChanged = true;
	}
	m_originChanged = false;
	voxel::StreamResults results = streamer.Take();
	std::set<voxel::CubeKey> changed;
	const auto drop = [&](const voxel::CubeKey& cube){
		const voxel::CubeKey key = BatchOf(cube);
		if(const auto at = m_batches.find(key); at != m_batches.end() && at->second.cubes.erase(cube)) changed.insert(key);
	};
	if(!results.removed.empty() || !results.removedColumns.empty()){
		const std::set<voxel::CubeKey> removed(results.removed.begin(), results.removed.end());
		const std::set<voxel::ColumnKey> columns(results.removedColumns.begin(), results.removedColumns.end());
		for(const voxel::CubeKey& key : removed) drop(key);
		for(const voxel::ColumnKey& key : columns) m_maskChanged |= m_columns.erase(key) > 0;
		std::erase_if(m_waiting, [&](const voxel::CubeResult& result){ return result.mesh ? removed.contains(result.key) : columns.contains({result.key.x, result.key.z}); });
	}
	for(voxel::CubeResult& result : results.cubes) m_waiting.push_back(std::move(result));
	for(voxel::FarResult& result : results.tiles) m_waitingFar.push_back(std::move(result));
	std::size_t cubes = 0, batches = 0;
	for(; cubes < m_waiting.size(); ++cubes){
		voxel::CubeResult& result = m_waiting[cubes];
		if(!result.mesh){
			m_maskChanged |= m_columns.insert({result.key.x, result.key.z}).second;
			continue;
		}
		if(result.mesh->Empty()){ drop(result.key); continue; }
		const voxel::CubeKey key = BatchOf(result.key);
		if(!changed.contains(key)){
			if(!all && (batches >= kBatchesPerFrame || cubes >= kCubesPerFrame)) break;
			++batches;
			changed.insert(key);
		}
		Batch& batch = m_batches[key];
		batch.grass = result.grass;
		batch.foliage = result.foliage;
		batch.climate = result.climate;
		batch.cubes[result.key] = std::move(result.mesh);
	}
	m_waiting.erase(m_waiting.begin(), m_waiting.begin() + static_cast<std::ptrdiff_t>(cubes));
	for(const voxel::CubeKey& key : changed){
		const auto at = m_batches.find(key);
		if(at == m_batches.end()) continue;
		if(at->second.cubes.empty()) m_batches.erase(at);
		else BuildBatch(key, at->second);
	}
	const std::size_t tiles = all ? m_waitingFar.size() : (std::min)(m_waitingFar.size(), std::size_t{3});
	for(std::size_t n = 0; n < tiles; ++n) UploadFar(std::move(m_waitingFar[n]));
	if(tiles > 0){
		m_waitingFar.erase(m_waitingFar.begin(), m_waitingFar.begin() + static_cast<std::ptrdiff_t>(tiles));
		const std::set<voxel::FarKey> wanted = streamer.WantedFar();
		std::erase_if(m_far, [&](const auto& item){ return !wanted.contains(item.first); });
	}
	m_anyWater = std::any_of(m_batches.begin(), m_batches.end(), [](const auto& item){ return item.second.water.count > 0; }) || std::any_of(m_far.begin(), m_far.end(), [](const auto& item){ return item.second.water; });
}

void VoxelRenderer::UpdateMask(ID3D11DeviceContext* dc){
	if(!m_maskChanged) return;
	m_maskChanged = false;
	std::fill(m_maskPixels.begin(), m_maskPixels.end(), std::uint8_t{0});
	for(const voxel::ColumnKey& key : m_columns) m_maskPixels[static_cast<std::size_t>((key.z + m_originZ / kChunk) & 255) * kMaskSize + static_cast<std::size_t>((key.x + m_originX / kChunk) & 255)] = 255;
	dc->UpdateSubresource(m_maskTexture.Get(), 0, nullptr, m_maskPixels.data(), kMaskSize, 0);
}

VoxelRenderer::ViewConstants VoxelRenderer::MakeConstants(const RenderPassContext& view, const VoxelWorldComponent& settings, std::uint32_t contextID, std::uint32_t entity,
	std::uint32_t width, std::uint32_t height, const voxel::Streamer& streamer) const {
	ViewConstants c{};
	const XMMATRIX matrix = view.viewMatrix * view.projectionMatrix;
	XMStoreFloat4x4(&c.viewProjection, XMMatrixTranspose(matrix));
	XMStoreFloat4x4(&c.inverse, XMMatrixTranspose(XMMatrixInverse(nullptr, matrix)));
	c.camera = {view.CameraPosition.x, view.CameraPosition.y, view.CameraPosition.z, PostGraphRenderer::Instance().Time()};
	const float direction = XMConvertToRadians(settings.windDirection);
	c.wind = {std::sin(direction), std::cos(direction), settings.wind, settings.plantDistance};
	c.screen = {1.0f / static_cast<float>((std::max)(width, 1u)), 1.0f / static_cast<float>((std::max)(height, 1u)), std::floor(c.camera.x / kChunk), std::floor(c.camera.z / kChunk)};
	c.object = {contextID, entity, 1u, MATERIAL_FLAG_USE_ENVIRONMENT_MAP};
	// 赤い光ほど早く吸われる。透明度の深さで、緑の光がおよそ 1/8 になる。
	const float absorb = 2.0f / (std::max)(settings.waterClarity, 0.1f);
	c.water = {absorb * 2.1f, absorb, absorb * 0.85f, settings.waves};
	// 水に浸かったスラブや階段の隙間も、水の中になる。
	const float ex = std::floor(c.camera.x), ey = std::floor(c.camera.y), ez = std::floor(c.camera.z);
	const voxel::BlockId around = streamer.LiquidAt({static_cast<int>(ex) - m_originX, static_cast<int>(ey) - m_originY, static_cast<int>(ez) - m_originZ}, c.camera.x - ex, c.camera.y - ey, c.camera.z - ez);
	c.waterColor = {settings.waterColor[0], settings.waterColor[1], settings.waterColor[2], around ? 1.0f : 0.0f};
	if(const voxel::Block& liquid = m_rules.Of(around); around && liquid.light > 0.0f) c.waterColor = {liquid.mapColor[0] * liquid.light * 0.4f, liquid.mapColor[1] * liquid.light * 0.4f, liquid.mapColor[2] * liquid.light * 0.4f, 2.0f};
	const float texels = m_rules.texels <= 64 ? static_cast<float>(m_rules.texels) : 0.0f;
	c.drift = {settings.drift[0], settings.drift[1], settings.cloudDrift[0], settings.cloudDrift[1]};
	c.season = {settings.season - std::floor(settings.season), std::clamp(settings.rain, 0.0f, 1.0f), settings.bladeDistance * (render::CurrentQuality().ambientOcclusion ? 1.0f : 0.6f), std::clamp(settings.bladeDensity, 0.0f, 1.0f)};
	c.press = {settings.press[0], settings.press[1], settings.press[2], settings.press[3]};
	c.cloud = {settings.cloudHeight, 52.0f, 16.0f, std::clamp(settings.clouds, 0.0f, 1.0f)};
	// カメラのいる土地の気候は、一番近いまとまりから。
	const Batch* here = nullptr;
	float nearest = 1.0e9f, temperature = 0.3f, humidity = 0.5f;
	for(const auto& [key, batch] : m_batches){
		const float dx = (static_cast<float>(key.x) + 0.5f) * kWideMetres + static_cast<float>(m_originX) - c.camera.x, dz = (static_cast<float>(key.z) + 0.5f) * kWideMetres + static_cast<float>(m_originZ) - c.camera.z;
		if(const float distance = dx * dx + dz * dz; distance < nearest){ nearest = distance; here = &batch; }
	}
	if(here){
		temperature = humidity = 0.0f;
		for(const auto& corner : here->climate){ temperature += corner[0] * 0.25f; humidity += corner[1] * 0.25f; }
	}
	namespace weather = voxel::weather;
	humidity = weather::Moisture(humidity, temperature, c.season.x);
	c.here = {humidity, weather::Temperature(temperature, c.season.x), weather::LeafFall(c.season.x) * (0.1f + 0.9f * weather::Seasonal(temperature)), 0.0f};
	const float local = weather::RainAt(weather::Field(c.camera.x, c.camera.z, {c.drift.z, c.drift.w, c.season.y}), c.season.y, humidity), melted = c.here.y < weather::kSnowBelow ? 0.0f : local;
	c.look = {texels, settings.pixelLight ? (texels > 0.0f ? texels : 16.0f) : 0.0f, std::clamp((std::max)(settings.wetness, melted), 0.0f, 1.0f), melted};
	return c;
}

void VoxelRenderer::UpdateRain(const voxel::Streamer& streamer, const XMFLOAT4& camera){
	// 初めの 1 回は全部、その後は 1 Frame に 2 行ずつ。
	const int rows = m_rainReady ? 2 : static_cast<int>(kRainSide), side = static_cast<int>(kRainSide);
	const int x0 = static_cast<int>(std::floor(camera.x)) - side / 2, z0 = static_cast<int>(std::floor(camera.z)) - side / 2;
	for(int row = 0; row < rows; ++row, m_rainNext = (m_rainNext + 1) % side) for(int n = 0; n < side; ++n){
		const int x = x0 + n, z = z0 + m_rainNext;
		const std::size_t at = static_cast<std::size_t>((z & (side - 1)) * side + (x & (side - 1))) * 2;
		const float top = streamer.SurfaceHeight(x - m_originX, z - m_originZ);
		const voxel::Block& block = m_rules.blocks[streamer.GetBlock(x - m_originX, static_cast<int>(std::ceil(top)) - 1, z - m_originZ).value_or(voxel::kAir)];
		m_rainHeights[at] = top + static_cast<float>(m_originY);
		m_rainHeights[at + 1] = block.shape == voxel::BlockShape::Leaves && block.tint == voxel::BlockTint::Foliage ? 1.0f : 0.0f;
	}
	m_rainReady = true;
}

// 落ちている物などの箱と札。
void VoxelRenderer::DrawProps(ID3D11DeviceContext* dc, bool shadow){
	if(props.empty()) return;
	const UINT count = (std::min)(static_cast<UINT>(props.size()), kMaxProps);
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(dc->Map(m_propBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
	std::copy_n(props.data(), count, static_cast<Prop*>(mapped.pData));
	dc->Unmap(m_propBuffer.Get(), 0);
	EnsureIndices(count * 6);
	// 草の色は、近くのまとまりの物を借りる。
	if(!m_batches.empty()){
		const auto near_ = m_batches.lower_bound(BatchOf({voxel::FloorDiv(static_cast<int>(std::floor(props[0].position.x)) - m_originX, kChunk), voxel::FloorDiv(static_cast<int>(std::floor(props[0].position.y)) - m_originY, kChunk), voxel::FloorDiv(static_cast<int>(std::floor(props[0].position.z)) - m_originZ, kChunk)}));
		const Batch& batch = near_ == m_batches.end() ? m_batches.begin()->second : near_->second;
		dc->VSSetConstantBuffers(kChunkSlot, 1, batch.constants.GetAddressOf());
		dc->PSSetConstantBuffers(kChunkSlot, 1, batch.constants.GetAddressOf());
	}
	dc->VSSetShaderResources(4, 1, m_propView.GetAddressOf());
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	Use(dc, ItemVS, shadow ? -1 : ItemPS);
	dc->DrawIndexed(count * 36, 0, 0);
}

bool VoxelRenderer::HasRain(const ViewConstants& c){
	if(c.season.y <= 0.0f) return false;
	for(int n = 0; n < 9; ++n) if(voxel::weather::RainAt(voxel::weather::Field(c.camera.x + static_cast<float>(n % 3 - 1) * 18.0f, c.camera.z + static_cast<float>(n / 3 - 1) * 18.0f, {c.drift.z, c.drift.w, c.season.y}), c.season.y, c.here.x) > 0.0f) return true;
	return false;
}

// 近くの草の面に、葉を生やす。離れるほど本数を減らし、その分だけ太くする (太さは Shader)。
void VoxelRenderer::DrawBlades(ID3D11DeviceContext* dc, const ViewConstants& constants, const XMMATRIX& matrix){
	const float reach = constants.season.z, density = constants.season.w;
	if(reach <= 1.0f || density <= 0.0f) return;
	for(BladeRing& ring : m_blades) ring.tiles.clear();
	for(const auto& [key, batch] : m_batches){
		if(batch.blades.empty() || Distance(batch.all, constants.camera) > reach || Outside(batch.all, matrix)) continue;
		const float x = static_cast<float>(key.x * kWideMetres + m_originX), y = static_cast<float>(key.y * kTallMetres + m_originY), z = static_cast<float>(key.z * kWideMetres + m_originZ);
		for(BladeTile tile : batch.blades){
			tile.at = {tile.at.x + x, tile.at.y + y, tile.at.z + z};
			const float dx = tile.at.x + 0.5f - constants.camera.x, dy = tile.at.y - constants.camera.y, dz = tile.at.z + 0.5f - constants.camera.z, distance = std::sqrt(dx * dx + dy * dy + dz * dz);
			if(distance > reach) continue;
			const Box box{{tile.at.x - 0.4f, tile.at.y, tile.at.z - 0.4f}, {tile.at.x + 1.4f, tile.at.y + 0.8f, tile.at.z + 1.4f}};
			if(Outside(box, matrix)) continue;
			// 6 m までは全部。その先は距離に合わせてなめらかに減り、終わりの 1/4 で消える。
			const float share = (std::min)(1.0f, 7.0f / (std::max)(distance, 1.0f)), end = std::clamp((reach - distance) / (reach * 0.25f), 0.0f, 1.0f);
			tile.density = share * end * density;
			const std::size_t ring = tile.density > 0.5f ? 0 : tile.density > 0.25f ? 1 : 2;
			tile.segments = ring == 0 ? 3 : 2;
			if(tile.density > 0.01f && m_blades[ring].tiles.size() < kBladeTiles) m_blades[ring].tiles.push_back(tile);
		}
	}
	EnsureIndices(kBlades * 3);
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	dc->RSSetState(m_twoSided.Get());
	Use(dc, BladeVS, BladePS);
	for(std::size_t n = 0; n < m_blades.size(); ++n){
		BladeRing& ring = m_blades[n];
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if(ring.tiles.empty() || FAILED(dc->Map(ring.buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
		std::copy(ring.tiles.begin(), ring.tiles.end(), static_cast<BladeTile*>(mapped.pData));
		dc->Unmap(ring.buffer.Get(), 0);
		dc->VSSetShaderResources(4, 1, ring.view.GetAddressOf());
		dc->DrawIndexedInstanced((kBlades >> n) * ring.tiles[0].segments * 6, static_cast<UINT>(ring.tiles.size()), 0, 0, 0);
	}
}

void VoxelRenderer::DrawClouds(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* depth){
	Bind(dc, constants);
	dc->OMSetDepthStencilState(m_depthOff.Get(), 0);
	dc->RSSetState(m_twoSided.Get());
	// 先に、カメラの周りの雲の地図を描く。
	ComPtr<ID3D11RenderTargetView> target;
	D3D11_VIEWPORT viewport{};
	UINT viewports = 1;
	dc->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
	dc->RSGetViewports(&viewports, &viewport);
	const CD3D11_VIEWPORT whole(0.0f, 0.0f, 512.0f, 512.0f);
	dc->OMSetRenderTargets(1, m_cloudTarget.GetAddressOf(), nullptr);
	dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	dc->RSSetViewports(1, &whole);
	Use(dc, ScreenVS, CloudMapPS);
	dc->Draw(3, 0);
	dc->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
	dc->RSSetViewports(1, &viewport);

	dc->PSSetShaderResources(6, 1, &depth);
	dc->PSSetShaderResources(8, 1, m_cloudMap.GetAddressOf());
	dc->PSSetSamplers(1, 1, m_clamp.GetAddressOf());
	dc->PSSetSamplers(3, 1, m_wrap.GetAddressOf());
	dc->OMSetBlendState(m_overlay.Get(), nullptr, 0xffffffff);
	Use(dc, ScreenVS, CloudPS);
	dc->Draw(3, 0);
	ID3D11ShaderResourceView* const none = nullptr;
	dc->PSSetShaderResources(8, 1, &none);
}

void VoxelRenderer::DrawRain(ID3D11DeviceContext* dc, const ViewConstants& constants){
	if(!m_rainReady) return;
	dc->UpdateSubresource(m_rainTexture.Get(), 0, nullptr, m_rainHeights.data(), kRainSide * sizeof(float) * 2, 0);
	EnsureIndices(kRainDrops + kLeafDrops);
	Bind(dc, constants);
	dc->VSSetShaderResources(4, 1, m_rainFloor.GetAddressOf());
	dc->PSSetSamplers(3, 1, m_wrap.GetAddressOf());
	dc->OMSetBlendState(m_overlay.Get(), nullptr, 0xffffffff);
	dc->OMSetDepthStencilState(m_depthRead.Get(), 0);
	dc->RSSetState(m_twoSided.Get());
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	Use(dc, RainVS, RainPS);
	if(HasRain(constants)) dc->DrawIndexed(kRainDrops * 6, 0, 0);
	if(HasLeaves(constants)) dc->DrawIndexed(kLeafDrops * 6, kRainDrops * 6, 0);
}

void VoxelRenderer::Bind(ID3D11DeviceContext* dc, const ViewConstants& constants){
	dc->UpdateSubresource(m_viewBuffer.Get(), 0, nullptr, &constants, 0, 0);
	dc->VSSetConstantBuffers(kViewSlot, 1, m_viewBuffer.GetAddressOf());
	dc->PSSetConstantBuffers(kViewSlot, 1, m_viewBuffer.GetAddressOf());
	dc->IASetInputLayout(nullptr);
	dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ID3D11ShaderResourceView* const vertexViews[] = {m_colors.Get(), m_details.Get(), m_surfaces.Get()};
	dc->VSSetShaderResources(1, 3, vertexViews);
	dc->VSSetSamplers(0, 1, m_sampler.GetAddressOf());
	ID3D11ShaderResourceView* const views[] = {m_colors.Get(), m_details.Get(), m_surfaces.Get(), m_mask.Get()};
	dc->PSSetShaderResources(1, 4, views);
	dc->PSSetSamplers(0, 1, m_sampler.GetAddressOf());
}

void VoxelRenderer::Use(ID3D11DeviceContext* dc, Shader vertex, int pixel) const {
	dc->VSSetShader(m_vertexShaders[vertex]->m_VertexShader.Get(), nullptr, 0);
	dc->PSSetShader(pixel < 0 ? nullptr : m_pixelShaders[static_cast<std::size_t>(pixel)]->m_PixelShader.Get(), nullptr, 0);
}

void VoxelRenderer::DrawRange(ID3D11DeviceContext* dc, const Batch& batch, const Range& range, UINT perQuad) const {
	dc->VSSetConstantBuffers(kChunkSlot, 1, batch.constants.GetAddressOf());
	dc->VSSetShaderResources(0, 1, batch.view.GetAddressOf());
	dc->DrawIndexed(range.count * perQuad * 6, range.start * perQuad * 6, 0);
}

bool VoxelRenderer::FarReady(const voxel::FarKey& key) const {
	return m_far.contains(key);
}

// 細かい 4 枚がそろっている所だけ、細かい方を描く。
void VoxelRenderer::CollectFar(const voxel::FarKey& key, const XMFLOAT4& camera, const XMMATRIX& matrix, std::vector<const Far*>& out) const {
	const auto found = m_far.find(key);
	if(found == m_far.end() || Outside(found->second.box, matrix)) return;
	const double size = static_cast<double>(key.step) * voxel::kFarCells;
	const bool split = key.step > voxel::Streamer::kFarLeaf && voxel::Streamer::FarDistance(key, camera.x - m_originX, camera.z - m_originZ) <= size * voxel::Streamer::kFarSplit;
	if(split){
		std::array<voxel::FarKey, 4> children;
		for(int n = 0; n < 4; ++n) children[static_cast<std::size_t>(n)] = {key.step / 2, key.x * 2 + (n & 1), key.z * 2 + (n >> 1)};
		// 近くのチャンクに隠れる所は、初めから作られない。
		const auto hidden = [&](const voxel::FarKey& child){
			const int cells = child.step * voxel::kFarCells / kChunk;
			for(int z = 0; z < cells; ++z) for(int x = 0; x < cells; ++x) if(!m_columns.contains({child.x * cells + x, child.z * cells + z})) return false;
			return true;
		};
		if(std::all_of(children.begin(), children.end(), [&](const voxel::FarKey& child){ return FarReady(child) || hidden(child); })){
			for(const voxel::FarKey& child : children) CollectFar(child, camera, matrix, out);
			return;
		}
	}
	out.push_back(&found->second);
}

void VoxelRenderer::DrawGBuffer(ID3D11DeviceContext* dc, const ViewConstants& constants){
	const XMMATRIX matrix = XMMatrixTranspose(XMLoadFloat4x4(&constants.viewProjection));
	UpdateMask(dc);
	Bind(dc, constants);
	dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	dc->OMSetDepthStencilState(m_depthWrite.Get(), GBufferMaterialStencilRef(constants.object.z));
	dc->RSSetState(m_cull.Get());
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);

	// 手前から描いて、隠れる所の計算を省く。
	struct Item { float distance; const Batch* batch; bool lit; };
	std::vector<Item> items;
	for(const auto& [key, batch] : m_batches){
		if(!batch.view || Outside(batch.all, matrix)) continue;
		items.push_back({Distance(batch.all, constants.camera), &batch, !Outside(batch.lit, matrix)});
	}
	std::sort(items.begin(), items.end(), [](const Item& a, const Item& b){ return a.distance < b.distance; });
	UseBody(dc, nullptr);
	Use(dc, SolidVS, SolidPS);
	for(const Item& item : items) if(item.lit && item.batch->opaque.count) DrawRange(dc, *item.batch, item.batch->opaque);
	for(const Item& item : items) if(item.batch->dark.count && item.distance < kDarkDistance) DrawRange(dc, *item.batch, item.batch->dark);
	Use(dc, SolidVS, LeafPS);
	for(const Item& item : items) if(item.lit && item.batch->leaves.count) DrawRange(dc, *item.batch, item.batch->leaves);
	dc->RSSetState(m_twoSided.Get());
	Use(dc, CardVS, CardPS);
	for(const Item& item : items) if(item.batch->cards.count && item.distance < constants.wind.w) DrawRange(dc, *item.batch, item.batch->cards, 2);

	bool moved = false;
	for(const auto& [id, body] : m_bodies){
		if(body.parts.empty() || Outside(body.box, matrix)) continue;
		moved = true;
		Pose pose = body.pose;
		if(id == m_marked) pose.mark = {static_cast<float>(m_markCell[0] + m_originX), static_cast<float>(m_markCell[1] + m_originY), static_cast<float>(m_markCell[2] + m_originZ), m_markProgress};
		UseBody(dc, &pose);
		dc->RSSetState(m_cull.Get());
		Use(dc, SolidVS, SolidPS);
		for(const auto& [key, part] : body.parts) for(const Range* range : {&part.opaque, &part.dark}) if(range->count) DrawRange(dc, part, *range);
		Use(dc, SolidVS, LeafPS);
		for(const auto& [key, part] : body.parts) if(part.leaves.count) DrawRange(dc, part, part.leaves);
		dc->RSSetState(m_twoSided.Get());
		Use(dc, CardVS, CardPS);
		for(const auto& [key, part] : body.parts) if(part.cards.count && Distance(body.box, constants.camera) < constants.wind.w) DrawRange(dc, part, part.cards, 2);
	}
	if(moved) UseBody(dc, nullptr);

	DrawBlades(dc, constants, matrix);
	DrawProps(dc, false);

	std::vector<const Far*> tiles;
	for(const auto& [key, tile] : m_far) if(key.step == voxel::Streamer::kFarRoot) CollectFar(key, constants.camera, matrix, tiles);
	dc->RSSetState(m_twoSided.Get());
	dc->IASetIndexBuffer(m_farIndices.Get(), DXGI_FORMAT_R16_UINT, 0);
	Use(dc, FarVS, FarPS);
	for(const Far* tile : tiles){
		dc->VSSetConstantBuffers(kChunkSlot, 1, tile->constants.GetAddressOf());
		dc->VSSetShaderResources(0, 1, tile->view.GetAddressOf());
		dc->DrawIndexed(m_farIndexCount, 0, 0);
	}
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	Use(dc, FarTreeVS, FarTreePS);
	dc->VSSetShaderResources(4, 1, m_mask.GetAddressOf());
	dc->VSSetShaderResources(5, 1, m_treeShapes.GetAddressOf());
	for(const Far* tile : tiles) if(tile->treeCount){
		dc->VSSetConstantBuffers(kChunkSlot, 1, tile->constants.GetAddressOf());
		dc->VSSetShaderResources(0, 1, tile->trees.GetAddressOf());
		dc->DrawIndexedInstanced((tile->step <= voxel::Streamer::kFarLeaf ? 11 : 9) * 6, tile->treeCount, 0, 0, 0);     // 幹は近くだけ
	}
}

void VoxelRenderer::DrawShadow(ID3D11DeviceContext* dc, const RenderPassContext& light, const VoxelWorldComponent& settings, bool perspective){
	if(!m_ready || m_batches.empty()) return;
	ViewConstants constants{};
	const XMMATRIX matrix = light.viewMatrix * light.projectionMatrix;
	XMStoreFloat4x4(&constants.viewProjection, XMMatrixTranspose(matrix));
	constants.camera = {light.CameraPosition.x, light.CameraPosition.y, light.CameraPosition.z, PostGraphRenderer::Instance().Time()};
	const float direction = XMConvertToRadians(settings.windDirection);
	constants.wind = {std::sin(direction), std::cos(direction), settings.wind, settings.plantDistance};
	constants.drift = {settings.drift[0], settings.drift[1], settings.cloudDrift[0], settings.cloudDrift[1]};
	constants.season = {settings.season - std::floor(settings.season), settings.rain, 0.0f, 0.0f};
	std::vector<const Batch*> chunks;
	for(const auto& [key, chunk] : m_batches) if(chunk.view && !Outside(perspective ? chunk.all : chunk.lit, matrix, !perspective)) chunks.push_back(&chunk);
	if(chunks.empty()) return;

	ComPtr<ID3D11RasterizerState> rasterizer;
	dc->RSGetState(rasterizer.GetAddressOf());
	D3D11_PRIMITIVE_TOPOLOGY topology{};
	dc->IAGetPrimitiveTopology(&topology);
	ComPtr<ID3D11SamplerState> sampler;
	dc->PSGetSamplers(0, 1, sampler.GetAddressOf());
	Bind(dc, constants);
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	UseBody(dc, nullptr);
	Use(dc, SolidVS, -1);
	for(const Batch* chunk : chunks){
		if(chunk->opaque.count) DrawRange(dc, *chunk, chunk->opaque);
		// 洞窟の中のたいまつの影。
		if(perspective && chunk->dark.count) DrawRange(dc, *chunk, chunk->dark);
	}
	Use(dc, SolidVS, ShadowPS);
	for(const Batch* chunk : chunks) if(chunk->leaves.count) DrawRange(dc, *chunk, chunk->leaves);
	// 細かい影が映る範囲 (近くの分割) だけ、草花と葉のはみ出しも落とす。
	XMFLOAT4X4 projection;
	XMStoreFloat4x4(&projection, light.projectionMatrix);
	if(perspective || projection._11 > 2.0f / 70.0f){
		D3D11_RASTERIZER_DESC desc{};
		if(rasterizer) rasterizer->GetDesc(&desc);
		else{ desc.FillMode = D3D11_FILL_SOLID; desc.DepthClipEnable = TRUE; }
		desc.CullMode = D3D11_CULL_NONE;
		ComPtr<ID3D11RasterizerState> open;
		m_context->graphics->GetDevice()->CreateRasterizerState(&desc, open.GetAddressOf());      // 同じ設定なら D3D が同じ物を返す
		dc->RSSetState(open.Get());
		Use(dc, CardVS, ShadowPS);
		for(const Batch* chunk : chunks) if(chunk->cards.count) DrawRange(dc, *chunk, chunk->cards, 2);
		DrawProps(dc, true);
	}
	for(const auto& [id, body] : m_bodies){
		if(body.parts.empty() || Outside(body.box, matrix, !perspective)) continue;
		UseBody(dc, &body.pose);
		dc->RSSetState(rasterizer.Get());
		Use(dc, SolidVS, -1);
		for(const auto& [key, part] : body.parts) for(const Range* range : {&part.opaque, &part.dark}) if(range->count) DrawRange(dc, part, *range);
		Use(dc, SolidVS, ShadowPS);
		for(const auto& [key, part] : body.parts) if(part.leaves.count) DrawRange(dc, part, part.leaves);
	}
	dc->RSSetState(rasterizer.Get());
	dc->IASetPrimitiveTopology(topology);
	dc->PSSetSamplers(0, 1, sampler.GetAddressOf());
	ID3D11ShaderResourceView* const none[5]{};
	dc->VSSetShaderResources(0, 5, none);
	dc->PSSetShaderResources(0, 5, none);
}

void VoxelRenderer::DrawWater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* position){
	const XMMATRIX matrix = XMMatrixTranspose(XMLoadFloat4x4(&constants.viewProjection));
	Bind(dc, constants);
	ID3D11ShaderResourceView* const views[] = {color, position};
	dc->PSSetShaderResources(5, 2, views);
	dc->PSSetSamplers(1, 1, m_clamp.GetAddressOf());
	dc->PSSetSamplers(3, 1, m_wrap.GetAddressOf());
	dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	dc->OMSetDepthStencilState(m_depthWrite.Get(), GBufferMaterialStencilRef(constants.object.z));
	dc->RSSetState(m_twoSided.Get());
	Use(dc, WaterVS, WaterPS);
	dc->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
	for(const auto& [key, chunk] : m_batches) if(chunk.water.count && !Outside(chunk.all, matrix)) DrawRange(dc, chunk, chunk.water);
	std::vector<const Far*> tiles;
	for(const auto& [key, tile] : m_far) if(key.step == voxel::Streamer::kFarRoot) CollectFar(key, constants.camera, matrix, tiles);
	Use(dc, FarWaterVS, WaterPS);
	dc->IASetIndexBuffer(m_farIndices.Get(), DXGI_FORMAT_R16_UINT, 0);
	for(const Far* tile : tiles) if(tile->water){
		dc->VSSetConstantBuffers(kChunkSlot, 1, tile->constants.GetAddressOf());
		dc->VSSetShaderResources(0, 1, tile->view.GetAddressOf());
		dc->DrawIndexed(m_farIndexCount, 0, 0);
	}
}

void VoxelRenderer::DrawUnderwater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* depth){
	Bind(dc, constants);
	dc->PSSetShaderResources(6, 1, &depth);
	dc->PSSetSamplers(3, 1, m_wrap.GetAddressOf());
	dc->OMSetBlendState(m_overlay.Get(), nullptr, 0xffffffff);
	dc->OMSetDepthStencilState(m_depthOff.Get(), 0);
	dc->RSSetState(m_twoSided.Get());
	Use(dc, ScreenVS, UnderwaterPS);
	dc->Draw(3, 0);
}
