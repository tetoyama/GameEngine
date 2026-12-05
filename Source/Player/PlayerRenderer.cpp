// =======================================================================
//
// PlayerRenderer.cpp
//
// =======================================================================
#include "Player/PlayerRenderer.h"

#include "Service/Graphics/RHI/RHIInterfaces.h"
#include "Service/Graphics/RHI/RHIRenderGraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace player {
using namespace RHI;

namespace {

void Require(bool ok, const char* message){ if(!ok) throw std::runtime_error(message); }

template<typename T>
std::span<const std::byte> Bytes(const T& value){ return std::as_bytes(std::span(&value, 1)); }

constexpr uint32_t kShadowSize = 2048;
constexpr Format kGBufferFormats[5] = {
	Format::RGBA16_Float,  // GBufferA: Albedo
	Format::RGBA16_Float,  // GBufferB: Normal
	Format::RGBA32_Float,  // GBufferC: World Position (16F では 100m 超で精度不足)
	Format::RGBA16_Float,  // GBufferD: Material
	Format::RGBA16_Float,  // GBufferE: Emissive
};
constexpr Format kSceneColorFormat = Format::RGBA16_Float;
constexpr Format kOutputFormat = Format::RGBA8_UNorm;

// HLSL の cbuffer と同じ並び (float4 / float4x4 のみ = DXIL / SPIR-V / MSL で同一 Layout)。
struct ObjectVS {
	Matrix world;
	Matrix viewProjection;
	Float4 uvTransform;
};
struct MaterialPS {
	Float4 baseColor;
	Float4 materialParams;
	Float4 emissive;
	Float4 flags;
};
struct LightingPS {
	Float4 cameraPosition;
	Float4 lightDirection;
	Float4 lightColor;
	Float4 lightAmbient;
	Matrix lightViewProjection;
	Float4 shadowParams;
	Float4 clearColor;
};
static_assert(sizeof(ObjectVS) == 144 && sizeof(MaterialPS) == 64 && sizeof(LightingPS) == 160);

struct Target {
	TextureHandle texture;
	TextureViewHandle attachment, sample;
	Format format = Format::Unknown;
};

struct GpuMesh {
	BufferHandle vertices, indices;
	uint32_t indexCount = 0;
};

struct GpuTexture {
	TextureHandle texture;
	TextureViewHandle view;
};

} // namespace

struct PlayerRenderer::Impl {
	IRHIDevice& device;
	IRHIDevice::LifetimeToken lifetime;
	ShaderSource shaderSource;
	std::vector<ShaderHandle> shaders;
	std::vector<PipelineStateHandle> pipelines;
	std::vector<GpuMesh> meshes{ GpuMesh{} };          // index 0 = invalid
	std::vector<GpuTexture> textures{ GpuTexture{} };  // index 0 = 白
	BufferHandle objectBuffer, materialBuffer, lightingBuffer;
	SamplerHandle pointClamp, linearClamp, linearRepeat;
	ShaderHandle fullscreenVS, outputPS;
	PipelineStateHandle gbufferPipeline, shadowPipeline, lightingPipeline, outputPipeline, presentPipeline;
	Format presentFormat = Format::Unknown;
	std::array<Target, 5> gbuffer{};
	Target sceneDepth, shadow, sceneColor, output;
	// SceneOverlay (Effekseer) 用のコピー。Overlay がある間だけ作る。
	SceneOverlay* overlay = nullptr;
	ShaderHandle copyPS;
	PipelineStateHandle copyDepthPipeline, copyColorPipeline;
	Target overlayDepth, overlayBackground;
	bool overlayInitialized = false;
	uint32_t width = 0, height = 0;
	bool targetsInitialized = false;
	std::unique_ptr<IRHIFence> fence;
	uint64_t submitted = 0;
	RendererStats stats;

	Impl(IRHIDevice& d, ShaderSource source) : device(d), lifetime(d.GetLifetimeToken()), shaderSource(std::move(source)) {}

	~Impl(){
		if(lifetime.expired()) return;
		device.WaitIdle();
		DestroyTargets();
		DestroyTarget(shadow);
		for(auto p : pipelines) device.DestroyPipelineState(p);
		for(auto s : shaders) device.DestroyShader(s);
		for(auto& m : meshes){ if(m.vertices) device.DestroyBuffer(m.vertices); if(m.indices) device.DestroyBuffer(m.indices); }
		for(auto& t : textures){ if(t.view) device.DestroyTextureView(t.view); if(t.texture) device.DestroyTexture(t.texture); }
		for(auto b : { objectBuffer, materialBuffer, lightingBuffer }) if(b) device.DestroyBuffer(b);
		for(auto s : { pointClamp, linearClamp, linearRepeat }) if(s) device.DestroySampler(s);
		if(fence) device.DestroyFence(fence->GetHandle());
	}

