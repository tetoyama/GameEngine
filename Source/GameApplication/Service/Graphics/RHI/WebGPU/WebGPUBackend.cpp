// =======================================================================
//
// WebGPUBackend.cpp
//
// 設計は WebGPUBackend.h の冒頭を参照。SDLGPUBackend.cpp と同じ RHI 契約
// (Render Pass 単位、Barrier は検証と状態記録のみ、Uniform は CPU 側の影を持つ) に揃えている。
//
// Uniform: RHI の Constant Buffer は CPU 側の影 (bytes) だけを持ち、Draw / Dispatch の時点の内容を
//   Command List ごとの Uniform Ring (256 KiB の GPU Buffer の列) へ詰めて Dynamic Offset で Bind する。
//   Ring の中身は Queue::Submit で wgpuQueueWriteBuffer してから Command Buffer を提出する
//   (writeBuffer は Queue 上で後続の Submit より前に実行される)。D3D11 と同じ「Draw 時点の内容」になる。
// 非 Uniform Buffer の UpdateBuffer は Staging Buffer + CopyBufferToBuffer を Encoder に積む (記録順を保つ)。
//
// =======================================================================
#include "WebGPUBackend.h"
#include "Service/Graphics/RHI/RHIResourcePool.h"

#include <webgpu/webgpu.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace RHI {

// ---------------------------------------------------------------- native handle RAII
template<typename T, void (*ReleaseFunction)(T)>
class NativeRef {
public:
	NativeRef() = default;
	explicit NativeRef(T value) : m_value(value) {}
	NativeRef(NativeRef&& other) noexcept : m_value(std::exchange(other.m_value, nullptr)) {}
	NativeRef& operator=(NativeRef&& other) noexcept {
		if(this != &other){ reset(); m_value = std::exchange(other.m_value, nullptr); }
		return *this;
	}
	NativeRef(const NativeRef&) = delete;
	NativeRef& operator=(const NativeRef&) = delete;
	~NativeRef(){ reset(); }
	void reset(T value = nullptr){ if(m_value) ReleaseFunction(m_value); m_value = value; }
	T get() const noexcept { return m_value; }
	explicit operator bool() const noexcept { return m_value != nullptr; }
private:
	T m_value = nullptr;
};

using InstanceRef = NativeRef<WGPUInstance, wgpuInstanceRelease>;
using AdapterRef = NativeRef<WGPUAdapter, wgpuAdapterRelease>;
using DeviceRef = NativeRef<WGPUDevice, wgpuDeviceRelease>;
using QueueRef = NativeRef<WGPUQueue, wgpuQueueRelease>;
using SurfaceRef = NativeRef<WGPUSurface, wgpuSurfaceRelease>;
using BufferRef = NativeRef<WGPUBuffer, wgpuBufferRelease>;
using TextureRef = NativeRef<WGPUTexture, wgpuTextureRelease>;
using TextureViewRef = NativeRef<WGPUTextureView, wgpuTextureViewRelease>;
using SamplerRef = NativeRef<WGPUSampler, wgpuSamplerRelease>;
using ShaderModuleRef = NativeRef<WGPUShaderModule, wgpuShaderModuleRelease>;
using BindGroupLayoutRef = NativeRef<WGPUBindGroupLayout, wgpuBindGroupLayoutRelease>;
using BindGroupRef = NativeRef<WGPUBindGroup, wgpuBindGroupRelease>;
using PipelineLayoutRef = NativeRef<WGPUPipelineLayout, wgpuPipelineLayoutRelease>;
using RenderPipelineRef = NativeRef<WGPURenderPipeline, wgpuRenderPipelineRelease>;
using ComputePipelineRef = NativeRef<WGPUComputePipeline, wgpuComputePipelineRelease>;
using CommandEncoderRef = NativeRef<WGPUCommandEncoder, wgpuCommandEncoderRelease>;
using CommandBufferRef = NativeRef<WGPUCommandBuffer, wgpuCommandBufferRelease>;
using RenderPassRef = NativeRef<WGPURenderPassEncoder, wgpuRenderPassEncoderRelease>;
using ComputePassRef = NativeRef<WGPUComputePassEncoder, wgpuComputePassEncoderRelease>;

// Adapter / Device の非同期取得状態。Backend と Device が共有する。
struct WebGPUBackend::State {
	WebGPUInitStatus status = WebGPUInitStatus::NotStarted;
	std::string error;
	std::string adapterDescription;
	bool debugLayer = false;
	InstanceRef instance;
	AdapterRef adapter;
	DeviceRef device;
	WGPULimits limits = WGPU_LIMITS_INIT;
	bool float32Filterable = false;
	bool depth32Stencil8 = false;
	bool deviceUsed = false;   // CreateDevice は 1 回だけ
};

