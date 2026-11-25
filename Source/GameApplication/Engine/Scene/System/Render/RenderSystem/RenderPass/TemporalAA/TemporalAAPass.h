// =======================================================================
//
// TemporalAAPass.h
//
// Motion Vector と Temporal Anti-Aliasing (Player View専用)。
//
//   PrepareView  : 投影へ Halton(2,3) ジッターを加え、ジッターなし行列を保存する。
//                  GBuffer より前に1回呼ぶ。
//   ResolveView  : Forward の後、PostEffect の前に1回呼ぶ。
//                  1. Velocity   : GBuffer深度からカメラ速度を全画面で書き、
//                                  World行列が変わった Object を上書きする。
//                  2. Resolve    : 履歴を再投影・YCoCg分散Clipして合成し履歴へ書く。
//                  3. Sharpen    : アンシャープを掛けてシーン色 (Lighting RT) へ書き戻す。
//                  最後に viewContext の投影をジッターなしへ戻す (PostEffect / UI用)。
//
// Velocity Target は GBufferPass が所有する (GBufferPass::pVelocityTarget)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <memory>

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "../IRenderPass.h"
#include "TemporalJitter.h"

struct CbTemporal;
class GBufferPass;
class PostEffectShader;
struct RenderTarget;
struct VertexShaderData;
struct PixelShaderData;

class TemporalAAPass : public IRenderPass {
public:
	TemporalAAPass();
	~TemporalAAPass() override;

	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	// 単独では何もしない。PrepareView / ResolveView を使う。
	void Execute(const RenderPassContext& ctx) override;

	// GBuffer前。TAA有効時は viewContext.projectionMatrix をジッター付きへ置き換える。
	void PrepareView(RenderPassContext& viewContext);

	// Forward後 / PostEffect前。sceneColor を TAA 済みの色で上書きし、
	// viewContext.projectionMatrix をジッターなしへ戻す。
	void ResolveView(
		RenderPassContext& viewContext,
		GBufferPass& gBufferPass,
		RenderTarget& sceneColor
	);

	bool IsActiveThisFrame() const noexcept { return m_activeThisFrame; }
	// 起動引数 --taa-verify-motion。自動検証中はEdit modeでもPlayer Viewを毎Frame描く。
	static bool IsVerifyMotionRequested();
	std::uint64_t HistoryResetCount() const noexcept { return m_historyResetCount; }
	const temporal::JitterOffset& CurrentJitter() const noexcept { return m_currentJitter; }

private:
	struct ResolvedSettings {
		bool enabled = false;
		float feedback = 0.92f;
		float sharpness = 0.25f;
	};

	ResolvedSettings ResolveSettings() const;
	bool EnsureHistory(UINT width, UINT height);
	std::uint64_t ComputeSceneSignature() const;
	bool DetectCameraCut(const RenderPassContext& viewContext) const;
	void UploadConstants();
	void RenderVelocity(const RenderPassContext& viewContext, GBufferPass& gBufferPass);
	void ApplyVerifyMotion(RenderPassContext& viewContext);

	// GPU resources
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClampSampler;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_velocityDepthState;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_noDepthState;
	std::unique_ptr<PostEffectShader> m_velocityCameraShader;
	std::unique_ptr<PostEffectShader> m_resolveShader;
	std::unique_ptr<PostEffectShader> m_sharpenShader;
	std::shared_ptr<VertexShaderData> m_velocityObjectVS;
	std::shared_ptr<PixelShaderData> m_velocityObjectPS;
	std::unique_ptr<RenderTarget> m_history[2];
	int m_historyWriteIndex = 0;
	bool m_historyValid = false;
	UINT m_historyWidth = 0;
	UINT m_historyHeight = 0;

	// Per-frame state
	bool m_activeThisFrame = false;
	ResolvedSettings m_frameSettings;
	std::uint64_t m_frameIndex = 0;
	temporal::JitterOffset m_currentJitter;
	DirectX::XMMATRIX m_unjitteredProjection = DirectX::XMMatrixIdentity();
	DirectX::XMMATRIX m_jitteredProjection = DirectX::XMMatrixIdentity();
	DirectX::XMMATRIX m_currentViewProjection = DirectX::XMMatrixIdentity();
	DirectX::XMMATRIX m_previousViewProjection = DirectX::XMMatrixIdentity();
	bool m_hasPreviousViewProjection = false;
	DirectX::XMFLOAT3 m_previousCameraPosition{0.0f, 0.0f, 0.0f};
	DirectX::XMFLOAT3 m_previousCameraForward{0.0f, 0.0f, 1.0f};
	std::uint64_t m_previousCameraEntity = 0;
	std::uint64_t m_previousSceneSignature = 0;
	std::uint64_t m_historyResetCount = 0;

	std::unique_ptr<CbTemporal> m_constants;

	// 起動引数の上書き (自動検証用)。--taa on|off, --taa-verify-motion
	int m_launchOverride = -1; // -1: 設定通り, 0: 無効, 1: 有効
	bool m_verifyMotion = false;
	std::uint64_t m_verifyMotionFrame = 0;
};