	void WaitFrame(){
		// WebGPU (Browser) は Main Thread で GPU 完了を待てない。Uniform は Backend が Draw ごとに複製し、
		// Queue の順序で前 Frame の後に実行されるので待たなくても正しい。
		if(!device.GetCapabilities().supportsBlockingHostWait) return;
		if(submitted) Require(fence->Wait(submitted, 10'000'000'000ull), "GPU frame completion timed out");
	}

	ShaderHandle LoadShader(const char* name, ShaderStage stage, uint32_t textureCount, uint32_t uniforms){
		ShaderDesc desc;
		desc.stage = stage;
		desc.sampledTextures = textureCount;
		desc.uniformBuffers = uniforms;
		desc.debugName = name;
		std::string extension;
		switch(device.GetBackendType()){
		case BackendType::Direct3D12: extension = ".dxil"; desc.codeFormat = ShaderDesc::CodeFormat::DXIL; desc.entryPoint = "main"; break;
		case BackendType::Vulkan: extension = ".spv"; desc.codeFormat = ShaderDesc::CodeFormat::SPIRV; desc.entryPoint = "main"; break;
		case BackendType::Metal: extension = ".msl"; desc.codeFormat = ShaderDesc::CodeFormat::MetalSource; desc.entryPoint = "main0"; break;
		case BackendType::WebGPU: extension = ".wgsl"; desc.codeFormat = ShaderDesc::CodeFormat::WGSL; desc.entryPoint = "main"; break;
		default: throw std::runtime_error("Portable shaders do not support the selected backend");
		}
		auto bytes = shaderSource(std::string(name) + extension);
		if(!bytes) throw std::runtime_error(std::string("Missing portable shader: ") + name + extension);
		if(desc.codeFormat == ShaderDesc::CodeFormat::MetalSource) bytes->push_back(std::byte{ 0 });
		const ShaderHandle handle = device.CreateShader(desc, *bytes);
		if(!handle) throw std::runtime_error(std::string("Shader creation failed: ") + name);
		shaders.push_back(handle);
		return handle;
	}

	PipelineStateHandle CreatePipeline(const PipelineStateDesc& desc, const char* name){
		const PipelineStateHandle handle = device.CreatePipelineState(desc);
		if(!handle) throw std::runtime_error(std::string("Pipeline creation failed: ") + name);
		pipelines.push_back(handle);
		return handle;
	}

	PipelineStateDesc FullscreenPipeline(ShaderHandle pixel, Format format){
		PipelineStateDesc desc;
		desc.vertexShader = fullscreenVS;
		desc.pixelShader = pixel;
		desc.depthStencil.depthEnable = false;
		desc.depthStencil.depthWriteEnable = false;
		desc.rasterizer.cullMode = CullMode::None;
		desc.renderTargets.colorAttachmentCount = 1;
		desc.renderTargets.colorFormats[0] = format;
		return desc;
	}

	BufferHandle Uniforms(uint32_t size){
		BufferDesc desc;
		desc.byteSize = size;
		desc.bindFlags = BufferBindFlags::Constant;
		const BufferHandle handle = device.CreateBuffer(desc);
		Require(bool(handle), "Uniform buffer creation failed");
		return handle;
	}

	SamplerHandle Sampler(FilterMode filter, SamplerAddressMode address){
		SamplerDesc desc;
		desc.minFilter = desc.magFilter = filter;
		desc.mipmapMode = MipmapMode::Nearest;
		desc.addressU = desc.addressV = desc.addressW = address;
		desc.maxLod = 0.0f;
		const SamplerHandle handle = device.CreateSampler(desc);
		Require(bool(handle), "Sampler creation failed");
		return handle;
	}

	void Initialize(){
		Require(device.GetCapabilities().maximumColorAttachments >= 5, "Renderer requires five color attachments");
		fence = device.CreateFence();
		Require(bool(fence), "Fence creation failed");
		objectBuffer = Uniforms(sizeof(ObjectVS));
		materialBuffer = Uniforms(sizeof(MaterialPS));
		lightingBuffer = Uniforms(sizeof(LightingPS));
		pointClamp = Sampler(FilterMode::Nearest, SamplerAddressMode::ClampToEdge);
		linearClamp = Sampler(FilterMode::Linear, SamplerAddressMode::ClampToEdge);
		linearRepeat = Sampler(FilterMode::Linear, SamplerAddressMode::Repeat);

		ImageData white;
		white.width = white.height = 1;
		white.rgba = { std::byte{ 255 }, std::byte{ 255 }, std::byte{ 255 }, std::byte{ 255 } };
		const TextureId whiteId = CreateTexture(white);
		textures[0] = textures[whiteId];
		textures.pop_back();

		const ShaderHandle geometryVS = LoadShader("Geometry.vert", ShaderStage::Vertex, 0, 1);
		const ShaderHandle gbufferPS = LoadShader("GBuffer.frag", ShaderStage::Pixel, 1, 1);
		const ShaderHandle shadowPS = LoadShader("Shadow.frag", ShaderStage::Pixel, 0, 0);
		fullscreenVS = LoadShader("Fullscreen.vert", ShaderStage::Vertex, 0, 0);
		const ShaderHandle lightingPS = LoadShader("Lighting.frag", ShaderStage::Pixel, 7, 1);
		outputPS = LoadShader("Output.frag", ShaderStage::Pixel, 1, 0);

		PipelineStateDesc geometry;
		geometry.vertexShader = geometryVS;
		geometry.pixelShader = gbufferPS;
		// D3D11 版の Model は閉じた Mesh と内向きの Sky Sphere が混在するため両面を描く。
		geometry.rasterizer.cullMode = CullMode::None;
		geometry.depthStencil.depthEnable = true;
		geometry.depthStencil.depthWriteEnable = true;
		geometry.depthStencil.depthFunction = ComparisonFunc::LessEqual;
		geometry.inputLayout = {
			{ "TEXCOORD", 0, Format::RGB32_Float, 0, static_cast<uint32_t>(offsetof(MeshVertex, position)), false, 0, 0 },
			{ "TEXCOORD", 1, Format::RGB32_Float, 0, static_cast<uint32_t>(offsetof(MeshVertex, normal)), false, 0, 1 },
			{ "TEXCOORD", 2, Format::RG32_Float, 0, static_cast<uint32_t>(offsetof(MeshVertex, texCoord)), false, 0, 2 },
		};
		geometry.vertexBuffers = { { 0, sizeof(MeshVertex), false } };
		geometry.renderTargets.colorAttachmentCount = 5;
		for(uint32_t i = 0; i < 5; ++i) geometry.renderTargets.colorFormats[i] = kGBufferFormats[i];
		geometry.renderTargets.depthStencilFormat = Format::D32_Float;
		gbufferPipeline = CreatePipeline(geometry, "GBuffer");

		PipelineStateDesc shadowDesc = geometry;
		shadowDesc.pixelShader = shadowPS;
		shadowDesc.renderTargets.colorAttachmentCount = 0;
		shadowPipeline = CreatePipeline(shadowDesc, "Shadow");

		lightingPipeline = CreatePipeline(FullscreenPipeline(lightingPS, kSceneColorFormat), "Lighting");
		outputPipeline = CreatePipeline(FullscreenPipeline(outputPS, kOutputFormat), "Output");

		shadow = CreateTarget(kShadowSize, kShadowSize, Format::D32_Float, true, "ShadowAtlas");
	}

	Target CreateTarget(uint32_t w, uint32_t h, Format format, bool depth, const char* name){
		TextureDesc desc;
		desc.width = w; desc.height = h; desc.format = format; desc.debugName = name;
		desc.bindFlags = TextureBindFlags::ShaderResource | (depth ? TextureBindFlags::DepthStencil : TextureBindFlags::RenderTarget);
		Target target;
		target.format = format;
		target.texture = device.CreateTexture(desc);
		Require(bool(target.texture), "Render target creation failed");
		TextureViewDesc view;
		view.texture = target.texture;
		view.type = depth ? TextureViewType::DepthStencil : TextureViewType::RenderTarget;
		target.attachment = device.CreateTextureView(view);
		view.type = TextureViewType::ShaderResource;
		target.sample = device.CreateTextureView(view);
		Require(target.attachment && target.sample, "Render target view creation failed");
		return target;
	}

	void DestroyTarget(Target& target){
		if(target.attachment) device.DestroyTextureView(target.attachment);
		if(target.sample) device.DestroyTextureView(target.sample);
		if(target.texture) device.DestroyTexture(target.texture);
		target = {};
	}

	void DestroyTargets(){
		for(auto& t : gbuffer) DestroyTarget(t);
		DestroyTarget(sceneDepth); DestroyTarget(sceneColor); DestroyTarget(output);
		DestroyTarget(overlayDepth); DestroyTarget(overlayBackground);
		width = height = 0;
		targetsInitialized = false;
		overlayInitialized = false;
	}

	void Resize(uint32_t w, uint32_t h){
		Require(w && h, "Invalid render size");
		const uint32_t limit = device.GetCapabilities().maximumTextureDimension2D;
		w = std::min(w, limit); h = std::min(h, limit);
		if(w == width && h == height) return;
		WaitFrame();
		device.WaitIdle();
		DestroyTargets();
		static constexpr const char* names[5] = { "GBufferA", "GBufferB", "GBufferC", "GBufferD", "GBufferE" };
		for(uint32_t i = 0; i < 5; ++i) gbuffer[i] = CreateTarget(w, h, kGBufferFormats[i], false, names[i]);
		sceneDepth = CreateTarget(w, h, Format::D32_Float, true, "SceneDepth");
		sceneColor = CreateTarget(w, h, kSceneColorFormat, false, "SceneColor");
		output = CreateTarget(w, h, kOutputFormat, false, "PostOutput");
		width = w; height = h;
	}

	MeshId CreateMesh(const MeshData& mesh){
		GpuMesh gpu;
		BufferDesc vertices;
		vertices.byteSize = static_cast<uint32_t>(mesh.vertices.size() * sizeof(MeshVertex));
		vertices.stride = sizeof(MeshVertex);
		vertices.bindFlags = BufferBindFlags::Vertex;
		vertices.usage = ResourceUsage::Immutable;
		gpu.vertices = device.CreateBuffer(vertices, std::as_bytes(std::span(mesh.vertices)));
		BufferDesc indices;
		indices.byteSize = static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t));
		indices.stride = sizeof(uint32_t);
		indices.bindFlags = BufferBindFlags::Index;
		indices.usage = ResourceUsage::Immutable;
		gpu.indices = device.CreateBuffer(indices, std::as_bytes(std::span(mesh.indices)));
		if(!gpu.vertices || !gpu.indices){
			if(gpu.vertices) device.DestroyBuffer(gpu.vertices);
			if(gpu.indices) device.DestroyBuffer(gpu.indices);
			return 0;
		}
		gpu.indexCount = static_cast<uint32_t>(mesh.indices.size());
		meshes.push_back(gpu);
		return static_cast<MeshId>(meshes.size() - 1);
	}

