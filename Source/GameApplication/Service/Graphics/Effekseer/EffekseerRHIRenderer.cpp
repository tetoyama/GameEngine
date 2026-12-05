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
// Update は「次のDrawで使う状態」を確定するだけ。Draw の記録時に Pipeline / Sampler を解決する。
class RenderState final : public EffekseerRenderer::RenderStateBase {
public:
	void Update(bool forced) override {
		(void)forced;
		next_.CopyTo(active_);
	}
	const State& Active() const { return active_; }
};

// ---------------------------------------------------------------- Renderer

class RendererImplemented final : public Renderer, public Effekseer::ReferenceObject, public UploadRecorder {
public:
	explicit RendererImplemented(int32_t squareMaxCount) : m_squareMaxCount(squareMaxCount){}
	~RendererImplemented() override;

	bool Initialize(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings);

	// --- Renderer (RHI) ---
	void SubmitUploads(RHI::IRHICommandList& commandList) override;
	void SubmitDraws(RHI::IRHICommandList& commandList) override;
	// --- UploadRecorder ---
	bool RecordUpload(RHI::BufferHandle buffer, const void* data, int32_t size, int32_t offset, RHI::BufferUpdateMode mode) override;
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
	void BeginShader(ShaderProgram* shader){ m_currentShader = shader; }
	void EndShader(ShaderProgram*){ m_currentShader = nullptr; }
	void SetVertexBufferToShader(const void* data, int32_t size, int32_t dstOffset);
	void SetPixelBufferToShader(const void* data, int32_t size, int32_t dstOffset);
	void SetTextures(ShaderProgram* shader, Effekseer::Backend::TextureRef* textures, int32_t count);

	// ShaderProgram::SetConstantBuffer から。
	void UploadConstants(const std::vector<uint8_t>& vertex, const std::vector<uint8_t>& pixel);

	const GraphicsDeviceRef& Device() const { return m_graphicsDevice; }
	ShaderProgram* ModelShader(size_t index) const { return m_modelShaders[index].get(); }

private:
	struct RecordedUpload {
		RHI::BufferHandle buffer;
		uint32_t offset = 0;
		uint32_t size = 0;
		size_t data = 0;   // m_uploadData 内の位置
		RHI::BufferUpdateMode mode = RHI::BufferUpdateMode::Discard;
	};
	struct RecordedDraw {
		RHI::PipelineStateHandle pipeline;
		RHI::BufferHandle vertexBuffer;
		uint32_t vertexStride = 0;
		RHI::BufferHandle indexBuffer;
		RHI::IndexFormat indexFormat = RHI::IndexFormat::UInt16;
		std::array<RHI::TextureViewHandle, Effekseer::TextureSlotMax> textures{};
		std::array<RHI::SamplerHandle, Effekseer::TextureSlotMax> samplers{};
		uint32_t textureCount = 0;
		uint32_t vertexConstants = 0, vertexConstantSize = 0;   // m_constantData 内
		uint32_t pixelConstants = 0, pixelConstantSize = 0;
		uint32_t indexCount = 0;
		uint32_t instanceCount = 0;   // 0 = DrawIndexed
		int32_t baseVertex = 0;
	};

	bool RecordDraw(uint32_t indexCount, uint32_t instanceCount, int32_t baseVertex);
	uint32_t AppendConstants(const std::vector<uint8_t>& data);
	RHI::PipelineStateHandle ResolvePipeline(const ShaderProgram& shader, const EffekseerRenderer::RenderStateBase::State& state);
	RHI::SamplerHandle Sampler(Effekseer::TextureFilterType filter, Effekseer::TextureWrapType wrap);
	RHI::BufferHandle AcquireConstantBuffer(uint32_t size);
	std::unique_ptr<ShaderProgram> MakeShader(const ShaderBytecode& code, EffekseerRenderer::RendererShaderType layout, bool model);

	int32_t m_squareMaxCount = 0;
	RHI::IRHIDevice* m_device = nullptr;
	GraphicsDeviceRef m_graphicsDevice;
	RendererSettings m_settings;
	std::unique_ptr<RenderState> m_renderState;
	std::unique_ptr<EffekseerRenderer::StandardRenderer<RendererImplemented, ShaderProgram>> m_standardRenderer;
	Effekseer::Backend::IndexBufferRef m_indexBuffer;
	Effekseer::Backend::IndexBufferRef m_indexBufferWireframe;
	std::array<std::unique_ptr<ShaderProgram>, static_cast<size_t>(BuiltinShader::Count)> m_modelShaders;

