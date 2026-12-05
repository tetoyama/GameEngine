// =======================================================================
// RenderFrameGraph.h
//
// View単位・Frame単位で構築するFrame Graph。
//   - Passは読み書きを宣言する（ReadTexture / WriteRenderTarget / WriteDepth …）
//   - 依存解析・Pass Culling・資源寿命は既存の低水準 RHI::RenderGraph でCompileする
//   - Transient資源は RenderFrameGraphRuntime のPoolから寿命Aliasing付きで割り当てる
//   - D3D11のBinding Hazard（SRV ↔ RTV/DSV/UAV）は宣言から導出して実行前に解除する
//   - 全PassをGPU Timing（Pass名）とPIX Markerで自動計測する
// 契約: Docs/Design/Rendering_Roadmap.md §4
// =======================================================================
#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <d3d11.h>

#include "Service/Graphics/GpuFrameTiming.h"
#include "Service/Graphics/RHI/RHIFrameGraphTypes.h"
#include "Service/Graphics/RHI/RHIHandle.h"
#include "Service/Graphics/RHI/D3D11/D3D11FrameGraphResources.h"

class GraphicsContext;
class GpuPassTimingProfiler;
class RenderFrameGraphRuntime;
struct RenderTarget;
namespace RHI { class IRHICommandList; class IRHIDevice; }

struct FrameResourceHandle {
	static constexpr uint32_t Invalid = (std::numeric_limits<uint32_t>::max)();
	uint32_t index = Invalid;
	constexpr explicit operator bool() const noexcept { return index != Invalid; }
	friend constexpr bool operator==(const FrameResourceHandle&, const FrameResourceHandle&) noexcept = default;
};

// D3D11で意味の異なるBinding種別。Hazard導出の単位。
enum class FrameAccess : uint8_t {
	ShaderRead,      // SRV（全Shader Stage）
	RenderTarget,    // RTV
	DepthWrite,      // DSV（書込）
	DepthRead,       // DSV（Depth / Stencil Testのみ。D3D11ではOM Binding）
	UnorderedAccess, // UAV
	CopySource,
	CopyDest
};

const char* FrameAccessName(FrameAccess access) noexcept;

enum class FrameResourceOrigin : uint8_t { Transient, Imported, Persistent };

enum class FrameHazardOp : uint8_t { UnbindShaderResource, UnbindOutput, UnbindUnorderedAccess };

class RenderFramePassBuilder {
public:
	void ReadTexture(FrameResourceHandle h) { Add(h, FrameAccess::ShaderRead); }
	void ReadBuffer(FrameResourceHandle h) { Add(h, FrameAccess::ShaderRead); }
	void WriteRenderTarget(FrameResourceHandle h) { Add(h, FrameAccess::RenderTarget); }
	void WriteDepth(FrameResourceHandle h) { Add(h, FrameAccess::DepthWrite); }
	void ReadDepth(FrameResourceHandle h) { Add(h, FrameAccess::DepthRead); }
	void ReadWriteUAV(FrameResourceHandle h) { Add(h, FrameAccess::UnorderedAccess); }
	void CopySource(FrameResourceHandle h) { Add(h, FrameAccess::CopySource); }
	void CopyDest(FrameResourceHandle h) { Add(h, FrameAccess::CopyDest); }

	// 出力が誰にも使われないとき、このPassを除去してよい（Feature向け）。
	void AllowCulling() noexcept { m_cullable = true; }
	// 既存の固定GPU Timing区間（Player GBuffer等）にも集計する。
	void SetTimingGroup(GpuPassTimingScope scope) noexcept { m_timingGroup = scope; }

	struct Access {
		FrameResourceHandle resource;
		FrameAccess access = FrameAccess::ShaderRead;
	};

private:
	friend class RenderFrameGraph;
	void Add(FrameResourceHandle h, FrameAccess access){
		if(!h) return;
		for(const Access& existing : m_accesses){
			if(existing.resource == h && existing.access == access) return;
		}
		m_accesses.push_back({h, access});
	}
	std::vector<Access> m_accesses;
	bool m_cullable = false;
	std::optional<GpuPassTimingScope> m_timingGroup;
};

class RenderFrameGraph;

class RenderFramePassContext {
public:
	ID3D11DeviceContext* Context() const noexcept { return m_context; }
	GraphicsContext* Graphics() const noexcept { return m_graphics; }

	ID3D11ShaderResourceView* SRV(FrameResourceHandle h) const;
	ID3D11RenderTargetView* RTV(FrameResourceHandle h) const;
	ID3D11DepthStencilView* DSV(FrameResourceHandle h) const;
	ID3D11UnorderedAccessView* UAV(FrameResourceHandle h) const;
	ID3D11Resource* Resource(FrameResourceHandle h) const;
	RHI::D3D11FrameViews Views(FrameResourceHandle h) const;

	// 既存Pass互換: 物理資源をRenderTarget構造体として見せる（Transientは毎Frame差し替わる）。
	RenderTarget* LegacyTarget(FrameResourceHandle h) const;

	// RTV（+DSV）をBindし、Viewportを資源サイズに合わせる。
	void SetRenderTarget(FrameResourceHandle color, FrameResourceHandle depth = {}) const;

	// 実行時に決まるImport資源（例: PostEffect Chainの最終出力）のViewを更新する。
	void UpdateImportedViews(FrameResourceHandle h, const RHI::D3D11FrameViews& views) const;