namespace {

WGPUStringView View(std::string_view text){ return { text.data(), text.size() }; }
std::string ToString(WGPUStringView view){
	if(!view.data) return {};
	return view.length == WGPU_STRLEN ? std::string(view.data) : std::string(view.data, view.length);
}

// Verify tooling と同じ "[log] <level> <source>: <message>"。
void Log(const char* level, const std::string& message){
	std::fprintf(stderr, "[log] %s WebGPU: %s\n", level, message.c_str());
	std::fflush(stderr);
}

bool Error(const std::string& message){ Log("error", message); return false; }

constexpr uint32_t kUniformBlockSize = 256u * 1024u;
constexpr uint32_t kMaxSlots = 16;
constexpr uint32_t kStageCount = 3;   // Vertex, Pixel, Compute

uint32_t AlignUp(uint32_t value, uint32_t alignment){ return (value + alignment - 1) / alignment * alignment; }

WGPUTextureFormat TextureFormat(Format format){
	switch(format){
	case Format::R8_UNorm: return WGPUTextureFormat_R8Unorm;
	case Format::RG8_UNorm: return WGPUTextureFormat_RG8Unorm;
	case Format::RGBA8_UNorm: return WGPUTextureFormat_RGBA8Unorm;
	case Format::RGBA8_UNorm_sRGB: return WGPUTextureFormat_RGBA8UnormSrgb;
	case Format::BGRA8_UNorm: return WGPUTextureFormat_BGRA8Unorm;
	case Format::R16_UInt: return WGPUTextureFormat_R16Uint;
	case Format::R32_UInt: return WGPUTextureFormat_R32Uint;
	case Format::R16_Float: return WGPUTextureFormat_R16Float;
	case Format::R32_Float: return WGPUTextureFormat_R32Float;
	case Format::RG16_Float: return WGPUTextureFormat_RG16Float;
	case Format::RG32_Float: return WGPUTextureFormat_RG32Float;
	case Format::RGBA16_Float: return WGPUTextureFormat_RGBA16Float;
	case Format::RGBA32_Float: return WGPUTextureFormat_RGBA32Float;
	case Format::RGBA32_UInt: return WGPUTextureFormat_RGBA32Uint;
	case Format::D24_UNorm_S8_UInt: return WGPUTextureFormat_Depth24PlusStencil8;
	case Format::D32_Float: return WGPUTextureFormat_Depth32Float;
	case Format::D32_Float_S8X24_UInt: return WGPUTextureFormat_Depth32FloatStencil8;
	default: return WGPUTextureFormat_Undefined;
	}
}
Format FromNative(WGPUTextureFormat format){
	if(format == WGPUTextureFormat_BGRA8Unorm) return Format::BGRA8_UNorm;
	if(format == WGPUTextureFormat_RGBA8Unorm) return Format::RGBA8_UNorm;
	return Format::Unknown;
}
uint32_t FormatSize(Format format){
	switch(format){
	case Format::R8_UNorm: return 1;
	case Format::RG8_UNorm: case Format::R16_UInt: case Format::R16_Float: return 2;
	case Format::RGBA8_UNorm: case Format::RGBA8_UNorm_sRGB: case Format::BGRA8_UNorm: case Format::R32_UInt:
	case Format::R32_Float: case Format::RG16_Float: case Format::D32_Float: return 4;
	case Format::RG32_Float: case Format::RGBA16_Float: return 8;
	case Format::RGB32_Float: return 12;
	case Format::RGBA32_Float: case Format::RGBA32_UInt: return 16;
	default: return 0;
	}
}
bool IsDepth(Format format){
	return format == Format::D24_UNorm_S8_UInt || format == Format::D32_Float || format == Format::D32_Float_S8X24_UInt;
}
bool HasStencil(Format format){ return format == Format::D24_UNorm_S8_UInt || format == Format::D32_Float_S8X24_UInt; }
bool IsUInt(Format format){ return format == Format::R16_UInt || format == Format::R32_UInt || format == Format::RGBA32_UInt; }
bool IsFloat32(Format format){ return format == Format::R32_Float || format == Format::RG32_Float || format == Format::RGBA32_Float; }

WGPUVertexFormat VertexFormat(Format format){
	switch(format){
	case Format::R32_Float: return WGPUVertexFormat_Float32;
	case Format::RG32_Float: return WGPUVertexFormat_Float32x2;
	case Format::RGB32_Float: return WGPUVertexFormat_Float32x3;
	case Format::RGBA32_Float: return WGPUVertexFormat_Float32x4;
	case Format::RGBA8_UNorm: return WGPUVertexFormat_Unorm8x4;
	case Format::R32_UInt: return WGPUVertexFormat_Uint32;
	case Format::RGBA32_UInt: return WGPUVertexFormat_Uint32x4;
	default: return static_cast<WGPUVertexFormat>(0);
	}
}
WGPUCompareFunction Compare(ComparisonFunc value){
	switch(value){
	case ComparisonFunc::Never: return WGPUCompareFunction_Never;
	case ComparisonFunc::Less: return WGPUCompareFunction_Less;
	case ComparisonFunc::Equal: return WGPUCompareFunction_Equal;
	case ComparisonFunc::LessEqual: return WGPUCompareFunction_LessEqual;
	case ComparisonFunc::Greater: return WGPUCompareFunction_Greater;
	case ComparisonFunc::NotEqual: return WGPUCompareFunction_NotEqual;
	case ComparisonFunc::GreaterEqual: return WGPUCompareFunction_GreaterEqual;
	default: return WGPUCompareFunction_Always;
	}
}
WGPUBlendFactor Blend(BlendFactor value){
	switch(value){
	case BlendFactor::Zero: return WGPUBlendFactor_Zero;
	case BlendFactor::One: return WGPUBlendFactor_One;
	case BlendFactor::SourceColor: return WGPUBlendFactor_Src;
	case BlendFactor::InverseSourceColor: return WGPUBlendFactor_OneMinusSrc;
	case BlendFactor::SourceAlpha: return WGPUBlendFactor_SrcAlpha;
	case BlendFactor::InverseSourceAlpha: return WGPUBlendFactor_OneMinusSrcAlpha;
	case BlendFactor::DestinationColor: return WGPUBlendFactor_Dst;
	case BlendFactor::InverseDestinationColor: return WGPUBlendFactor_OneMinusDst;
	case BlendFactor::DestinationAlpha: return WGPUBlendFactor_DstAlpha;
	default: return WGPUBlendFactor_OneMinusDstAlpha;
	}
}
WGPUBlendOperation BlendOp(BlendOperation value){
	switch(value){
	case BlendOperation::Add: return WGPUBlendOperation_Add;
	case BlendOperation::Subtract: return WGPUBlendOperation_Subtract;
	case BlendOperation::ReverseSubtract: return WGPUBlendOperation_ReverseSubtract;
	case BlendOperation::Minimum: return WGPUBlendOperation_Min;
	default: return WGPUBlendOperation_Max;
	}
}
WGPUAddressMode Address(SamplerAddressMode value){
	switch(value){
	case SamplerAddressMode::Repeat: return WGPUAddressMode_Repeat;
	case SamplerAddressMode::MirroredRepeat: return WGPUAddressMode_MirrorRepeat;
	default: return WGPUAddressMode_ClampToEdge;
	}
}
WGPUShaderStage StageBit(ShaderStage stage){
	switch(stage){
	case ShaderStage::Vertex: return WGPUShaderStage_Vertex;
	case ShaderStage::Pixel: return WGPUShaderStage_Fragment;
	default: return WGPUShaderStage_Compute;
	}
}

// ---------------------------------------------------------------- resources
struct Buffer {
	BufferDesc desc;
	BufferRef native;
	std::vector<std::byte> uniform;   // Constant Buffer は CPU 側の影だけ
	uint64_t version = 1;
	ResourceState state = ResourceState::Common;
};
struct Texture {
	TextureDesc desc;
	TextureRef native;
	bool swapchain = false;
	uint64_t generation = 1;   // Swapchain は Acquire ごとに native が変わる
	ResourceState state = ResourceState::Common;
};
struct BufferView { BufferViewDesc desc; };
struct TextureView {
	TextureViewDesc desc;
	TextureViewRef native;
	uint64_t nativeGeneration = 0;
};
struct Sampler { SamplerDesc desc; SamplerRef native; };
struct Shader { ShaderDesc desc; ShaderModuleRef module; };
struct Pipeline {
	PipelineStateDesc desc;
	bool compute = false;
	std::array<ShaderDesc, kStageCount> shaders{};
	std::array<ShaderModuleRef, kStageCount> modules{};
	std::vector<VertexBufferLayoutDesc> layouts;   // slot 昇順
	std::vector<std::vector<WGPUVertexAttribute>> attributes;   // layouts と同じ並び
	std::map<std::vector<uintptr_t>, RenderPipelineRef> renderVariants;
	std::map<std::vector<uintptr_t>, ComputePipelineRef> computeVariants;
};
struct FenceState {
	std::shared_ptr<uint64_t> completed;
	uint64_t submitted = 0;
};
struct UniformBlock {
	BufferRef buffer;
	std::vector<std::byte> staging;
	uint32_t used = 0;
};

class GPUDevice;

class CommandList final : public IRHICommandList {
public:
	explicit CommandList(GPUDevice& device);
	~CommandList() override;
	CommandQueueType GetQueueType() const noexcept override { return CommandQueueType::Graphics; }
	void Begin() override;
	void End() override;
	bool ResourceBarrier(std::span<const ResourceBarrierDesc>) override;
	bool BeginRenderPass(const RenderPassDesc&) override;
	void EndRenderPass() override;
	bool SetPipelineState(PipelineStateHandle) override;
	void SetViewport(const Viewport&) override;
	bool SetVertexBuffer(uint32_t, BufferHandle, uint32_t, uint32_t) override;
	bool SetIndexBuffer(BufferHandle, IndexFormat, uint32_t) override;
	bool SetConstantBuffer(ShaderStage, uint32_t, BufferHandle) override;
	bool SetBufferView(ShaderStage, uint32_t, BufferViewHandle) override;
	bool SetTextureView(ShaderStage, uint32_t, TextureViewHandle) override;
	bool SetSampler(ShaderStage, uint32_t, SamplerHandle) override;
	bool UpdateBuffer(BufferHandle, std::span<const std::byte>, uint32_t, BufferUpdateMode) override;
	void Draw(uint32_t, uint32_t) override;
	void DrawIndexed(uint32_t, uint32_t, int32_t) override;
	bool DrawIndexedInstanced(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override;
	void Dispatch(uint32_t, uint32_t, uint32_t) override;

	bool AcquireImage();
	bool Ready() const { return !m_lifetime.expired() && m_encoder && !m_closed; }
	bool IsClosed() const { return !m_lifetime.expired() && m_closed && m_finished; }
	GPUDevice& Device() { return m_device; }
	bool Acquired() const { return m_acquired; }
	// Submit 用: Uniform Ring を Queue へ書き、Command Buffer を渡す。Ring Block は Device に返す。
	WGPUCommandBuffer PrepareSubmit();
	void FinishSubmit();

private:
	struct UniformBinding { BufferHandle buffer; uint64_t version = 0; WGPUBuffer block = nullptr; uint32_t offset = 0; uint32_t size = 0; };
	bool PrepareGraphics();
	bool PrepareCompute(WGPUComputePassEncoder pass);
	bool BuildResourceGroup(const ShaderDesc& shader, ShaderStage stage, WGPUBindGroupLayout& layout, WGPUBindGroup& group);
	bool BuildUniformGroup(const ShaderDesc& shader, ShaderStage stage, WGPUBindGroupLayout& layout, WGPUBindGroup& group,
		std::vector<uint32_t>& offsets);
	bool PushUniform(ShaderStage stage, uint32_t slot);
	void ReturnBlocks();
	void Abandon();

	GPUDevice& m_device;
	IRHIDevice::LifetimeToken m_lifetime;
	CommandEncoderRef m_encoder;
	CommandBufferRef m_finished;
	RenderPassRef m_pass;
	PipelineStateHandle m_pipeline;
	WGPURenderPipeline m_boundPipeline = nullptr;
	bool m_closed = false;
	bool m_acquired = false;
	bool m_indexBound = false;
	uint32_t m_indexCapacity = 0;
	std::array<bool, kMaxSlots> m_vertexBound{};
	std::vector<Format> m_colorFormats;
	Format m_depthFormat = Format::Unknown;
	std::array<std::array<TextureViewHandle, kMaxSlots>, kStageCount> m_textures{};
	std::array<std::array<SamplerHandle, kMaxSlots>, kStageCount> m_samplers{};
	std::array<std::array<BufferViewHandle, kMaxSlots>, kStageCount> m_buffers{};      // SRV
	std::array<BufferViewHandle, kMaxSlots> m_uavBuffers{};                           // Compute UAV
	std::array<TextureViewHandle, kMaxSlots> m_uavTextures{};                         // Compute UAV
	std::array<std::array<UniformBinding, 4>, kStageCount> m_uniforms{};
	std::vector<std::unique_ptr<UniformBlock>> m_blocks;
};

class SwapChain final : public IRHISwapChain {
public:
	explicit SwapChain(GPUDevice& device) : m_device(device) {}
	bool Resize(uint32_t width, uint32_t height) override;
	bool Present(bool) override { return true; }   // Browser は rAF の終わりに表示する。Native は Submit 後に Present
	const SwapChainDesc& GetDesc() const override { return desc; }
	uint32_t GetImageCount() const noexcept override { return 1; }
	uint32_t GetCurrentImageIndex() const noexcept override { return 0; }
	TextureHandle GetImage(uint32_t index) const noexcept override { return index == 0 ? image : TextureHandle{}; }
	CommandQueueType GetPresentQueueType() const noexcept override { return CommandQueueType::Graphics; }
	bool AcquireNextImage(IRHICommandList& list) override;
	bool Configure();
	SwapChainDesc desc;
	TextureHandle image;
	SurfaceRef surface;
	WGPUTextureFormat nativeFormat = WGPUTextureFormat_Undefined;
	WGPUCompositeAlphaMode alphaMode = WGPUCompositeAlphaMode_Auto;
private:
	GPUDevice& m_device;
};

class Queue final : public IRHICommandQueue {
public:
	explicit Queue(GPUDevice& device) : m_device(device) {}
	CommandQueueType GetType() const noexcept override { return CommandQueueType::Graphics; }
	bool Submit(const QueueSubmitDesc&) override;
	bool Present(IRHISwapChain& chain, bool vsync) override;
	void WaitIdle() override;
private:
	GPUDevice& m_device;
};

class Fence final : public IRHIFence {
public:
	Fence(GPUDevice& device, FenceHandle handle);
	FenceHandle GetHandle() const noexcept override { return m_handle; }
	uint64_t GetCompletedValue() const override;
	bool Wait(uint64_t, uint64_t) override;
private:
	GPUDevice& m_device;
	FenceHandle m_handle;
	IRHIDevice::LifetimeToken m_lifetime;
};

class GPUDevice final : public IRHIDevice {
public:
	explicit GPUDevice(std::shared_ptr<WebGPUBackend::State> state)
		: m_state(std::move(state)), m_queue(*this), m_swap(*this) {
		device = m_state->device.get();
		nativeQueue.reset(wgpuDeviceGetQueue(device));
		WGPULimits limits = WGPU_LIMITS_INIT;
		if(wgpuDeviceGetLimits(device, &limits) != WGPUStatus_Success) limits = m_state->limits;
		uniformAlignment = std::max<uint32_t>(limits.minUniformBufferOffsetAlignment, 16);
		storageAlignment = std::max<uint32_t>(limits.minStorageBufferOffsetAlignment, 16);
		m_capabilities.backend = BackendType::WebGPU;
		m_capabilities.maximumColorAttachments = std::min<uint32_t>(8, limits.maxColorAttachments);
		m_capabilities.maximumTextureDimension2D = limits.maxTextureDimension2D;
		m_capabilities.maximumConstantBufferSize = static_cast<uint32_t>(std::min<uint64_t>(65536, limits.maxUniformBufferBindingSize));
		m_capabilities.maximumVertexBufferSlots = std::min<uint32_t>(kMaxSlots, limits.maxVertexBuffers);
		m_capabilities.maximumShaderResourceSlots = std::min<uint32_t>(kMaxSlots, limits.maxSampledTexturesPerShaderStage);
		m_capabilities.supportsCompute = true;
		m_capabilities.supportsIndirectDraw = false;   // IRHICommandList に Indirect API が無い
#if defined(__EMSCRIPTEN__)
		m_capabilities.supportsBlockingHostWait = false;
#else
		m_capabilities.supportsBlockingHostWait = true;
#endif
		maxColorBytesPerSample = limits.maxColorAttachmentBytesPerSample;
	}
	~GPUDevice() override {
		// Pool の中身 (Native Ref) を Device / Instance より先に解放する。
		m_swap.surface.reset();
		fences.Clear(); pipelines.Clear(); shaders.Clear(); samplers.Clear();
		textureViews.Clear(); bufferViews.Clear(); textures.Clear(); buffers.Clear();
		bindGroups.clear(); layouts.clear(); pipelineLayouts.clear(); freeBlocks.clear();
		nativeQueue.reset();
	}

	bool InitializeSwap(const DeviceCreateDesc& create){
		if(!create.nativeWindow.window) return true;
		if(create.nativeWindow.kind != NativeWindowHandle::Kind::HtmlCanvas) return Error("WebGPU surface requires an HTML canvas selector");
#if defined(__EMSCRIPTEN__)
		const std::string selector = static_cast<const char*>(create.nativeWindow.window);
		WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
		canvas.selector = View(selector);
		WGPUSurfaceDescriptor descriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
		descriptor.nextInChain = &canvas.chain;
		descriptor.label = View("Canvas");
		m_swap.surface.reset(wgpuInstanceCreateSurface(m_state->instance.get(), &descriptor));
		if(!m_swap.surface) return Error("wgpuInstanceCreateSurface failed for " + selector);
		WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
		if(wgpuSurfaceGetCapabilities(m_swap.surface.get(), m_state->adapter.get(), &caps) != WGPUStatus_Success)
			return Error("wgpuSurfaceGetCapabilities failed");
		for(size_t i = 0; i < caps.formatCount && m_swap.nativeFormat == WGPUTextureFormat_Undefined; ++i)
			if(FromNative(caps.formats[i]) != Format::Unknown) m_swap.nativeFormat = caps.formats[i];
		for(size_t i = 0; i < caps.alphaModeCount; ++i)
			if(caps.alphaModes[i] == WGPUCompositeAlphaMode_Opaque) m_swap.alphaMode = WGPUCompositeAlphaMode_Opaque;
		wgpuSurfaceCapabilitiesFreeMembers(caps);
		if(m_swap.nativeFormat == WGPUTextureFormat_Undefined) return Error("no supported canvas format (bgra8unorm / rgba8unorm)");
		m_swap.desc = create.swapChain;
		m_swap.desc.format = FromNative(m_swap.nativeFormat);
		TextureDesc desc;
		desc.width = create.swapChain.width; desc.height = create.swapChain.height;
		desc.format = m_swap.desc.format; desc.bindFlags = TextureBindFlags::RenderTarget;
		desc.initialState = ResourceState::Present;
		Texture image; image.desc = desc; image.swapchain = true; image.state = ResourceState::Present;
		m_swap.image = textures.Create(std::move(image));
		m_hasSwap = m_swap.Configure();
		return m_hasSwap;
#else
		return Error("HTML canvas surfaces exist only in the Emscripten build");
#endif
	}

