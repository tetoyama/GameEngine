#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "Graphics/graphicsContext.h"
#include "System/Render/Culling/RenderPacketViewCulling.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketBuffer.h"
#include "System/Render/StaticBatch/StaticBatchD3D11VertexInputState.h"
#include "System/Render/StaticBatch/StaticBatchDrawSubmission.h"
#include "System/Render/StaticBatch/StaticBatchGpuCulling.h"
#include "System/Render/StaticBatch/StaticBatchPacketReplacementSet.h"
#include "System/Render/StaticBatch/StaticBatchShadowGroupEligibility.h"
#include "System/Render/StaticBatch/StaticBatchShadowPixelState.h"
#include "System/Render/StaticBatch/StaticBatchShadowSubmissionTelemetry.h"
#include "System/Render/StaticBatch/StaticBatchUploadSystem.h"
#include "System/Render/StaticBatch/StaticBatchViewSelectionPolicy.h"

namespace StaticBatchShadowSubmission {

inline bool IsGroupMappingEquivalent(
	const StaticBatchInstanceGroup& sourceGroup,
	const StaticBatchPacketCacheEntry& cacheEntry
) noexcept {
	return sourceGroup.key == cacheEntry.key &&
		sourceGroup.sceneContextID == cacheEntry.sceneContextID &&
		sourceGroup.representativePacketIndex ==
			cacheEntry.representativePacketIndex &&
		sourceGroup.firstInstance == cacheEntry.firstInstance &&
		sourceGroup.instanceCount == cacheEntry.instanceCount;
}

class SubmissionTelemetryRecorder final {
public:
	SubmissionTelemetryRecorder(
		const StaticBatchUploadSystem& uploadSystem,
		StaticBatchShadowSubmissionTelemetry& telemetry
	) noexcept
		: m_uploadSystem(uploadSystem),
		  m_telemetry(telemetry) {
	}

	~SubmissionTelemetryRecorder(){
		m_uploadSystem.RecordShadowSubmissionTelemetry(m_telemetry);
	}