	// ---- RHI で描く Feature 用（Effekseer 等）----
	// BeginRHI: D3D11 Context の状態（Blend / Depth / Rasterizer / IA / Shader / Constant / SRV / Sampler）を
	// 退避し、RHI Command List を開く。描画先は SetRenderTarget で Bind しておく（D3D11 RHI は Render Pass を持たない）。
	// EndRHI: Submit して状態を戻す（後続の Legacy Pass が暗黙の既定状態に依存しないため）。
	// RHI Device が D3D11 でなければ null。
	RHI::IRHICommandList* BeginRHI() const;
	void EndRHI() const;
	// Graph 資源の SRV を RHI の Texture View として見せる（Runtime が Cache し、数 Frame 未使用で解放）。
	RHI::TextureViewHandle RHIShaderView(FrameResourceHandle h) const;

private:
	friend class RenderFrameGraph;
	RenderFrameGraph* m_graph = nullptr;
	ID3D11DeviceContext* m_context = nullptr;
	GraphicsContext* m_graphics = nullptr;
};

struct RenderFrameGraphPassDebug {
	std::string name;
	bool culled = false;
	uint32_t executionIndex = FrameResourceHandle::Invalid;
	std::string accesses;
	std::string hazards;
	std::string dependencies;
	uint32_t hazardUnbinds = 0;   // 実行時に実際に外したBinding数
};

struct RenderFrameGraphResourceDebug {
	std::string name;
	FrameResourceOrigin origin = FrameResourceOrigin::Transient;
	std::string desc;
	uint64_t bytes = 0;
	uint32_t firstExecution = FrameResourceHandle::Invalid;
	uint32_t lastExecution = FrameResourceHandle::Invalid;
	uint32_t physicalSlot = FrameResourceHandle::Invalid;
	bool aliased = false;
};

struct RenderFrameGraphDebugSnapshot {
	std::string viewName;
	uint64_t frame = 0;
	std::vector<RenderFrameGraphPassDebug> passes;
	std::vector<RenderFrameGraphResourceDebug> resources;
	std::string error;
	uint64_t transientBytesRequested = 0;   // 論理Transientの合計
	uint64_t transientBytesPhysical = 0;    // 割当後の物理合計
};

class RenderFrameGraph {
public:
	using SetupCallback = std::function<void(RenderFramePassBuilder&)>;
	using ExecuteCallback = std::function<void(RenderFramePassContext&)>;

	RenderFrameGraph(RenderFrameGraphRuntime& runtime, std::string viewName);

	const std::string& ViewName() const noexcept { return m_viewName; }

	FrameResourceHandle CreateTexture(std::string name, const RHI::FrameResourceDesc& desc);
	FrameResourceHandle CreateBuffer(std::string name, const RHI::FrameResourceDesc& desc){
		return CreateTexture(std::move(name), desc);
	}
	FrameResourceHandle Import(std::string name, const RHI::D3D11FrameViews& views);
	FrameResourceHandle ImportRenderTarget(std::string name, RenderTarget* target);
	// View単位でFrameを跨いで保持する資源（TAA History、HZB等）。Descが変わると再生成。
	// createdThisFrame: 初回 / 再生成Frameでtrue（内容未定義なのでFeatureがClearする）。
	FrameResourceHandle Persistent(std::string name, const RHI::FrameResourceDesc& desc, bool* createdThisFrame = nullptr);

	uint32_t AddPass(std::string name, const SetupCallback& setup, ExecuteCallback execute);
	uint32_t AddCopyPass(std::string name, FrameResourceHandle source, FrameResourceHandle dest);

	bool Compile();
	bool Execute(GraphicsContext* graphics, GpuPassTimingProfiler* profiler);

	const std::string& Error() const noexcept { return m_error; }
	RenderFrameGraphDebugSnapshot BuildDebugSnapshot() const;
	size_t PassCount() const noexcept { return m_passes.size(); }

private:
	friend class RenderFramePassContext;

	struct Resource {
		std::string name;
		FrameResourceOrigin origin = FrameResourceOrigin::Transient;
		RHI::FrameResourceDesc desc;
		RHI::D3D11FrameViews views;
		RenderTarget* legacyTarget = nullptr;
		uint32_t physicalSlot = FrameResourceHandle::Invalid;
		bool aliased = false;
	};
	struct Hazard {
		FrameResourceHandle resource;
		FrameHazardOp op = FrameHazardOp::UnbindShaderResource;
	};
	struct Pass {
		std::string name;
		std::wstring wideName;
		std::vector<RenderFramePassBuilder::Access> accesses;
		bool cullable = false;
		std::optional<GpuPassTimingScope> timingGroup;
		ExecuteCallback execute;
		std::vector<Hazard> hazards;
		bool culled = false;
		uint32_t hazardUnbinds = 0;
	};

	enum class BindState : uint8_t { Unknown, ShaderRead, Output, UnorderedAccess, None };

	void BuildHazards();
	void ApplyHazards(ID3D11DeviceContext* context, Pass& pass);
	RenderTarget* EnsureLegacyTarget(uint32_t index);

	RenderFrameGraphRuntime& m_runtime;
	std::string m_viewName;
	std::vector<Resource> m_resources;
	std::vector<Pass> m_passes;
	std::vector<uint32_t> m_executionOrder;
	std::vector<std::vector<uint32_t>> m_dependencies;
	std::vector<std::pair<uint32_t, uint32_t>> m_lifetimes;   // first/last execution index
	std::vector<std::unique_ptr<RenderTarget>> m_legacyTargets;
	std::string m_error;
	bool m_compiled = false;
	uint64_t m_transientBytesRequested = 0;
	uint64_t m_transientBytesPhysical = 0;
};