	BackendType GetBackendType() const noexcept override { return BackendType::WebGPU; }
	const DeviceCapabilities& GetCapabilities() const noexcept override { return m_capabilities; }
	BufferHandle CreateBuffer(const BufferDesc&, std::span<const std::byte>) override;
	TextureHandle CreateTexture(const TextureDesc&, std::span<const std::byte>, uint32_t) override;
	BufferViewHandle CreateBufferView(const BufferViewDesc&) override;
	TextureViewHandle CreateTextureView(const TextureViewDesc&) override;
	SamplerHandle CreateSampler(const SamplerDesc&) override;
	ShaderHandle CreateShader(const ShaderDesc&, std::span<const std::byte>) override;
	PipelineStateHandle CreatePipelineState(const PipelineStateDesc&) override;
	bool DestroyBuffer(BufferHandle h) override { InvalidateBindGroups(); return buffers.Destroy(h); }
	bool DestroyTexture(TextureHandle h) override { auto* t = textures.TryGet(h); return t && !t->swapchain && textures.Destroy(h); }
	bool DestroyBufferView(BufferViewHandle h) override { InvalidateBindGroups(); return bufferViews.Destroy(h); }
	bool DestroyTextureView(TextureViewHandle h) override {
		// RT / DS View は Bind Group に入らない (毎 Frame の Swapchain View で Cache を捨てない)。
		auto* view = textureViews.TryGet(h);
		if(view && (view->desc.type == TextureViewType::ShaderResource || view->desc.type == TextureViewType::UnorderedAccess)) InvalidateBindGroups();
		return textureViews.Destroy(h);
	}
	bool DestroySampler(SamplerHandle h) override { InvalidateBindGroups(); return samplers.Destroy(h); }
	bool DestroyShader(ShaderHandle h) override { return shaders.Destroy(h); }
	bool DestroyPipelineState(PipelineStateHandle h) override { return pipelines.Destroy(h); }
	const BufferDesc* GetBufferDesc(BufferHandle h) const override { auto* p = buffers.TryGet(h); return p ? &p->desc : nullptr; }
	const TextureDesc* GetTextureDesc(TextureHandle h) const override { auto* p = textures.TryGet(h); return p ? &p->desc : nullptr; }
	const BufferViewDesc* GetBufferViewDesc(BufferViewHandle h) const override { auto* p = bufferViews.TryGet(h); return p ? &p->desc : nullptr; }
	const TextureViewDesc* GetTextureViewDesc(TextureViewHandle h) const override { auto* p = textureViews.TryGet(h); return p ? &p->desc : nullptr; }
	const SamplerDesc* GetSamplerDesc(SamplerHandle h) const override { auto* p = samplers.TryGet(h); return p ? &p->desc : nullptr; }
	const ShaderDesc* GetShaderDesc(ShaderHandle h) const override { auto* p = shaders.TryGet(h); return p ? &p->desc : nullptr; }
	const PipelineStateDesc* GetPipelineStateDesc(PipelineStateHandle h) const override { auto* p = pipelines.TryGet(h); return p ? &p->desc : nullptr; }
	IRHICommandQueue* GetQueue(CommandQueueType type) override { return type == CommandQueueType::Graphics ? &m_queue : nullptr; }
	const IRHICommandQueue* GetQueue(CommandQueueType type) const override { return type == CommandQueueType::Graphics ? &m_queue : nullptr; }
	std::unique_ptr<IRHICommandList> CreateCommandList(const CommandListCreateDesc& desc) override {
		if(desc.queueType != CommandQueueType::Graphics || desc.secondary) return nullptr;
		return std::make_unique<CommandList>(*this);
	}
	std::unique_ptr<IRHIFence> CreateFence(uint64_t value) override {
		auto handle = fences.Create(FenceState{ std::make_shared<uint64_t>(value), value });
		return std::make_unique<Fence>(*this, handle);
	}
	bool DestroyFence(FenceHandle h) override { return fences.Destroy(h); }
	IRHISwapChain* GetSwapChain() override { return m_hasSwap ? &m_swap : nullptr; }
	const IRHISwapChain* GetSwapChain() const override { return m_hasSwap ? &m_swap : nullptr; }
	void WaitIdle() override { ProcessEvents(); }   // Browser では待てない (Native Ref は GPU 完了まで WebGPU が保持する)
	bool ReadTexture(TextureHandle, TextureReadback&, uint64_t) override;
	std::shared_ptr<TextureReadbackRequest> RequestReadTexture(TextureHandle) override;

	void ProcessEvents(){ if(m_state->instance) wgpuInstanceProcessEvents(m_state->instance.get()); }
	uint64_t Completed(FenceHandle h){ ProcessEvents(); auto* f = fences.TryGet(h); return f ? *f->completed : 0; }
	bool WaitFence(FenceHandle h, uint64_t value, uint64_t timeout);

	WGPUTextureView NativeView(TextureViewHandle handle, TextureViewType expected);
	WGPUBindGroupLayout Layout(const std::vector<WGPUBindGroupLayoutEntry>& entries);
	WGPUBindGroup Group(WGPUBindGroupLayout layout, const std::vector<WGPUBindGroupEntry>& entries, std::vector<uint64_t> key);
	WGPUPipelineLayout PipelineLayout(const std::vector<WGPUBindGroupLayout>& groups);
	WGPURenderPipeline RenderVariant(Pipeline& pipeline, const std::array<WGPUBindGroupLayout, 4>& groups);
	WGPUComputePipeline ComputeVariant(Pipeline& pipeline, const std::array<WGPUBindGroupLayout, 2>& groups);
	std::unique_ptr<UniformBlock> AcquireBlock();
	void ReleaseBlock(std::unique_ptr<UniformBlock> block){ block->used = 0; freeBlocks.push_back(std::move(block)); }
	void InvalidateBindGroups(){ bindGroups.clear(); }
	WGPUInstance Instance() const { return m_state->instance.get(); }
	bool Float32Filterable() const { return m_state->float32Filterable; }

