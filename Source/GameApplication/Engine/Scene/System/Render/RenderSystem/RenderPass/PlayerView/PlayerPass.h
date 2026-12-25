// =======================================================================
// 
// PlayerPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include <memory>
#include "Backends/myVector2.h"

class IRenderable;
struct RenderTarget;
class PostEffectShader;

struct PixelShaderData;
struct VertexShaderData;

class ShadowMapPass;
class GBufferPass;
class LightingPass;
class ForwardPass;
class PostEffectPass;
class OverlayUIPass;
class RenderFrameGraphRuntime;

// プレイヤービュー用の統合レンダリングパス
class PlayerPass : public IRenderPass {
public:
	PlayerPass();
	~PlayerPass() override;

	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	// ISSUE-064: Bake 用 Capture。Legacy 経路で GBuffer → Shadow → Lighting → Forward だけを描き、
	// HDR (Post Effect 前) の Lighting RT を返す。Camera Entity を持たない Context でよい。
	RenderTarget* RenderCapture(RenderPassContext& viewContext);

	std::unique_ptr<RenderTarget> playerRenderTarget;

	ID3D11ShaderResourceView* result = nullptr;

	std::unique_ptr<ShadowMapPass> shadowMapPass;
	std::unique_ptr<GBufferPass> gBufferPass;
	std::unique_ptr<LightingPass> lightingPass;
	std::unique_ptr<ForwardPass> forwardPass;
	std::unique_ptr<PostEffectPass> postEffectPass;
	std::unique_ptr<OverlayUIPass> overlayUIPass;

private:
	void ExecuteLegacy(RenderPassContext& viewContext);
	void ExecuteFrameGraph(RenderPassContext& viewContext, RenderFrameGraphRuntime& runtime);
	void CompositeRuntimeUi();
	void Upscale(ID3D11ShaderResourceView* source, ID3D11RenderTargetView* target);

	Vector2 m_outputSize{ 1.0f, 1.0f };   // 画面の大きさ。3D を描く大きさは画質の設定で小さくなる
	bool m_upscale = false;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClamp;
	std::unique_ptr<PostEffectShader> m_runtimeUiCopyShader;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_runtimeUiBlendState;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_runtimeUiDepthState;
};
