// =======================================================================
//
// renderEffectSystem.h
//
// Effekseer Runtime（Manager + Renderer Backend）。
//   - Renderer: 既定はエンジンRHI上の EffekseerRendererRHI（Service/Graphics/Effekseer）。
//               起動引数 `--effekseer-renderer dx11` で従来の EffekseerRendererDX11 に切り替わる
//               （RHI版が全機能でParityになるまでのFallback。Custom Material はDX11側のみ）。
//   - 更新: EffectSystem が Job System 上（AnyWorker）で呼ぶ。Managerへのアクセスは Mutex() で直列化。
//           `--effekseer-update main` でMain Thread実行（Web等のSingle Thread構成と同じ経路）。
//   - 可視性: 描画した各ViewのFrustumを記録し、次Frameの更新で画面外のEffectを止める（IsVisible）。
//   - 描画: Render Feature（Render/Features/Effekseer）が View ごとに DrawView を1回呼ぶ。
//
// =======================================================================
#pragma once

#include <Effekseer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer.h>

#include <DirectXMath.h>
#include <cstdint>
#include <mutex>
#include <vector>

#include "Service/Graphics/RHI/RHIHandle.h"

class GraphicsContext;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
namespace RHI { class IRHICommandList; }

enum class EffekseerRendererKind : uint8_t {
	RHI,
	D3D11
};

// 1 View 分の描画入力。描画先（Scene Color + Scene Depth）とViewportは呼び出し側がBind済み。
struct EffekseerViewDraw {
	DirectX::XMMATRIX view = DirectX::XMMatrixIdentity();
	DirectX::XMMATRIX projection = DirectX::XMMatrixIdentity();   // Jitterなし
	DirectX::XMFLOAT3 cameraPosition{};
	uint32_t width = 0;
	uint32_t height = 0;
	// RHI Renderer
	RHI::IRHICommandList* commandList = nullptr;
	RHI::TextureViewHandle depthView;        // Soft particle（Scene Depthのコピー）
	RHI::TextureViewHandle backgroundView;   // Distortion（描画前のScene Colorのコピー）
	// D3D11 Fallback Renderer
	ID3D11ShaderResourceView* depthSrv = nullptr;
	ID3D11ShaderResourceView* backgroundSrv = nullptr;
};

struct EffekseerDrawStats {
	uint32_t drawnHandles = 0;
	uint32_t culledHandles = 0;
	uint32_t drawCalls = 0;
	uint32_t allocations = 0;   // Draw中のHeap確保（Debug CRT計測）
	double cpuMs = 0.0;
};

// EffectSystem が更新後に公開する再生中Effectの一覧（描画とCullingに使う）。
struct EffekseerInstanceInfo {
	Effekseer::Handle handle = -1;
	const void* effectKey = nullptr;   // 同じEffectを連続して描き、Batchを効かせるためのKey
	DirectX::XMFLOAT3 center{};
	float radius = 0.0f;               // <= 0 は Culling しない
};

class RenderEffectSystem {
public:
	RenderEffectSystem(){}
	~RenderEffectSystem(){}

	bool Initialize(GraphicsContext* graphics);
	void Shutdown();

	// RendererはRHI DeviceがGraphicsContextに束ねられた後（初回使用時）に作る。
	bool EnsureRenderer();
	EffekseerRendererKind Kind() const noexcept { return m_kind; }
	static bool UpdateOnWorkerThread();
	// 計測用の切替（起動引数）。`--effekseer-cull off`: 画面外の停止 / View単位の描画除外をしない。
	// `--effekseer-batch off`: 同じEffectをまとめる並べ替えをしない。
	static bool CullingEnabled();
	static bool BatchingEnabled();

	// このThreadで Begin〜End 間に起きたHeap確保の回数（Debug CRTのAlloc Hook。Release / 非MSVCでは0）。
	static void BeginAllocationCount();
	static uint64_t EndAllocationCount();
	static uint64_t LastAllocationBytes();
	static uint64_t CurrentAllocationCount();   // 直前のBegin〜Endで確保したByte数

	// Managerへのアクセス（更新Job / Main Threadの描画 / Componentの再生操作）を直列化する。
	std::recursive_mutex& Mutex() noexcept { return m_mutex; }

	// ---- Culling ----
	// 直近に描いたViewのどれかに入っているか（Viewがまだ無ければtrue）。
	bool IsVisible(const DirectX::XMFLOAT3& center, float radius) const;
	// 更新の終わりに呼ぶ: 再生中一覧を差し替え、記録済みViewを「前Frame」に回す。
	void PublishInstances(std::vector<EffekseerInstanceInfo>& instances);

	// ---- Draw ----
	bool HasInstances() const;
	EffekseerDrawStats DrawView(const EffekseerViewDraw& draw);

	Effekseer::ManagerRef manager; // エフェクトの管理クラス
	EffekseerRenderer::RendererRef renderer;  // エフェクトの描画クラス（RHI / DX11）

private:
	struct Frustum { DirectX::XMFLOAT4 planes[6]; };
	static Frustum MakeFrustum(const DirectX::XMMATRIX& viewProjection);
	static bool Intersects(const Frustum& frustum, const DirectX::XMFLOAT3& center, float radius);

	GraphicsContext* m_graphics = nullptr;
	EffekseerRendererKind m_kind = EffekseerRendererKind::RHI;
	bool m_rendererFailed = false;
	mutable std::recursive_mutex m_mutex;

	std::vector<Frustum> m_recordedViews;   // このFrameに描いたView
	std::vector<Frustum> m_cullingViews;    // 更新が使うView（前Frame）
	std::vector<EffekseerInstanceInfo> m_instances;
	std::vector<uint32_t> m_drawOrder;      // 再利用（Frame毎の確保を避ける）
	Effekseer::Backend::TextureRef m_dx11Depth;
	Effekseer::Backend::TextureRef m_dx11Background;
};