	WGPUDevice device = nullptr;
	QueueRef nativeQueue;
	uint32_t uniformAlignment = 256;
	uint32_t storageAlignment = 256;
	uint32_t maxColorBytesPerSample = 32;
	ResourcePool<BufferHandle, Buffer> buffers;
	ResourcePool<TextureHandle, Texture> textures;
	ResourcePool<BufferViewHandle, BufferView> bufferViews;
	ResourcePool<TextureViewHandle, TextureView> textureViews;
	ResourcePool<SamplerHandle, Sampler> samplers;
	ResourcePool<ShaderHandle, Shader> shaders;
	ResourcePool<PipelineStateHandle, Pipeline> pipelines;
	ResourcePool<FenceHandle, FenceState> fences;
	std::map<std::vector<uint64_t>, BindGroupLayoutRef> layouts;
	std::map<std::vector<uint64_t>, BindGroupRef> bindGroups;
	std::map<std::vector<uintptr_t>, PipelineLayoutRef> pipelineLayouts;
	std::vector<std::unique_ptr<UniformBlock>> freeBlocks;
	SwapChain& Swap(){ return m_swap; }

private:
	std::shared_ptr<WebGPUBackend::State> m_state;
	DeviceCapabilities m_capabilities;
	Queue m_queue;
	SwapChain m_swap;
	bool m_hasSwap = false;
};

// ---------------------------------------------------------------- device: resources
BufferHandle GPUDevice::CreateBuffer(const BufferDesc& desc, std::span<const std::byte> initial){
	if(!desc.byteSize || initial.size() > desc.byteSize || desc.usage == ResourceUsage::Staging) return {};
	Buffer result;
	result.desc = desc;
	result.state = desc.initialState;
	if(HasAnyFlag(desc.bindFlags, BufferBindFlags::Constant)){
		if(desc.byteSize > m_capabilities.maximumConstantBufferSize || desc.byteSize % 16 != 0 ||
			desc.bindFlags != BufferBindFlags::Constant) return {};
		result.uniform.resize(desc.byteSize);
		std::copy(initial.begin(), initial.end(), result.uniform.begin());
		return buffers.Create(std::move(result));
	}
	WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
	info.label = View(desc.debugName);
	info.size = AlignUp(desc.byteSize, 4);
	info.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc;
	if(HasAnyFlag(desc.bindFlags, BufferBindFlags::Vertex)) info.usage |= WGPUBufferUsage_Vertex;
	if(HasAnyFlag(desc.bindFlags, BufferBindFlags::Index)) info.usage |= WGPUBufferUsage_Index;
	if(HasAnyFlag(desc.bindFlags, BufferBindFlags::ShaderResource | BufferBindFlags::UnorderedAccess)) info.usage |= WGPUBufferUsage_Storage;
	if(HasAnyFlag(desc.bindFlags, BufferBindFlags::IndirectArguments)) info.usage |= WGPUBufferUsage_Indirect;
	if(info.usage == (WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc)) return {};
	result.native.reset(wgpuDeviceCreateBuffer(device, &info));
	if(!result.native) return {};
	if(!initial.empty()){
		// writeBuffer は 4 byte 単位。端数は 0 で埋めて送る。
		std::vector<std::byte> padded(AlignUp(static_cast<uint32_t>(initial.size()), 4));
		std::copy(initial.begin(), initial.end(), padded.begin());
		wgpuQueueWriteBuffer(nativeQueue.get(), result.native.get(), 0, padded.data(), padded.size());
	}
	return buffers.Create(std::move(result));
}

TextureHandle GPUDevice::CreateTexture(const TextureDesc& desc, std::span<const std::byte> initial, uint32_t rowPitch){
	if(!desc.width || !desc.height || desc.width > m_capabilities.maximumTextureDimension2D ||
		desc.height > m_capabilities.maximumTextureDimension2D || !desc.mipLevels || !desc.arraySize || desc.depth != 1 ||
		desc.sampleCount != 1 || desc.usage == ResourceUsage::Staging || desc.generateMips) return {};
	const WGPUTextureFormat format = TextureFormat(desc.format);
	if(format == WGPUTextureFormat_Undefined) return {};
	if(desc.format == Format::D32_Float_S8X24_UInt && !m_state->depth32Stencil8) return {};
	WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
	info.label = View(desc.debugName);
	info.dimension = WGPUTextureDimension_2D;
	info.size = { desc.width, desc.height, desc.arraySize };
	info.format = format;
	info.mipLevelCount = desc.mipLevels;
	info.sampleCount = 1;
	info.usage = WGPUTextureUsage_CopySrc;
	if(!IsDepth(desc.format)) info.usage |= WGPUTextureUsage_CopyDst;
	if(HasAnyFlag(desc.bindFlags, TextureBindFlags::ShaderResource)) info.usage |= WGPUTextureUsage_TextureBinding;
	if(HasAnyFlag(desc.bindFlags, TextureBindFlags::RenderTarget | TextureBindFlags::DepthStencil)) info.usage |= WGPUTextureUsage_RenderAttachment;
	if(HasAnyFlag(desc.bindFlags, TextureBindFlags::UnorderedAccess)) info.usage |= WGPUTextureUsage_StorageBinding;
	Texture result;
	result.desc = desc;
	result.state = desc.initialState;
	result.native.reset(wgpuDeviceCreateTexture(device, &info));
	if(!result.native) return {};
	if(!initial.empty()){
		// 全 Mip を順に詰めた初期データ (D3D11 / SDL_GPU Backend と同じ契約):
		// level 0 は rowPitch、level n は詰めた行 (max(1, width >> n) * bytes per pixel)。
		const uint32_t size = FormatSize(desc.format);
		if(!size || desc.arraySize != 1 || IsDepth(desc.format)) return {};
		if(!rowPitch) rowPitch = desc.width * size;
		if(rowPitch < desc.width * size) return {};
		uint64_t offset = 0;
		for(uint32_t level = 0; level < desc.mipLevels; ++level){
			const uint32_t width = std::max(1u, desc.width >> level), height = std::max(1u, desc.height >> level);
			const uint64_t pitch = level == 0 ? rowPitch : uint64_t(width) * size;
			const uint64_t bytes = pitch * height;
			if(offset + bytes > initial.size()){
				if(level == 0) return {};
				break;   // level 0 だけ渡された Mipmap Texture (残りは未定義、他 Backend と同じ)
			}
			WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			destination.texture = result.native.get();
			destination.mipLevel = level;
			WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
			layout.offset = 0;
			layout.bytesPerRow = static_cast<uint32_t>(pitch);
			layout.rowsPerImage = height;
			const WGPUExtent3D extent{ width, height, 1 };
			wgpuQueueWriteTexture(nativeQueue.get(), &destination, initial.data() + offset, static_cast<size_t>(bytes), &layout, &extent);
			offset += bytes;
		}
	}
	return textures.Create(std::move(result));
}

BufferViewHandle GPUDevice::CreateBufferView(const BufferViewDesc& desc){
	const auto* buffer = buffers.TryGet(desc.buffer);
	if(!buffer || !buffer->native || !buffer->desc.structured || !buffer->desc.stride || desc.format != Format::Unknown ||
		desc.firstElement != 0 || desc.elementCount != buffer->desc.byteSize / buffer->desc.stride) return {};
	const auto flag = desc.type == BufferViewType::ShaderResource ? BufferBindFlags::ShaderResource : BufferBindFlags::UnorderedAccess;
	return HasAnyFlag(buffer->desc.bindFlags, flag) ? bufferViews.Create(BufferView{ desc }) : BufferViewHandle{};
}

TextureViewHandle GPUDevice::CreateTextureView(const TextureViewDesc& desc){
	const auto* texture = textures.TryGet(desc.texture);
	if(!texture || !desc.mipLevelCount || !desc.arrayLayerCount ||
		uint32_t(desc.baseMipLevel) + desc.mipLevelCount > texture->desc.mipLevels ||
		uint32_t(desc.baseArrayLayer) + desc.arrayLayerCount > texture->desc.arraySize ||
		(desc.format != Format::Unknown && desc.format != texture->desc.format)) return {};
	const auto flag = desc.type == TextureViewType::ShaderResource ? TextureBindFlags::ShaderResource :
		desc.type == TextureViewType::RenderTarget ? TextureBindFlags::RenderTarget :
		desc.type == TextureViewType::DepthStencil ? TextureBindFlags::DepthStencil : TextureBindFlags::UnorderedAccess;
	if(!HasAnyFlag(texture->desc.bindFlags, flag)) return {};
	if((desc.type == TextureViewType::RenderTarget || desc.type == TextureViewType::DepthStencil) &&
		(desc.mipLevelCount != 1 || desc.arrayLayerCount != 1)) return {};
	TextureView view;
	view.desc = desc;
	return textureViews.Create(std::move(view));
}

// RHI の View は記述だけ持ち、Native View は使う時に作る (Swapchain は Acquire ごとに Texture が変わる)。
WGPUTextureView GPUDevice::NativeView(TextureViewHandle handle, TextureViewType expected){
	auto* view = textureViews.TryGet(handle);
	if(!view || view->desc.type != expected) return nullptr;
	auto* texture = textures.TryGet(view->desc.texture);
	if(!texture || !texture->native) return nullptr;
	if(!view->native || view->nativeGeneration != texture->generation){
		WGPUTextureViewDescriptor info = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
		info.format = TextureFormat(texture->desc.format);
		info.dimension = view->desc.arrayLayerCount > 1 || (expected == TextureViewType::ShaderResource && texture->desc.arraySize > 1)
			? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D;
		info.baseMipLevel = view->desc.baseMipLevel;
		info.mipLevelCount = view->desc.mipLevelCount;
		info.baseArrayLayer = view->desc.baseArrayLayer;
		info.arrayLayerCount = view->desc.arrayLayerCount;
		// 深度 + Stencil を Sample するときは深度面だけ。
		info.aspect = IsDepth(texture->desc.format) && expected != TextureViewType::DepthStencil ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
		view->native.reset(wgpuTextureCreateView(texture->native.get(), &info));
		view->nativeGeneration = texture->generation;
	}
	return view->native.get();
}

SamplerHandle GPUDevice::CreateSampler(const SamplerDesc& desc){
	if(desc.addressU == SamplerAddressMode::ClampToBorder || desc.addressV == SamplerAddressMode::ClampToBorder ||
		desc.addressW == SamplerAddressMode::ClampToBorder || desc.mipLodBias != 0) return {};   // WebGPU に無い (SDL_GPU Backend と同じく拒否)
	WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
	info.label = View(desc.debugName);
	info.addressModeU = Address(desc.addressU); info.addressModeV = Address(desc.addressV); info.addressModeW = Address(desc.addressW);
	info.minFilter = desc.minFilter == FilterMode::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
	info.magFilter = desc.magFilter == FilterMode::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
	info.mipmapFilter = desc.mipmapMode == MipmapMode::Linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
	info.lodMinClamp = std::clamp(desc.minLod, 0.0f, 32.0f);
	info.lodMaxClamp = std::clamp(desc.maxLod, info.lodMinClamp, 32.0f);
	info.compare = desc.comparisonEnable ? Compare(desc.comparisonFunction) : WGPUCompareFunction_Undefined;
	const bool allLinear = desc.minFilter == FilterMode::Linear && desc.magFilter == FilterMode::Linear && desc.mipmapMode == MipmapMode::Linear;
	info.maxAnisotropy = desc.anisotropyEnable && allLinear ? std::clamp<uint16_t>(desc.maxAnisotropy, 1, 16) : 1;
	Sampler result{ desc, SamplerRef(wgpuDeviceCreateSampler(device, &info)) };
	if(!result.native) return {};
	return samplers.Create(std::move(result));
}

ShaderHandle GPUDevice::CreateShader(const ShaderDesc& desc, std::span<const std::byte> bytes){
	if(bytes.empty() || desc.entryPoint.empty() || desc.sampledTextures > kMaxSlots || desc.storageBuffers > kMaxSlots ||
		desc.storageTextures > kMaxSlots || desc.uniformBuffers > 4) return {};
	if(desc.codeFormat != ShaderDesc::CodeFormat::WGSL && desc.codeFormat != ShaderDesc::CodeFormat::BackendNative) return {};
	std::string source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	while(!source.empty() && source.back() == '\0') source.pop_back();
	WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
	wgsl.code = View(source);
	WGPUShaderModuleDescriptor info = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	info.nextInChain = &wgsl.chain;
	info.label = View(desc.debugName);
	Shader result{ desc, ShaderModuleRef(wgpuDeviceCreateShaderModule(device, &info)) };
	if(!result.module) return {};
	return shaders.Create(std::move(result));
}

PipelineStateHandle GPUDevice::CreatePipelineState(const PipelineStateDesc& desc){
	Pipeline result;
	result.desc = desc;
	if(desc.computeShader){
		auto* shader = shaders.TryGet(desc.computeShader);
		if(!shader || shader->desc.stage != ShaderStage::Compute || desc.vertexShader || desc.pixelShader) return {};
		result.compute = true;
		result.shaders[2] = shader->desc;
		wgpuShaderModuleAddRef(shader->module.get());
		result.modules[2].reset(shader->module.get());
		return pipelines.Create(std::move(result));
	}
	auto* vertex = shaders.TryGet(desc.vertexShader);
	auto* fragment = desc.pixelShader ? shaders.TryGet(desc.pixelShader) : nullptr;
	if(!vertex || vertex->desc.stage != ShaderStage::Vertex || (desc.pixelShader && (!fragment || fragment->desc.stage != ShaderStage::Pixel)) ||
		desc.renderTargets.colorAttachmentCount > m_capabilities.maximumColorAttachments || desc.renderTargets.sampleCount != 1 ||
		desc.blend.alphaToCoverageEnable || desc.rasterizer.scissorEnable || desc.rasterizer.fillMode != FillMode::Solid) return {};
	if(desc.depthStencil.depthEnable && desc.renderTargets.depthStencilFormat == Format::Unknown) return {};
	uint32_t colorBytes = 0;
	for(uint32_t i = 0; i < desc.renderTargets.colorAttachmentCount; ++i){
		if(TextureFormat(desc.renderTargets.colorFormats[i]) == WGPUTextureFormat_Undefined) return {};
		const uint32_t bytes = FormatSize(desc.renderTargets.colorFormats[i]);
		colorBytes = AlignUp(colorBytes, std::min(bytes, 4u)) + bytes;
	}
	if(colorBytes > maxColorBytesPerSample)
		Log("warning", "pipeline '" + desc.debugName + "' writes " + std::to_string(colorBytes) +
			" bytes per sample (device limit " + std::to_string(maxColorBytesPerSample) + ")");
	result.shaders[0] = vertex->desc;
	wgpuShaderModuleAddRef(vertex->module.get());
	result.modules[0].reset(vertex->module.get());
	if(fragment){
		result.shaders[1] = fragment->desc;
		wgpuShaderModuleAddRef(fragment->module.get());
		result.modules[1].reset(fragment->module.get());
	}
	// Vertex 入力 (SDL_GPU Backend と同じ検証と location 規約)。
	std::array<uint32_t, kMaxSlots> strides{};
	std::array<bool, kMaxSlots> used{}, perInstance{};
	std::array<bool, 32> locations{};
	std::array<std::vector<WGPUVertexAttribute>, kMaxSlots> attributes;
	for(uint32_t index = 0; index < desc.inputLayout.size(); ++index){
		const auto& item = desc.inputLayout[index];
		const uint32_t location = item.location == AllSubresources ? index : item.location;
		const WGPUVertexFormat format = VertexFormat(item.format);
		const uint32_t size = FormatSize(item.format);
		if(item.inputSlot >= kMaxSlots || location >= locations.size() || locations[location] || format == 0 ||
			(item.perInstance && item.instanceStepRate != 1)) return {};
		if(used[item.inputSlot] && perInstance[item.inputSlot] != item.perInstance) return {};
		used[item.inputSlot] = true; perInstance[item.inputSlot] = item.perInstance; locations[location] = true;
		strides[item.inputSlot] = std::max(strides[item.inputSlot], item.alignedByteOffset + size);
		WGPUVertexAttribute attribute = WGPU_VERTEX_ATTRIBUTE_INIT;
		attribute.format = format;
		attribute.offset = item.alignedByteOffset;
		attribute.shaderLocation = location;
		attributes[item.inputSlot].push_back(attribute);
	}
	for(const auto& layout : desc.vertexBuffers){
		if(layout.slot >= kMaxSlots || !used[layout.slot] || layout.stride < strides[layout.slot] || perInstance[layout.slot] != layout.perInstance) return {};
		strides[layout.slot] = layout.stride;
	}
	for(uint32_t slot = 0; slot < kMaxSlots; ++slot) if(used[slot]){
		result.layouts.push_back({ slot, AlignUp(strides[slot], 4), perInstance[slot] });
		result.attributes.push_back(std::move(attributes[slot]));
	}
	return pipelines.Create(std::move(result));
}

// ---------------------------------------------------------------- device: binding caches
WGPUBindGroupLayout GPUDevice::Layout(const std::vector<WGPUBindGroupLayoutEntry>& entries){
	std::vector<uint64_t> key;
	for(const auto& e : entries){
		key.push_back(uint64_t(e.binding) | (uint64_t(e.visibility) << 32));
		key.push_back(uint64_t(e.buffer.type) | (uint64_t(e.buffer.hasDynamicOffset) << 8) | (uint64_t(e.sampler.type) << 16) |
			(uint64_t(e.texture.sampleType) << 24) | (uint64_t(e.texture.viewDimension) << 32) |
			(uint64_t(e.storageTexture.access) << 40) | (uint64_t(e.storageTexture.format) << 48));
	}
	auto found = layouts.find(key);
	if(found != layouts.end()) return found->second.get();
	WGPUBindGroupLayoutDescriptor info = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	info.entryCount = entries.size();
	info.entries = entries.data();
	WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(device, &info);
	layouts.emplace(std::move(key), BindGroupLayoutRef(layout));
	return layout;
}

WGPUBindGroup GPUDevice::Group(WGPUBindGroupLayout layout, const std::vector<WGPUBindGroupEntry>& entries, std::vector<uint64_t> key){
	key.insert(key.begin(), reinterpret_cast<uintptr_t>(layout));
	auto found = bindGroups.find(key);
	if(found != bindGroups.end()) return found->second.get();
	WGPUBindGroupDescriptor info = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	info.layout = layout;
	info.entryCount = entries.size();
	info.entries = entries.data();
	WGPUBindGroup group = wgpuDeviceCreateBindGroup(device, &info);
	bindGroups.emplace(std::move(key), BindGroupRef(group));
	return group;
}

WGPUPipelineLayout GPUDevice::PipelineLayout(const std::vector<WGPUBindGroupLayout>& groups){
	std::vector<uintptr_t> key;
	for(auto* g : groups) key.push_back(reinterpret_cast<uintptr_t>(g));
	auto found = pipelineLayouts.find(key);
	if(found != pipelineLayouts.end()) return found->second.get();
	WGPUPipelineLayoutDescriptor info = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	info.bindGroupLayoutCount = groups.size();
	info.bindGroupLayouts = groups.data();
	WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(device, &info);
	pipelineLayouts.emplace(std::move(key), PipelineLayoutRef(layout));
	return layout;
}

WGPURenderPipeline GPUDevice::RenderVariant(Pipeline& pipeline, const std::array<WGPUBindGroupLayout, 4>& groups){
	std::vector<uintptr_t> key;
	for(auto* g : groups) key.push_back(reinterpret_cast<uintptr_t>(g));
	auto found = pipeline.renderVariants.find(key);
	if(found != pipeline.renderVariants.end()) return found->second.get();

	const PipelineStateDesc& desc = pipeline.desc;
	// 穴 (未使用 slot) は stepMode Undefined + attribute 0 個。
	const uint32_t bufferCount = pipeline.layouts.empty() ? 0 : pipeline.layouts.back().slot + 1;
	std::vector<WGPUVertexBufferLayout> buffers(bufferCount, WGPU_VERTEX_BUFFER_LAYOUT_INIT);
	for(size_t i = 0; i < pipeline.layouts.size(); ++i){
		auto& b = buffers[pipeline.layouts[i].slot];
		b.stepMode = pipeline.layouts[i].perInstance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
		b.arrayStride = pipeline.layouts[i].stride;
		b.attributeCount = pipeline.attributes[i].size();
		b.attributes = pipeline.attributes[i].data();
	}
	WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	info.label = View(desc.debugName);
	info.layout = PipelineLayout({ groups.begin(), groups.end() });
	info.vertex.module = pipeline.modules[0].get();
	info.vertex.entryPoint = View(pipeline.shaders[0].entryPoint);
	info.vertex.bufferCount = buffers.size();
	info.vertex.buffers = buffers.data();
	switch(desc.topology){
	case PrimitiveTopology::PointList: info.primitive.topology = WGPUPrimitiveTopology_PointList; break;
	case PrimitiveTopology::LineList: info.primitive.topology = WGPUPrimitiveTopology_LineList; break;
	case PrimitiveTopology::LineStrip: info.primitive.topology = WGPUPrimitiveTopology_LineStrip; break;
	case PrimitiveTopology::TriangleStrip: info.primitive.topology = WGPUPrimitiveTopology_TriangleStrip; break;
	default: info.primitive.topology = WGPUPrimitiveTopology_TriangleList; break;
	}
	info.primitive.frontFace = desc.rasterizer.frontCounterClockwise ? WGPUFrontFace_CCW : WGPUFrontFace_CW;
	info.primitive.cullMode = desc.rasterizer.cullMode == CullMode::None ? WGPUCullMode_None :
		desc.rasterizer.cullMode == CullMode::Back ? WGPUCullMode_Back : WGPUCullMode_Front;
	WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
	if(desc.renderTargets.depthStencilFormat != Format::Unknown){
		depth.format = TextureFormat(desc.renderTargets.depthStencilFormat);
		depth.depthWriteEnabled = desc.depthStencil.depthEnable && desc.depthStencil.depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
		depth.depthCompare = desc.depthStencil.depthEnable ? Compare(desc.depthStencil.depthFunction) : WGPUCompareFunction_Always;
		info.depthStencil = &depth;
	}
	info.multisample.count = 1;
	std::vector<WGPUColorTargetState> targets(desc.renderTargets.colorAttachmentCount, WGPU_COLOR_TARGET_STATE_INIT);
	std::vector<WGPUBlendState> blends(targets.size(), WGPU_BLEND_STATE_INIT);
	for(uint32_t i = 0; i < targets.size(); ++i){
		const auto& blend = desc.blend.targets[desc.blend.independentBlendEnable ? i : 0];
		targets[i].format = TextureFormat(desc.renderTargets.colorFormats[i]);
		targets[i].writeMask = static_cast<WGPUColorWriteMask>(blend.writeMask & 0x0f);
		if(blend.blendEnable){
			blends[i].color = { BlendOp(blend.colorOperation), Blend(blend.sourceColor), Blend(blend.destinationColor) };
			blends[i].alpha = { BlendOp(blend.alphaOperation), Blend(blend.sourceAlpha), Blend(blend.destinationAlpha) };
			targets[i].blend = &blends[i];
		}
	}
	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	if(pipeline.modules[1]){
		fragment.module = pipeline.modules[1].get();
		fragment.entryPoint = View(pipeline.shaders[1].entryPoint);
		fragment.targetCount = targets.size();
		fragment.targets = targets.data();
		info.fragment = &fragment;
	}
	WGPURenderPipeline native = wgpuDeviceCreateRenderPipeline(device, &info);
	pipeline.renderVariants.emplace(std::move(key), RenderPipelineRef(native));
	return native;
}

WGPUComputePipeline GPUDevice::ComputeVariant(Pipeline& pipeline, const std::array<WGPUBindGroupLayout, 2>& groups){
	std::vector<uintptr_t> key{ reinterpret_cast<uintptr_t>(groups[0]), reinterpret_cast<uintptr_t>(groups[1]) };
	auto found = pipeline.computeVariants.find(key);
	if(found != pipeline.computeVariants.end()) return found->second.get();
	WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
	info.label = View(pipeline.desc.debugName);
	info.layout = PipelineLayout({ groups[0], groups[1] });
	info.compute.module = pipeline.modules[2].get();
	info.compute.entryPoint = View(pipeline.shaders[2].entryPoint);
	WGPUComputePipeline native = wgpuDeviceCreateComputePipeline(device, &info);
	pipeline.computeVariants.emplace(std::move(key), ComputePipelineRef(native));
	return native;
}

std::unique_ptr<UniformBlock> GPUDevice::AcquireBlock(){
	if(!freeBlocks.empty()){
		auto block = std::move(freeBlocks.back());
		freeBlocks.pop_back();
		return block;
	}
	auto block = std::make_unique<UniformBlock>();
	WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
	info.label = View("UniformRing");
	info.size = kUniformBlockSize;
	info.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
	block->buffer.reset(wgpuDeviceCreateBuffer(device, &info));
	block->staging.resize(kUniformBlockSize);
	return block;
}

// ---------------------------------------------------------------- readback
struct ReadbackContext {
	std::shared_ptr<TextureReadbackRequest> request;
	BufferRef buffer;
	uint32_t width = 0, height = 0, pixelSize = 0, alignedPitch = 0;
	Format format = Format::Unknown;
};

void OnReadbackMapped(WGPUMapAsyncStatus status, WGPUStringView message, void* userdata1, void*){
	std::unique_ptr<ReadbackContext> context(static_cast<ReadbackContext*>(userdata1));
	auto& request = *context->request;
	if(status == WGPUMapAsyncStatus_Success){
		const size_t size = size_t(context->alignedPitch) * context->height;
		const auto* mapped = static_cast<const std::byte*>(wgpuBufferGetConstMappedRange(context->buffer.get(), 0, size));
		if(mapped){
			TextureReadback& out = request.result;
			out.width = context->width; out.height = context->height; out.format = context->format;
			out.rowPitch = context->width * context->pixelSize;
			out.pixels.resize(size_t(out.rowPitch) * out.height);
			for(uint32_t y = 0; y < out.height; ++y)
				std::memcpy(out.pixels.data() + size_t(y) * out.rowPitch, mapped + size_t(y) * context->alignedPitch, out.rowPitch);
			request.succeeded = true;
		}
		wgpuBufferUnmap(context->buffer.get());
	} else {
		Log("error", "readback map failed: " + ToString(message));
	}
	request.complete = true;
}

std::shared_ptr<TextureReadbackRequest> GPUDevice::RequestReadTexture(TextureHandle h){
	auto request = std::make_shared<TextureReadbackRequest>();
	auto* texture = textures.TryGet(h);
	const uint32_t size = texture ? FormatSize(texture->desc.format) : 0;
	if(!texture || !texture->native || texture->swapchain || texture->desc.arraySize != 1 || !size || IsDepth(texture->desc.format)){
		request->complete = true;
		return request;
	}
	auto context = std::make_unique<ReadbackContext>();
	context->request = request;
	context->width = texture->desc.width; context->height = texture->desc.height;
	context->pixelSize = size; context->format = texture->desc.format;
	context->alignedPitch = AlignUp(context->width * size, 256);   // copyTextureToBuffer の bytesPerRow 規約
	WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
	info.label = View("Readback");
	info.size = uint64_t(context->alignedPitch) * context->height;
	info.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
	context->buffer.reset(wgpuDeviceCreateBuffer(device, &info));
	CommandEncoderRef encoder(wgpuDeviceCreateCommandEncoder(device, nullptr));
	WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	source.texture = texture->native.get();
	WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
	destination.buffer = context->buffer.get();
	destination.layout.bytesPerRow = context->alignedPitch;
	destination.layout.rowsPerImage = context->height;
	const WGPUExtent3D extent{ context->width, context->height, 1 };
	wgpuCommandEncoderCopyTextureToBuffer(encoder.get(), &source, &destination, &extent);
	CommandBufferRef commands(wgpuCommandEncoderFinish(encoder.get(), nullptr));
	WGPUCommandBuffer list[] = { commands.get() };
	wgpuQueueSubmit(nativeQueue.get(), 1, list);
	WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
	callback.mode = WGPUCallbackMode_AllowSpontaneous;
	callback.callback = &OnReadbackMapped;
	WGPUBuffer buffer = context->buffer.get();
	const size_t bytes = size_t(info.size);
	callback.userdata1 = context.release();
	wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, bytes, callback);
	return request;
}

bool GPUDevice::ReadTexture(TextureHandle h, TextureReadback& result, uint64_t timeout){
	auto request = RequestReadTexture(h);
	if(m_capabilities.supportsBlockingHostWait){
		// Native Dawn: Event を回して待つ。
		const uint64_t step = 100'000;
		for(uint64_t waited = 0; !request->complete && (timeout == UINT64_MAX || waited < timeout); waited += step) ProcessEvents();
	}
	if(!request->complete || !request->succeeded) return false;   // Browser では同期 Readback できない
	result = std::move(request->result);
	return true;
}

bool GPUDevice::WaitFence(FenceHandle h, uint64_t value, uint64_t timeout){
	auto* state = fences.TryGet(h);
	if(!state || value > state->submitted) return false;
	if(Completed(h) >= value) return true;
	if(!m_capabilities.supportsBlockingHostWait || timeout == 0) return false;
	for(uint64_t spins = 0; Completed(h) < value; ++spins){
		if(timeout != UINT64_MAX && spins * 100'000 >= timeout) return false;
	}
	return true;
}

Fence::Fence(GPUDevice& device, FenceHandle h) : m_device(device), m_handle(h), m_lifetime(device.GetLifetimeToken()) {}
uint64_t Fence::GetCompletedValue() const { return m_lifetime.expired() ? 0 : m_device.Completed(m_handle); }
bool Fence::Wait(uint64_t value, uint64_t timeout){ return !m_lifetime.expired() && m_device.WaitFence(m_handle, value, timeout); }

// ---------------------------------------------------------------- swapchain
bool SwapChain::Configure(){
	WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
	config.device = m_device.device;
	config.format = nativeFormat;
	config.usage = WGPUTextureUsage_RenderAttachment;
	config.width = desc.width;
	config.height = desc.height;
	config.alphaMode = alphaMode;
	config.presentMode = WGPUPresentMode_Fifo;
	wgpuSurfaceConfigure(surface.get(), &config);
	return true;
}
bool SwapChain::Resize(uint32_t width, uint32_t height){
	if(!width || !height || !surface) return false;
	desc.width = width; desc.height = height;
	return Configure();
}
bool SwapChain::AcquireNextImage(IRHICommandList& list){
	auto* command = dynamic_cast<CommandList*>(&list);
	return command && &command->Device() == &m_device && command->AcquireImage();
}

// ---------------------------------------------------------------- queue
struct WorkDoneContext {
	std::vector<std::pair<std::shared_ptr<uint64_t>, uint64_t>> signals;
};
void OnWorkDone(WGPUQueueWorkDoneStatus status, WGPUStringView message, void* userdata1, void*){
	std::unique_ptr<WorkDoneContext> context(static_cast<WorkDoneContext*>(userdata1));
	if(status != WGPUQueueWorkDoneStatus_Success) Log("warning", "queue work-done callback: " + ToString(message));
	// 失敗 (Device 喪失 / 破棄) でも待ち手を解放する。
	for(auto& [completed, value] : context->signals) *completed = std::max(*completed, value);
}

bool Queue::Submit(const QueueSubmitDesc& desc){
	if(desc.commandLists.empty()) return false;
	std::vector<QueueFenceWait> waits(desc.waits.begin(), desc.waits.end());
	std::vector<QueueFenceSignal> signals(desc.signals.begin(), desc.signals.end());
	if(desc.waitFence) waits.push_back({ desc.waitFence, desc.waitValue });
	if(desc.signalFence) signals.push_back({ desc.signalFence, desc.signalValue });
	std::vector<CommandList*> commands;
	for(auto* list : desc.commandLists){
		auto* command = dynamic_cast<CommandList*>(list);
		if(!command || &command->Device() != &m_device || !command->IsClosed() ||
			std::find(commands.begin(), commands.end(), command) != commands.end()) return false;
		commands.push_back(command);
	}
	for(size_t i = 0; i < signals.size(); ++i){
		auto* state = m_device.fences.TryGet(signals[i].fence);
		if(!state || signals[i].value <= state->submitted) return false;
		for(size_t j = 0; j < i; ++j) if(signals[j].fence == signals[i].fence) return false;
	}
	// 単一の順序付き Queue: 提出済みの Signal を待つ Wait は実行順で満たされる。未提出の値は待てない。
	for(const auto& wait : waits){
		auto* state = m_device.fences.TryGet(wait.fence);
		if(!state || wait.value > state->submitted) return false;
	}
	std::vector<WGPUCommandBuffer> native;
	bool presented = false;
	for(auto* command : commands){
		WGPUCommandBuffer buffer = command->PrepareSubmit();
		if(!buffer) return false;
		native.push_back(buffer);
		presented |= command->Acquired();
	}
	wgpuQueueSubmit(m_device.nativeQueue.get(), native.size(), native.data());
	for(auto* command : commands) command->FinishSubmit();
#if !defined(__EMSCRIPTEN__)
	if(presented && m_device.GetSwapChain()) wgpuSurfacePresent(m_device.Swap().surface.get());
#else
	(void)presented;   // Browser は requestAnimationFrame の終わりに Canvas を表示する
#endif
	if(!signals.empty()){
		auto context = std::make_unique<WorkDoneContext>();
		for(const auto& signal : signals){
			auto* state = m_device.fences.TryGet(signal.fence);
			state->submitted = signal.value;
			context->signals.emplace_back(state->completed, signal.value);
		}
		WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_AllowSpontaneous;
		callback.callback = &OnWorkDone;
		callback.userdata1 = context.release();
		wgpuQueueOnSubmittedWorkDone(m_device.nativeQueue.get(), callback);
	}
	return true;
}
bool Queue::Present(IRHISwapChain& chain, bool vsync){ return &chain == m_device.GetSwapChain() && chain.Present(vsync); }
void Queue::WaitIdle(){ m_device.WaitIdle(); }

// ---------------------------------------------------------------- command list
CommandList::CommandList(GPUDevice& device) : m_device(device), m_lifetime(device.GetLifetimeToken()) {}
CommandList::~CommandList(){ Abandon(); }

void CommandList::ReturnBlocks(){
	if(m_lifetime.expired()){ m_blocks.clear(); return; }
	for(auto& block : m_blocks) m_device.ReleaseBlock(std::move(block));
	m_blocks.clear();
}

void CommandList::Abandon(){
	if(m_lifetime.expired()){
		// Device と一緒に Native も消えている。参照を捨てるだけ (Release は呼ばない)。
		(void)m_pass; return;
	}
	if(m_pass){ wgpuRenderPassEncoderEnd(m_pass.get()); m_pass.reset(); }
	m_encoder.reset();
	m_finished.reset();
	ReturnBlocks();
}

void CommandList::Begin(){
	if(m_lifetime.expired()) throw std::runtime_error("RHI device expired");
	Abandon();
	m_encoder.reset(wgpuDeviceCreateCommandEncoder(m_device.device, nullptr));
	if(!m_encoder) throw std::runtime_error("wgpuDeviceCreateCommandEncoder failed");
	m_closed = false; m_acquired = false; m_indexBound = false; m_boundPipeline = nullptr;
	m_pipeline = {}; m_textures = {}; m_samplers = {}; m_buffers = {}; m_uavBuffers = {}; m_uavTextures = {};
	m_vertexBound = {}; m_uniforms = {};
}

void CommandList::End(){
	if(!Ready()) throw std::runtime_error("Invalid RHI command-list end");
	EndRenderPass();
	m_finished.reset(wgpuCommandEncoderFinish(m_encoder.get(), nullptr));
	m_encoder.reset();
	m_closed = true;
}

WGPUCommandBuffer CommandList::PrepareSubmit(){
	if(!IsClosed()) return nullptr;
	for(auto& block : m_blocks)
		if(block->used) wgpuQueueWriteBuffer(m_device.nativeQueue.get(), block->buffer.get(), 0, block->staging.data(), AlignUp(block->used, 4));
	return m_finished.get();
}

void CommandList::FinishSubmit(){
	m_finished.reset();
	m_closed = false;
	ReturnBlocks();
}

bool CommandList::AcquireImage(){
	if(!Ready() || m_pass || m_acquired || !m_device.GetSwapChain()) return false;
	SwapChain& swap = m_device.Swap();
	auto* texture = m_device.textures.TryGet(swap.image);
	if(!texture) return false;
	WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
	wgpuSurfaceGetCurrentTexture(swap.surface.get(), &current);
	if(current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
		current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal){
		if(current.texture) wgpuTextureRelease(current.texture);
		if(current.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || current.status == WGPUSurfaceGetCurrentTextureStatus_Lost) swap.Configure();
		return false;
	}
	texture->native.reset(current.texture);
	++texture->generation;
	texture->desc.width = wgpuTextureGetWidth(current.texture);
	texture->desc.height = wgpuTextureGetHeight(current.texture);
	m_acquired = true;
	return true;
}

bool CommandList::ResourceBarrier(std::span<const ResourceBarrierDesc> barriers){
	if(!Ready() || m_pass) return false;
	// WebGPU は Usage Scope から自動で同期する。公開契約の検証と論理状態の記録だけ行う。
	for(const auto& barrier : barriers){
		if(!barrier.HasExactlyOneResource() || barrier.after == ResourceState::Undefined) return false;
		if(barrier.buffer){
			if(!m_device.buffers.TryGet(barrier.buffer) || barrier.subresource != AllSubresources) return false;
		} else {
			auto* texture = m_device.textures.TryGet(barrier.texture);
			if(!texture || (barrier.subresource != AllSubresources && barrier.subresource >= uint32_t(texture->desc.mipLevels) * texture->desc.arraySize)) return false;
		}
	}
	for(const auto& barrier : barriers){
		if(barrier.buffer) m_device.buffers.TryGet(barrier.buffer)->state = barrier.after;
		else m_device.textures.TryGet(barrier.texture)->state = barrier.after;
	}
	return true;
}

WGPULoadOp LoadOp(LoadOperation op){ return op == LoadOperation::Load ? WGPULoadOp_Load : WGPULoadOp_Clear; }   // Discard は Clear (WebGPU に Don't care が無い)
WGPUStoreOp StoreOp(StoreOperation op){ return op == StoreOperation::Store ? WGPUStoreOp_Store : WGPUStoreOp_Discard; }

bool CommandList::BeginRenderPass(const RenderPassDesc& desc){
	if(!Ready() || m_pass || desc.colorAttachments.size() > 8 || (desc.colorAttachments.empty() && !desc.hasDepthAttachment)) return false;
	std::vector<WGPURenderPassColorAttachment> colors;
	std::vector<Format> formats;
	for(const auto& attachment : desc.colorAttachments){
		const auto* view = m_device.textureViews.TryGet(attachment.view);
		const auto* texture = view ? m_device.textures.TryGet(view->desc.texture) : nullptr;
		if(!texture || (texture->swapchain && !m_acquired)) return false;
		WGPUTextureView native = m_device.NativeView(attachment.view, TextureViewType::RenderTarget);
		if(!native) return false;
		WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
		color.view = native;
		color.loadOp = LoadOp(attachment.loadOperation);
		color.storeOp = StoreOp(attachment.storeOperation);
		color.clearValue = { attachment.clearColor[0], attachment.clearColor[1], attachment.clearColor[2], attachment.clearColor[3] };
		colors.push_back(color);
		formats.push_back(texture->desc.format);
	}
	WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	Format depthFormat = Format::Unknown;
	if(desc.hasDepthAttachment){
		const auto* view = m_device.textureViews.TryGet(desc.depthAttachment.view);
		const auto* texture = view ? m_device.textures.TryGet(view->desc.texture) : nullptr;
		WGPUTextureView native = m_device.NativeView(desc.depthAttachment.view, TextureViewType::DepthStencil);
		if(!texture || !native) return false;
		depthFormat = texture->desc.format;
		depth.view = native;
		depth.depthLoadOp = LoadOp(desc.depthAttachment.depthLoadOperation);
		depth.depthStoreOp = StoreOp(desc.depthAttachment.depthStoreOperation);
		depth.depthClearValue = desc.depthAttachment.clearDepth;
		if(HasStencil(depthFormat)){
			depth.stencilLoadOp = LoadOp(desc.depthAttachment.stencilLoadOperation);
			depth.stencilStoreOp = StoreOp(desc.depthAttachment.stencilStoreOperation);
			depth.stencilClearValue = desc.depthAttachment.clearStencil;
		}
	}
	WGPURenderPassDescriptor info = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	info.label = View(desc.debugName);
	info.colorAttachmentCount = colors.size();
	info.colorAttachments = colors.data();
	info.depthStencilAttachment = desc.hasDepthAttachment ? &depth : nullptr;
	m_pass.reset(wgpuCommandEncoderBeginRenderPass(m_encoder.get(), &info));
	m_pipeline = {}; m_boundPipeline = nullptr; m_indexBound = false; m_vertexBound = {};
	m_colorFormats = std::move(formats); m_depthFormat = depthFormat;
	return static_cast<bool>(m_pass);
}

void CommandList::EndRenderPass(){
	if(m_pass && !m_lifetime.expired()){ wgpuRenderPassEncoderEnd(m_pass.get()); m_pass.reset(); }
	m_pipeline = {}; m_boundPipeline = nullptr;
}

bool CommandList::SetPipelineState(PipelineStateHandle h){
	if(!Ready()) return false;
	auto* pipeline = m_device.pipelines.TryGet(h);
	if(!pipeline) return false;
	if(pipeline->compute){
		if(m_pass) return false;
	} else {
		if(!m_pass) return false;
		const auto& targets = pipeline->desc.renderTargets;
		if(targets.colorAttachmentCount != m_colorFormats.size() || targets.depthStencilFormat != m_depthFormat) return false;
		for(size_t i = 0; i < m_colorFormats.size(); ++i) if(targets.colorFormats[i] != m_colorFormats[i]) return false;
	}
	m_pipeline = h;
	return true;
}

void CommandList::SetViewport(const Viewport& viewport){
	if(!Ready() || !m_pass || viewport.width <= 0 || viewport.height <= 0) throw std::runtime_error("Invalid RHI viewport");
	wgpuRenderPassEncoderSetViewport(m_pass.get(), viewport.x, viewport.y, viewport.width, viewport.height, viewport.minDepth, viewport.maxDepth);
}

bool CommandList::SetVertexBuffer(uint32_t slot, BufferHandle h, uint32_t stride, uint32_t offset){
	if(!Ready() || !m_pass || slot >= kMaxSlots) return false;
	auto* buffer = m_device.buffers.TryGet(h);
	auto* pipeline = m_device.pipelines.TryGet(m_pipeline);
	if(!buffer || !buffer->native || !pipeline || offset >= buffer->desc.byteSize || !HasAnyFlag(buffer->desc.bindFlags, BufferBindFlags::Vertex)) return false;
	auto layout = std::find_if(pipeline->layouts.begin(), pipeline->layouts.end(), [slot](const auto& l){ return l.slot == slot; });
	if(layout == pipeline->layouts.end() || layout->stride != AlignUp(stride, 4)) return false;
	wgpuRenderPassEncoderSetVertexBuffer(m_pass.get(), slot, buffer->native.get(), offset, buffer->desc.byteSize - offset);
	m_vertexBound[slot] = true;
	return true;
}

bool CommandList::SetIndexBuffer(BufferHandle h, IndexFormat format, uint32_t offset){
	if(!Ready() || !m_pass) return false;
	auto* buffer = m_device.buffers.TryGet(h);
	const uint32_t size = format == IndexFormat::UInt16 ? 2 : 4;
	if(!buffer || !buffer->native || offset >= buffer->desc.byteSize || !HasAnyFlag(buffer->desc.bindFlags, BufferBindFlags::Index) || offset % size) return false;
	wgpuRenderPassEncoderSetIndexBuffer(m_pass.get(), buffer->native.get(),
		format == IndexFormat::UInt16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32, offset, buffer->desc.byteSize - offset);
	m_indexBound = true;
	m_indexCapacity = (buffer->desc.byteSize - offset) / size;
	return true;
}

bool CommandList::SetConstantBuffer(ShaderStage stage, uint32_t slot, BufferHandle h){
	if(!Ready() || slot >= 4 || static_cast<size_t>(stage) >= kStageCount) return false;
	auto* buffer = m_device.buffers.TryGet(h);
	if(!buffer || buffer->uniform.empty()) return false;
	auto& binding = m_uniforms[static_cast<size_t>(stage)][slot];
	if(binding.buffer != h){ binding = {}; binding.buffer = h; }
	return true;
}
bool CommandList::SetBufferView(ShaderStage stage, uint32_t slot, BufferViewHandle h){
	auto* view = m_device.bufferViews.TryGet(h);
	if(!Ready() || slot >= kMaxSlots || static_cast<size_t>(stage) >= kStageCount || !view) return false;
	if(view->desc.type == BufferViewType::UnorderedAccess){
		if(stage != ShaderStage::Compute) return false;
		m_uavBuffers[slot] = h;
	} else m_buffers[static_cast<size_t>(stage)][slot] = h;
	return true;
}
bool CommandList::SetTextureView(ShaderStage stage, uint32_t slot, TextureViewHandle h){
	auto* view = m_device.textureViews.TryGet(h);
	if(!Ready() || slot >= kMaxSlots || static_cast<size_t>(stage) >= kStageCount || !view) return false;
	if(view->desc.type == TextureViewType::UnorderedAccess){
		if(stage != ShaderStage::Compute) return false;
		m_uavTextures[slot] = h;
	} else if(view->desc.type == TextureViewType::ShaderResource) m_textures[static_cast<size_t>(stage)][slot] = h;
	else return false;
	return true;
}
bool CommandList::SetSampler(ShaderStage stage, uint32_t slot, SamplerHandle h){
	if(!Ready() || slot >= kMaxSlots || static_cast<size_t>(stage) >= kStageCount || !m_device.samplers.TryGet(h)) return false;
	m_samplers[static_cast<size_t>(stage)][slot] = h;
	return true;
}

bool CommandList::UpdateBuffer(BufferHandle h, std::span<const std::byte> data, uint32_t offset, BufferUpdateMode){
	if(!Ready()) return false;
	auto* buffer = m_device.buffers.TryGet(h);
	if(!buffer || data.size() > buffer->desc.byteSize || offset > buffer->desc.byteSize - data.size()) return false;
	if(!buffer->uniform.empty()){
		// Draw 時点の内容を Ring へ詰めるので、Pass の中でも更新できる (SDL_GPU Backend と同じ)。
		std::copy(data.begin(), data.end(), buffer->uniform.begin() + offset);
		++buffer->version;
		return true;
	}
	if(m_pass || buffer->desc.usage == ResourceUsage::Immutable) return false;
	if(data.empty()) return true;
	// 記録順を保つため Encoder 上の Copy にする (Discard / NoOverwrite とも同じ: 前の Draw は既に記録済み)。
	if(offset % 4 || data.size() % 4) return Error("UpdateBuffer requires 4-byte aligned offset and size on WebGPU");
	WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
	info.size = data.size();
	info.usage = WGPUBufferUsage_CopySrc;
	info.mappedAtCreation = true;
	BufferRef staging(wgpuDeviceCreateBuffer(m_device.device, &info));
	void* mapped = staging ? wgpuBufferGetMappedRange(staging.get(), 0, data.size()) : nullptr;
	if(!mapped) return false;
	std::memcpy(mapped, data.data(), data.size());
	wgpuBufferUnmap(staging.get());
	wgpuCommandEncoderCopyBufferToBuffer(m_encoder.get(), staging.get(), 0, buffer->native.get(), offset, data.size());
	return true;
}

// Draw 時点の Constant Buffer の内容を Ring へ詰める (前回と同じ版なら詰め直さない)。
bool CommandList::PushUniform(ShaderStage stage, uint32_t slot){
	auto& binding = m_uniforms[static_cast<size_t>(stage)][slot];
	auto* buffer = m_device.buffers.TryGet(binding.buffer);
	if(!buffer || buffer->uniform.empty()) return false;
	if(binding.block && binding.version == buffer->version) return true;
	const uint32_t size = static_cast<uint32_t>(buffer->uniform.size());
	if(m_blocks.empty() || AlignUp(m_blocks.back()->used, m_device.uniformAlignment) + size > kUniformBlockSize)
		m_blocks.push_back(m_device.AcquireBlock());
	UniformBlock& block = *m_blocks.back();
	const uint32_t offset = AlignUp(block.used, m_device.uniformAlignment);
	std::memcpy(block.staging.data() + offset, buffer->uniform.data(), size);
	block.used = offset + size;
	binding.version = buffer->version;
	binding.block = block.buffer.get();
	binding.offset = offset;
	binding.size = size;
	return true;
}

// Sample Type は Format と組の Sampler から決める (WebGPU は 32bit Float と Depth を Filter できない)。
WGPUTextureSampleType SampleType(Format format, const SamplerDesc* sampler, bool float32Filterable){
	if(IsUInt(format)) return WGPUTextureSampleType_Uint;
	if(IsDepth(format)) return sampler && sampler->comparisonEnable ? WGPUTextureSampleType_Depth : WGPUTextureSampleType_UnfilterableFloat;
	if(IsFloat32(format) && !float32Filterable) return WGPUTextureSampleType_UnfilterableFloat;
	return WGPUTextureSampleType_Float;
}
WGPUSamplerBindingType SamplerType(const SamplerDesc& sampler){
	if(sampler.comparisonEnable) return WGPUSamplerBindingType_Comparison;
	const bool filtering = sampler.minFilter == FilterMode::Linear || sampler.magFilter == FilterMode::Linear || sampler.mipmapMode == MipmapMode::Linear;
	return filtering ? WGPUSamplerBindingType_Filtering : WGPUSamplerBindingType_NonFiltering;
}

bool CommandList::BuildResourceGroup(const ShaderDesc& shader, ShaderStage stage, WGPUBindGroupLayout& layout, WGPUBindGroup& group){
	const size_t s = static_cast<size_t>(stage);
	const WGPUShaderStage visibility = StageBit(stage);
	std::vector<WGPUBindGroupLayoutEntry> layoutEntries;
	std::vector<WGPUBindGroupEntry> entries;
	std::vector<uint64_t> key;
	auto addBuffer = [&](uint32_t binding, BufferViewHandle handle, WGPUBufferBindingType type) -> bool {
		const auto* view = m_device.bufferViews.TryGet(handle);
		const auto* buffer = view ? m_device.buffers.TryGet(view->desc.buffer) : nullptr;
		if(!buffer || !buffer->native) return false;
		WGPUBindGroupLayoutEntry l = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		l.binding = binding; l.visibility = visibility; l.buffer.type = type;
		layoutEntries.push_back(l);
		WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
		e.binding = binding; e.buffer = buffer->native.get(); e.offset = 0; e.size = buffer->desc.byteSize;
		entries.push_back(e);
		key.push_back(handle.PackedValue());
		return true;
	};
	const auto& textures = m_textures[s];
	const auto& samplers = m_samplers[s];
	for(uint32_t slot = 0; slot < shader.sampledTextures; ++slot){
		const auto* view = m_device.textureViews.TryGet(textures[slot]);
		const auto* sampler = m_device.samplers.TryGet(samplers[slot]);
		const auto* texture = view ? m_device.textures.TryGet(view->desc.texture) : nullptr;
		WGPUTextureView native = m_device.NativeView(textures[slot], TextureViewType::ShaderResource);
		if(!texture || !sampler || !native || texture->swapchain) return Error("missing texture / sampler binding at slot " + std::to_string(slot));
		WGPUBindGroupLayoutEntry t = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		t.binding = slot * 2; t.visibility = visibility;
		t.texture.sampleType = SampleType(texture->desc.format, &sampler->desc, m_device.Float32Filterable());
		t.texture.viewDimension = view->desc.arrayLayerCount > 1 || texture->desc.arraySize > 1 ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D;
		WGPUBindGroupLayoutEntry p = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		p.binding = slot * 2 + 1; p.visibility = visibility;
		p.sampler.type = SamplerType(sampler->desc);
		if(p.sampler.type == WGPUSamplerBindingType_Filtering && t.texture.sampleType == WGPUTextureSampleType_UnfilterableFloat)
			return Error("linear sampler bound to an unfilterable texture (32-bit float / depth) at slot " + std::to_string(slot));
		layoutEntries.push_back(t);
		layoutEntries.push_back(p);
		WGPUBindGroupEntry te = WGPU_BIND_GROUP_ENTRY_INIT;
		te.binding = slot * 2; te.textureView = native;
		WGPUBindGroupEntry se = WGPU_BIND_GROUP_ENTRY_INIT;
		se.binding = slot * 2 + 1; se.sampler = sampler->native.get();
		entries.push_back(te);
		entries.push_back(se);
		key.push_back(textures[slot].PackedValue());
		key.push_back(samplers[slot].PackedValue());
	}
	if(stage == ShaderStage::Compute){
		// Compute は SRV / UAV の slot が別空間なので、Bind されているものを全部入れる。
		for(uint32_t slot = 0; slot < kMaxSlots; ++slot)
			if(m_buffers[s][slot] && !addBuffer(32 + slot, m_buffers[s][slot], WGPUBufferBindingType_ReadOnlyStorage)) return false;
		for(uint32_t slot = 0; slot < kMaxSlots; ++slot)
			if(m_uavBuffers[slot] && !addBuffer(64 + slot, m_uavBuffers[slot], WGPUBufferBindingType_Storage)) return false;
		for(uint32_t slot = 0; slot < kMaxSlots; ++slot){
			if(!m_uavTextures[slot]) continue;
			const auto* view = m_device.textureViews.TryGet(m_uavTextures[slot]);
			const auto* texture = view ? m_device.textures.TryGet(view->desc.texture) : nullptr;
			WGPUTextureView native = m_device.NativeView(m_uavTextures[slot], TextureViewType::UnorderedAccess);
			if(!texture || !native) return false;
			WGPUBindGroupLayoutEntry l = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
			l.binding = 96 + slot; l.visibility = visibility;
			l.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
			l.storageTexture.format = TextureFormat(texture->desc.format);
			l.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
			layoutEntries.push_back(l);
			WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
			e.binding = 96 + slot; e.textureView = native;
			entries.push_back(e);
			key.push_back(m_uavTextures[slot].PackedValue());
		}
	} else {
		for(uint32_t slot = 0; slot < shader.storageBuffers; ++slot)
			if(!addBuffer(32 + slot, m_buffers[s][slot], WGPUBufferBindingType_ReadOnlyStorage))
				return Error("missing storage buffer binding at slot " + std::to_string(slot));
	}
	layout = m_device.Layout(layoutEntries);
	group = m_device.Group(layout, entries, std::move(key));
	return layout && group;
}

bool CommandList::BuildUniformGroup(const ShaderDesc& shader, ShaderStage stage, WGPUBindGroupLayout& layout, WGPUBindGroup& group,
	std::vector<uint32_t>& offsets){
	std::vector<WGPUBindGroupLayoutEntry> layoutEntries;
	std::vector<WGPUBindGroupEntry> entries;
	std::vector<uint64_t> key;
	offsets.clear();
	for(uint32_t slot = 0; slot < shader.uniformBuffers; ++slot){
		if(!PushUniform(stage, slot)) return Error("missing constant buffer at slot " + std::to_string(slot));
		const auto& binding = m_uniforms[static_cast<size_t>(stage)][slot];
		WGPUBindGroupLayoutEntry l = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		l.binding = slot; l.visibility = StageBit(stage);
		l.buffer.type = WGPUBufferBindingType_Uniform;
		l.buffer.hasDynamicOffset = true;
		layoutEntries.push_back(l);
		WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
		e.binding = slot; e.buffer = binding.block; e.offset = 0; e.size = binding.size;
		entries.push_back(e);
		key.push_back(reinterpret_cast<uintptr_t>(binding.block));
		key.push_back(binding.size);
		offsets.push_back(binding.offset);
	}
	layout = m_device.Layout(layoutEntries);
	group = m_device.Group(layout, entries, std::move(key));
	return layout && group;
}

bool CommandList::PrepareGraphics(){
	if(!Ready() || !m_pass) return false;
	auto* pipeline = m_device.pipelines.TryGet(m_pipeline);
	if(!pipeline || pipeline->compute) return false;
	for(const auto& layout : pipeline->layouts) if(!m_vertexBound[layout.slot]) return Error("vertex buffer slot " + std::to_string(layout.slot) + " is not bound");
	std::array<WGPUBindGroupLayout, 4> layouts{};
	std::array<WGPUBindGroup, 4> groups{};
	std::array<std::vector<uint32_t>, 4> offsets;
	ShaderDesc none;
	const ShaderDesc& vertex = pipeline->shaders[0];
	const ShaderDesc& pixel = pipeline->modules[1] ? pipeline->shaders[1] : none;
	if(!BuildResourceGroup(vertex, ShaderStage::Vertex, layouts[0], groups[0]) ||
		!BuildUniformGroup(vertex, ShaderStage::Vertex, layouts[1], groups[1], offsets[1]) ||
		!BuildResourceGroup(pixel, ShaderStage::Pixel, layouts[2], groups[2]) ||
		!BuildUniformGroup(pixel, ShaderStage::Pixel, layouts[3], groups[3], offsets[3])) return false;
	WGPURenderPipeline native = m_device.RenderVariant(*pipeline, layouts);
	if(!native) return false;
	if(native != m_boundPipeline){
		wgpuRenderPassEncoderSetPipeline(m_pass.get(), native);
		m_boundPipeline = native;
	}
	for(uint32_t g = 0; g < 4; ++g)
		wgpuRenderPassEncoderSetBindGroup(m_pass.get(), g, groups[g], offsets[g].size(), offsets[g].data());
	return true;
}

bool CommandList::PrepareCompute(WGPUComputePassEncoder pass){
	auto* pipeline = m_device.pipelines.TryGet(m_pipeline);
	if(!pipeline || !pipeline->compute) return false;
	std::array<WGPUBindGroupLayout, 2> layouts{};
	std::array<WGPUBindGroup, 2> groups{};
	std::vector<uint32_t> offsets;
	const ShaderDesc& shader = pipeline->shaders[2];
	if(!BuildResourceGroup(shader, ShaderStage::Compute, layouts[0], groups[0]) ||
		!BuildUniformGroup(shader, ShaderStage::Compute, layouts[1], groups[1], offsets)) return false;
	WGPUComputePipeline native = m_device.ComputeVariant(*pipeline, layouts);
	if(!native) return false;
	wgpuComputePassEncoderSetPipeline(pass, native);
	wgpuComputePassEncoderSetBindGroup(pass, 0, groups[0], 0, nullptr);
	wgpuComputePassEncoderSetBindGroup(pass, 1, groups[1], offsets.size(), offsets.data());
	return true;
}

void CommandList::Draw(uint32_t count, uint32_t first){
	if(!PrepareGraphics()) throw std::runtime_error("Missing or invalid RHI draw bindings");
	wgpuRenderPassEncoderDraw(m_pass.get(), count, 1, first, 0);
}
void CommandList::DrawIndexed(uint32_t count, uint32_t first, int32_t offset){
	if(!DrawIndexedInstanced(count, 1, first, offset, 0)) throw std::runtime_error("Missing or invalid RHI indexed-draw bindings");
}
bool CommandList::DrawIndexedInstanced(uint32_t count, uint32_t instances, uint32_t first, int32_t offset, uint32_t firstInstance){
	if(!m_indexBound || first > m_indexCapacity || count > m_indexCapacity - first || !PrepareGraphics()) return false;
	wgpuRenderPassEncoderDrawIndexed(m_pass.get(), count, instances, first, offset, firstInstance);
	return true;
}
void CommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z){
	if(!Ready() || m_pass) throw std::runtime_error("Dispatch must be recorded outside a render pass");
	ComputePassRef pass(wgpuCommandEncoderBeginComputePass(m_encoder.get(), nullptr));
	const bool ok = PrepareCompute(pass.get());
	if(ok) wgpuComputePassEncoderDispatchWorkgroups(pass.get(), x, y, z);
	wgpuComputePassEncoderEnd(pass.get());
	if(!ok) throw std::runtime_error("Missing or invalid RHI dispatch bindings");
}

// ---------------------------------------------------------------- initialization callbacks
void OnUncapturedError(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*){
	static int reported = 0;
	if(++reported > 50) return;   // 同じ Validation Error が毎 Frame 出ても Log を溢れさせない
	const char* kind = type == WGPUErrorType_Validation ? "validation" : type == WGPUErrorType_OutOfMemory ? "out-of-memory" : "internal";
	Log("error", std::string(kind) + ": " + ToString(message));
}
void OnDeviceLost(WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void*, void*){
	if(reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) return;
	Log("error", "device lost: " + ToString(message));
}

using WeakState = std::weak_ptr<WebGPUBackend::State>;

void OnDevice(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata1, void*){
	std::unique_ptr<WeakState> weak(static_cast<WeakState*>(userdata1));
	auto state = weak->lock();
	if(!state){ if(device) wgpuDeviceRelease(device); return; }
	if(status != WGPURequestDeviceStatus_Success || !device){
		state->status = WebGPUInitStatus::Failed;
		state->error = "requestDevice failed: " + ToString(message);
		return;
	}
	state->device.reset(device);
	state->status = WebGPUInitStatus::Ready;
}

void OnAdapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata1, void*){
	std::unique_ptr<WeakState> weak(static_cast<WeakState*>(userdata1));
	auto state = weak->lock();
	if(!state){ if(adapter) wgpuAdapterRelease(adapter); return; }
	if(status != WGPURequestAdapterStatus_Success || !adapter){
		state->status = WebGPUInitStatus::Failed;
		state->error = "requestAdapter failed: " + ToString(message);
		return;
	}
	state->adapter.reset(adapter);
	WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
	if(wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success){
		state->adapterDescription = ToString(info.vendor) + " / " + ToString(info.architecture) + " / " + ToString(info.description);
		wgpuAdapterInfoFreeMembers(info);
	}
	// Adapter の上限をそのまま要求する (GBuffer 5 枚 = 48 byte/sample は既定上限 32 を超える)。
	state->limits = WGPU_LIMITS_INIT;
	wgpuAdapterGetLimits(adapter, &state->limits);
	std::vector<WGPUFeatureName> features;
	if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_Float32Filterable)){ features.push_back(WGPUFeatureName_Float32Filterable); state->float32Filterable = true; }
	if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_Depth32FloatStencil8)){ features.push_back(WGPUFeatureName_Depth32FloatStencil8); state->depth32Stencil8 = true; }
	WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
	descriptor.label = View("GameEngine");
	descriptor.requiredFeatureCount = features.size();
	descriptor.requiredFeatures = features.data();
	descriptor.requiredLimits = &state->limits;
	descriptor.uncapturedErrorCallbackInfo.callback = &OnUncapturedError;
	descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
	descriptor.deviceLostCallbackInfo.callback = &OnDeviceLost;
	WGPURequestDeviceCallbackInfo callback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
	callback.mode = WGPUCallbackMode_AllowSpontaneous;
	callback.callback = &OnDevice;
	callback.userdata1 = new WeakState(state);
	wgpuAdapterRequestDevice(adapter, &descriptor, callback);
}

} // namespace