	ShaderProgram* m_currentShader = nullptr;
	// 記録中の「次の Draw の状態」
	bool m_recording = false;
	RHI::BufferHandle m_currentVertexBuffer;
	uint32_t m_currentVertexStride = 0;
	RHI::BufferHandle m_currentIndexBuffer;
	RHI::IndexFormat m_currentIndexFormat = RHI::IndexFormat::UInt16;
	std::array<RHI::TextureViewHandle, Effekseer::TextureSlotMax> m_currentTextures{};
	int32_t m_textureCount = 0;
	uint32_t m_vertexConstants = 0, m_vertexConstantSize = 0;
	uint32_t m_pixelConstants = 0, m_pixelConstantSize = 0;

	// 記録（Frame / View を跨いで容量を再利用し、定常状態では確保しない）
	std::vector<RecordedUpload> m_uploads;
	std::vector<std::byte> m_uploadData;
	std::vector<RecordedDraw> m_draws;
	std::vector<uint8_t> m_constantData;
	bool m_overlapReported = false;

	RHI::TextureHandle m_whiteTexture;
	RHI::TextureViewHandle m_whiteView;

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
		if(m_whiteView) device->DestroyTextureView(m_whiteView);
		if(m_whiteTexture) device->DestroyTexture(m_whiteTexture);
	}
}