	TextureId CreateTexture(const ImageData& image){
		TextureDesc desc;
		desc.width = image.width; desc.height = image.height;
		desc.format = image.srgb ? Format::RGBA8_UNorm_sRGB : Format::RGBA8_UNorm;
		desc.bindFlags = TextureBindFlags::ShaderResource;
		desc.initialState = ResourceState::ShaderResource;
		GpuTexture gpu;
		gpu.texture = device.CreateTexture(desc, image.rgba, image.width * 4);
		if(!gpu.texture) return 0;
		TextureViewDesc view;
		view.texture = gpu.texture;
		gpu.view = device.CreateTextureView(view);
		if(!gpu.view){ device.DestroyTexture(gpu.texture); return 0; }
		textures.push_back(gpu);
		return static_cast<TextureId>(textures.size() - 1);
	}

	void EnsureOverlayTargets(){
		if(!copyPS){
			copyPS = LoadShader("Copy.frag", ShaderStage::Pixel, 1, 0);
			copyDepthPipeline = CreatePipeline(FullscreenPipeline(copyPS, Format::R32_Float), "Effekseer.CopyDepth");
			copyColorPipeline = CreatePipeline(FullscreenPipeline(copyPS, kSceneColorFormat), "Effekseer.CopyBackground");
		}
		if(!overlayDepth.texture){
			// Soft Particle が Sample する Scene Depth。D32 は Draw 中に Depth Attachment なので R32F へ写す。
			overlayDepth = CreateTarget(width, height, Format::R32_Float, false, "Effekseer.SceneDepth");
			overlayBackground = CreateTarget(width, height, kSceneColorFormat, false, "Effekseer.Background");
			overlayInitialized = false;
		}
	}

