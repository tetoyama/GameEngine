// =======================================================================
//
// GpuCullingFeature.h
//
// GPU-driven StaticBatch culling as a Render Feature
// (Docs/Design/Rendering_Roadmap.md §4, gpu-culling).
//
//   BeforeGBuffer  GpuCulling.Cull    phase-1 cull CS (frustum + last-frame
//                                     visibility history) -> indirect args
//   (GBuffer)                         the builtin GBuffer pass calls the
//                                     IGBufferStaticBatchSubmitter on the view
//                                     blackboard (phase-1 indirect draws),
//                                     then draws the ordinary packets
//   AfterGBuffer   GpuCulling.HZB     max-depth pyramid from SceneDepth into
//                                     Persistent("GpuCulling.HZB")
//                  GpuCulling.Phase2  HZB cull of the instances not drawn in
//                                     phase 1 + their indirect draws into the
//                                     GBuffer (two-phase: no popping)
//
// Shadow views get GPU frustum culling inside StaticBatchShadowSubmission
// while this feature is active for the frame. Under the legacy frame path
// (--legacy-frame) the feature does not run and the CPU path is used.
//
// =======================================================================
#pragma once

#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"

class GBufferPass;

class GpuCullingFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "GpuCulling"; }
	RenderStageMask Stages() const override {
		return RenderStageBit(RenderStage::BeforeGBuffer) |
			RenderStageBit(RenderStage::AfterGBuffer);
	}
	bool IsEnabled(const RenderFrameView& view) const override;
	void Initialize(const RenderFeatureInitContext& context) override;
	void Finalize() override;
	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override;

private:
	GBufferPass* FindGBuffer(const RenderFrameView& view) const;

	RenderSystem* m_renderSystem = nullptr;
	SceneManagerContext* m_context = nullptr;
};
