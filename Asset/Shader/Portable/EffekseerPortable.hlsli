// =======================================================================
//
// EffekseerPortable.hlsli
//
// Effekseer 組み込み Shader (EffekseerRendererDX11/Shader/*.fx) を Portable Shader Pipeline
// (DXC → DXIL / SPIR-V → MSL、-D GE_WEBGPU の SPIR-V → Tint → WGSL) に通すための定義。
// .fx は Tools/Portable/EffekseerShaderPort.cmake がビルド時に書き換えたものを使う:
//   Texture2D X : register(tN)        → GE_EFK_TEXTURE(X, N)
//   SamplerState X : register(sN)     → GE_EFK_SAMPLER(X, N)
//   cbuffer VS_ConstantBuffer : (b0)  → GE_EFK_VS_UNIFORMS(VS_ConstantBuffer)   (Vertex Uniform slot 0)
//   cbuffer PS_ConstantBuffer : (b1)  → GE_EFK_PS_UNIFORMS(PS_ConstantBuffer)   (Fragment Uniform slot 0)
//   VS_Input の i 番目の Member       → GE_EFK_LOC(i) ... : TEXCOORDi           (D3D12 の SDL_GPU 規約)
//   VS_Output / PS_Input の Member    → GE_EFK_LOC(TEXCOORDn = n, COLOR = 8)   (Stage 間を Semantic で対応)
// Binding は PortableCommon.hlsli と同じ SDL_GPU / WebGPU 規約:
//   Fragment Texture + Sampler = set 2 / space2 (SPIR-V は Combined、WebGPU は binding 2n / 2n+1)
//   Vertex Uniform = set 1 / space1、Fragment Uniform = set 3 / space3
// D3D11 (.cso, FxCompile) はこの書き換えを通らない。
//
// =======================================================================
#ifndef EFFEKSEER_PORTABLE_HLSLI
#define EFFEKSEER_PORTABLE_HLSLI

#ifdef __spirv__
#define GE_EFK_LOC(index) [[vk::location(index)]]
#else
#define GE_EFK_LOC(index)
#endif

#if defined(GE_WEBGPU)
#define GE_EFK_TEXTURE(name, slot) [[vk::binding((slot) * 2, 2)]] Texture2D name : register(t##slot, space2)
#define GE_EFK_SAMPLER(name, slot) [[vk::binding((slot) * 2 + 1, 2)]] SamplerState name : register(s##slot, space2)
#elif defined(__spirv__)
#define GE_EFK_TEXTURE(name, slot) [[vk::combinedImageSampler]] [[vk::binding(slot, 2)]] Texture2D name : register(t##slot, space2)
#define GE_EFK_SAMPLER(name, slot) [[vk::combinedImageSampler]] [[vk::binding(slot, 2)]] SamplerState name : register(s##slot, space2)
#else
#define GE_EFK_TEXTURE(name, slot) Texture2D name : register(t##slot, space2)
#define GE_EFK_SAMPLER(name, slot) SamplerState name : register(s##slot, space2)
#endif

#ifdef __spirv__
#define GE_EFK_VS_UNIFORMS(name) [[vk::binding(0, 1)]] cbuffer name : register(b0, space1)
#define GE_EFK_PS_UNIFORMS(name) [[vk::binding(0, 3)]] cbuffer name : register(b0, space3)
#else
#define GE_EFK_VS_UNIFORMS(name) cbuffer name : register(b0, space1)
#define GE_EFK_PS_UNIFORMS(name) cbuffer name : register(b0, space3)
#endif

#endif