	void Bind(IRHICommandList& list, uint32_t slot, TextureViewHandle view, SamplerHandle sampler){
		Require(list.SetTextureView(ShaderStage::Pixel, slot, view) && list.SetSampler(ShaderStage::Pixel, slot, sampler), "Texture binding failed");
	}

	// Shadow 用の正射影。Camera 視錐台の手前部分 (shadowDistance まで) を包む球に合わせる。
	Matrix ShadowMatrix(const FrameView& view, float& depthRange, float& shadowRadius){
		const Matrix inverseViewProjection = Inverse(Multiply(view.view, view.projection));
		const float shadowDistance = std::min(view.farZ, 60.0f);
		// 遠平面 z を shadowDistance に相当する NDC 深度へ (Perspective LH の z = f/(f-n) * (1 - n/d))。
		const float n = view.nearZ, f = view.farZ;
		const float zFar = (f / (f - n)) * (1.0f - n / shadowDistance);
		Float3 corners[8];
		int index = 0;
		for(float z : { 0.0f, zFar })
			for(float y : { -1.0f, 1.0f })
				for(float x : { -1.0f, 1.0f }){
					const Float4 p = Transform({ x, y, z, 1 }, inverseViewProjection);
					corners[index++] = { p.x / p.w, p.y / p.w, p.z / p.w };
				}
		Float3 center{};
		for(const auto& c : corners) center = center + c;
		center = center * (1.0f / 8.0f);
		float radius = 0;
		for(const auto& c : corners) radius = std::max(radius, Length(c - center));
		radius = std::ceil(radius);
		const Float3 direction = Normalize(view.light->direction);
		const Float3 up = std::fabs(direction.y) > 0.99f ? Float3{ 0, 0, 1 } : Float3{ 0, 1, 0 };
		const float backoff = radius + 100.0f;
		const Matrix lightView = LookAtLH(center - direction * backoff, center, up);
		depthRange = backoff + radius;
		shadowRadius = radius;
		return Multiply(lightView, OrthographicOffCenterLH(-radius, radius, -radius, radius, 0.0f, depthRange));
	}

