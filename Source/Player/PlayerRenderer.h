// =======================================================================
//
// PlayerRenderer.h
//
// Portable Player の描画。RHI (IRHIDevice) と低水準 Frame Graph
// (RHI::RenderGraph: 依存解析・Pass Culling・Barrier) だけを使い、
// SDL / D3D / Vulkan / Metal のヘッダを一切含まない。
//
// Pass 構成 (D3D11 版 Frame Graph の Builtin Pass と同じ名前・順序):
//   Shadow → GBuffer → Lighting → [Effekseer.CopyDepth → Effekseer.CopyBackground → Effekseer.Draw] → Output (→ Present)
// [] は SceneOverlay (Effekseer、Source/Player/PlayerEffects.cpp) が描くものを持つ Frame だけ。
// Blackboard 資源名も D3D11 版 FrameResource に合わせる
// (SceneDepth, GBufferA..E, ShadowAtlas, SceneColor, PostOutput)。
// D3D11 版 Render Feature (TAA / Clustered / GPU Culling) はまだ載らない
// (Docs/Design/Portable_And_Web_Plan.md)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Player/PlayerAssetDecoders.h"
#include "Service/Graphics/RHI/RHIHandle.h"
#include "Player/PlayerMath.h"
#include "Player/PlayerScene.h"

namespace RHI { class IRHIDevice; class IRHICommandList; }

namespace player {

using MeshId = uint32_t;     // 0 = invalid
using TextureId = uint32_t;  // 0 = invalid (白 1x1 を使う)

struct DrawItem {
	MeshId mesh = 0;
	TextureId texture = 0;
	Matrix world;
	Float4 uvTransform{ 0, 0, 1, 1 };
	SceneMaterial material;
	bool castsShadow = true;
};

struct FrameView {
	Matrix view;
	Matrix projection;
	Float3 cameraPosition;
	float nearZ = 0.1f, farZ = 1000.0f;
	std::optional<SceneDirectionalLight> light;
	TextureId environment = 0;
	std::vector<DrawItem> draws;
};

struct RendererStats {
	uint64_t frames = 0;
	uint32_t draws = 0;
	uint32_t shadowDraws = 0;
	uint32_t graphPasses = 0;
	uint32_t culledPasses = 0;
};

// Lighting の後の Scene Color に合成する描画 (Effekseer)。D3D11 版の Render Feature (AfterForward) に当たる。
// Renderer が Scene Depth (R32F) と描画前の Scene Color (RGBA16F) のコピーを用意して渡す。
class SceneOverlay {
public:
	virtual ~SceneOverlay() = default;
	// CPU 側で 1 Frame 分を記録する (Render Graph の構築中)。false なら描くものが無く、Pass を足さない。
	virtual bool Record(const FrameView& view, uint32_t width, uint32_t height,
		RHI::TextureViewHandle depthCopy, RHI::TextureViewHandle backgroundCopy) = 0;
	virtual void SubmitUploads(RHI::IRHICommandList& list) = 0;   // Render Pass の外
	virtual void SubmitDraws(RHI::IRHICommandList& list) = 0;     // Scene Color + Scene Depth の Render Pass の中
};

// シェーダは「名前 + 拡張子 (.dxil / .spv / .msl)」でバイト列を返す関数から読む。
using ShaderSource = std::function<std::optional<std::vector<std::byte>>(const std::string& fileName)>;

class PlayerRenderer {
public:
	PlayerRenderer(RHI::IRHIDevice& device, ShaderSource shaders);
	~PlayerRenderer();
	PlayerRenderer(const PlayerRenderer&) = delete;
	PlayerRenderer& operator=(const PlayerRenderer&) = delete;

	// null で外す。Overlay は Renderer より先に破棄しないこと (外してから破棄する)。
	void SetOverlay(SceneOverlay* overlay);

	MeshId CreateMesh(const MeshData& mesh);
	TextureId CreateTexture(const ImageData& image);

	void Resize(uint32_t width, uint32_t height);
	// present = false なら Swapchain へ出さない (--hidden / Offscreen)。
	void Render(const FrameView& view, bool present, bool verticalSync);
	// 直近 Frame の Output (RGBA8, 行間詰め) を読む。
	bool Capture(ImageData& image);
	// 非同期版 (WebGPU は Map を待てない)。BeginCapture 後、PollCapture が true を返したら完了で ok に成否。
	void BeginCapture();
	bool PollCapture(ImageData& image, bool& ok);
	const RendererStats& Stats() const;

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};

} // namespace player
