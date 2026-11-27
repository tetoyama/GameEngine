// =======================================================================
// RenderFeature.h
//
// Render Feature登録契約（Docs/Design/Rendering_Roadmap.md §4）。
// 新しい描画機能は IRenderFeature を実装し、.cpp末尾で
//     RENDER_FEATURE_REGISTER(MyFeature);
// と書くだけでPlayer / Editor両Viewの該当StageにPassを追加できる。
// Frame Code（PlayerPass / EditorPass / RenderSystem）を編集しない。
// =======================================================================
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <d3d11.h>

class RenderFrameGraph;
class RenderFrameView;
class RenderSystem;
struct SceneManagerContext;

using RenderFrameGraphBuilder = RenderFrameGraph;

enum class RenderStage : uint8_t {
	BeginView,         // Graph構築前（CPU）。View行列を変更してよい（TAA Jitter）
	BeforeGBuffer,     // GBufferの前（GPU Instance Cull 等）
	AfterGBuffer,      // GBuffer直後（HZB / Velocity / Decal）
	AfterShadow,       // Shadow Atlas生成後（Contact Shadow 等）
	BeforeLighting,    // Deferred Lightingの直前（Clustered Light Grid）
	AfterLighting,     // Lighting後・Forward前
	AfterForward,      // Forward後・Camera PostEffect前（TAA Resolve）
	AfterPostProcess,  // PostEffect Chain後・Overlay前（Tonemap / Upscale）
	EndView,           // View全Pass後（Debug Overlay）
	Count
};

using RenderStageMask = uint32_t;

constexpr RenderStageMask RenderStageBit(RenderStage stage) noexcept {
	return 1u << static_cast<uint32_t>(stage);
}

const char* RenderStageName(RenderStage stage) noexcept;

struct RenderFeatureInitContext {
	RenderSystem* renderSystem = nullptr;
	SceneManagerContext* context = nullptr;
	ID3D11Device* device = nullptr;
};

class IRenderFeature {
public:
	virtual ~IRenderFeature() = default;

	// Pass名の接頭辞・Debug表示に使う（例: "TAA"）。
	virtual const char* Name() const = 0;
	// 参加するStage（RenderStageBitのOR）。
	virtual RenderStageMask Stages() const = 0;
	// 同Stage内の順序（小さい方が先）。
	virtual int Order(RenderStage) const { return 0; }
	virtual bool IsEnabled(const RenderFrameView&) const { return true; }

	virtual void Initialize(const RenderFeatureInitContext&) {}
	virtual void Finalize() {}

	// BeginView Stage。CPUのみ。view.passContextの行列を変更してよい。
	virtual void OnBeginView(RenderFrameView&) {}
	// BeginView以外のStage。graphへPassを追加し、viewのBlackboardを読み書きする。
	virtual void AddPasses(RenderStage, RenderFrameGraphBuilder&, RenderFrameView&) {}
};

class RenderFeatureRegistry {
public:
	using Factory = std::function<std::unique_ptr<IRenderFeature>()>;
	struct Entry {
		std::string name;
		Factory factory;
	};

	static bool Register(const char* name, Factory factory);
	static const std::vector<Entry>& Entries();
};

// Featureの.cpp末尾に1行書く。
#define RENDER_FEATURE_REGISTER(FeatureType) \
	namespace { \
		[[maybe_unused]] const bool g_renderFeatureRegistered_##FeatureType = \
			::RenderFeatureRegistry::Register(#FeatureType, []{ \
				return std::unique_ptr<::IRenderFeature>(new FeatureType()); \
			}); \
	}

// 指定StageのFeatureを順序通りに呼ぶ（Builtin View構築コード用）。
void RunRenderFeatureStage(
	std::vector<std::unique_ptr<IRenderFeature>>& features,
	const std::vector<std::string>& disabledFeatures,
	RenderStage stage,
	RenderFrameGraph& graph,
	RenderFrameView& view
);
