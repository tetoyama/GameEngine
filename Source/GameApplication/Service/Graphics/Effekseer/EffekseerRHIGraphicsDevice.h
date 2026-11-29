// =======================================================================
// EffekseerRHIGraphicsDevice.h
//
// Effekseer::Backend::GraphicsDevice をエンジンRHI（RHI::IRHIDevice / IRHICommandList）
// だけで実装する。D3D11固有の呼び出しを含まないので、RHIの別Backend（SDL_GPU / WebGPU）
// でもそのまま動く。構成は EffekseerRendererDX11/GraphicsDevice.* を下敷きにしている
// （Effekseer, MIT License, Copyright (c) 2011 Effekseer Project）。
//
// - Vertex Buffer: Dynamic（CPU書込）か Immutable。更新は描画中のCommand Listへ積む。
// - Index Buffer : Default。Effekseerは生成直後に1回書くだけ。
// - Texture      : RGBA8 / BGRA8 / R8 / 16F / 32F。Mipは CPU で box filter 生成して
//                  全段を初期データとして渡す（RHIにGenerateMipsコマンドが無いため）。
// - Shader       : Engine Shader Pipeline（FxCompile → Asset/Shader/Effekseer/*.cso）の
//                  Bytecodeを受け取る。Runtime Compileはしない。
// =======================================================================
#pragma once

#include <Effekseer.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Service/Graphics/RHI/RHIInterfaces.h"

namespace EffekseerRendererRHI {

class GraphicsDevice;
using GraphicsDeviceRef = Effekseer::RefPtr<GraphicsDevice>;

class VertexBuffer final : public Effekseer::Backend::VertexBuffer {
public:
	explicit VertexBuffer(GraphicsDevice* device);
	~VertexBuffer() override;
	bool Init(int32_t size, const void* initialData, bool isDynamic);
	void UpdateData(const void* src, int32_t size, int32_t offset) override;
	RHI::BufferHandle Handle() const noexcept { return m_buffer; }
	int32_t Size() const noexcept { return m_size; }

private:
	GraphicsDeviceRef m_device;
	RHI::BufferHandle m_buffer;
	int32_t m_size = 0;
	int32_t m_cursor = 0;   // 現在の版で書いた末尾（Ring追記の判定）
	bool m_dynamic = false;
};

class IndexBuffer final : public Effekseer::Backend::IndexBuffer {
public:
	explicit IndexBuffer(GraphicsDevice* device);
	~IndexBuffer() override;
	bool Init(int32_t elementCount, const void* initialData, Effekseer::Backend::IndexBufferStrideType stride);
	void UpdateData(const void* src, int32_t size, int32_t offset) override;
	RHI::BufferHandle Handle() const noexcept { return m_buffer; }
	RHI::IndexFormat Format() const noexcept {
		return strideType_ == Effekseer::Backend::IndexBufferStrideType::Stride2
			? RHI::IndexFormat::UInt16 : RHI::IndexFormat::UInt32;
	}

private:
	GraphicsDeviceRef m_device;
	RHI::BufferHandle m_buffer;
	int32_t m_byteSize = 0;
};

// Built-in描画はShader側のCPU Constant Bufferを使う（Shader::SetConstantBuffer）。
// これはMaterial / GPU Particle用のCPU保持だけ（GPU側はDraw時にPoolから確保）。
class UniformBuffer final : public Effekseer::Backend::UniformBuffer {
public:
	bool Init(int32_t size, const void* initialData);
	void UpdateData(const void* src, int32_t size, int32_t offset);
	const std::vector<uint8_t>& Data() const noexcept { return m_data; }

private:
	std::vector<uint8_t> m_data;
};

class VertexLayout final : public Effekseer::Backend::VertexLayout {
public:
	VertexLayout(const Effekseer::Backend::VertexLayoutElement* elements, int32_t count);
	const std::vector<RHI::InputElementDesc>& Elements() const noexcept { return m_elements; }
	uint32_t Stride() const noexcept { return m_stride; }

private:
	std::vector<RHI::InputElementDesc> m_elements;
	uint32_t m_stride = 0;
};

class Shader final : public Effekseer::Backend::Shader {
public:
	explicit Shader(GraphicsDevice* device);
	~Shader() override;
	bool Init(const void* vsData, int32_t vsSize, const void* psData, int32_t psSize);
	RHI::ShaderHandle VertexShader() const noexcept { return m_vertex; }
	RHI::ShaderHandle PixelShader() const noexcept { return m_pixel; }
	// PSO Cache Key用の一意ID（Handleは再利用されるので別に振る）。
	uint32_t Id() const noexcept { return m_id; }

private:
	GraphicsDeviceRef m_device;
	RHI::ShaderHandle m_vertex;
	RHI::ShaderHandle m_pixel;
	uint32_t m_id = 0;
};

class Texture final : public Effekseer::Backend::Texture {
public:
	explicit Texture(GraphicsDevice* device);
	~Texture() override;
	bool Init(const Effekseer::Backend::TextureParameter& param, const Effekseer::CustomVector<uint8_t>& initialData);
	// 外部所有のView（Frame Graphの資源など）を参照する。破棄しない。
	void InitExternal(RHI::TextureViewHandle view, int32_t width, int32_t height);
	RHI::TextureViewHandle View() const noexcept { return m_view; }

private:
	void ReleaseResources();
	GraphicsDeviceRef m_device;
	RHI::TextureHandle m_texture;
	RHI::TextureViewHandle m_view;
	bool m_external = false;
};

class GraphicsDevice final : public Effekseer::Backend::GraphicsDevice {
public:
	explicit GraphicsDevice(RHI::IRHIDevice* device)
		: m_device(device), m_lifetime(device ? device->GetLifetimeToken() : RHI::IRHIDevice::LifetimeToken{}){}
	~GraphicsDevice() override = default;

