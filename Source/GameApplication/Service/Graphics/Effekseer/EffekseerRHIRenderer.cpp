// =======================================================================
// EffekseerRHIRenderer.cpp
//
// EffekseerRendererDX11（Renderer / RenderState / Shader / ModelRenderer）をRHIへ移植したもの。
// Effekseer, MIT License, Copyright (c) 2011 Effekseer Project.
// =======================================================================
#include "EffekseerRHIRenderer.h"
#include "EffekseerRHIGraphicsDevice.h"

#include <EffekseerRendererCommon/EffekseerRenderer.ModelRendererBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.RenderStateBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer_Impl.h>
#include <EffekseerRendererCommon/EffekseerRenderer.RibbonRendererBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.RingRendererBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.ShaderBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.SpriteRendererBase.h>
#include <EffekseerRendererCommon/EffekseerRenderer.StandardRenderer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.TrackRendererBase.h>
#include <EffekseerRendererCommon/ModelLoader.h>
#include <EffekseerRendererCommon/TextureLoader.h>

#include <array>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace EffekseerRendererRHI {

class RendererImplemented;
using RendererImplementedRef = Effekseer::RefPtr<RendererImplemented>;

// ---------------------------------------------------------------- Shader

// EffekseerRenderer::ShaderBase（CPU側Constant Buffer）+ Backend Shader + Vertex Layout。
class ShaderProgram final : public EffekseerRenderer::ShaderBase {
public:
	ShaderProgram(RendererImplemented* renderer, Effekseer::RefPtr<Shader> shader, Effekseer::RefPtr<VertexLayout> layout)
		: m_renderer(renderer), m_shader(std::move(shader)), m_layout(std::move(layout)){}

	void OverrideShader(Effekseer::Backend::ShaderRef shader) override {
		m_override = shader.DownCast<Shader>();
	}
	void SetVertexConstantBufferSize(int32_t size) override { m_vertexConstants.assign(static_cast<size_t>(size), 0); }
	void SetPixelConstantBufferSize(int32_t size) override { m_pixelConstants.assign(static_cast<size_t>(size), 0); }
	void* GetVertexConstantBuffer() override { return m_vertexConstants.data(); }
	void* GetPixelConstantBuffer() override { return m_pixelConstants.data(); }
	int32_t GetVertexConstantBufferSize() const { return static_cast<int32_t>(m_vertexConstants.size()); }
	int32_t GetPixelConstantBufferSize() const { return static_cast<int32_t>(m_pixelConstants.size()); }
	void SetConstantBuffer() override;

	const Shader* Program() const { return m_override != nullptr ? m_override.Get() : m_shader.Get(); }
	const VertexLayout* Layout() const { return m_layout.Get(); }

private:
	RendererImplemented* m_renderer = nullptr;
	Effekseer::RefPtr<Shader> m_shader;
	Effekseer::RefPtr<Shader> m_override;
	Effekseer::RefPtr<VertexLayout> m_layout;
	std::vector<uint8_t> m_vertexConstants;
	std::vector<uint8_t> m_pixelConstants;
};

// ---------------------------------------------------------------- RenderState

// D3D11版は State ごとに Device State を即時Bindするが、RHIでは Pipeline State にまとまるので
// Update は「次のDrawで使う状態」を確定するだけ。Bind は Draw 直前（RendererImplemented::FlushState）。
class RenderState final : public EffekseerRenderer::RenderStateBase {
public:
	void Update(bool forced) override {
		(void)forced;
		next_.CopyTo(active_);
		m_dirty = true;
	}
	const State& Active() const { return active_; }
	bool ConsumeDirty(){ const bool dirty = m_dirty; m_dirty = false; return dirty; }
	void MarkDirty(){ m_dirty = true; }

private:
	bool m_dirty = true;
};

// ---------------------------------------------------------------- Renderer

class RendererImplemented final : public Renderer, public Effekseer::ReferenceObject {
public:
	explicit RendererImplemented(int32_t squareMaxCount) : m_squareMaxCount(squareMaxCount){}
	~RendererImplemented() override;

	bool Initialize(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings);

	// --- Renderer (RHI) ---
	void SetRHICommandList(RHI::IRHICommandList* commandList) override {
		m_commandList = commandList;
		m_graphicsDevice->SetCommandList(commandList);
	}
	void SetDepthView(RHI::TextureViewHandle view, int32_t width, int32_t height,
		const EffekseerRenderer::DepthReconstructionParameter& parameter) override;
	void SetBackgroundView(RHI::TextureViewHandle view, int32_t width, int32_t height) override;
	RendererStats GetStats() const override { return m_stats; }
	void ResetStats() override {
		const uint32_t created = m_stats.pipelinesCreated;
		m_stats = {};
		m_stats.pipelinesCreated = created;
	}

