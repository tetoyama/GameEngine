// =======================================================================
// EffekseerRHIRenderer.h
//
// Effekseer の Renderer Backend をエンジンRHIで実装したもの（EffekseerRendererDX11 の置き換え）。
// Sprite / Ribbon / Ring / Track / Model の描画は EffekseerRendererCommon の共通実装
// （StandardRenderer / *RendererBase）を使い、GPUへの発行だけを RHI::IRHICommandList で行う。
//   - Blend / Depth / Cull / Shader / Vertex Layout は RHI Pipeline State にまとめ、Keyで Cache する
//   - Sampler は (Filter, Wrap) ごとに RHI Sampler を1つ
//   - Constant Buffer は Draw ごとに Pool から別Bufferを取る（同一Frame内で同じBufferを
//     書き換えない: WebGPU の writeBuffer 順序でも正しい）
// 記録と再生:
//   BeginRendering〜EndRendering の間は GPU へ何も発行せず、Vertex Ring / Index の更新と Draw ごとの
//   状態（Pipeline / Buffer / Texture / Sampler / Constant）を記録するだけ。その後
//     SubmitUploads(list) … Render Pass の外（SDL_GPU / WebGPU は Pass 内で Buffer を更新できない）
//     SubmitDraws(list)   … 描画先を Bind した Render Pass の中（D3D11 は RT を Bind 済みの同じ List で可）
//   の順に呼ぶ。D3D11 Editor も同じ順で発行するので、1 View 内の内容は即時発行と同じになる。
// 未対応: Custom Material（.efkmat。Runtime Shader生成が必要）、GPU Particle、Wireframe描画。
// =======================================================================
#pragma once

#include <Effekseer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Service/Graphics/RHI/RHIInterfaces.h"

namespace EffekseerRendererRHI {

enum class BuiltinShader : uint8_t {
	Unlit,
	Lit,
	Distortion,
	AdvancedUnlit,
	AdvancedLit,
	AdvancedDistortion,
	Count
};

struct ShaderBytecode {
	std::vector<std::byte> vertex;
	std::vector<std::byte> pixel;
	// Portable Backend（SDL_GPU / WebGPU）向け。D3D11 の .cso は BackendNative のまま。
	RHI::ShaderDesc::CodeFormat codeFormat = RHI::ShaderDesc::CodeFormat::BackendNative;
	std::string entryPoint = "main";   // MSL (spirv-cross) は "main0"
	uint32_t pixelTextures = 0;        // Pixel Shader の Texture + Sampler 数（RendererSettings::declareResourceCounts 時）
	bool IsValid() const noexcept { return !vertex.empty() && !pixel.empty(); }
};

// Engine Shader Pipeline でコンパイルした Effekseer 組み込みShader。
//   standard: sprite_*_vs + model_*_ps（Sprite / Ribbon / Ring / Track）
//   model   : model_*_vs + model_*_ps（__INST__=40 の Instancing）
struct BuiltinShaderSet {
	std::array<ShaderBytecode, static_cast<size_t>(BuiltinShader::Count)> standard;
	std::array<ShaderBytecode, static_cast<size_t>(BuiltinShader::Count)> model;
};

struct RendererSettings {
	int32_t squareMaxCount = 8192;
	// Pipeline State の Render Target Layout（描画先と一致させる）。
	RHI::Format colorFormat = RHI::Format::RGBA16_Float;
	RHI::Format depthFormat = RHI::Format::D32_Float;
	// Pixel Constant Buffer の Slot。D3D11 の .cso は b1、Portable Shader は Fragment Uniform slot 0。
	uint32_t pixelConstantSlot = 1;
	// Texture / Sampler を Vertex Stage にも Bind する（D3D11 の EffekseerRendererDX11 互換）。
	bool bindVertexTextures = true;
	// ShaderDesc に Resource 数（Uniform 1 / Pixel Texture 数）を書き、未使用 Slot も白 Texture で埋める
	// （SDL_GPU / WebGPU は Draw 時に宣言した全 Slot の Binding を要求する）。
	bool declareResourceCounts = false;
	// Scene Depth（Soft particle）を Nearest Sampler で読む（WebGPU は R32F / Depth を Filter できない）。
	// D3D11 は従来どおり Effekseer の指定（Linear）。
	bool nearestDepthSampler = false;
};

struct RendererStats {
	uint32_t drawCalls = 0;
	uint32_t pipelineBinds = 0;      // SetPipelineState（直前と同じなら省略）
	uint32_t pipelinesCreated = 0;   // 累計（Cache miss）
	uint32_t constantUploads = 0;
	uint32_t bufferUploads = 0;      // SubmitUploads で発行した UpdateBuffer（連続範囲はまとめる）
	uint32_t uploadBytes = 0;
};

class Renderer : public EffekseerRenderer::Renderer {
public:
	static Effekseer::RefPtr<Renderer> Create(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings);

	// EndRendering の後に、記録した Buffer 更新を発行する（Render Pass の外）。
	virtual void SubmitUploads(RHI::IRHICommandList& commandList) = 0;
	// SubmitUploads の後に、記録した Draw を発行する（描画先を Bind した Render Pass の中）。
	virtual void SubmitDraws(RHI::IRHICommandList& commandList) = 0;
	// Soft particle 用の Scene Depth（SRV）。無効Handleで解除。
	virtual void SetDepthView(RHI::TextureViewHandle view, int32_t width, int32_t height,
		const EffekseerRenderer::DepthReconstructionParameter& parameter) = 0;
	// Distortion 用の背景（描画前の Scene Color のコピー）。無効Handleで解除。
	virtual void SetBackgroundView(RHI::TextureViewHandle view, int32_t width, int32_t height) = 0;

	virtual RendererStats GetStats() const = 0;
	virtual void ResetStats() = 0;
};

using RendererRef = Effekseer::RefPtr<Renderer>;

} // namespace EffekseerRendererRHI