	void Render(const FrameView& view, bool present, bool vsync){
		Require(!lifetime.expired(), "RHI device expired");
		Require(width && height, "Resize the renderer before rendering");
		WaitFrame();   // 共有 Uniform Buffer の上書きは CPU 側コピー (SDL が Push 時に複製) なので待ちは 1 Frame 分のみ

		const Matrix viewProjection = Multiply(view.view, view.projection);
		const bool hasLight = view.light.has_value();
		const bool castShadow = hasLight && view.light->castShadow;
		float depthRange = 1.0f, shadowRadius = 1.0f;
		const Matrix lightViewProjection = castShadow ? ShadowMatrix(view, depthRange, shadowRadius) : Matrix{};

		LightingPS lighting{};
		lighting.cameraPosition = { view.cameraPosition.x, view.cameraPosition.y, view.cameraPosition.z, 1 };
		if(hasLight){
			lighting.lightDirection = { view.light->direction.x, view.light->direction.y, view.light->direction.z, 1 };
			lighting.lightColor = { view.light->diffuse.x, view.light->diffuse.y, view.light->diffuse.z, castShadow ? 1.0f : 0.0f };
			lighting.lightAmbient = { view.light->ambient.x, view.light->ambient.y, view.light->ambient.z, 0 };
		}
		lighting.lightViewProjection = lightViewProjection;
		// Shadow Texel の World サイズ基準: Depth Bias 1 texel、Normal Offset 1.5 texel (Acne 対策)。
		const float texelWorld = 2.0f * shadowRadius / float(kShadowSize);
		lighting.shadowParams = { 1.0f / kShadowSize, texelWorld / depthRange, 1.5f * texelWorld, view.environment ? 1.0f : 0.0f };
		lighting.clearColor = { 0, 0, 0, 1 };

		const TextureViewHandle environment = textures[view.environment < textures.size() ? view.environment : 0].view;

		stats.draws = 0;
		stats.shadowDraws = 0;

		RenderGraph graph;
		const ResourceState initial = targetsInitialized ? ResourceState::ShaderResource : ResourceState::Common;
		std::array<RenderGraphResource, 5> gb{};
		static constexpr const char* names[5] = { "GBufferA", "GBufferB", "GBufferC", "GBufferD", "GBufferE" };
		for(size_t i = 0; i < 5; ++i) gb[i] = graph.ImportTexture(gbuffer[i].texture, initial, names[i]);
		const auto depthResource = graph.ImportTexture(sceneDepth.texture, targetsInitialized ? ResourceState::DepthWrite : ResourceState::Common, "SceneDepth");
		const auto shadowResource = graph.ImportTexture(shadow.texture, targetsInitialized ? ResourceState::ShaderResource : ResourceState::Common, "ShadowAtlas");
		const auto colorResource = graph.ImportTexture(sceneColor.texture, initial, "SceneColor");
		const auto outputResource = graph.ImportTexture(output.texture, initial, "PostOutput");
		graph.MarkOutput(outputResource);

		auto drawGeometry = [&](IRHICommandList& list, bool shadowPass){
			list.SetViewport({ 0, 0, float(shadowPass ? kShadowSize : width), float(shadowPass ? kShadowSize : height), 0, 1 });
			Require(list.SetPipelineState(shadowPass ? shadowPipeline : gbufferPipeline), "Geometry pipeline binding failed");
			for(const DrawItem& draw : view.draws){
				if(draw.mesh == 0 || draw.mesh >= meshes.size()) continue;
				if(shadowPass && !draw.castsShadow) continue;
				const GpuMesh& mesh = meshes[draw.mesh];
				ObjectVS object{ draw.world, shadowPass ? lightViewProjection : viewProjection, draw.uvTransform };
				Require(list.UpdateBuffer(objectBuffer, Bytes(object)) && list.SetConstantBuffer(ShaderStage::Vertex, 0, objectBuffer), "Object uniforms failed");
				if(!shadowPass){
					const SceneMaterial& m = draw.material;
					MaterialPS material{
						m.baseColor,
						{ m.metallic, m.roughness, m.ao, static_cast<float>(m.shaderId) },
						{ m.emissiveColor.x, m.emissiveColor.y, m.emissiveColor.z, m.emissiveIntensity },
						{ m.useDiffuseTexture ? 1.0f : 0.0f, m.useEnvironmentMap ? 1.0f : 0.0f, 0, 0 } };
					Require(list.UpdateBuffer(materialBuffer, Bytes(material)) && list.SetConstantBuffer(ShaderStage::Pixel, 0, materialBuffer), "Material uniforms failed");
					const TextureId textureId = draw.texture < textures.size() ? draw.texture : 0;
					Bind(list, 0, textures[textureId].view, linearRepeat);
				}
				Require(list.SetVertexBuffer(0, mesh.vertices, sizeof(MeshVertex)), "Vertex buffer binding failed");
				Require(list.SetIndexBuffer(mesh.indices, IndexFormat::UInt32), "Index buffer binding failed");
				Require(list.DrawIndexedInstanced(mesh.indexCount, 1), "Draw failed");
				++(shadowPass ? stats.shadowDraws : stats.draws);
			}
		};

		graph.AddPass("Shadow", [&](RenderGraphPassBuilder& b){ b.Write(shadowResource, ResourceState::DepthWrite); },
			[&](IRHICommandList& list){
				RenderPassDesc pass;
				pass.hasDepthAttachment = true;
				pass.depthAttachment.view = shadow.attachment;
				pass.depthAttachment.depthLoadOperation = LoadOperation::Clear;
				pass.depthAttachment.stencilLoadOperation = LoadOperation::Discard;
				pass.depthAttachment.stencilStoreOperation = StoreOperation::Discard;
				Require(list.BeginRenderPass(pass), "Shadow pass failed");
				if(castShadow) drawGeometry(list, true);
				list.EndRenderPass();
			});

		graph.AddPass("GBuffer", [&](RenderGraphPassBuilder& b){
				for(auto r : gb) b.Write(r, ResourceState::RenderTarget);
				b.Write(depthResource, ResourceState::DepthWrite);
			},
			[&](IRHICommandList& list){
				RenderPassDesc pass;
				for(auto& target : gbuffer) pass.colorAttachments.push_back({ target.attachment, LoadOperation::Clear, StoreOperation::Store, { 0, 0, 0, 0 } });
				pass.hasDepthAttachment = true;
				pass.depthAttachment.view = sceneDepth.attachment;
				pass.depthAttachment.depthLoadOperation = LoadOperation::Clear;
				pass.depthAttachment.stencilLoadOperation = LoadOperation::Discard;
				pass.depthAttachment.stencilStoreOperation = StoreOperation::Discard;
				Require(list.BeginRenderPass(pass), "GBuffer pass failed");
				drawGeometry(list, false);
				list.EndRenderPass();
			});

		graph.AddPass("Lighting", [&](RenderGraphPassBuilder& b){
				for(auto r : gb) b.Read(r, ResourceState::ShaderResource);
				b.Read(shadowResource, ResourceState::ShaderResource);
				b.Write(colorResource, ResourceState::RenderTarget);
			},
			[&](IRHICommandList& list){
				RenderPassDesc pass;
				pass.colorAttachments.push_back({ sceneColor.attachment, LoadOperation::Discard });
				Require(list.BeginRenderPass(pass), "Lighting pass failed");
				Require(list.SetPipelineState(lightingPipeline), "Lighting pipeline failed");
				list.SetViewport({ 0, 0, float(width), float(height), 0, 1 });
				for(uint32_t i = 0; i < 5; ++i) Bind(list, i, gbuffer[i].sample, pointClamp);
				Bind(list, 5, shadow.sample, pointClamp);
				Bind(list, 6, environment, linearRepeat);
				Require(list.UpdateBuffer(lightingBuffer, Bytes(lighting)) && list.SetConstantBuffer(ShaderStage::Pixel, 0, lightingBuffer), "Lighting uniforms failed");
				list.Draw(3);
				list.EndRenderPass();
			});

		// ---- SceneOverlay (Effekseer): D3D11 版 EffekseerFeature と同じ CopyDepth → CopyBackground → Draw。
		bool overlayActive = false;
		if(overlay){
			EnsureOverlayTargets();
			overlayActive = overlay->Record(view, width, height, overlayDepth.sample, overlayBackground.sample);
		}
		if(overlayActive){
			const ResourceState overlayInitial = overlayInitialized ? ResourceState::ShaderResource : ResourceState::Common;
			const auto depthCopy = graph.ImportTexture(overlayDepth.texture, overlayInitial, "Effekseer.SceneDepth");
			const auto backgroundCopy = graph.ImportTexture(overlayBackground.texture, overlayInitial, "Effekseer.Background");
			auto copy = [&](const char* name, RenderGraphResource source, TextureViewHandle sourceView,
				RenderGraphResource dest, const Target& target, PipelineStateHandle pipeline){
				graph.AddPass(name, [&](RenderGraphPassBuilder& b){
						b.Read(source, ResourceState::ShaderResource);
						b.Write(dest, ResourceState::RenderTarget);
					},
					[this, sourceView, &target, pipeline, name](IRHICommandList& list){
						RenderPassDesc pass;
						pass.colorAttachments.push_back({ target.attachment, LoadOperation::Discard });
						Require(list.BeginRenderPass(pass), name);
						Require(list.SetPipelineState(pipeline), name);
						list.SetViewport({ 0, 0, float(width), float(height), 0, 1 });
						Bind(list, 0, sourceView, pointClamp);
						list.Draw(3);
						list.EndRenderPass();
					});
			};
			copy("Effekseer.CopyDepth", depthResource, sceneDepth.sample, depthCopy, overlayDepth, copyDepthPipeline);
			copy("Effekseer.CopyBackground", colorResource, sceneColor.sample, backgroundCopy, overlayBackground, copyColorPipeline);
			graph.AddPass("Effekseer.Draw", [&](RenderGraphPassBuilder& b){
					b.Read(depthCopy, ResourceState::ShaderResource);
					b.Read(backgroundCopy, ResourceState::ShaderResource);
					b.Write(colorResource, ResourceState::RenderTarget);
					b.Write(depthResource, ResourceState::DepthWrite);
				},
				[this](IRHICommandList& list){
					// SDL_GPU / WebGPU は Render Pass の中で Buffer を更新できないので、Vertex Ring 等の更新を先に出す。
					overlay->SubmitUploads(list);
					RenderPassDesc pass;
					pass.colorAttachments.push_back({ sceneColor.attachment, LoadOperation::Load, StoreOperation::Store });
					pass.hasDepthAttachment = true;
					pass.depthAttachment.view = sceneDepth.attachment;
					pass.depthAttachment.depthLoadOperation = LoadOperation::Load;
					pass.depthAttachment.depthStoreOperation = StoreOperation::Store;
					pass.depthAttachment.stencilLoadOperation = LoadOperation::Discard;
					pass.depthAttachment.stencilStoreOperation = StoreOperation::Discard;
					Require(list.BeginRenderPass(pass), "Effekseer pass failed");
					list.SetViewport({ 0, 0, float(width), float(height), 0, 1 });
					overlay->SubmitDraws(list);
					list.EndRenderPass();
				});
		}

		// Camera PostEffect Chain は未移植。Output は D3D11 Player View と同じ 0..1 Clamp。
		graph.AddPass("Output", [&](RenderGraphPassBuilder& b){
				b.Read(colorResource, ResourceState::ShaderResource);
				b.Write(outputResource, ResourceState::RenderTarget);
			},
			[&](IRHICommandList& list){
				RenderPassDesc pass;
				pass.colorAttachments.push_back({ output.attachment, LoadOperation::Discard });
				Require(list.BeginRenderPass(pass), "Output pass failed");
				Require(list.SetPipelineState(outputPipeline), "Output pipeline failed");
				list.SetViewport({ 0, 0, float(width), float(height), 0, 1 });
				Bind(list, 0, sceneColor.sample, pointClamp);
				list.Draw(3);
				list.EndRenderPass();
			});

		// 次 Frame / Capture / Present が ShaderResource として読む状態で終える。
		graph.AddPass("Publish", [&](RenderGraphPassBuilder& b){
				b.Read(outputResource, ResourceState::ShaderResource);
			}, [](IRHICommandList&){});

		auto commands = device.CreateCommandList({});
		Require(bool(commands), "Command list allocation failed");
		if(!graph.Execute(*commands)) throw std::runtime_error("RenderGraph execution failed: " + graph.Error());
		stats.graphPasses = 0;
		stats.culledPasses = 0;
		for(uint32_t i = 0; i < 5; ++i) (graph.IsPassCulled(i) ? stats.culledPasses : stats.graphPasses)++;
		Submit(*commands);
		targetsInitialized = true;
		if(overlayActive) overlayInitialized = true;
		++stats.frames;
		if(present && device.GetSwapChain()) Present(vsync);
	}