	// --- EffekseerRenderer::Renderer ---
	void OnLostDevice() override {}
	void OnResetDevice() override {}
	void SetRestorationOfStatesFlag(bool) override {}
	bool BeginRendering() override;
	bool EndRendering() override;
	int32_t GetSquareMaxCount() const override { return m_squareMaxCount; }
	Effekseer::SpriteRendererRef CreateSpriteRenderer() override {
		return Effekseer::SpriteRendererRef(new EffekseerRenderer::SpriteRendererBase<RendererImplemented, false>(this));
	}
	Effekseer::RibbonRendererRef CreateRibbonRenderer() override {
		return Effekseer::RibbonRendererRef(new EffekseerRenderer::RibbonRendererBase<RendererImplemented, false>(this));
	}
	Effekseer::RingRendererRef CreateRingRenderer() override {
		return Effekseer::RingRendererRef(new EffekseerRenderer::RingRendererBase<RendererImplemented, false>(this));
	}
	Effekseer::ModelRendererRef CreateModelRenderer() override;
	Effekseer::TrackRendererRef CreateTrackRenderer() override {
		return Effekseer::TrackRendererRef(new EffekseerRenderer::TrackRendererBase<RendererImplemented, false>(this));
	}
	Effekseer::TextureLoaderRef CreateTextureLoader(Effekseer::FileInterfaceRef fileInterface) override {
		return EffekseerRenderer::CreateTextureLoader(m_graphicsDevice, fileInterface, Effekseer::ColorSpaceType::Gamma);
	}
	Effekseer::ModelLoaderRef CreateModelLoader(Effekseer::FileInterfaceRef fileInterface) override {
		return Effekseer::MakeRefPtr<EffekseerRenderer::ModelLoader>(m_graphicsDevice, fileInterface);
	}
	// Custom Material（.efkmat）は Runtime で HLSL を生成・Compileする必要があり、RHI経路では未対応。
	// Loaderを返さないので、Material を使う Node は描画されない（DX11 Fallbackでは描画される）。
	Effekseer::MaterialLoaderRef CreateMaterialLoader(Effekseer::FileInterfaceRef) override { return nullptr; }
	void ResetRenderState() override {
		m_renderState->GetActiveState().Reset();
		m_renderState->Update(true);
	}
	EffekseerRenderer::DistortingCallback* GetDistortingCallback() override { return nullptr; }
	void SetDistortingCallback(EffekseerRenderer::DistortingCallback* callback) override { delete callback; }
	Effekseer::Backend::GraphicsDeviceRef GetGraphicsDevice() const override { return m_graphicsDevice; }

	int GetRef() override { return Effekseer::ReferenceObject::GetRef(); }
	int AddRef() override { return Effekseer::ReferenceObject::AddRef(); }
	int Release() override { return Effekseer::ReferenceObject::Release(); }

	// --- StandardRenderer / *RendererBase が呼ぶ（Template） ---
	EffekseerRenderer::StandardRenderer<RendererImplemented, ShaderProgram>* GetStandardRenderer() { return m_standardRenderer.get(); }
	EffekseerRenderer::RenderStateBase* GetRenderState() { return m_renderState.get(); }
	Effekseer::Backend::IndexBufferRef GetIndexBuffer() { return m_indexBuffer; }

	void SetVertexBuffer(const Effekseer::Backend::VertexBufferRef& vertexBuffer, int32_t stride);
	void SetIndexBuffer(const Effekseer::Backend::IndexBufferRef& indexBuffer);
	void SetLayout(ShaderProgram* shader){ (void)shader; }
	void DrawSprites(int32_t spriteCount, int32_t vertexOffset);
	void DrawPolygon(int32_t vertexCount, int32_t indexCount);
	void DrawPolygonInstanced(int32_t vertexCount, int32_t indexCount, int32_t instanceCount);
	void BeginShader(ShaderProgram* shader){ m_currentShader = shader; m_renderState->MarkDirty(); }
	void EndShader(ShaderProgram*){ m_currentShader = nullptr; }
	void SetVertexBufferToShader(const void* data, int32_t size, int32_t dstOffset);
	void SetPixelBufferToShader(const void* data, int32_t size, int32_t dstOffset);
	void SetTextures(ShaderProgram* shader, Effekseer::Backend::TextureRef* textures, int32_t count);

