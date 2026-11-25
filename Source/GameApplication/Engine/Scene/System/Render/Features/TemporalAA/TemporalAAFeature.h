// =======================================================================
//
// TemporalAAFeature.h
//
// Motion Vector + Temporal Anti-Aliasing（Render Feature契約: Rendering_Roadmap.md §4）。
// Player View専用。Editor View / Gizmo / UIはジッターしない。
//
//   BeginView    : 投影へ Halton(2,3) ジッター（view.unjitteredProjectionは保持済み）
//   AfterForward : TemporalAA.CameraVelocity  深度からカメラ速度を全画面で FrameResource::Velocity へ
//                  TemporalAA.ObjectVelocity  World行列が前Frameから変わったObjectを上書き
//                  TemporalAA.Resolve         履歴の再投影 + YCoCg分散Clip → 履歴(Persistent, ping-pong)
//                  TemporalAA.Sharpen         アンシャープ → 新しいSceneColor(Transient)
//                  以降のPostEffect / Overlayはジッターなしの投影で動く。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "TemporalJitter.h"

class PostEffectShader;
struct CbTemporal;
struct VertexShaderData;
struct PixelShaderData;
struct RenderPassContext;

class TemporalAAFeature final : public IRenderFeature {
public:
	TemporalAAFeature();
	~TemporalAAFeature() override;

	const char* Name() const override { return "TemporalAA"; }
	RenderStageMask Stages() const override {
		return RenderStageBit(RenderStage::BeginView) | RenderStageBit(RenderStage::AfterForward);
	}
	bool IsEnabled(const RenderFrameView& view) const override;

	void Initialize(const RenderFeatureInitContext& context) override;
	void Finalize() override;
	void OnBeginView(RenderFrameView& view) override;
	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override;

	// 起動引数 --taa-verify-motion（Frame番号で決まるカメラ運動。自動検証用）。
	static bool IsVerifyMotionRequested();

private:
	struct Settings {
		bool enabled = false;
		float feedback = 0.92f;
		float sharpness = 0.25f;
	};

	// View名ごとの時間方向の状態。
	struct ViewState {
		bool jittered = false;
		Settings settings;
		uint64_t jitterIndex = 0;
		temporal::JitterOffset jitter;
		DirectX::XMFLOAT4X4 unjitteredProjection{};
		DirectX::XMFLOAT4X4 jitteredProjection{};
		DirectX::XMFLOAT4X4 previousViewProjection{};
		bool hasPrevious = false;
		int historyWriteIndex = 0;
		uint32_t historyWidth = 0;
		uint32_t historyHeight = 0;
		uint64_t previousCameraEntity = 0;
		uint64_t previousSceneSignature = 0;
		DirectX::XMFLOAT3 previousCameraPosition{0.0f, 0.0f, 0.0f};
		DirectX::XMFLOAT3 previousCameraForward{0.0f, 0.0f, 1.0f};
		uint64_t historyResetCount = 0;
		uint64_t verifyMotionFrame = 0;
	};

	Settings ResolveSettings() const;
	uint64_t ComputeSceneSignature() const;
	void ApplyVerifyMotion(RenderPassContext& context, ViewState& state);
	void UploadConstants(ID3D11DeviceContext* context, const CbTemporal& constants);
	void DrawObjectVelocity(
		const RenderPassContext& context,
		ID3D11DeviceContext* deviceContext,
		const DirectX::XMMATRIX& jitteredProjection,
		CbTemporal constants
	);
	bool ResourcesReady() const noexcept;

	RenderSystem* m_renderSystem = nullptr;
	SceneManagerContext* m_context = nullptr;

	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClampSampler;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_velocityDepthState;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_noDepthState;
	std::unique_ptr<PostEffectShader> m_velocityCameraShader;
	std::unique_ptr<PostEffectShader> m_resolveShader;
	std::unique_ptr<PostEffectShader> m_sharpenShader;
	std::shared_ptr<VertexShaderData> m_velocityObjectVS;
	std::shared_ptr<PixelShaderData> m_velocityObjectPS;

	std::unordered_map<std::string, ViewState> m_views;

	int m_launchOverride = -1; // -1: 設定通り, 0: 無効, 1: 有効（--taa on|off）
	bool m_verifyMotion = false;
};
