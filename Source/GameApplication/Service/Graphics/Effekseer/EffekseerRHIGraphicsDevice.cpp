// =======================================================================
// EffekseerRHIGraphicsDevice.cpp
// =======================================================================
#include "EffekseerRHIGraphicsDevice.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

namespace EffekseerRendererRHI {

namespace {

std::span<const std::byte> AsBytes(const void* data, size_t size){
	return {static_cast<const std::byte*>(data), size};
}

RHI::Format ToVertexFormat(Effekseer::Backend::VertexLayoutFormat format, uint32_t& size){
	using F = Effekseer::Backend::VertexLayoutFormat;
	switch(format){
		case F::R32_FLOAT: size = 4; return RHI::Format::R32_Float;
		case F::R32G32_FLOAT: size = 8; return RHI::Format::RG32_Float;
		case F::R32G32B32_FLOAT: size = 12; return RHI::Format::RGB32_Float;
		case F::R32G32B32A32_FLOAT: size = 16; return RHI::Format::RGBA32_Float;
		case F::R8G8B8A8_UNORM: size = 4; return RHI::Format::RGBA8_UNorm;
		default: size = 4; return RHI::Format::Unknown;   // R8G8B8A8_UINT: GPU Particle専用、未対応
	}
}

struct TextureFormatInfo {
	RHI::Format format = RHI::Format::Unknown;
	uint32_t bytesPerPixel = 0;
	bool canBoxFilter = false;   // 8bit/ch: CPUでMipを作れる
};

TextureFormatInfo ToTextureFormat(Effekseer::Backend::TextureFormatType format){
	using F = Effekseer::Backend::TextureFormatType;
	switch(format){
		case F::R8G8B8A8_UNORM: return {RHI::Format::RGBA8_UNorm, 4, true};
		case F::B8G8R8A8_UNORM: return {RHI::Format::BGRA8_UNorm, 4, true};
		case F::R8_UNORM: return {RHI::Format::R8_UNorm, 1, true};
		case F::R16_FLOAT: return {RHI::Format::R16_Float, 2, false};
		case F::R32_FLOAT: return {RHI::Format::R32_Float, 4, false};
		case F::R16G16_FLOAT: return {RHI::Format::RG16_Float, 4, false};
		case F::R16G16B16A16_FLOAT: return {RHI::Format::RGBA16_Float, 8, false};
		case F::R32G32B32A32_FLOAT: return {RHI::Format::RGBA32_Float, 16, false};
		default: return {};   // BC* / *_SRGB: Gamma空間のPNG / TGAでは出ない。DDSは未対応
	}
}

uint32_t FullMipCount(uint32_t width, uint32_t height){
	uint32_t count = 1;
	while(width > 1 || height > 1){
		width = (std::max)(1u, width / 2);
		height = (std::max)(1u, height / 2);
		++count;
	}
	return count;
}

// 8bit/ch画像の2x2 box filter縮小（端は clamp）。
void Downsample(const uint8_t* src, uint32_t srcW, uint32_t srcH, uint32_t channels, uint8_t* dst, uint32_t dstW, uint32_t dstH){
	for(uint32_t y = 0; y < dstH; ++y){
		const uint32_t y0 = (std::min)(y * 2, srcH - 1);
		const uint32_t y1 = (std::min)(y * 2 + 1, srcH - 1);
		for(uint32_t x = 0; x < dstW; ++x){
			const uint32_t x0 = (std::min)(x * 2, srcW - 1);
			const uint32_t x1 = (std::min)(x * 2 + 1, srcW - 1);
			for(uint32_t c = 0; c < channels; ++c){
				const uint32_t sum =
					src[(y0 * srcW + x0) * channels + c] + src[(y0 * srcW + x1) * channels + c] +
					src[(y1 * srcW + x0) * channels + c] + src[(y1 * srcW + x1) * channels + c];
				dst[(y * dstW + x) * channels + c] = static_cast<uint8_t>((sum + 2) / 4);
			}
		}
	}
}

} // namespace

// 資源はGraphicsDeviceを参照で保持する（Rendererより長生きする資源があるため）。
VertexBuffer::VertexBuffer(GraphicsDevice* device) : m_device(GraphicsDeviceRef::FromPinned(device)){}
IndexBuffer::IndexBuffer(GraphicsDevice* device) : m_device(GraphicsDeviceRef::FromPinned(device)){}
Shader::Shader(GraphicsDevice* device) : m_device(GraphicsDeviceRef::FromPinned(device)){}
Texture::Texture(GraphicsDevice* device) : m_device(GraphicsDeviceRef::FromPinned(device)){}

// ---------------------------------------------------------------- VertexBuffer

VertexBuffer::~VertexBuffer(){
	if(m_buffer && m_device != nullptr && m_device->Device()) m_device->Device()->DestroyBuffer(m_buffer);
}

bool VertexBuffer::Init(int32_t size, const void* initialData, bool isDynamic){
	RHI::IRHIDevice* rhi = m_device->Device();
	if(!rhi || size <= 0) return false;
	RHI::BufferDesc desc;
	desc.byteSize = static_cast<uint32_t>(size);
	desc.stride = 4;   // Draw時に実Strideを指定する。0はRHIが拒否する
	desc.bindFlags = RHI::BufferBindFlags::Vertex;
	desc.initialState = RHI::ResourceState::VertexBuffer;
	desc.debugName = isDynamic ? "Effekseer.DynamicVertexBuffer" : "Effekseer.VertexBuffer";
	if(isDynamic){
		desc.usage = RHI::ResourceUsage::Dynamic;
		desc.cpuAccess = RHI::CpuAccessFlags::Write;
	} else{
		desc.usage = initialData ? RHI::ResourceUsage::Immutable : RHI::ResourceUsage::Default;
	}
	m_buffer = rhi->CreateBuffer(desc, initialData ? AsBytes(initialData, size) : std::span<const std::byte>{});
	m_size = size;
	m_dynamic = isDynamic;
	return static_cast<bool>(m_buffer);
}

void VertexBuffer::UpdateData(const void* src, int32_t size, int32_t offset){
	if(!m_buffer || size <= 0) return;
	// EffekseerのVertexBufferRingは同じFrame内でOffsetを単調に進め、満杯で0へ戻る。
	// 既に書いた範囲の後ろなら追記（NoOverwrite）、戻ったら新しい版（Discard）。
	RHI::BufferUpdateMode mode = RHI::BufferUpdateMode::Discard;
	if(m_dynamic && offset > 0 && offset >= m_cursor) mode = RHI::BufferUpdateMode::NoOverwrite;
	if(m_device->UploadBuffer(m_buffer, src, size, offset, mode)){
		m_cursor = offset + size;
	}
}

// ---------------------------------------------------------------- IndexBuffer

IndexBuffer::~IndexBuffer(){
	if(m_buffer && m_device != nullptr && m_device->Device()) m_device->Device()->DestroyBuffer(m_buffer);
}

bool IndexBuffer::Init(int32_t elementCount, const void* initialData, Effekseer::Backend::IndexBufferStrideType stride){
	RHI::IRHIDevice* rhi = m_device->Device();
	if(!rhi || elementCount <= 0) return false;
	strideType_ = stride;
	elementCount_ = elementCount;
	const uint32_t elementSize = stride == Effekseer::Backend::IndexBufferStrideType::Stride2 ? 2u : 4u;
	m_byteSize = static_cast<int32_t>(elementSize * static_cast<uint32_t>(elementCount));
	RHI::BufferDesc desc;
	desc.byteSize = static_cast<uint32_t>(m_byteSize);
	desc.stride = elementSize;
	desc.usage = RHI::ResourceUsage::Default;
	desc.bindFlags = RHI::BufferBindFlags::Index;
	desc.initialState = RHI::ResourceState::IndexBuffer;
	desc.debugName = "Effekseer.IndexBuffer";
	m_buffer = rhi->CreateBuffer(desc, initialData ? AsBytes(initialData, m_byteSize) : std::span<const std::byte>{});
	return static_cast<bool>(m_buffer);
}

void IndexBuffer::UpdateData(const void* src, int32_t size, int32_t offset){
	if(!m_buffer || size <= 0) return;
	m_device->UploadBuffer(m_buffer, src, size, offset);
}

// ---------------------------------------------------------------- UniformBuffer

bool UniformBuffer::Init(int32_t size, const void* initialData){
	if(size <= 0) return false;
	m_data.assign(static_cast<size_t>(size), 0);
	if(initialData) std::memcpy(m_data.data(), initialData, m_data.size());
	return true;
}

void UniformBuffer::UpdateData(const void* src, int32_t size, int32_t offset){
	if(offset < 0 || size <= 0 || static_cast<size_t>(offset + size) > m_data.size()) return;
	std::memcpy(m_data.data() + offset, src, static_cast<size_t>(size));
}

// ---------------------------------------------------------------- VertexLayout

VertexLayout::VertexLayout(const Effekseer::Backend::VertexLayoutElement* elements, int32_t count){
	uint32_t offset = 0;
	m_elements.reserve(static_cast<size_t>(count));
	for(int32_t i = 0; i < count; ++i){
		uint32_t size = 0;
		RHI::InputElementDesc element;
		element.semanticName = elements[i].SemanticName.c_str();
		element.semanticIndex = static_cast<uint32_t>(elements[i].SemanticIndex);
		element.format = ToVertexFormat(elements[i].Format, size);
		element.inputSlot = 0;
		element.alignedByteOffset = offset;
		offset += size;
		m_elements.push_back(std::move(element));
	}
	m_stride = offset;
}

// ---------------------------------------------------------------- Shader

Shader::~Shader(){
	if(m_device == nullptr || !m_device->Device()) return;
	if(m_vertex) m_device->Device()->DestroyShader(m_vertex);
	if(m_pixel) m_device->Device()->DestroyShader(m_pixel);
}

bool Shader::Init(const void* vsData, int32_t vsSize, const void* psData, int32_t psSize,
	const RHI::ShaderDesc& vertexDesc, const RHI::ShaderDesc& pixelDesc){
	RHI::IRHIDevice* rhi = m_device->Device();
	if(!rhi || !vsData || !psData || vsSize <= 0 || psSize <= 0) return false;
	RHI::ShaderDesc vs = vertexDesc;
	vs.stage = RHI::ShaderStage::Vertex;
	if(vs.entryPoint.empty()) vs.entryPoint = "main";
	if(vs.debugName.empty()) vs.debugName = "Effekseer.VS";
	RHI::ShaderDesc ps = pixelDesc;
	ps.stage = RHI::ShaderStage::Pixel;
	if(ps.entryPoint.empty()) ps.entryPoint = "main";
	if(ps.debugName.empty()) ps.debugName = "Effekseer.PS";
	m_vertex = rhi->CreateShader(vs, AsBytes(vsData, static_cast<size_t>(vsSize)));
	m_pixel = rhi->CreateShader(ps, AsBytes(psData, static_cast<size_t>(psSize)));
	m_pixelTextures = ps.sampledTextures;
	m_id = m_device->NextShaderId();
	return m_vertex && m_pixel;
}

// ---------------------------------------------------------------- Texture

Texture::~Texture(){
	ReleaseResources();
}

void Texture::ReleaseResources(){
	if(!m_external && m_device != nullptr && m_device->Device()){
		if(m_view) m_device->Device()->DestroyTextureView(m_view);
		if(m_texture) m_device->Device()->DestroyTexture(m_texture);
	}
	m_view = {};
	m_texture = {};
	m_external = false;
}

bool Texture::Init(const Effekseer::Backend::TextureParameter& param, const Effekseer::CustomVector<uint8_t>& initialData){
	ReleaseResources();
	RHI::IRHIDevice* rhi = m_device->Device();
	if(!rhi) return false;
	if(param.Dimension != 2 || param.Size[0] <= 0 || param.Size[1] <= 0 || param.SampleCount > 1) return false;
	if((param.Usage & Effekseer::Backend::TextureUsageType::RenderTarget) != Effekseer::Backend::TextureUsageType::None) return false;

	const TextureFormatInfo info = ToTextureFormat(param.Format);
	if(info.format == RHI::Format::Unknown){
		Effekseer::Log(Effekseer::LogType::Error, "EffekseerRendererRHI: texture format is not supported (" +
			std::to_string(static_cast<int>(param.Format)) + ")");
		return false;
	}

	const uint32_t width = static_cast<uint32_t>(param.Size[0]);
	const uint32_t height = static_cast<uint32_t>(param.Size[1]);
	const size_t baseSize = static_cast<size_t>(width) * height * info.bytesPerPixel;
	const bool providedMips = param.MipLevelCount > 1 && initialData.size() > baseSize;
	uint32_t mipLevels = 1;
	if(param.MipLevelCount < 1 || param.MipLevelCount > 1){
		// 0 = 全段生成（EffekseerのPNG / TGA Loader）、>1 = 指定段数（DDS等）
		mipLevels = param.MipLevelCount < 1 ? FullMipCount(width, height)
			: (std::min)(static_cast<uint32_t>(param.MipLevelCount), FullMipCount(width, height));
	}

	std::vector<uint8_t> chain;
	std::span<const std::byte> upload;
	if(!initialData.empty()){
		if(mipLevels > 1 && !providedMips){
			if(info.canBoxFilter && initialData.size() >= baseSize){
				size_t total = 0;
				for(uint32_t level = 0; level < mipLevels; ++level){
					total += static_cast<size_t>((std::max)(1u, width >> level)) * (std::max)(1u, height >> level) * info.bytesPerPixel;
				}
				chain.resize(total);
				std::memcpy(chain.data(), initialData.data(), baseSize);
				size_t srcOffset = 0;
				size_t dstOffset = baseSize;
				for(uint32_t level = 1; level < mipLevels; ++level){
					const uint32_t sw = (std::max)(1u, width >> (level - 1));
					const uint32_t sh = (std::max)(1u, height >> (level - 1));
					const uint32_t dw = (std::max)(1u, width >> level);
					const uint32_t dh = (std::max)(1u, height >> level);
					Downsample(chain.data() + srcOffset, sw, sh, info.bytesPerPixel, chain.data() + dstOffset, dw, dh);
					srcOffset = dstOffset;
					dstOffset += static_cast<size_t>(dw) * dh * info.bytesPerPixel;
				}
				upload = AsBytes(chain.data(), chain.size());
			} else{
				mipLevels = 1;   // CPUで縮小できない形式は1段
				upload = AsBytes(initialData.data(), (std::min)(initialData.size(), baseSize));
			}
		} else{
			upload = AsBytes(initialData.data(), initialData.size());
		}
	}

	RHI::TextureDesc desc;
	desc.width = width;
	desc.height = height;
	desc.mipLevels = static_cast<uint16_t>(mipLevels);
	desc.format = info.format;
	desc.usage = upload.empty() ? RHI::ResourceUsage::Default : RHI::ResourceUsage::Immutable;
	desc.bindFlags = RHI::TextureBindFlags::ShaderResource;
	desc.initialState = RHI::ResourceState::ShaderResource;
	desc.debugName = "Effekseer.Texture";
	m_texture = rhi->CreateTexture(desc, upload, width * info.bytesPerPixel);
	if(!m_texture) return false;

	RHI::TextureViewDesc view;
	view.texture = m_texture;
	view.type = RHI::TextureViewType::ShaderResource;
	view.format = info.format;
	view.mipLevelCount = desc.mipLevels;
	view.debugName = "Effekseer.TextureView";
	m_view = rhi->CreateTextureView(view);
	if(!m_view){
		ReleaseResources();
		return false;
	}

	param_ = param;
	param_.MipLevelCount = static_cast<int32_t>(mipLevels);
	return true;
}

void Texture::InitExternal(RHI::TextureViewHandle view, int32_t width, int32_t height){
	ReleaseResources();
	m_view = view;
	m_external = true;
	param_ = {};
	param_.Size = {width, height, 1};
}

// ---------------------------------------------------------------- GraphicsDevice

bool GraphicsDevice::UploadBuffer(RHI::BufferHandle buffer, const void* data, int32_t size, int32_t offset, RHI::BufferUpdateMode mode){
	if(!Device() || !buffer || !data || size <= 0 || offset < 0) return false;
	if(m_recorder){
		return m_recorder->RecordUpload(buffer, data, size, offset, mode);
	}
	const std::span<const std::byte> bytes = AsBytes(data, static_cast<size_t>(size));
	RHI::CommandListCreateDesc createDesc;
	createDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> list = m_device->CreateCommandList(createDesc);
	if(!list) return false;
	list->Begin();
	const bool ok = list->UpdateBuffer(buffer, bytes, static_cast<uint32_t>(offset), mode);
	list->End();
	if(RHI::IRHICommandQueue* queue = m_device->GetQueue(RHI::CommandQueueType::Graphics)){
		std::array<RHI::IRHICommandList*, 1> lists{list.get()};
		RHI::QueueSubmitDesc submit;
		submit.commandLists = lists;
		queue->Submit(submit);
	}
	return ok;
}

Effekseer::Backend::VertexBufferRef GraphicsDevice::CreateVertexBuffer(int32_t size, const void* initialData, bool isDynamic){
	auto buffer = Effekseer::MakeRefPtr<VertexBuffer>(this);
	if(!buffer->Init(size, initialData, isDynamic)) return nullptr;
	return buffer;
}

Effekseer::Backend::IndexBufferRef GraphicsDevice::CreateIndexBuffer(int32_t elementCount, const void* initialData, Effekseer::Backend::IndexBufferStrideType stride){
	auto buffer = Effekseer::MakeRefPtr<IndexBuffer>(this);
	if(!buffer->Init(elementCount, initialData, stride)) return nullptr;
	return buffer;
}

bool GraphicsDevice::UpdateVertexBuffer(Effekseer::Backend::VertexBufferRef& buffer, int32_t size, int32_t offset, const void* data){
	if(buffer == nullptr) return false;
	buffer.DownCast<VertexBuffer>()->UpdateData(data, size, offset);
	return true;
}

bool GraphicsDevice::UpdateIndexBuffer(Effekseer::Backend::IndexBufferRef& buffer, int32_t size, int32_t offset, const void* data){
	if(buffer == nullptr) return false;
	buffer.DownCast<IndexBuffer>()->UpdateData(data, size, offset);
	return true;
}

bool GraphicsDevice::UpdateUniformBuffer(Effekseer::Backend::UniformBufferRef& buffer, int32_t size, int32_t offset, const void* data){
	if(buffer == nullptr) return false;
	buffer.DownCast<UniformBuffer>()->UpdateData(data, size, offset);
	return true;
}

Effekseer::Backend::VertexLayoutRef GraphicsDevice::CreateVertexLayout(const Effekseer::Backend::VertexLayoutElement* elements, int32_t elementCount){
	return Effekseer::MakeRefPtr<VertexLayout>(elements, elementCount);
}

Effekseer::Backend::UniformBufferRef GraphicsDevice::CreateUniformBuffer(int32_t size, const void* initialData){
	auto buffer = Effekseer::MakeRefPtr<UniformBuffer>();
	if(!buffer->Init(size, initialData)) return nullptr;
	return buffer;
}

Effekseer::Backend::TextureRef GraphicsDevice::CreateTexture(const Effekseer::Backend::TextureParameter& param, const Effekseer::CustomVector<uint8_t>& initialData){
	auto texture = Effekseer::MakeRefPtr<Texture>(this);
	if(!texture->Init(param, initialData)) return nullptr;
	return texture;
}

Effekseer::Backend::ShaderRef GraphicsDevice::CreateShaderFromBinary(const void* vsData, int32_t vsDataSize, const void* psData, int32_t psDataSize){
	return CreateShader(vsData, vsDataSize, psData, psDataSize, RHI::ShaderDesc{}, RHI::ShaderDesc{});
}

Effekseer::Backend::ShaderRef GraphicsDevice::CreateShader(const void* vsData, int32_t vsDataSize, const void* psData, int32_t psDataSize,
	const RHI::ShaderDesc& vertexDesc, const RHI::ShaderDesc& pixelDesc){
	auto shader = Effekseer::MakeRefPtr<Shader>(this);
	if(!shader->Init(vsData, vsDataSize, psData, psDataSize, vertexDesc, pixelDesc)) return nullptr;
	return shader;
}

Effekseer::Backend::TextureRef GraphicsDevice::CreateExternalTexture(RHI::TextureViewHandle view, int32_t width, int32_t height){
	auto texture = Effekseer::MakeRefPtr<Texture>(this);
	texture->InitExternal(view, width, height);
	return texture;
}

} // namespace EffekseerRendererRHI