	// ShaderProgram::SetConstantBuffer から。
	void UploadConstants(const std::vector<uint8_t>& vertex, const std::vector<uint8_t>& pixel);

	const GraphicsDeviceRef& Device() const { return m_graphicsDevice; }
	ShaderProgram* ModelShader(size_t index) const { return m_modelShaders[index].get(); }

private:
	bool FlushState();
	RHI::PipelineStateHandle ResolvePipeline(const ShaderProgram& shader, const EffekseerRenderer::RenderStateBase::State& state);
	RHI::SamplerHandle Sampler(Effekseer::TextureFilterType filter, Effekseer::TextureWrapType wrap);
	RHI::BufferHandle AcquireConstantBuffer(uint32_t size);
	std::unique_ptr<ShaderProgram> MakeShader(const ShaderBytecode& code, EffekseerRenderer::RendererShaderType layout, bool model);

	int32_t m_squareMaxCount = 0;
	RHI::IRHIDevice* m_device = nullptr;
	RHI::IRHICommandList* m_commandList = nullptr;
	GraphicsDeviceRef m_graphicsDevice;
	RendererSettings m_settings;
	std::unique_ptr<RenderState> m_renderState;
	std::unique_ptr<EffekseerRenderer::StandardRenderer<RendererImplemented, ShaderProgram>> m_standardRenderer;
	Effekseer::Backend::IndexBufferRef m_indexBuffer;
	Effekseer::Backend::IndexBufferRef m_indexBufferWireframe;
	std::array<std::unique_ptr<ShaderProgram>, static_cast<size_t>(BuiltinShader::Count)> m_modelShaders;

	ShaderProgram* m_currentShader = nullptr;
	// Bind済み状態（同じなら再発行しない）
	RHI::PipelineStateHandle m_boundPipeline;
	RHI::BufferHandle m_boundVertexBuffer;
	uint32_t m_boundVertexStride = 0;
	RHI::BufferHandle m_boundIndexBuffer;
	std::array<RHI::TextureViewHandle, Effekseer::TextureSlotMax> m_boundTextures{};
	std::array<RHI::SamplerHandle, Effekseer::TextureSlotMax> m_boundSamplers{};
	int32_t m_textureCount = 0;

	std::unordered_map<uint64_t, RHI::PipelineStateHandle> m_pipelines;
	std::array<RHI::SamplerHandle, 2 * 3> m_samplers{};
	struct ConstantPool {
		uint32_t size = 0;
		std::vector<RHI::BufferHandle> buffers;
		size_t next = 0;
	};
	std::vector<ConstantPool> m_constantPools;

	Effekseer::Backend::TextureRef m_depthTexture;
	Effekseer::Backend::TextureRef m_backgroundTexture;
	RendererStats m_stats;
};

void ShaderProgram::SetConstantBuffer(){
	m_renderer->UploadConstants(m_vertexConstants, m_pixelConstants);
}

// ---------------------------------------------------------------- ModelRenderer

class ModelRenderer final : public EffekseerRenderer::ModelRendererBase {
public:
	explicit ModelRenderer(const RendererImplementedRef& renderer) : m_renderer(renderer){
		VertexType = EffekseerRenderer::ModelRendererVertexType::Instancing;
	}
	void BeginRendering(const Effekseer::ModelRenderer::NodeParameter& parameter, int32_t count, void* userData) override {
		BeginRendering_(m_renderer.Get(), parameter, count, userData);
	}
	void Rendering(const Effekseer::ModelRenderer::NodeParameter& parameter, const InstanceParameter& instanceParameter, void* userData) override {
		Rendering_<RendererImplemented>(m_renderer.Get(), parameter, instanceParameter, userData);
	}
	void EndRendering(const Effekseer::ModelRenderer::NodeParameter& parameter, void* userData) override;

private:
	RendererImplementedRef m_renderer;
};