std::unique_ptr<ShaderProgram> RendererImplemented::MakeShader(const ShaderBytecode& code, EffekseerRenderer::RendererShaderType layoutType, bool model){
	if(!code.IsValid()) return nullptr;
	RHI::ShaderDesc vertex;
	vertex.codeFormat = code.codeFormat;
	vertex.entryPoint = code.entryPoint;
	RHI::ShaderDesc pixel = vertex;
	if(m_settings.declareResourceCounts){
		vertex.uniformBuffers = 1;
		pixel.uniformBuffers = m_settings.pixelConstantSlot + 1;
		pixel.sampledTextures = code.pixelTextures;
	}
	auto backend = m_graphicsDevice->CreateShader(
		code.vertex.data(), static_cast<int32_t>(code.vertex.size()),
		code.pixel.data(), static_cast<int32_t>(code.pixel.size()), vertex, pixel);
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
	auto* common = GetImpl();
	const Entry entries[] = {
		{BuiltinShader::Unlit, RST::Unlit, &common->ShaderUnlit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::Lit, RST::Lit, &common->ShaderLit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::Distortion, RST::BackDistortion, &common->ShaderDistortion, sizeof(EffekseerRenderer::PixelConstantBufferDistortion)},
		{BuiltinShader::AdvancedUnlit, RST::AdvancedUnlit, &common->ShaderAdUnlit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::AdvancedLit, RST::AdvancedLit, &common->ShaderAdLit, sizeof(EffekseerRenderer::PixelConstantBuffer)},
		{BuiltinShader::AdvancedDistortion, RST::AdvancedBackDistortion, &common->ShaderAdDistortion, sizeof(EffekseerRenderer::PixelConstantBufferDistortion)},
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

	// 未使用 Slot / null Texture の代わり（SDL_GPU / WebGPU は宣言した全 Slot の Binding が要る）。
	{
		const std::array<std::byte, 4> white{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
		RHI::TextureDesc desc;
		desc.width = desc.height = 1;
		desc.format = RHI::Format::RGBA8_UNorm;
		desc.usage = RHI::ResourceUsage::Immutable;
		desc.bindFlags = RHI::TextureBindFlags::ShaderResource;
		desc.initialState = RHI::ResourceState::ShaderResource;
		desc.debugName = "Effekseer.White";
		m_whiteTexture = m_device->CreateTexture(desc, white, 4);
		RHI::TextureViewDesc view;
		view.texture = m_whiteTexture;
		view.type = RHI::TextureViewType::ShaderResource;
		m_whiteView = m_whiteTexture ? m_device->CreateTextureView(view) : RHI::TextureViewHandle{};
		if(!m_whiteView) return false;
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
	impl->CalculateCameraProjectionMatrix();

	m_uploads.clear();
	m_uploadData.clear();
	m_draws.clear();
	m_constantData.clear();
	m_currentVertexBuffer = {};
	m_currentVertexStride = 0;
	m_currentIndexBuffer = {};
	m_currentTextures.fill({});
	m_textureCount = 0;
	m_vertexConstantSize = m_pixelConstantSize = 0;
	m_currentShader = nullptr;
	m_recording = true;
	m_graphicsDevice->SetUploadRecorder(this);

	m_renderState->GetActiveState().Reset();
	m_renderState->Update(true);
	m_standardRenderer->ResetAndRenderingIfRequired();
	return true;
}

bool RendererImplemented::EndRendering(){
	m_standardRenderer->ResetAndRenderingIfRequired();
	m_currentShader = nullptr;
	m_recording = false;
	m_graphicsDevice->SetUploadRecorder(nullptr);
	return true;
}

bool RendererImplemented::RecordUpload(RHI::BufferHandle buffer, const void* data, int32_t size, int32_t offset, RHI::BufferUpdateMode mode){
	if(!buffer || !data || size <= 0 || offset < 0) return false;
	const uint32_t begin = static_cast<uint32_t>(offset);
	const uint32_t bytes = static_cast<uint32_t>(size);
	// Vertex Ring が 1 View 内で一周すると、先に記録した Draw が後の内容を読む（即時発行では起きない）。
	if(!m_overlapReported){
		for(const RecordedUpload& upload : m_uploads){
			if(upload.buffer == buffer && begin < upload.offset + upload.size && upload.offset < begin + bytes){
				Effekseer::Log(Effekseer::LogType::Warning, "EffekseerRendererRHI: vertex ring wrapped within one view; raise squareMaxCount");
				m_overlapReported = true;
				break;
			}
		}
	}
	// Discard（Ring の一周）は D3D11 / SDL_GPU では Buffer の版を切り替える。この View の更新はまとめて先に発行するので、
	// 途中の Discard はそれより前に記録した内容（先の Draw が読む）まで捨ててしまう。そこで Discard はこの View で
	// その Buffer への最初の更新に移し、以降は NoOverwrite で同じ新しい版へ書く（前 Frame の GPU 読み出しとは別の版になる。
	// 一周後の書き込みは先頭からで、この View の先の範囲と重ならない限り正しい。重なりは上で警告する）。
	if(mode == RHI::BufferUpdateMode::Discard){
		for(RecordedUpload& upload : m_uploads){
			if(upload.buffer == buffer){
				upload.mode = RHI::BufferUpdateMode::Discard;
				mode = RHI::BufferUpdateMode::NoOverwrite;
				break;
			}
		}
	}
	const size_t at = m_uploadData.size();
	m_uploadData.resize(at + bytes);
	std::memcpy(m_uploadData.data() + at, data, bytes);
	// Ring の追記は連続範囲になるので 1 回の UpdateBuffer にまとめる（WebGPU は更新ごとに Staging Buffer を作る）。
	if(!m_uploads.empty()){
		RecordedUpload& last = m_uploads.back();
		if(last.buffer == buffer && last.offset + last.size == begin && last.data + last.size == at){
			last.size += bytes;
			return true;
		}
	}
	m_uploads.push_back({buffer, begin, bytes, at, mode});
	return true;
}

void RendererImplemented::SubmitUploads(RHI::IRHICommandList& commandList){
	for(const RecordedUpload& upload : m_uploads){
		if(commandList.UpdateBuffer(upload.buffer, {m_uploadData.data() + upload.data, upload.size}, upload.offset, upload.mode)){
			++m_stats.bufferUploads;
			m_stats.uploadBytes += upload.size;
		}
	}
}

void RendererImplemented::SubmitDraws(RHI::IRHICommandList& commandList){
	// Constant Buffer は Draw ごとに Pool の別 Buffer（同一 View 内で同じ Buffer を書き換えない）。
	// 次の View / Frame で同じ Buffer を再び使う（D3D11 は MAP_WRITE_DISCARD で版が分かれ、
	// SDL_GPU / WebGPU の Uniform は Backend が Draw 時点の内容を複製する）。
	for(ConstantPool& pool : m_constantPools) pool.next = 0;
	RHI::PipelineStateHandle pipeline;
	RHI::BufferHandle vertexBuffer, indexBuffer;
	uint32_t vertexStride = 0;
	std::array<RHI::TextureViewHandle, Effekseer::TextureSlotMax> textures{};
	std::array<RHI::SamplerHandle, Effekseer::TextureSlotMax> samplers{};
	auto constants = [&](uint32_t offset, uint32_t size, RHI::ShaderStage stage, uint32_t slot){
		if(size == 0) return;
		const RHI::BufferHandle buffer = AcquireConstantBuffer(size);
		if(!buffer) return;
		commandList.UpdateBuffer(buffer, {reinterpret_cast<const std::byte*>(m_constantData.data() + offset), size}, 0);
		commandList.SetConstantBuffer(stage, slot, buffer);
		++m_stats.constantUploads;
	};
	for(const RecordedDraw& draw : m_draws){
		if(draw.pipeline != pipeline){
			if(!commandList.SetPipelineState(draw.pipeline)) continue;
			pipeline = draw.pipeline;
			vertexBuffer = {};   // SDL_GPU は Pipeline の Vertex Stride で Binding を検証する
			++m_stats.pipelineBinds;
		}
		if(draw.vertexBuffer != vertexBuffer || draw.vertexStride != vertexStride){
			if(commandList.SetVertexBuffer(0, draw.vertexBuffer, draw.vertexStride, 0)){
				vertexBuffer = draw.vertexBuffer;
				vertexStride = draw.vertexStride;
			}
		}
		if(draw.indexBuffer != indexBuffer && commandList.SetIndexBuffer(draw.indexBuffer, draw.indexFormat, 0)){
			indexBuffer = draw.indexBuffer;
		}
		for(uint32_t slot = 0; slot < draw.textureCount; ++slot){
			if(draw.textures[slot] && draw.textures[slot] != textures[slot]){
				if(m_settings.bindVertexTextures) commandList.SetTextureView(RHI::ShaderStage::Vertex, slot, draw.textures[slot]);
				commandList.SetTextureView(RHI::ShaderStage::Pixel, slot, draw.textures[slot]);
				textures[slot] = draw.textures[slot];
			}
			if(draw.samplers[slot] && draw.samplers[slot] != samplers[slot]){
				if(m_settings.bindVertexTextures) commandList.SetSampler(RHI::ShaderStage::Vertex, slot, draw.samplers[slot]);
				commandList.SetSampler(RHI::ShaderStage::Pixel, slot, draw.samplers[slot]);
				samplers[slot] = draw.samplers[slot];
			}
		}
		// Effekseer HLSL: VS b0 / PS b1（D3D11 .cso）、Portable は Vertex / Fragment Uniform slot 0。
		constants(draw.vertexConstants, draw.vertexConstantSize, RHI::ShaderStage::Vertex, 0);
		constants(draw.pixelConstants, draw.pixelConstantSize, RHI::ShaderStage::Pixel, m_settings.pixelConstantSlot);
		if(draw.instanceCount > 0){
			commandList.DrawIndexedInstanced(draw.indexCount, draw.instanceCount, 0, draw.baseVertex, 0);
		} else{
			commandList.DrawIndexed(draw.indexCount, 0, draw.baseVertex);
		}
	}
}

void RendererImplemented::SetVertexBuffer(const Effekseer::Backend::VertexBufferRef& vertexBuffer, int32_t stride){
	m_currentVertexBuffer = vertexBuffer.DownCast<VertexBuffer>()->Handle();
	m_currentVertexStride = static_cast<uint32_t>(stride);
}

void RendererImplemented::SetIndexBuffer(const Effekseer::Backend::IndexBufferRef& indexBuffer){
	auto* buffer = indexBuffer.DownCast<IndexBuffer>().Get();
	m_currentIndexBuffer = buffer->Handle();
	m_currentIndexFormat = buffer->Format();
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
		// null は直前の Binding を残す（EffekseerRendererDX11 と同じ）。Shader は未使用 Slot を読まない。
		if(textures[slot] == nullptr) continue;
		const RHI::TextureViewHandle view = textures[slot].DownCast<Texture>()->View();
		if(view) m_currentTextures[static_cast<size_t>(slot)] = view;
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

uint32_t RendererImplemented::AppendConstants(const std::vector<uint8_t>& data){
	// 16 byte 境界に揃えて詰める（Pool の Buffer も 16 byte 単位）。
	const uint32_t at = static_cast<uint32_t>((m_constantData.size() + 15u) & ~size_t{15});
	m_constantData.resize(at + ((data.size() + 15u) & ~size_t{15}), 0);
	std::memcpy(m_constantData.data() + at, data.data(), data.size());
	return at;
}

void RendererImplemented::UploadConstants(const std::vector<uint8_t>& vertex, const std::vector<uint8_t>& pixel){
	m_vertexConstantSize = static_cast<uint32_t>(vertex.size());
	m_pixelConstantSize = static_cast<uint32_t>(pixel.size());
	if(!vertex.empty()) m_vertexConstants = AppendConstants(vertex);
	if(!pixel.empty()) m_pixelConstants = AppendConstants(pixel);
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
	// SDL_GPU / WebGPU は Pipeline に Vertex Buffer の Stride が要る（D3D11 は Draw 時の Stride）。
	desc.vertexBuffers = {{0, shader.Layout()->Stride(), false}};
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

bool RendererImplemented::RecordDraw(uint32_t indexCount, uint32_t instanceCount, int32_t baseVertex){
	if(!m_recording || !m_currentShader || !m_currentVertexBuffer || !m_currentIndexBuffer) return false;
	const auto& state = m_renderState->Active();
	RecordedDraw draw;
	draw.pipeline = ResolvePipeline(*m_currentShader, state);
	if(!draw.pipeline) return false;
	draw.vertexBuffer = m_currentVertexBuffer;
	draw.vertexStride = m_currentVertexStride;
	draw.indexBuffer = m_currentIndexBuffer;
	draw.indexFormat = m_currentIndexFormat;
	const Shader* program = m_currentShader->Program();
	const uint32_t required = m_settings.declareResourceCounts && program ? program->PixelTextureCount() : 0;
	draw.textureCount = (std::min)((std::max)(static_cast<uint32_t>(m_textureCount), required), static_cast<uint32_t>(Effekseer::TextureSlotMax));
	const RHI::TextureViewHandle depthView = m_depthTexture != nullptr ? m_depthTexture.DownCast<Texture>()->View() : RHI::TextureViewHandle{};
	for(uint32_t slot = 0; slot < draw.textureCount; ++slot){
		RHI::TextureViewHandle view = slot < static_cast<uint32_t>(m_textureCount) ? m_currentTextures[slot] : RHI::TextureViewHandle{};
		if(!view && m_settings.declareResourceCounts) view = m_whiteView;
		draw.textures[slot] = view;
		// Scene Depth（R32F / D32）は Filter できない Backend がある（WebGPU）。
		const Effekseer::TextureFilterType filter = m_settings.nearestDepthSampler && view && view == depthView
			? Effekseer::TextureFilterType::Nearest : state.TextureFilterTypes[slot];
		draw.samplers[slot] = Sampler(filter, state.TextureWrapTypes[slot]);
	}
	draw.vertexConstants = m_vertexConstants;
	draw.vertexConstantSize = m_vertexConstantSize;
	draw.pixelConstants = m_pixelConstants;
	draw.pixelConstantSize = m_pixelConstantSize;
	draw.indexCount = indexCount;
	draw.instanceCount = instanceCount;
	draw.baseVertex = baseVertex;
	m_draws.push_back(draw);
	++m_stats.drawCalls;
	return true;
}

void RendererImplemented::DrawSprites(int32_t spriteCount, int32_t vertexOffset){
	if(GetRenderMode() != Effekseer::RenderMode::Normal) return;
	if(!RecordDraw(static_cast<uint32_t>(spriteCount * 6), 0, vertexOffset)) return;
	impl->drawcallCount++;
	impl->drawvertexCount += spriteCount * 4;
}

void RendererImplemented::DrawPolygon(int32_t vertexCount, int32_t indexCount){
	if(GetRenderMode() != Effekseer::RenderMode::Normal) return;
	if(!RecordDraw(static_cast<uint32_t>(indexCount), 0, 0)) return;
	impl->drawcallCount++;
	impl->drawvertexCount += vertexCount;
}

void RendererImplemented::DrawPolygonInstanced(int32_t vertexCount, int32_t indexCount, int32_t instanceCount){
	if(GetRenderMode() != Effekseer::RenderMode::Normal) return;
	if(!RecordDraw(static_cast<uint32_t>(indexCount), static_cast<uint32_t>(instanceCount), 0)) return;
	impl->drawcallCount++;
	impl->drawvertexCount += vertexCount * instanceCount;
}

// ---------------------------------------------------------------- factory

Effekseer::RefPtr<Renderer> Renderer::Create(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings){
	auto renderer = Effekseer::MakeRefPtr<RendererImplemented>(settings.squareMaxCount);
	if(!renderer->Initialize(device, shaders, settings)) return nullptr;
	return renderer;
}

} // namespace EffekseerRendererRHI
