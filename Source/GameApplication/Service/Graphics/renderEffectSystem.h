// =======================================================================
//
// renderEffectSystem.h
//
// Effekseer Runtime（Manager + Renderer Backend）。OS / D3D11 に依存しない（Editor と Portable Player で共有）。
//   - Renderer: 既定はエンジンRHI上の EffekseerRendererRHI（Service/Graphics/Effekseer）。
//               D3D11 Editor では起動引数 `--effekseer-renderer dx11` で従来の EffekseerRendererDX11 に切り替わる
//               （EffekseerFallbackRenderer。Windows 専用の EffekseerEditorBackend.cpp が実装する）。
//   - 更新: EffectSystem が Job System 上（AnyWorker）で呼ぶ。Managerへのアクセスは Mutex() で直列化。
//           `--effekseer-update main` でMain Thread実行（Web等のSingle Thread構成と同じ経路）。
//   - 可視性: 描画した各ViewのFrustumを記録し、次Frameの更新で画面外のEffectを止める（IsVisible）。
//   - 描画: View ごとに RecordView → SubmitUploads（Render Pass の外）→ SubmitDraws（描画先を Bind した中）。
//           DX11 Fallback は RecordView の中で即時に描く。
//   - 行列は行ベクトル規約（v * M）・左手系（D3D と同じ）。m[row][column]。
//
// =======================================================================
#pragma once

#include <Effekseer.h>
#include <EffekseerRendererCommon/EffekseerRenderer.Renderer.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Service/Graphics/Effekseer/EffekseerRHIRenderer.h"

namespace RHI { class IRHIDevice; class IRHICommandList; }

enum class EffekseerRendererKind : uint8_t {
	RHI,
	D3D11
};

struct EffekseerFloat3 {
	float x = 0.0f, y = 0.0f, z = 0.0f;
};