void ModelRenderer::EndRendering(const Effekseer::ModelRenderer::NodeParameter& parameter, void* userData){
	if(!parameter.IsExternalMode && parameter.ModelIndex < 0) return;
	Effekseer::ModelRef model;
	if(parameter.IsExternalMode) model = parameter.ExternalModel;
	else if(parameter.IsProceduralMode) model = parameter.EffectPointer->GetProceduralModel(parameter.ModelIndex);
	else model = parameter.EffectPointer->GetModel(parameter.ModelIndex);
	if(model == nullptr) return;

	model->StoreBufferToGPU(m_renderer->Device().Get());
	if(!model->GetIsBufferStoredOnGPU()) return;
	if(m_renderer->GetRenderMode() == Effekseer::RenderMode::Wireframe) return;   // 未対応

	auto shader = [this](BuiltinShader type){ return m_renderer->ModelShader(static_cast<size_t>(type)); };
	EndRendering_<RendererImplemented, ShaderProgram, Effekseer::Model, true, 40>(
		m_renderer.Get(),
		shader(BuiltinShader::AdvancedLit), shader(BuiltinShader::AdvancedUnlit), shader(BuiltinShader::AdvancedDistortion),
		shader(BuiltinShader::Lit), shader(BuiltinShader::Unlit), shader(BuiltinShader::Distortion),
		parameter, userData);
}

// ---------------------------------------------------------------- RendererImplemented

RendererImplemented::~RendererImplemented(){
	GetImpl()->DeleteProxyTextures(this);
	m_standardRenderer.reset();
	m_depthTexture = nullptr;
	m_backgroundTexture = nullptr;
	if(RHI::IRHIDevice* device = m_graphicsDevice != nullptr ? m_graphicsDevice->Device() : nullptr){
		for(auto& [key, pipeline] : m_pipelines) device->DestroyPipelineState(pipeline);
		for(RHI::SamplerHandle sampler : m_samplers) if(sampler) device->DestroySampler(sampler);
		for(ConstantPool& pool : m_constantPools){
			for(RHI::BufferHandle buffer : pool.buffers) device->DestroyBuffer(buffer);
		}
	}
}

std::unique_ptr<ShaderProgram> RendererImplemented::MakeShader(const ShaderBytecode& code, EffekseerRenderer::RendererShaderType layoutType, bool model){
	if(!code.IsValid()) return nullptr;
	auto backend = m_graphicsDevice->CreateShaderFromBinary(
		code.vertex.data(), static_cast<int32_t>(code.vertex.size()),
		code.pixel.data(), static_cast<int32_t>(code.pixel.size()));
	if(backend == nullptr) return nullptr;
	Effekseer::Backend::VertexLayoutRef layout = model
		? EffekseerRenderer::GetModelRendererVertexLayout(m_graphicsDevice)
		: EffekseerRenderer::GetVertexLayout(m_graphicsDevice, layoutType);
	if(layout == nullptr) return nullptr;
	return std::make_unique<ShaderProgram>(this, backend.DownCast<Shader>(), layout.DownCast<VertexLayout>());
}

bool RendererImplemented::Initialize(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings){
	if(!device) return false;
	m_device = device;
	m_settings = settings;
	m_graphicsDevice = Effekseer::MakeRefPtr<GraphicsDevice>(device);

	GetImpl()->InternalVertexBuffer = std::make_shared<EffekseerRenderer::VertexBufferRing>(
		m_graphicsDevice, EffekseerRenderer::GetMaximumVertexSizeInAllTypes() * m_squareMaxCount * 4, 1);
	if(!GetImpl()->InternalVertexBuffer->GetIsValid()){
		GetImpl()->InternalVertexBuffer = nullptr;
		return false;
	}
	if(!EffekseerRenderer::GenerateIndexDataStride<int16_t>(m_graphicsDevice, m_squareMaxCount, m_indexBuffer, m_indexBufferWireframe)){
		return false;
	}

	m_renderState = std::make_unique<RenderState>();

	using RST = EffekseerRenderer::RendererShaderType;
	struct Entry { BuiltinShader type; RST layout; std::unique_ptr<EffekseerRenderer::ShaderBase>* slot; int32_t pixelSize; };
	auto* impl = GetImpl();
	const Entry entries[] = {
		{BuiltinShader::Unlit, RST::Unlit, &impl->ShaderUnlit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::Lit, RST::Lit, &impl->ShaderLit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::Distortion, RST::BackDistortion, &impl->ShaderDistortion, sizeof(EffekseerRenderer::PixelConstantBufferDistortion)},
		{BuiltinShader::AdvancedUnlit, RST::AdvancedUnlit, &impl->ShaderAdUnlit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::AdvancedLit, RST::AdvancedLit, &impl->ShaderAdLit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::AdvancedDistortion, RST::AdvancedBackDistortion, &impl->ShaderAdDistortion, sizeof(EffekseerRenderer::PixelConstantBufferDistortion)},
	};
	for(const Entry& entry : entries){
		const size_t index = static_cast<size_t>(entry.type);
		std::unique_ptr<ShaderProgram> standard = MakeShader(shaders.standard[index], entry.layout, false);
		std::unique_ptr<ShaderProgram> model = MakeShader(shaders.model[index], entry.layout, true);
		if(!standard || !model){
			Effekseer::Log(Effekseer::LogType::Error, "EffekseerRendererRHI: built-in shader " + std::to_string(index) + " is missing or invalid");
			return false;
		}
		standard->SetVertexConstantBufferSize(sizeof(EffekseerRenderer::StandardRendererVertexBuffer));
		standard->SetPixelConstantBufferSize(entry.pixelSize);
		const bool advanced = entry.type >= BuiltinShader::AdvancedUnlit;
		model->SetVertexConstantBufferSize(advanced
			? sizeof(EffekseerRenderer::ModelRendererAdvancedVertexConstantBuffer<40>)
			: sizeof(EffekseerRenderer::ModelRendererVertexConstantBuffer<40>));
		model->SetPixelConstantBufferSize(entry.pixelSize);
		*entry.slot = std::move(standard);
		m_modelShaders[index] = std::move(model);
	}

	m_standardRenderer = std::make_unique<EffekseerRenderer::StandardRenderer<RendererImplemented, ShaderProgram>>(this);
	GetImpl()->CreateProxyTextures(this);
	GetImpl()->isSoftParticleEnabled = true;
	GetImpl()->isDepthReversed = false;
	return true;
}