// ---------------------------------------------------------------- backend
WebGPUBackend::WebGPUBackend() : m_state(std::make_shared<State>()) {}
WebGPUBackend::~WebGPUBackend() = default;

bool WebGPUBackend::IsSupported() const {
#if defined(__EMSCRIPTEN__)
	return true;   // navigator.gpu の有無は Loader (index.html) が wasm を読む前に確かめる
#else
	return m_state->status != WebGPUInitStatus::Failed;
#endif
}

std::vector<AdapterInfo> WebGPUBackend::EnumerateAdapters() const {
	// Browser は Adapter を 1 つしか見せない。Index 0 = requestAdapter の結果。
	return { { 0, m_state->adapterDescription.empty() ? std::string("webgpu default adapter") : m_state->adapterDescription, 0, 0, false } };
}

WebGPUInitStatus WebGPUBackend::PollInitialization(bool enableDebugLayer){
	State& state = *m_state;
	if(state.status == WebGPUInitStatus::NotStarted){
		state.debugLayer = enableDebugLayer;
		state.instance.reset(wgpuCreateInstance(nullptr));
		if(!state.instance){
			state.status = WebGPUInitStatus::Failed;
			state.error = "wgpuCreateInstance failed";
			return state.status;
		}
		WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
		options.powerPreference = WGPUPowerPreference_HighPerformance;
		WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_AllowSpontaneous;
		callback.callback = &OnAdapter;
		callback.userdata1 = new WeakState(m_state);
		state.status = WebGPUInitStatus::Pending;
		wgpuInstanceRequestAdapter(state.instance.get(), &options, callback);
	}
	if(state.status == WebGPUInitStatus::Pending && state.instance) wgpuInstanceProcessEvents(state.instance.get());
	return state.status;
}

const std::string& WebGPUBackend::InitializationError() const { return m_state->error; }
const std::string& WebGPUBackend::AdapterDescription() const { return m_state->adapterDescription; }

std::unique_ptr<IRHIDevice> WebGPUBackend::CreateDevice(const DeviceCreateDesc& desc){
	if(m_state->status != WebGPUInitStatus::Ready || m_state->deviceUsed || desc.adapterIndex != 0 || desc.allowSoftwareAdapter){
		if(m_state->status != WebGPUInitStatus::Ready) Log("error", "CreateDevice before PollInitialization() returned Ready");
		return nullptr;
	}
	m_state->deviceUsed = true;
	auto device = std::make_unique<GPUDevice>(m_state);
	if(!device->InitializeSwap(desc)) return nullptr;
	return device;
}

bool RegisterWebGPUBackend(BackendRegistry& registry){
	return registry.Register(BackendType::WebGPU, +[]() -> std::unique_ptr<IRHIBackend> { return std::make_unique<WebGPUBackend>(); });
}

} // namespace RHI