	// RHI Deviceが破棄済みならnull（Effect資源がGraphicsより後に解放される場合の保護）。
	RHI::IRHIDevice* Device() const noexcept { return m_lifetime.expired() ? nullptr : m_device; }

	// 描画中のCommand List（Renderer::BeginRendering〜EndRendering）。
	// nullの間のBuffer更新は使い捨てのCommand Listで即時Submitする。
	void SetCommandList(RHI::IRHICommandList* commandList) noexcept { m_commandList = commandList; }
	RHI::IRHICommandList* CommandList() const noexcept { return m_commandList; }
	bool UploadBuffer(RHI::BufferHandle buffer, const void* data, int32_t size, int32_t offset,
		RHI::BufferUpdateMode mode = RHI::BufferUpdateMode::Discard);

	uint32_t NextShaderId() noexcept { return ++m_shaderIdCounter; }

	Effekseer::Backend::VertexBufferRef CreateVertexBuffer(int32_t size, const void* initialData, bool isDynamic) override;
	Effekseer::Backend::IndexBufferRef CreateIndexBuffer(int32_t elementCount, const void* initialData, Effekseer::Backend::IndexBufferStrideType stride) override;
	bool UpdateVertexBuffer(Effekseer::Backend::VertexBufferRef& buffer, int32_t size, int32_t offset, const void* data) override;
	bool UpdateIndexBuffer(Effekseer::Backend::IndexBufferRef& buffer, int32_t size, int32_t offset, const void* data) override;
	bool UpdateUniformBuffer(Effekseer::Backend::UniformBufferRef& buffer, int32_t size, int32_t offset, const void* data) override;
	Effekseer::Backend::VertexLayoutRef CreateVertexLayout(const Effekseer::Backend::VertexLayoutElement* elements, int32_t elementCount) override;
	Effekseer::Backend::UniformBufferRef CreateUniformBuffer(int32_t size, const void* initialData) override;
	Effekseer::Backend::TextureRef CreateTexture(const Effekseer::Backend::TextureParameter& param, const Effekseer::CustomVector<uint8_t>& initialData) override;
	Effekseer::Backend::ShaderRef CreateShaderFromBinary(const void* vsData, int32_t vsDataSize, const void* psData, int32_t psDataSize) override;
	std::string GetDeviceName() const override { return "GameEngine RHI"; }

	// 外部View（Frame Graph資源）を包むTexture。
	Effekseer::Backend::TextureRef CreateExternalTexture(RHI::TextureViewHandle view, int32_t width, int32_t height);

private:
	RHI::IRHIDevice* m_device = nullptr;
	RHI::IRHIDevice::LifetimeToken m_lifetime;
	RHI::IRHICommandList* m_commandList = nullptr;
	uint32_t m_shaderIdCounter = 0;
};

} // namespace EffekseerRendererRHI