Effekseer::ModelRendererRef RendererImplemented::CreateModelRenderer(){
	return Effekseer::ModelRendererRef(new ModelRenderer(RendererImplementedRef::FromPinned(this)));
}

void RendererImplemented::SetDepthView(RHI::TextureViewHandle view, int32_t width, int32_t height,
	const EffekseerRenderer::DepthReconstructionParameter& parameter){
	if(!view){
		m_depthTexture = nullptr;
		Renderer::SetDepth(nullptr, parameter);
		return;
	}
	if(m_depthTexture == nullptr) m_depthTexture = m_graphicsDevice->CreateExternalTexture(view, width, height);
	else m_depthTexture.DownCast<Texture>()->InitExternal(view, width, height);
	Renderer::SetDepth(m_depthTexture, parameter);
}

void RendererImplemented::SetBackgroundView(RHI::TextureViewHandle view, int32_t width, int32_t height){
	if(!view){
		Renderer::SetBackground(nullptr);
		return;
	}
	if(m_backgroundTexture == nullptr) m_backgroundTexture = m_graphicsDevice->CreateExternalTexture(view, width, height);
	else m_backgroundTexture.DownCast<Texture>()->InitExternal(view, width, height);
	Renderer::SetBackground(m_backgroundTexture);
}

bool RendererImplemented::BeginRendering(){
	if(!m_commandList) return false;
	impl->CalculateCameraProjectionMatrix();

	// Command Listの状態は呼び出し側と共有なので、毎回Bind状態を忘れる。
	m_boundPipeline = {};
	m_boundVertexBuffer = {};
	m_boundVertexStride = 0;
	m_boundIndexBuffer = {};
	m_boundTextures.fill({});
	m_boundSamplers.fill({});
	m_currentShader = nullptr;
	// Constant BufferはFrame内で再利用しない（WebGPU等の writeBuffer 順序でも正しい）。
	// 次のFrameで同じBufferを再び使う（GPUがFrameを越えて読み残すことは無い前提: Frame Latency分は
	// Driver / Backend が版を保持する。D3D11 は MAP_WRITE_DISCARD で版が分かれる）。
	for(ConstantPool& pool : m_constantPools) pool.next = 0;

	m_renderState->GetActiveState().Reset();
	m_renderState->Update(true);
	m_standardRenderer->ResetAndRenderingIfRequired();
	return true;
}

bool RendererImplemented::EndRendering(){
	m_standardRenderer->ResetAndRenderingIfRequired();
	m_currentShader = nullptr;
	return true;
}

