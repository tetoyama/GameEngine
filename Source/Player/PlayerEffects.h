// =======================================================================
//
// PlayerEffects.h
//
// Portable Player の Effekseer。D3D11 Editor と同じ RenderEffectSystem / EffekseerRendererRHI を
// SDL_GPU (D3D12 / Vulkan / Metal) と WebGPU で使う。
//   - 読み込み: .efkefc と参照する Texture / Model / Curve を Asset 層 (Directory / .gepak) から読む。
//   - Shader : shaders/Effekseer_<name>.<dxil|spv|msl|wgsl> (Pack では Engine/Shader/Portable/)。
//   - 更新   : Main Thread で 1 Frame に 1 回 (D3D11 版 EffectSystem::Simulate + EffectComponent::Tick と同じ順序)。
//              Web は Single Thread なので、Editor の `--effekseer-update main` と同じ経路。
//   - 描画   : PlayerRenderer の SceneOverlay (Lighting の後、Output の前)。
//   - 未対応 : Custom Material (.efkmat) を使う Effect は警告を出して再生しない (ISSUE-040)。
//
// =======================================================================
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Player/PlayerRenderer.h"
#include "Player/PlayerScene.h"

namespace assets { class AssetFileSystem; }

namespace player {

class PlayerEffects final : public SceneOverlay {
public:
	using LogFunction = std::function<void(const char* level, const std::string& message)>;

	PlayerEffects(RHI::IRHIDevice& device, const assets::AssetFileSystem& files, ShaderSource shaders, LogFunction log);
	~PlayerEffects() override;
	PlayerEffects(const PlayerEffects&) = delete;
	PlayerEffects& operator=(const PlayerEffects&) = delete;

	// Scene の EffectComponent を読み込み、PlayOnStart のものを再生する。再生できる Effect の数を返す。
	size_t Load(const std::vector<SceneEffect>& effects);
	// 1 Frame 進める (秒)。
	void Update(float deltaSeconds);

	// SceneOverlay
	bool Record(const FrameView& view, uint32_t width, uint32_t height,
		RHI::TextureViewHandle depthCopy, RHI::TextureViewHandle backgroundCopy) override;
	void SubmitUploads(RHI::IRHICommandList& list) override;
	void SubmitDraws(RHI::IRHICommandList& list) override;

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};

} // namespace player