	SubmissionTelemetryRecorder(const SubmissionTelemetryRecorder&) = delete;
	SubmissionTelemetryRecorder& operator=(
		const SubmissionTelemetryRecorder&
	) = delete;

private:
	const StaticBatchUploadSystem& m_uploadSystem;
	StaticBatchShadowSubmissionTelemetry& m_telemetry;
};

// 平行光の影の地図で、画素の半分にあたる World の長さ。奥行きで変わる光 (透視) では 0。
inline float HalfTexel(ID3D11DeviceContext* context, const DirectX::XMFLOAT4X4& m){
	if(std::fabs(m._14) + std::fabs(m._24) + std::fabs(m._34) > 1.0e-6f) return 0.0f;
	D3D11_VIEWPORT viewport{};
	UINT count = 1;
	context->RSGetViewports(&count, &viewport);
	const float scale = std::sqrt(m._11 * m._11 + m._21 * m._21 + m._31 * m._31);      // World 1 m あたりの NDC
	return count > 0 && viewport.Width > 0.0f && scale > 0.0f ? 1.0f / (scale * viewport.Width) : 0.0f;
}

// GPU-driven shadow path: per light view GPU frustum culling (no HZB) into
// the shared compacted instance buffer + one indirect draw per group.
// Returns false (with no side effects on replacements) when the GPU path is
// unavailable, so the CPU path can run instead.
inline bool SubmitGpuCulled(
	GraphicsContext& graphics,
	const RenderPacketFrameBuffer& frameBuffer,
	const StaticBatchUploadSystem& uploadSystem,
	const RenderPacketCullingView& cullingView,
	const bool* renderLayerVisibility,
	std::size_t renderLayerCount,
	StaticBatchPacketReplacementSet& replacements,
	StaticBatchShadowSubmissionTelemetry& telemetry
){
	const StaticBatchGpuCullingSettings& settings =
		StaticBatchGpuCullingConfig::Settings();
	if(!settings.gpuCulling || !settings.shadowGpuCulling) return false;
	SceneManager* sceneManager = uploadSystem.GetSceneManager();
	ID3D11Device* device = graphics.GetDevice();
	ID3D11DeviceContext* context = graphics.GetDeviceContext();
	if(!sceneManager || !device || !context) return false;

	const StaticBatchInstanceDataBuffer& source = frameBuffer.StaticBatchInstances();
	const StaticBatchPacketCache& cache = frameBuffer.StaticBatchCache();
	StaticBatchGpuCullingResources& gpu = uploadSystem.GetGpuCullingResources();
	// Only in frames armed by the GpuCulling render feature (frame graph path).
	if(!gpu.IsShadowArmed(frameBuffer.Generation())) return false;
	if(!gpu.Synchronize(
		device, context, frameBuffer, *sceneManager,
		uploadSystem.GetGeometryBindingCache())){
		return false;
	}

	const std::span<const RenderPacket> packets = frameBuffer.Packets();
	const std::span<const StaticBatchInstanceGroup> groups = source.Groups();
	const std::span<const StaticBatchPacketCacheEntry> cacheEntries = cache.Entries();
	const std::span<const std::size_t> packetIndices = cache.PacketIndices();

	struct GpuShadowDraw {
		std::size_t groupIndex = 0;
		const StaticBatchD3D11GeometryBinding* geometry = nullptr;
		StaticBatchModelMaterialState material;
	};
	std::vector<GpuShadowDraw> draws;
	draws.reserve(groups.size());
	StaticBatchShadowPixelState pixelBindings(context, TextureSlot_Albedo);
	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		if(groupIndex >= cacheEntries.size() ||
			!IsGroupMappingEquivalent(group, cacheEntries[groupIndex])){
			++telemetry.mappingFallbackCount;
			continue;
		}
		const std::size_t minimumInstances = gpu.IsGroupClustered(groupIndex) ? 1 : 2;
		if(group.instanceCount < minimumInstances){
			++telemetry.singleInstanceFallbackCount;
			continue;
		}
		const StaticBatchShadowGroupEligibilityResult eligibility =
			StaticBatchShadowGroupEligibility::Resolve(group, packetIndices, packets, minimumInstances);
		if(!eligibility.IsEligible()){
			++telemetry.eligibilityFallbackCount;
			continue;
		}
		const int layerIndex = static_cast<int>(group.key.layer);
		if(layerIndex < 0 ||
			static_cast<std::size_t>(layerIndex) >= renderLayerCount ||
			!renderLayerVisibility[layerIndex]){
			++telemetry.layerFallbackCount;
			continue;
		}
		const StaticBatchD3D11GeometryBinding* geometry =
			uploadSystem.GetGeometryBindingCache().FindByGroupIndex(groupIndex);
		if(!geometry || !geometry->IsReady() ||
			geometry->GeometryResourceKey() != group.key.geometryKey ||
			!gpu.IsGroupDrawable(groupIndex)){
			++telemetry.geometryFallbackCount;
			continue;
		}
		if(eligibility.material.UsesDiffuseTexture() &&
			!pixelBindings.CanSampleDiffuseTexture()){
			++telemetry.textureBindingFallbackCount;
			continue;
		}
		draws.push_back({groupIndex, geometry, eligibility.material});
	}
	if(draws.empty()) return false;

	RHI::IRHIDevice* rhiDevice = nullptr;
	if(RHI::RenderHardwareInterfaceService* service = graphics.GetRHIService()){
		rhiDevice = service->GetDevice();
	}
	if(!rhiDevice) return false;
	RHI::CommandListCreateDesc commandDesc;
	commandDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> commandList =
		rhiDevice->CreateCommandList(commandDesc);
	RHI::IRHICommandQueue* queue = rhiDevice->GetQueue(RHI::CommandQueueType::Graphics);
	if(!commandList || !queue){
		++telemetry.drawFailureCount;
		return false;
	}

	gpu.BeginShadowFrame(context, frameBuffer.Generation());
	gpu.CountShadowView();