void RendererImplemented::SetVertexBuffer(const Effekseer::Backend::VertexBufferRef& vertexBuffer, int32_t stride){
	const RHI::BufferHandle handle = vertexBuffer.DownCast<VertexBuffer>()->Handle();
	if(handle == m_boundVertexBuffer && static_cast<uint32_t>(stride) == m_boundVertexStride) return;
	if(m_commandList->SetVertexBuffer(0, handle, static_cast<uint32_t>(stride), 0)){
		m_boundVertexBuffer = handle;
		m_boundVertexStride = static_cast<uint32_t>(stride);
	}
}

void RendererImplemented::SetIndexBuffer(const Effekseer::Backend::IndexBufferRef& indexBuffer){
	auto* buffer = indexBuffer.DownCast<IndexBuffer>().Get();
	if(buffer->Handle() == m_boundIndexBuffer) return;
	if(m_commandList->SetIndexBuffer(buffer->Handle(), buffer->Format(), 0)){
		m_boundIndexBuffer = buffer->Handle();
	}
}

void RendererImplemented::SetVertexBufferToShader(const void* data, int32_t size, int32_t dstOffset){
	if(!m_currentShader || dstOffset + size > m_currentShader->GetVertexConstantBufferSize()) return;
	std::memcpy(static_cast<uint8_t*>(m_currentShader->GetVertexConstantBuffer()) + dstOffset, data, static_cast<size_t>(size));
}

void RendererImplemented::SetPixelBufferToShader(const void* data, int32_t size, int32_t dstOffset){
	if(!m_currentShader || dstOffset + size > m_currentShader->GetPixelConstantBufferSize()) return;
	std::memcpy(static_cast<uint8_t*>(m_currentShader->GetPixelConstantBuffer()) + dstOffset, data, static_cast<size_t>(size));
}

void RendererImplemented::SetTextures(ShaderProgram*, Effekseer::Backend::TextureRef* textures, int32_t count){
	m_textureCount = (std::min)(count, static_cast<int32_t>(Effekseer::TextureSlotMax));
	for(int32_t slot = 0; slot < m_textureCount; ++slot){
		if(textures[slot] == nullptr) continue;   // RHIはnull Bindを持たない。Shaderは未使用Slotを読まない
		const RHI::TextureViewHandle view = textures[slot].DownCast<Texture>()->View();
		if(!view || view == m_boundTextures[static_cast<size_t>(slot)]) continue;
		m_commandList->SetTextureView(RHI::ShaderStage::Vertex, static_cast<uint32_t>(slot), view);
		m_commandList->SetTextureView(RHI::ShaderStage::Pixel, static_cast<uint32_t>(slot), view);
		m_boundTextures[static_cast<size_t>(slot)] = view;
	}
}

RHI::BufferHandle RendererImplemented::AcquireConstantBuffer(uint32_t size){
	size = (size + 15u) & ~15u;
	ConstantPool* pool = nullptr;
	for(ConstantPool& candidate : m_constantPools){
		if(candidate.size == size){ pool = &candidate; break; }
	}
	if(!pool){
		m_constantPools.push_back({size, {}, 0});
		pool = &m_constantPools.back();
	}
	if(pool->next == pool->buffers.size()){
		RHI::BufferDesc desc;
		desc.byteSize = size;
		desc.usage = RHI::ResourceUsage::Dynamic;
		desc.cpuAccess = RHI::CpuAccessFlags::Write;
		desc.bindFlags = RHI::BufferBindFlags::Constant;
		desc.initialState = RHI::ResourceState::ConstantBuffer;
		desc.debugName = "Effekseer.Constants";
		const RHI::BufferHandle buffer = m_device->CreateBuffer(desc, {});
		if(!buffer) return {};
		pool->buffers.push_back(buffer);
	}
	return pool->buffers[pool->next++];
}

void RendererImplemented::UploadConstants(const std::vector<uint8_t>& vertex, const std::vector<uint8_t>& pixel){
	if(!m_commandList) return;
	auto upload = [this](const std::vector<uint8_t>& data, RHI::ShaderStage stage, uint32_t slot){
		if(data.empty()) return;
		const RHI::BufferHandle buffer = AcquireConstantBuffer(static_cast<uint32_t>(data.size()));
		if(!buffer) return;
		m_commandList->UpdateBuffer(buffer, {reinterpret_cast<const std::byte*>(data.data()), data.size()}, 0);
		m_commandList->SetConstantBuffer(stage, slot, buffer);
		++m_stats.constantUploads;
	};
	// Effekseer HLSL: VS b0 / PS b1（EffekseerRendererDX11 と同じ）
	upload(vertex, RHI::ShaderStage::Vertex, 0);
	upload(pixel, RHI::ShaderStage::Pixel, 1);
}

