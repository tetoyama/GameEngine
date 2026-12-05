// =======================================================================
//
// PortableCommon.hlsli
//
// Portable Player (SDL_GPU) 用 HLSL の共通定義。
// 1 つの HLSL から DXC で DXIL (D3D12) と SPIR-V (Vulkan) を作り、
// SPIR-V から spirv-cross で MSL (Metal)、-D GE_WEBGPU の SPIR-V から Tint で WGSL (WebGPU) を作る。
//
// SDL_GPU の Resource Layout:
//   Vertex   : Sampled Texture + Sampler = set 0 / space0, Uniform = set 1 / space1
//   Fragment : Sampled Texture + Sampler = set 2 / space2, Uniform = set 3 / space3
// Vertex 入力は D3D12 で "TEXCOORD<location>" を要求するので、Semantic と
// [[vk::location]] を同じ番号にする。
//
// 行列は C++ 側 (Row-vector, Left-handed, D3D と同じ) をそのまま送る。
// =======================================================================
#ifndef PORTABLE_COMMON_HLSLI
#define PORTABLE_COMMON_HLSLI

#ifdef __spirv__
#define GE_VK_BINDING(index, set) [[vk::binding(index, set)]]
#define GE_VK_COMBINED [[vk::combinedImageSampler]]
#define GE_VK_LOCATION(index) [[vk::location(index)]]
#else
#define GE_VK_BINDING(index, set)
#define GE_VK_COMBINED
#define GE_VK_LOCATION(index)
#endif

#if defined(GE_WEBGPU)
// WebGPU (DXC -spirv -D GE_WEBGPU → Tint → WGSL)。WGSL に Combined Image Sampler は無いので、
// Texture と Sampler を別 binding にする (Service/Graphics/RHI/WebGPU/WebGPUBackend.h の規約):
//   group 0 / 2 = Vertex / Fragment の Texture (binding 2n) と Sampler (2n+1)、group 1 / 3 = Uniform (binding n)。
#define GE_FRAGMENT_TEXTURE(name, slot) \
	[[vk::binding((slot) * 2, 2)]] Texture2D<float4> name : register(t##slot, space2); \
	[[vk::binding((slot) * 2 + 1, 2)]] SamplerState name##Sampler : register(s##slot, space2)
#else
// Fragment の Texture + Sampler (同じ slot 番号を組で使う)。
#define GE_FRAGMENT_TEXTURE(name, slot) \
	GE_VK_COMBINED GE_VK_BINDING(slot, 2) Texture2D<float4> name : register(t##slot, space2); \
	GE_VK_COMBINED GE_VK_BINDING(slot, 2) SamplerState name##Sampler : register(s##slot, space2)
#endif

#define GE_VERTEX_UNIFORMS(name, slot) GE_VK_BINDING(slot, 1) cbuffer name : register(b##slot, space1)
#define GE_FRAGMENT_UNIFORMS(name, slot) GE_VK_BINDING(slot, 3) cbuffer name : register(b##slot, space3)

static const float PI = 3.14159265f;

// MaterialComponent.ShaderID (EngineConfig ShaderMaterial の並び)。
#define SHADER_UNLIT 0
#define SHADER_PBR 1
#define SHADER_PBR_TOON 2
#define SHADER_TOON 3
#define SHADER_RIM_TOON 4

#define MATERIAL_FLAG_USE_ENVIRONMENT_MAP 1

#endif
