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
// 呼び出し側の責務: 描画先 Render Target / Depth と Viewport を Bind してから BeginRendering する。
// 未対応: Custom Material（.efkmat。Runtime Shader生成が必要）、GPU Particle、Wireframe描画。
// =======================================================================
#pragma once

#include <Effekseer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer.h>

#include <array>
#include <cstddef>
#include <cstdint>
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
};

struct RendererStats {
	uint32_t drawCalls = 0;
	uint32_t pipelineBinds = 0;      // SetPipelineState（直前と同じなら省略）
	uint32_t pipelinesCreated = 0;   // 累計（Cache miss）
	uint32_t constantUploads = 0;
};

class Renderer : public EffekseerRenderer::Renderer {
public:
	static Effekseer::RefPtr<Renderer> Create(RHI::IRHIDevice* device, const BuiltinShaderSet& shaders, const RendererSettings& settings);

	// 描画に使う Command List（BeginRendering 前に設定、EndRendering 後に null に戻してよい）。
	virtual void SetRHICommandList(RHI::IRHICommandList* commandList) = 0;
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