RHI::SamplerHandle RendererImplemented::Sampler(Effekseer::TextureFilterType filter, Effekseer::TextureWrapType wrap){
	const size_t filterIndex = filter == Effekseer::TextureFilterType::Linear ? 1 : 0;
	const size_t wrapIndex = (std::min)(static_cast<size_t>(wrap), size_t{2});
	RHI::SamplerHandle& sampler = m_samplers[filterIndex * 3 + wrapIndex];
	if(!sampler){
		RHI::SamplerDesc desc;
		const RHI::FilterMode mode = filterIndex == 1 ? RHI::FilterMode::Linear : RHI::FilterMode::Nearest;
		desc.minFilter = mode;
		desc.magFilter = mode;
		desc.mipmapMode = RHI::MipmapMode::Nearest;   // D3D11版: MIN_MAG_LINEAR_MIP_POINT / MIN_MAG_MIP_POINT
		static constexpr RHI::SamplerAddressMode kWrap[] = {
			RHI::SamplerAddressMode::Repeat, RHI::SamplerAddressMode::ClampToEdge, RHI::SamplerAddressMode::MirroredRepeat};
		desc.addressU = desc.addressV = desc.addressW = kWrap[wrapIndex];
		desc.debugName = "Effekseer.Sampler";
		sampler = m_device->CreateSampler(desc);
	}
	return sampler;
}

RHI::PipelineStateHandle RendererImplemented::ResolvePipeline(const ShaderProgram& shader, const EffekseerRenderer::RenderStateBase::State& state){
	const Shader* program = shader.Program();
	if(!program) return {};
	const uint64_t key =
		(static_cast<uint64_t>(program->Id()) << 32) |
		(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(shader.Layout()) & 0xffffu) << 16) |
		(static_cast<uint64_t>(state.AlphaBlend) << 8) |
		(static_cast<uint64_t>(state.CullingType) << 4) |
		(static_cast<uint64_t>(state.DepthTest ? 1 : 0) << 1) |
		static_cast<uint64_t>(state.DepthWrite ? 1 : 0);
	if(auto it = m_pipelines.find(key); it != m_pipelines.end()) return it->second;

	RHI::PipelineStateDesc desc;
	desc.vertexShader = program->VertexShader();
	desc.pixelShader = program->PixelShader();
	desc.inputLayout = shader.Layout()->Elements();
	desc.topology = RHI::PrimitiveTopology::TriangleList;
	// Effekseer::CullingType: Front(0) = 表を描く、Back(1)、Double(2)
	static constexpr RHI::CullMode kCull[] = {RHI::CullMode::Back, RHI::CullMode::Front, RHI::CullMode::None};
	desc.rasterizer.cullMode = kCull[(std::min)(static_cast<size_t>(state.CullingType), size_t{2})];
	desc.rasterizer.frontCounterClockwise = false;
	desc.depthStencil.depthEnable = state.DepthTest;
	desc.depthStencil.depthWriteEnable = state.DepthWrite;
	desc.depthStencil.depthFunction = RHI::ComparisonFunc::LessEqual;

	RHI::BlendTargetDesc& blend = desc.blend.targets[0];
	blend.blendEnable = true;
	blend.writeMask = 0x0f;
	blend.sourceAlpha = RHI::BlendFactor::One;
	blend.destinationAlpha = RHI::BlendFactor::One;
	blend.alphaOperation = RHI::BlendOperation::Maximum;
	const bool premultiplied = GetImpl()->IsPremultipliedAlphaEnabled;
	using BF = RHI::BlendFactor;
	switch(state.AlphaBlend){
		case Effekseer::AlphaBlendType::Opacity:
			blend.sourceColor = BF::One; blend.destinationColor = BF::Zero; blend.colorOperation = RHI::BlendOperation::Add;
			break;
		case Effekseer::AlphaBlendType::Blend:
			blend.sourceColor = BF::SourceAlpha; blend.destinationColor = BF::InverseSourceAlpha; blend.colorOperation = RHI::BlendOperation::Add;
			if(premultiplied){
				blend.alphaOperation = RHI::BlendOperation::Add;
				blend.sourceAlpha = BF::One; blend.destinationAlpha = BF::InverseSourceAlpha;
			}
			break;
		case Effekseer::AlphaBlendType::Add:
			blend.sourceColor = BF::SourceAlpha; blend.destinationColor = BF::One; blend.colorOperation = RHI::BlendOperation::Add;
			if(premultiplied){
				blend.alphaOperation = RHI::BlendOperation::Add;
				blend.sourceAlpha = BF::Zero; blend.destinationAlpha = BF::One;
			}
			break;
		case Effekseer::AlphaBlendType::Sub:
			blend.sourceColor = BF::SourceAlpha; blend.destinationColor = BF::One; blend.colorOperation = RHI::BlendOperation::ReverseSubtract;
			blend.sourceAlpha = BF::Zero; blend.destinationAlpha = BF::One; blend.alphaOperation = RHI::BlendOperation::Add;
			break;
		case Effekseer::AlphaBlendType::Mul:
			blend.sourceColor = BF::Zero; blend.destinationColor = BF::SourceColor; blend.colorOperation = RHI::BlendOperation::Add;
			blend.sourceAlpha = BF::Zero; blend.destinationAlpha = BF::One; blend.alphaOperation = RHI::BlendOperation::Add;
			break;
	}

	desc.renderTargets.colorAttachmentCount = 1;
	desc.renderTargets.colorFormats[0] = m_settings.colorFormat;
	desc.renderTargets.depthStencilFormat = m_settings.depthFormat;
	desc.debugName = "Effekseer.Pipeline";

	const RHI::PipelineStateHandle pipeline = m_device->CreatePipelineState(desc);
	if(pipeline){
		m_pipelines.emplace(key, pipeline);
		++m_stats.pipelinesCreated;
	}
	return pipeline;
}