	StaticBatchGpuCullDispatchDesc dispatch;
	StaticBatchGpuCulling::FillView(
		dispatch,
		RenderPacketViewCulling::BuildFrustum(cullingView),
		cullingView.viewProjection
	);
	dispatch.mode = StaticBatchGpuCullMode::FrustumOnly;
	dispatch.argsRegion = 0;
	dispatch.countersUav = gpu.ShadowCounters().Uav();
	// ISSUE-064: Shadow は主 View の LOD 選択に合わせる (cullingView.lod は主 View 由来)。
	dispatch.lod = cullingView.lod;
	dispatch.leastError = HalfTexel(context, dispatch.viewProjection);
	gpu.ResetArgs(context);
	gpu.Dispatch(context, dispatch);

	commandList->Begin();
	const bool pipelineBound = commandList->SetPipelineState(
		uploadSystem.GetShadowPipelineResources().PipelineState()
	);
	for(const GpuShadowDraw& entry : draws){
		if(!pipelineBound) break;
		if(!pixelBindings.BindDiffuseTexture(entry.material.diffuseTexture)){
			++telemetry.textureBindingFallbackCount;
			continue;
		}
		if(!commandList->SetVertexBuffer(
				0, entry.geometry->VertexBuffer(), entry.geometry->VertexStride(), 0) ||
			!commandList->SetIndexBuffer(
				entry.geometry->IndexBuffer(), entry.geometry->IndexFormat(), 0)){
			++telemetry.drawFailureCount;
			continue;
		}
		graphics.SetMaterial(entry.material.material);
		graphics.SetUVMatrixBuffer(entry.material.uv);
		gpu.DrawGroupIndirect(context, entry.groupIndex, 0);
	}
	gpu.UnbindInstanceStream(context);
	commandList->End();
	std::array<RHI::IRHICommandList*, 1> commandLists{commandList.get()};
	RHI::QueueSubmitDesc submitDesc;
	submitDesc.commandLists = commandLists;
	if(!queue->Submit(submitDesc)){
		++telemetry.queueFailureCount;
	}

	// A group whose draw was skipped above is still replaced: the GPU path
	// owns every eligible group, matching the GBuffer contract. Skips only
	// happen on binding failures, which are reported in telemetry.
	for(const GpuShadowDraw& entry : draws){
		const StaticBatchInstanceGroup& group = groups[entry.groupIndex];
		if(!replacements.AddGroup(group, packetIndices)) continue;
		++telemetry.submittedGroupCount;
		telemetry.submittedInstanceCount += group.instanceCount;
	}
	// Per-instance visible/culled counts come from the GPU counters
	// (StaticBatchGpuCullingResources::ShadowCounters), not this telemetry.
	return true;
}