	void Submit(IRHICommandList& list){
		IRHICommandList* lists[] = { &list };
		QueueSubmitDesc submit;
		submit.commandLists = lists;
		submit.signalFence = fence->GetHandle();
		submit.signalValue = ++submitted;
		IRHICommandQueue* queue = device.GetQueue(CommandQueueType::Graphics);
		Require(queue && queue->Submit(submit), "Queue submission failed");
	}

	void Present(bool vsync){
		IRHISwapChain* swap = device.GetSwapChain();
		Require(swap->Present(vsync), "Present mode selection failed");
		const Format format = swap->GetDesc().format;
		if(!presentPipeline || format != presentFormat){
			device.WaitIdle();
			presentPipeline = CreatePipeline(FullscreenPipeline(outputPS, format), "Present");
			presentFormat = format;
		}
		auto commands = device.CreateCommandList({});
		Require(bool(commands), "Present command list allocation failed");
		commands->Begin();
		if(!swap->AcquireNextImage(*commands)){
			commands->End();
			Submit(*commands);   // 最小化中など。空の Command Buffer を提出して整合を保つ
			return;
		}
		const TextureHandle image = swap->GetCurrentImage();
		TextureViewDesc viewDesc;
		viewDesc.texture = image;
		viewDesc.type = TextureViewType::RenderTarget;
		const TextureViewHandle view = device.CreateTextureView(viewDesc);
		Require(bool(view), "Swapchain view creation failed");
		const TextureDesc* desc = device.GetTextureDesc(image);
		RenderPassDesc pass;
		pass.colorAttachments.push_back({ view, LoadOperation::Discard });
		const bool ok = commands->BeginRenderPass(pass) && commands->SetPipelineState(presentPipeline);
		if(ok){
			commands->SetViewport({ 0, 0, float(desc->width), float(desc->height), 0, 1 });
			Bind(*commands, 0, output.sample, linearClamp);
			commands->Draw(3);
			commands->EndRenderPass();
		}
		commands->End();
		Submit(*commands);
		device.DestroyTextureView(view);
		Require(ok, "Present pass failed");
	}