bool RendererImplemented::FlushState(){
	if(!m_commandList || !m_currentShader) return false;
	if(!m_renderState->ConsumeDirty() && m_boundPipeline) return true;

	const auto& state = m_renderState->Active();
	const RHI::PipelineStateHandle pipeline = ResolvePipeline(*m_currentShader, state);
	if(!pipeline) return false;
	if(pipeline != m_boundPipeline){
		m_commandList->SetPipelineState(pipeline);
		m_boundPipeline = pipeline;
		++m_stats.pipelineBinds;
	}
	for(int32_t slot = 0; slot < m_textureCount; ++slot){
		const RHI::SamplerHandle sampler = Sampler(state.TextureFilterTypes[static_cast<size_t>(slot)], state.TextureWrapTypes[static_cast<size_t>(slot)]);
		if(!sampler || sampler == m_boundSamplers[static_cast<size_t>(slot)]) continue;
		m_commandList->SetSampler(RHI::ShaderStage::Vertex, static_cast<uint32_t>(slot), sampler);
		m_commandList->SetSampler(RHI::ShaderStage::Pixel, static_cast<uint32_t>(slot), sampler);
		m_boundSamplers[static_cast<size_t>(slot)] = sampler;
	}
	return true;
}

void RendererImplemented::DrawSprites(int32_t spriteCount, int32_t vertexOffset){
	if(GetRenderMode() != Effekseer::RenderMode::Normal || !FlushState()) return;
	impl->drawcallCount++;
	impl->drawvertexCount += spriteCount * 4;
	++m_stats.drawCalls;
	m_commandList->DrawIndexed(static_cast<uint32_t>(spriteCount * 6), 0, vertexOffset);
}

void RendererImplemented::DrawPolygon(int32_t vertexCount, int32_t indexCount){
	if(GetRenderMode() != Effekseer::RenderMode::Normal || !FlushState()) return;
	impl->drawcallCount++;
	impl->drawvertexCount += vertexCount;
	++m_stats.drawCalls;
	m_commandList->DrawIndexed(static_cast<uint32_t>(indexCount), 0, 0);
}

void RendererImplemented::DrawPolygonInstanced(int32_t vertexCount, int32_t indexCount, int32_t instanceCount){
	if(GetRenderMode() != Effekseer::RenderMode::Normal || !FlushState()) return;
	impl->drawcallCount++;
	impl->drawvertexCount += vertexCount * instanceCount;
	++m_stats.drawCalls;
	m_commandList->DrawIndexedInstanced(static_cast<uint32_t>(indexCount), static_cast<uint32_t>(instanceCount), 0, 0, 0);
}

// ---------------------------------------------------------------- factory

Effekseer::RefPtr<Renderer> Renderer::Create(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings){
	auto renderer = Effekseer::MakeRefPtr<RendererImplemented>(settings.squareMaxCount);
	if(!renderer->Initialize(device, shaders, settings)) return nullptr;
	return renderer;
}

} // namespace EffekseerRendererRHI
