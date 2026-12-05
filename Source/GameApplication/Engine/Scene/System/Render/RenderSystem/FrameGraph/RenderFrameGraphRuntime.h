// =======================================================================
// RenderFrameGraphRuntime.h
//
// RenderSystemが1つ所有するFrame Graph実行基盤:
//   - Transient Pool（寿命Aliasing、View間共有）
//   - View単位Persistent資源
//   - 登録済みRender Feature群
//   - Debug Snapshot（ImGui「Render Graph」）
//   - 起動引数: --legacy-frame / --render-graph-report <path> / --render-graph-capture <dir>
// =======================================================================
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <d3d11.h>

#include "Service/Graphics/RHI/RHITransientResourceAllocator.h"
#include "Service/Graphics/RHI/D3D11/D3D11FrameGraphResources.h"
#include "RenderFrameGraph.h"
#include "RenderFeature.h"

class GraphicsContext;
class GpuPassTimingProfiler;
class RenderSystem;
struct SceneManagerContext;

class RenderFrameGraphRuntime {
public:
	RenderFrameGraphRuntime();
	~RenderFrameGraphRuntime();
	RenderFrameGraphRuntime(const RenderFrameGraphRuntime&) = delete;
	RenderFrameGraphRuntime& operator=(const RenderFrameGraphRuntime&) = delete;

	using TransientPool = RHI::TransientResourceAllocator<
		RHI::FrameResourceDesc,
		RHI::D3D11FramePhysicalResource
	>;

	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context);
	void Finalize();

	// RenderSystem::Draw終端で1回呼ぶ。Pool Eviction、Report集計、Capture終了判定。
	void EndFrame(GpuPassTimingProfiler* profiler);

	bool UseFrameGraph() const noexcept { return m_useFrameGraph; }
	void SetUseFrameGraph(bool enabled) noexcept { m_useFrameGraph = enabled; }

	ID3D11Device* Device() const noexcept;
	TransientPool& Pool() noexcept { return m_pool; }

	RHI::D3D11FramePhysicalResource* AcquirePersistent(
		const std::string& viewName,
		const std::string& name,
		const RHI::FrameResourceDesc& desc,
		bool* createdThisFrame
	);

	void PublishDebug(RenderFrameGraphDebugSnapshot snapshot);
	// Debug UI用に、Graph内資源のSRVを名前付きで残す（Frame終了後に表示する用途のみ）。
	void SetDebugTexture(const std::string& key, ID3D11ShaderResourceView* srv){ m_debugTextures[key] = srv; }
	ID3D11ShaderResourceView* DebugTexture(const std::string& key) const {
		auto it = m_debugTextures.find(key);
		return it == m_debugTextures.end() ? nullptr : it->second;
	}
	void DrawDebugUI(const GpuPassTimingProfiler* profiler);

	// View結果のCapture（--render-graph-capture）。対象Frameなら保存する。
	void CaptureViewResult(const std::string& viewName, ID3D11ShaderResourceView* result);

	// RenderFramePassContext::BeginRHI / EndRHI / RHIShaderView の実体（D3D11 RHI Device と Context の橋渡し）。
	RHI::IRHICommandList* BeginRHI(ID3D11DeviceContext* context);
	void EndRHI();
	RHI::TextureViewHandle ImportRHIView(ID3D11ShaderResourceView* srv);

	std::vector<std::unique_ptr<IRenderFeature>>& Features() noexcept { return m_features; }
	const std::vector<std::string>& DisabledFeatures() const noexcept { return m_disabledFeatures; }
	uint64_t FrameIndex() const noexcept { return m_frameIndex; }

	// --player-view-realtime [WxH]: 検証用。Play Viewを毎Frame固定サイズで描画する
	// （非表示起動でDock裏のTabでも描く。ImGuiのTab選択のみでOSフォーカスは奪わない）。
	bool PlayerViewRealtime() const noexcept { return m_playerViewRealtime; }
	uint32_t PlayerViewRealtimeWidth() const noexcept { return m_playerViewWidth; }
	uint32_t PlayerViewRealtimeHeight() const noexcept { return m_playerViewHeight; }

private:
	void WriteReport(const GpuPassTimingProfiler* profiler) const;
	void ReleaseRHIImports(bool all);

	struct RHIBridge;
	std::unique_ptr<RHIBridge> m_rhi;

	RenderSystem* m_renderSystem = nullptr;
	SceneManagerContext* m_context = nullptr;
	TransientPool m_pool;
	std::map<std::string, std::unique_ptr<RHI::D3D11FramePhysicalResource>> m_persistent;
	std::map<std::string, uint64_t> m_persistentLastUsed;
	std::vector<std::unique_ptr<IRenderFeature>> m_features;
	std::vector<std::string> m_disabledFeatures;
	std::map<std::string, RenderFrameGraphDebugSnapshot> m_debug;
	std::map<std::string, ID3D11ShaderResourceView*> m_debugTextures;
	uint64_t m_frameIndex = 0;
	bool m_useFrameGraph = true;
	bool m_playerViewRealtime = false;
	uint32_t m_playerViewWidth = 1280;
	uint32_t m_playerViewHeight = 720;

	std::string m_reportPath;
	std::string m_captureDirectory;
	uint64_t m_captureFrame = 120;
	bool m_captureDone = false;
	std::vector<std::string> m_capturedViews;
	bool m_reportWritten = false;
};