	std::shared_ptr<TextureReadbackRequest> pendingCapture;

	void BeginCapture(){
		WaitFrame();
		pendingCapture = device.RequestReadTexture(output.texture);
	}

	bool PollCapture(ImageData& image, bool& ok){
		if(!pendingCapture || !pendingCapture->complete) return false;
		const auto request = std::move(pendingCapture);
		ok = request->succeeded && Convert(request->result, image);
		return true;
	}

	bool Capture(ImageData& image){
		BeginCapture();
		bool ok = false;
		return PollCapture(image, ok) && ok;   // ブロックできる Backend では RequestReadTexture が同期完了する
	}

	static bool Convert(const TextureReadback& readback, ImageData& image){
		if(readback.format != Format::RGBA8_UNorm) return false;
		image.width = readback.width;
		image.height = readback.height;
		image.rgba.resize(static_cast<size_t>(readback.width) * readback.height * 4);
		for(uint32_t y = 0; y < readback.height; ++y)
			std::memcpy(image.rgba.data() + static_cast<size_t>(y) * readback.width * 4,
				readback.pixels.data() + static_cast<size_t>(y) * readback.rowPitch, static_cast<size_t>(readback.width) * 4);
		return true;
	}
};

PlayerRenderer::PlayerRenderer(IRHIDevice& device, ShaderSource shaders)
	: m_impl(std::make_unique<Impl>(device, std::move(shaders))) { m_impl->Initialize(); }
PlayerRenderer::~PlayerRenderer() = default;
MeshId PlayerRenderer::CreateMesh(const MeshData& mesh){ return m_impl->CreateMesh(mesh); }
TextureId PlayerRenderer::CreateTexture(const ImageData& image){ return m_impl->CreateTexture(image); }
void PlayerRenderer::Resize(uint32_t width, uint32_t height){ m_impl->Resize(width, height); }
void PlayerRenderer::SetOverlay(SceneOverlay* overlay){ m_impl->overlay = overlay; }
void PlayerRenderer::Render(const FrameView& view, bool present, bool verticalSync){ m_impl->Render(view, present, verticalSync); }
bool PlayerRenderer::Capture(ImageData& image){ return m_impl->Capture(image); }
void PlayerRenderer::BeginCapture(){ m_impl->BeginCapture(); }
bool PlayerRenderer::PollCapture(ImageData& image, bool& ok){ return m_impl->PollCapture(image, ok); }
const RendererStats& PlayerRenderer::Stats() const { return m_impl->stats; }

} // namespace player