inline StaticBatchShadowSubmissionTelemetry Submit(
	RHI::IRHIDevice& device,
	GraphicsContext& graphics,
	const RenderPacketFrameBuffer& frameBuffer,
	const StaticBatchUploadSystem& uploadSystem,
	const CullingVisibilitySet& visibility,
	const RenderPacketCullingView& cullingView,
	const bool* renderLayerVisibility,
	std::size_t renderLayerCount,
	StaticBatchPacketReplacementSet& replacements
){
	StaticBatchShadowSubmissionTelemetry telemetry;
	[[maybe_unused]] SubmissionTelemetryRecorder telemetryRecorder(
		uploadSystem,
		telemetry
	);
	replacements.Begin(frameBuffer.Packets().size());
	if(device.GetBackendType() != RHI::BackendType::Direct3D11 ||
		!renderLayerVisibility || !frameBuffer.IsReady() ||
		!uploadSystem.IsShadowPipelineReady() ||
		!RenderPacketViewCulling::HasStableViewIdentity(cullingView)){
		return telemetry;
	}

	// D3D11 RHI Command ListはImmediate ContextへStatic Batch用VS / Layoutを
	// 直接Bindする。通常Shadow Packetへ戻る前に元のVertex Input状態を
	// 必ず復元し、INSTANCEWORLD / INSTANCEOBJECT Layoutの残留を防ぐ。
	[[maybe_unused]] StaticBatchD3D11VertexInputState vertexInputState(
		graphics.GetDeviceContext()
	);

	const StaticBatchInstanceDataBuffer& source =
		frameBuffer.StaticBatchInstances();
	const StaticBatchPacketCache& cache = frameBuffer.StaticBatchCache();
	telemetry.candidateGroupCount = source.Groups().size();
	if(!source.IsValid() || source.IsOverflowed() ||
		!cache.IsValid() || cache.IsOverflowed() ||
		cache.SourceRevision() != source.SourceRevision() ||
		cache.Entries().size() != source.Groups().size() ||
		cache.PacketIndices().size() != source.Instances().size()){
		return telemetry;
	}

	// [GPU-driven StaticBatch] shadow views: GPU frustum culling per view.
	if(SubmitGpuCulled(
		graphics,
		frameBuffer,
		uploadSystem,
		cullingView,
		renderLayerVisibility,
		renderLayerCount,
		replacements,
		telemetry
	)){
		return telemetry;
	}

	const std::span<const RenderPacket> packets = frameBuffer.Packets();
	const std::span<const StaticBatchInstanceGroup> sourceGroups =
		source.Groups();
	const std::span<const StaticBatchPacketCacheEntry> cacheEntries =
		cache.Entries();
	const std::span<const std::size_t> sourcePacketIndices =
		cache.PacketIndices();
	for(const std::size_t packetIndex : sourcePacketIndices){
		if(packetIndex >= packets.size()){
			++telemetry.visibilityFailureCount;
			return telemetry;
		}
	}

	const StaticBatchViewSelectionStoragePolicy storagePolicy =
		StaticBatchViewSelectionPolicy::ResolveStorage(
			sourceGroups,
			packets
		);
	if(!storagePolicy.valid){
		++telemetry.visibilityFailureCount;
		return telemetry;
	}

	StaticBatchVisibleInstanceBuffer& visibleInstances =
		uploadSystem.GetShadowVisibleInstanceBuffer();
	visibleInstances.Reserve(
		storagePolicy.reserveCount,
		storagePolicy.reserveCount
	);
	if(!visibleInstances.Build(
		sourceGroups,
		source.Instances(),
		sourcePacketIndices,
		source.SourceRevision(),
		StaticBatchViewSelectionPolicy::MakeViewRevision(
			visibility,
			cullingView
		),
		storagePolicy.allowRuntimeGrowth,
		[&](const StaticBatchInstanceData&, std::size_t sourceIndex){
			return RenderPacketViewCulling::ShouldRender(
				visibility,
				cullingView,
				packets[sourcePacketIndices[sourceIndex]]
			);
		}
	)){
		++telemetry.visibilityFailureCount;
		return telemetry;
	}

	const StaticBatchVisibleInstanceBufferTelemetry visibilityTelemetry =
		visibleInstances.Telemetry();
	telemetry.visibleInstanceCount = visibilityTelemetry.visibleInstanceCount;
	telemetry.culledInstanceCount = visibilityTelemetry.culledInstanceCount;
	telemetry.fullyCulledGroupCount =
		visibilityTelemetry.allCulledGroupCount;
	telemetry.compactedMixedGroupCount = visibilityTelemetry.mixedGroupCount;
	if(visibleInstances.Instances().empty()) return telemetry;

	StaticBatchGpuInstanceBuffer& visibleGpuInstances =
		uploadSystem.GetShadowVisibleGpuInstanceBuffer();
	if(!visibleGpuInstances.Reserve(device, storagePolicy.reserveCount)){
		++telemetry.instanceUploadFailureCount;
		return telemetry;
	}

	StaticBatchShadowPixelState pixelBindings(
		graphics.GetDeviceContext(),
		TextureSlot_Albedo
	);
	RHI::CommandListCreateDesc commandDesc;
	commandDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> commandList =
		device.CreateCommandList(commandDesc);
	if(!commandList){
		++telemetry.drawFailureCount;
		return telemetry;
	}

	const std::span<const StaticBatchInstanceGroup> groups =
		visibleInstances.Groups();
	const std::span<const std::size_t> sourceGroupIndices =
		visibleInstances.SourceGroupIndices();
	const std::span<const std::size_t> packetIndices =
		visibleInstances.PacketIndices();
	if(sourceGroupIndices.size() != groups.size()){
		++telemetry.visibilityFailureCount;
		return telemetry;
	}

	std::vector<std::size_t> submittedGroups;
	submittedGroups.reserve(groups.size());

	commandList->Begin();
	if(!visibleGpuInstances.Upload(
		device,
		*commandList,
		visibleInstances.Instances(),
		visibleInstances.SelectionRevision(),
		storagePolicy.allowRuntimeGrowth
	)){
		commandList->End();
		++telemetry.instanceUploadFailureCount;
		return telemetry;
	}

	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		const std::size_t sourceGroupIndex = sourceGroupIndices[groupIndex];
		if(sourceGroupIndex >= sourceGroups.size() ||
			sourceGroupIndex >= cacheEntries.size() ||
			!IsGroupMappingEquivalent(
				sourceGroups[sourceGroupIndex],
				cacheEntries[sourceGroupIndex]
			)){
			++telemetry.mappingFallbackCount;
			continue;
		}
		if(group.instanceCount < 2){
			++telemetry.singleInstanceFallbackCount;
			continue;
		}

		const StaticBatchShadowGroupEligibilityResult eligibility =
			StaticBatchShadowGroupEligibility::Resolve(
				group,
				packetIndices,
				packets
			);
		if(!eligibility.IsEligible()){
			++telemetry.eligibilityFallbackCount;
			continue;
		}

		const int layerIndex = static_cast<int>(group.key.layer);
		if(layerIndex < 0 ||
			static_cast<std::size_t>(layerIndex) >= renderLayerCount ||
			!renderLayerVisibility[layerIndex]){
			++telemetry.layerFallbackCount;
			continue;
		}

		const StaticBatchD3D11GeometryBinding* geometry =
			uploadSystem.GetGeometryBindingCache().FindByGroupIndex(
				sourceGroupIndex
			);
		if(!geometry || !geometry->IsReady() ||
			geometry->GeometryResourceKey() != group.key.geometryKey){
			++telemetry.geometryFallbackCount;
			continue;
		}

		if(eligibility.material.UsesDiffuseTexture() &&
			!pixelBindings.CanSampleDiffuseTexture()){
			++telemetry.textureBindingFallbackCount;
			continue;
		}
		if(!pixelBindings.BindDiffuseTexture(
			eligibility.material.diffuseTexture
		)){
			++telemetry.textureBindingFallbackCount;
			continue;
		}

		graphics.SetMaterial(eligibility.material.material);
		graphics.SetUVMatrixBuffer(eligibility.material.uv);

		StaticBatchDrawSubmissionDesc draw;
		draw.pipeline =
			uploadSystem.GetShadowPipelineResources().PipelineState();
		draw.vertexBuffer = geometry->VertexBuffer();
		draw.indexBuffer = geometry->IndexBuffer();
		draw.instanceBuffer = visibleGpuInstances.Buffer();
		draw.vertexStride = geometry->VertexStride();
		draw.indexFormat = geometry->IndexFormat();
		draw.indexCount = geometry->IndexCount();
		draw.instanceCount = static_cast<std::uint32_t>(group.instanceCount);
		draw.firstInstance = static_cast<std::uint32_t>(group.firstInstance);
		if(!SubmitStaticBatchDraw(*commandList, draw)){
			++telemetry.drawFailureCount;
			continue;
		}
		submittedGroups.push_back(groupIndex);
	}
	commandList->End();

	if(submittedGroups.empty()) return telemetry;
	RHI::IRHICommandQueue* queue =
		device.GetQueue(RHI::CommandQueueType::Graphics);
	if(!queue){
		++telemetry.queueFailureCount;
		return telemetry;
	}

	std::array<RHI::IRHICommandList*, 1> commandLists{
		commandList.get()
	};
	RHI::QueueSubmitDesc submitDesc;
	submitDesc.commandLists = commandLists;
	if(!queue->Submit(submitDesc)){
		++telemetry.queueFailureCount;
		return telemetry;
	}

	for(const std::size_t groupIndex : submittedGroups){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		if(!replacements.AddGroup(group, packetIndices)) continue;
		++telemetry.submittedGroupCount;
		telemetry.submittedInstanceCount += group.instanceCount;
	}
	return telemetry;
}

} // namespace StaticBatchShadowSubmission