struct EffekseerMatrix {
	float m[4][4]{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

// 1 View 分の描画入力。
struct EffekseerViewDraw {
	EffekseerMatrix view;
	EffekseerMatrix projection;   // Jitterなし
	EffekseerFloat3 cameraPosition;
	uint32_t width = 0;
	uint32_t height = 0;
	bool linearColor = false;     // 描画先がリニア HDR。Effect の色 (表示色で作られている) を変換して描く
	// RHI Renderer
	RHI::TextureViewHandle depthView;        // Soft particle（Scene Depthのコピー）
	RHI::TextureViewHandle backgroundView;   // Distortion（描画前のScene Colorのコピー）
	// DX11 Fallback Renderer（ID3D11ShaderResourceView*。描画先は呼び出し側が Bind 済み）
	void* nativeDepth = nullptr;
	void* nativeBackground = nullptr;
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
	EffekseerFloat3 center{};
	float radius = 0.0f;               // <= 0 は Culling しない
};

// 起動引数の切替（Editor は Command Line、Player は argv から設定する）。
struct EffekseerLaunchOptions {
	bool updateOnWorkerThread = true;   // --effekseer-update main で false
	bool culling = true;                // --effekseer-cull off
	bool batching = true;               // --effekseer-batch off
	bool dx11Renderer = false;          // --effekseer-renderer dx11（Editor のみ）
};

// D3D11 Editor の EffekseerRendererDX11（Windows 専用。EffekseerEditorBackend.cpp）。
class EffekseerFallbackRenderer {
public:
	virtual ~EffekseerFallbackRenderer() = default;
	virtual EffekseerRenderer::RendererRef Create(int32_t squareMaxCount) = 0;
	virtual void BeginView(EffekseerRenderer::Renderer& renderer, const EffekseerViewDraw& draw,
		const EffekseerRenderer::DepthReconstructionParameter& depth) = 0;
	virtual void EndView(EffekseerRenderer::Renderer& renderer, const EffekseerRenderer::DepthReconstructionParameter& depth) = 0;
	virtual void Release() {}
};

struct EffekseerSystemDesc {
	// RHI Device（初回描画時に問い合わせる。Graphics の初期化順に依存しないため）。
	std::function<RHI::IRHIDevice*()> device;
	// 組み込み Shader 18 本（Backend に合う形式）。false なら RHI Renderer は作れない。
	std::function<bool(RHI::IRHIDevice& device, EffekseerRendererRHI::BuiltinShaderSet& shaders)> loadShaders;
	// Effect / Texture / Model の読み込み元。null なら Effekseer 既定（OS の File）。
	Effekseer::FileInterfaceRef fileInterface;
	std::function<void(const std::string& message)> log;
	std::unique_ptr<EffekseerFallbackRenderer> fallback;   // null = Fallback なし
};

class RenderEffectSystem {
public:
	RenderEffectSystem(){}
	~RenderEffectSystem(){}

	bool Initialize(EffekseerSystemDesc desc);
	void Shutdown();

	// RendererはRHI Deviceが使えるようになった後（初回使用時）に作る。
	bool EnsureRenderer();
	EffekseerRendererKind Kind() const noexcept { return m_kind; }

	static void SetLaunchOptions(const EffekseerLaunchOptions& options);
	static const EffekseerLaunchOptions& LaunchOptions();
	static bool UpdateOnWorkerThread(){ return LaunchOptions().updateOnWorkerThread; }
	// 計測用の切替。CullingEnabled = false: 画面外の停止 / View単位の描画除外をしない。
	// BatchingEnabled = false: 同じEffectをまとめる並べ替えをしない。
	static bool CullingEnabled(){ return LaunchOptions().culling; }
	static bool BatchingEnabled(){ return LaunchOptions().batching; }

	// このThreadで Begin〜End 間に起きたHeap確保の回数（Debug CRTのAlloc Hook。Release / 非MSVCでは0）。
	static void BeginAllocationCount();
	static uint64_t EndAllocationCount();
	static uint64_t LastAllocationBytes();
	static uint64_t CurrentAllocationCount();   // 直前のBegin〜Endで確保したByte数

	// Managerへのアクセス（更新Job / Main Threadの描画 / Componentの再生操作）を直列化する。
	std::recursive_mutex& Mutex() noexcept { return m_mutex; }

	// ---- Random Seed ----
	// Effekseer は Play 毎に Manager の RandFunc から Instance の Seed を取る。既定の RandFunc は CRT の rand() で、
	// MSVC では Thread 毎の状態（Loop の再 Play は更新 Job の Worker Thread で起きる）かつ他のコードとも共有されるため、
	// 同じ操作でも Seed が実行毎に変わっていた。Manager 専用の決定的な列に置き換え、Play 開始時に巻き戻す。
	// 同じ順で Play すれば同じ Seed になる（--play lockstep の Capture が実行毎に一致する）。
	static constexpr uint32_t kDefaultRandomSeed = 0x5EEDu;
	void ResetRandomSeed(uint32_t seed = kDefaultRandomSeed) noexcept;

	// ---- Culling ----
	// 直近に描いたViewのどれかに入っているか（Viewがまだ無ければtrue）。
	bool IsVisible(const EffekseerFloat3& center, float radius) const;
	// 更新の終わりに呼ぶ: 再生中一覧を差し替え、記録済みViewを「前Frame」に回す。
	void PublishInstances(std::vector<EffekseerInstanceInfo>& instances);

	// ---- Draw ----
	bool HasInstances() const;
	// RHI: 1 View 分を記録する（GPU へは発行しない）。DX11 Fallback: 即時に描く。
	EffekseerDrawStats RecordView(const EffekseerViewDraw& draw);
	// RecordView で記録した Buffer 更新（Render Pass の外）と Draw（描画先を Bind した中）を発行する。
	void SubmitUploads(RHI::IRHICommandList& commandList);
	void SubmitDraws(RHI::IRHICommandList& commandList);
	// 直近の RecordView に発行するものがあるか。
	bool HasRecordedDraws() const noexcept { return m_recordedDraws; }

	Effekseer::ManagerRef manager; // エフェクトの管理クラス
	EffekseerRenderer::RendererRef renderer;  // エフェクトの描画クラス（RHI / DX11）

private:
	struct Frustum { float planes[6][4]; };
	static Frustum MakeFrustum(const EffekseerMatrix& viewProjection);
	static bool Intersects(const Frustum& frustum, const EffekseerFloat3& center, float radius);
	void Log(const std::string& message) const;

	EffekseerSystemDesc m_desc;
	EffekseerRendererKind m_kind = EffekseerRendererKind::RHI;
	bool m_rendererFailed = false;
	bool m_recordedDraws = false;
	mutable std::recursive_mutex m_mutex;
	std::atomic<uint32_t> m_randomBase{kDefaultRandomSeed};
	std::atomic<uint32_t> m_randomCounter{0};

	std::vector<Frustum> m_recordedViews;   // このFrameに描いたView
	std::vector<Frustum> m_cullingViews;    // 更新が使うView（前Frame）
	std::vector<EffekseerInstanceInfo> m_instances;
	std::vector<uint32_t> m_drawOrder;      // 再利用（Frame毎の確保を避ける）
	struct DrawGroup { uint32_t first; uint32_t begin; uint32_t end; };   // 同じ Effect のまとまり（m_drawOrder 上の範囲）
	std::vector<DrawGroup> m_drawGroups;      // 再利用
	std::vector<uint32_t> m_drawOrderScratch; // 再利用
};
