#pragma once

#include "Backends/ImGui/imgui.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/systemRegistry.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/EditorView/EditorPass.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/RenderPass/PlayerView/PlayerPass.h"
#include "System/Render/StaticBatch/StaticBatchUploadSystem.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"
#include "System/Render/StaticBatch/StaticBatchGpuDrivenView.h"
#include "Config/configSystem.h"

namespace StaticBatchTelemetryUI {

inline void DrawMetricRow(
	const char* name,
	std::size_t value,
	const char* meaning
){
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::TextUnformatted(name);
	ImGui::TableSetColumnIndex(1);
	ImGui::Text("%zu", value);
	ImGui::TableSetColumnIndex(2);
	ImGui::TextDisabled("%s", meaning);
}

inline bool BeginMetricTable(const char* id){
	if(!ImGui::BeginTable(
		id,
		3,
		ImGuiTableFlags_BordersInnerV |
		ImGuiTableFlags_RowBg |
		ImGuiTableFlags_SizingStretchProp
	)){
		return false;
	}
	ImGui::TableSetupColumn("Metric");
	ImGui::TableSetupColumn("Value");
	ImGui::TableSetupColumn("Meaning");
	ImGui::TableHeadersRow();
	return true;
}

inline void DrawGBufferTelemetry(
	const char* label,
	const GBufferPass* pass
){
	ImGui::SeparatorText(label);
	if(!pass){
		ImGui::TextDisabled("GBufferPass is not available.");
		return;
	}

	const auto& t = pass->GetStaticBatchTelemetry();
	if(BeginMetricTable(label)){
		DrawMetricRow("Candidate Groups", t.candidateGroupCount, "CPU candidate groups");
		DrawMetricRow("Visible Instances", t.visibleInstanceCount, "Instances selected for this view");
		DrawMetricRow("Culled Instances", t.culledInstanceCount, "Instances omitted from this view");
		DrawMetricRow("Compacted Mixed Groups", t.compactedMixedGroupCount, "Visible-only rebuilt groups");
		DrawMetricRow("Submitted Groups", t.submittedGroupCount, "Instanced groups submitted");
		DrawMetricRow("Submitted Instances", t.submittedInstanceCount, "Instances submitted");
		DrawMetricRow("Ordinary Draws Replaced", t.ReplacedOrdinaryDrawCallCount(), "Ordinary GBuffer draws removed");
		DrawMetricRow("Static Draw Calls", t.StaticDrawCallCount(), "Static GBuffer draw calls");
		DrawMetricRow("Estimated Draw Reduction", t.EstimatedDrawCallReduction(), "Replaced minus static draws");
		DrawMetricRow("Selection Failures", t.visibilitySelectionFailureCount, "View compaction failures");
		DrawMetricRow("Single Instance", t.singleInstanceFallbackCount, "Groups too small to instance");
		DrawMetricRow("Invalid Packet Range", t.packetRangeFallbackCount, "Packet or uint32 range failures");
		DrawMetricRow("Layer Fallback", t.layerFallbackCount, "Hidden or invalid layers");
		DrawMetricRow("Culled Groups", t.culledGroupCount, "Fully invisible groups");
		DrawMetricRow("Geometry Fallback", t.geometryFallbackCount, "Geometry unavailable");
		DrawMetricRow("Material Fallback", t.materialFallbackCount, "Material equivalence unavailable");
		DrawMetricRow("Draw Failures", t.drawFailureCount, "Draw creation failures");
		DrawMetricRow("Queue Failures", t.queueFailureCount, "Queue submission failures");
		DrawMetricRow("Target Failures", t.targetBindingFailureCount, "GBuffer target binding failures");
		ImGui::EndTable();
	}

	ImGui::Text(
		"Pipeline: %s | View Upload: %s | Revision: %llu",
		t.pipelineReady ? "Ready" : "Unavailable",
		t.instanceUploadReady ? "Ready" : "Unavailable",
		static_cast<unsigned long long>(t.sourceRevision)
	);
}

inline void DrawShadowTelemetry(const StaticBatchUploadSystem* upload){
	ImGui::SeparatorText("Shadow Submission (Player + Editor)");
	if(!upload){
		ImGui::TextDisabled("StaticBatchUploadSystem is not available.");
		return;
	}

	const auto& t = upload->GetShadowSubmissionTelemetry();
	if(BeginMetricTable("StaticBatchShadowSubmissionTelemetry")){
		DrawMetricRow("Light Tile Attempts", t.submissionAttemptCount, "Attempts since telemetry reset");
		DrawMetricRow("Candidate Group Visits", t.candidateGroupCount, "Groups evaluated across all light tiles");
		DrawMetricRow("Visible Instances", t.visibleInstanceCount, "Instances selected for light views");
		DrawMetricRow("Culled Instances", t.culledInstanceCount, "Instances omitted from light views");
		DrawMetricRow("Fully Culled Groups", t.fullyCulledGroupCount, "Groups omitted from static and ordinary shadow draws");
		DrawMetricRow("Compacted Mixed Groups", t.compactedMixedGroupCount, "Partially visible groups rebuilt with visible instances only");
		DrawMetricRow("Single Instance Fallback", t.singleInstanceFallbackCount, "Visible-only groups too small to instance");
		DrawMetricRow("Visibility Failures", t.visibilityFailureCount, "Invalid selection, packet mapping, or growth refusal");
		DrawMetricRow("Instance Upload Failures", t.instanceUploadFailureCount, "View-local GPU instance upload failures");
		DrawMetricRow("Submitted Groups", t.submittedGroupCount, "Instanced shadow groups submitted");
		DrawMetricRow("Submitted Instances", t.submittedInstanceCount, "Ordinary shadow draws replaced");
		DrawMetricRow("Ordinary Draws Replaced", t.ReplacedOrdinaryDrawCount(), "Ordinary model shadow draws removed");
		DrawMetricRow("Static Draw Calls", t.StaticDrawCallCount(), "Static shadow draw calls");
		DrawMetricRow("Estimated Draw Reduction", t.EstimatedDrawCallReduction(), "Replaced minus static draws");
		DrawMetricRow("Mapping Fallback", t.mappingFallbackCount, "CPU/cache group mismatch");
		DrawMetricRow("Eligibility Fallback", t.eligibilityFallbackCount, "Eligibility contract unavailable");
		DrawMetricRow("Texture Binding Fallback", t.textureBindingFallbackCount, "Diffuse SRV or sampler unavailable");
		DrawMetricRow("Layer Fallback", t.layerFallbackCount, "Hidden or invalid layers");
		DrawMetricRow("Geometry Fallback", t.geometryFallbackCount, "Geometry unavailable");
		DrawMetricRow("Draw Failures", t.drawFailureCount, "Draw creation failures");
		DrawMetricRow("Queue Failures", t.queueFailureCount, "Queue submission failures");
		ImGui::EndTable();
	}
	ImGui::Text(
		"Shadow Pipeline: %s | Cumulative until telemetry reset.",
		upload->IsShadowPipelineReady() ? "Ready" : "Unavailable"
	);
}

inline void DrawGpuCounters(
	const char* label,
	const StaticBatchGpuCullCounters& counters
){
	if(!counters.valid){
		ImGui::TextDisabled("%s: no GPU counters yet", label);
		return;
	}
	ImGui::Text(
		"%s (frame %llu): tested %u | frustum-culled %u | occlusion-culled %u | drawn %u (phase1 %u + phase2 %u)",
		label,
		static_cast<unsigned long long>(counters.frameSerial),
		counters.tested,
		counters.frustumCulled,
		counters.occlusionCulled,
		counters.Drawn(),
		counters.drawnPhase1,
		counters.drawnPhase2
	);
}

inline void DrawGpuView(const char* label){
	const StaticBatchGpuDrivenView* gpuView = StaticBatchGpuDriven::FindView(label);
	if(!gpuView){
		ImGui::TextDisabled("%s: GpuCulling feature has not run for this view.", label);
		return;
	}
	const StaticBatchGpuDrivenViewState& view = gpuView->State();
	ImGui::Text(
		"%s: path %s%s | GPU-driven CPU %.3f ms | eligible groups %zu | indirect draws %zu",
		label,
		view.lastFrameUsedGpuPath ? "GPU" : "CPU",
		view.lastFrameUsedOcclusion ? " + HZB" : "",
		view.lastCpuSubmitMilliseconds,
		gpuView->Stats().eligibleGroupCount,
		view.lastIndirectDrawCount
	);
	if(view.lastFrameUsedGpuPath){
		DrawGpuCounters(label, view.Counters().Latest());
	}

	StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	const StaticBatchHzb& hzb = view.Hzb();
	if(settings.visualizeHzb && hzb.VisualizationSrv() && hzb.Mip0Width() > 0){
		const float width = ImGui::GetContentRegionAvail().x;
		const float aspect = static_cast<float>(hzb.Mip0Height()) /
			static_cast<float>(hzb.Mip0Width());
		// The pyramid is padded to powers of two; show only the viewport part.
		const ImVec2 uvMax(
			static_cast<float>((hzb.ViewportWidth() + 1) / 2) / static_cast<float>(hzb.Mip0Width()),
			static_cast<float>((hzb.ViewportHeight() + 1) / 2) / static_cast<float>(hzb.Mip0Height())
		);
		ImGui::Image(
			(ImTextureRef)hzb.VisualizationSrv(),
			ImVec2(width, width * aspect * uvMax.y / (uvMax.x > 0.0f ? uvMax.x : 1.0f)),
			ImVec2(0, 0),
			uvMax
		);
	}
}

inline void DrawGpuCulling(SceneManager* sceneManager, const StaticBatchUploadSystem* upload, RenderSystem* render){
	ImGui::SeparatorText("GPU-driven Culling");
	ConfigService* config = sceneManager && sceneManager->GetContext()
		? sceneManager->GetContext()->config
		: nullptr;
	StaticBatchGpuCullingConfig::EnsureInitialized(config);
	StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	bool changed = false;
	changed |= ImGui::Checkbox("GPU culling (off = CPU fallback)", &settings.gpuCulling);
	ImGui::BeginDisabled(!settings.gpuCulling);
	changed |= ImGui::Checkbox("HZB occlusion (two-phase, main view)", &settings.occlusionCulling);
	ImGui::Checkbox("Shadow GPU frustum culling", &settings.shadowGpuCulling);
	ImGui::Checkbox("Fine meshes as clusters", &settings.clusters);
	ImGui::Checkbox("Visualize HZB", &settings.visualizeHzb);
	if(settings.visualizeHzb){
		ImGui::SliderInt("HZB mip", &settings.visualizeHzbMip, 0, 12);
	}
	ImGui::EndDisabled();
	if(changed){
		StaticBatchGpuCullingConfig::StoreToConfig(config);
	}

	if(upload){
		const StaticBatchGpuCullingTelemetry& t = upload->GetGpuCullingResources().Telemetry();
		ImGui::Text(
			"Shaders: %s | Source instances %zu / groups %zu | source uploads %zu | bounds refresh %zu (unbounded %zu) | args template uploads %zu",
			t.shadersReady ? "Ready" : "Unavailable",
			t.instanceCount,
			t.groupCount,
			t.sourceUploadCount,
			t.boundsRefreshCount,
			t.unboundedInstanceCount,
			t.argsTemplateUploadCount
		);
		ImGui::Text(
			"Shadow views last frame: %zu",
			upload->GetGpuCullingResources().ShadowViewCount()
		);
		DrawGpuCounters("Shadow (all views)", upload->GetGpuCullingResources().ShadowCounters().Latest());
	}

	(void)render;
	DrawGpuView("Player");
	DrawGpuView("Editor");
}

inline void Draw(SceneManager* sceneManager){
	SystemRegistry* registry =
		sceneManager ? sceneManager->GetSystemRegistry() : nullptr;
	if(!registry){
		ImGui::TextDisabled("SystemRegistry is not available.");
		return;
	}

	StaticBatchUploadSystem* upload =
		registry->GetSystem<StaticBatchUploadSystem>();
	RenderSystem* render = registry->GetSystem<RenderSystem>();

	ImGui::SeparatorText("Source Upload / Geometry Cache");
	if(!upload){
		ImGui::TextDisabled("StaticBatchUploadSystem is not available.");
	}else{
		const auto instance = upload->GetTelemetry();
		const auto geometry = upload->GetGeometryTelemetry();
		const auto modelGeometry = upload->GetModelGeometryRuntimeTelemetry();
		ImGui::Text(
			"GBuffer Pipeline: %s | Shadow Pipeline: %s | Source Upload: %s",
			upload->IsPipelineReady() ? "Ready" : "Unavailable",
			upload->IsShadowPipelineReady() ? "Ready" : "Unavailable",
			upload->LastUploadSucceeded() ? "Succeeded" : "Unavailable"
		);
		ImGui::Text(
			"Source Instances: %zu / %zu | Uploads: %zu | Reallocations: %zu | Failures: %zu | Growth Denied: %zu",
			instance.currentInstanceCount,
			instance.instanceCapacity,
			instance.uploadCount,
			instance.reallocationCount,
			instance.failedUploadCount,
			instance.growthDeniedCount
		);
		ImGui::Text(
			"Geometry Bindings: %zu | Groups: %zu | Creates: %zu | Reuses: %zu | Rejects: %zu",
			geometry.currentBindingCount,
			geometry.currentResolvedGroupCount,
			geometry.createCount,
			geometry.reuseCount,
			geometry.rejectedGroupCount
		);
		ImGui::Text(
			"Model Geometry Runtime: %zu / Peak %zu | Sync: %zu | Imports: %zu | Reuses: %zu | Replacements: %zu | Releases: %zu | Rejects: %zu",
			modelGeometry.currentEntryCount,
			modelGeometry.peakEntryCount,
			modelGeometry.synchronizationCount,
			modelGeometry.importCount,
			modelGeometry.reuseCount,
			modelGeometry.replacementCount,
			modelGeometry.releaseCount,
			modelGeometry.rejectedSourceCount
		);
	}

	DrawGpuCulling(sceneManager, upload, render);
	DrawShadowTelemetry(upload);

	const GBufferPass* playerPass =
		render && render->m_PlayerPass
			? render->m_PlayerPass->gBufferPass.get()
			: nullptr;
	const GBufferPass* editorPass =
		render && render->m_EditorPass
			? render->m_EditorPass->gBufferPass
			: nullptr;
	DrawGBufferTelemetry("Player GBuffer", playerPass);
	DrawGBufferTelemetry("Editor GBuffer", editorPass);
}

} // namespace StaticBatchTelemetryUI
