// =======================================================================
//
// StaticBatchGpuDrivenView.cpp
//
// =======================================================================
#include "StaticBatchGpuDrivenView.h"
#include "System/Render/RenderSystem/SurfaceMapBinding.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <span>
#include <unordered_map>

#include "sceneManager.h"
#include "Config/configSystem.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"
#include "Graphics/RHI/RHIService.h"
#include "Registry/systemRegistry.h"
#include "Resources/Data/shaderData.h"
#include "System/Render/Culling/RenderPacketViewCulling.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/MaterialGraph/MaterialGraphRuntime.h"
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/StaticBatch/StaticBatchModelMaterialResolver.h"
#include "System/Render/StaticBatch/StaticBatchPacketReplacementSet.h"
#include "System/Render/StaticBatch/StaticBatchUploadSystem.h"

namespace {

using Clock = std::chrono::steady_clock;

double ElapsedMilliseconds(Clock::time_point start){
	return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

bool IsPacketRangeValid(
	const StaticBatchPacketCacheEntry& group,
	std::span<const std::size_t> packetIndices,
	std::size_t packetCount
) noexcept {
	if(group.instanceCount == 0 ||
		group.firstInstance > packetIndices.size() ||
		group.instanceCount > packetIndices.size() - group.firstInstance){
		return false;
	}
	for(std::size_t offset = 0; offset < group.instanceCount; ++offset){
		if(packetIndices[group.firstInstance + offset] >= packetCount){
			return false;
		}
	}
	return true;
}

std::unordered_map<std::string, std::unique_ptr<StaticBatchGpuDrivenView>>& Views(){
	static std::unordered_map<std::string, std::unique_ptr<StaticBatchGpuDrivenView>> views;
	return views;
}

} // namespace

StaticBatchGpuDrivenView::StaticBatchGpuDrivenView(
	std::string name,
	SceneManagerContext* context,
	RenderSystem* renderSystem,
	GBufferPass* gBuffer
)
	: m_name(std::move(name)),
	  m_context(context),
	  m_renderSystem(renderSystem),
	  m_gBuffer(gBuffer) {
}

void StaticBatchGpuDrivenView::Begin(const RenderPassContext& passContext){
	m_frame = {};
	if(!m_context || !m_renderSystem) return;

	StaticBatchGpuCullingConfig::EnsureInitialized(m_context->config);
	const StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	if(!settings.gpuCulling) return;

	const auto cpuStart = Clock::now();
	if(!m_context->sceneManager || !m_context->graphics) return;
	SystemRegistry* registry = m_context->sceneManager->GetSystemRegistry();
	StaticBatchUploadSystem* uploadSystem = registry
		? registry->GetSystem<StaticBatchUploadSystem>()
		: nullptr;
	if(!uploadSystem || !uploadSystem->IsPipelineReady()) return;
	RHI::RenderHardwareInterfaceService* rhiService = m_context->graphics->GetRHIService();
	RHI::IRHIDevice* rhiDevice = rhiService ? rhiService->GetDevice() : nullptr;
	if(!rhiDevice || rhiDevice->GetBackendType() != RHI::BackendType::Direct3D11) return;

	const RenderPacketFrameBuffer& packetBuffer = m_renderSystem->GetRenderPacketBuffer();
	if(!packetBuffer.IsReady()) return;
	const StaticBatchInstanceDataBuffer& source = packetBuffer.StaticBatchInstances();
	const StaticBatchPacketCache& cache = packetBuffer.StaticBatchCache();
	if(!source.IsValid() || source.IsOverflowed() ||
		!cache.IsValid() || cache.IsOverflowed() ||
		cache.SourceRevision() != source.SourceRevision() ||
		cache.PacketIndices().size() != source.Instances().size() ||
		source.Instances().empty()){
		return;
	}

	ID3D11Device* device = m_context->graphics->GetDevice();
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	StaticBatchGpuCullingResources& gpu = uploadSystem->GetGpuCullingResources();
	if(!gpu.Synchronize(
		device, deviceContext, packetBuffer, *m_context->sceneManager,
		uploadSystem->GetGeometryBindingCache())){
		return;
	}

	// GBuffer excludes transparent / overlay layers (same as GBufferPass).
	bool layerVisibility[RenderLayer::MaxRenderLayer];
	for(int layer = 0; layer < RenderLayer::MaxRenderLayer; ++layer){
		layerVisibility[layer] = passContext.renderLayerVisibility[layer];
	}
	layerVisibility[RenderLayer::SortTransparent3D] = false;
	layerVisibility[RenderLayer::Transparent3D] = false;
	layerVisibility[RenderLayer::OverlayUI] = false;

	const std::span<const StaticBatchInstanceGroup> groups = source.Groups();
	const std::span<const std::size_t> packetIndices = cache.PacketIndices();
	m_frame.draws.reserve(groups.size());
	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		if(group.instanceCount < 2 && !gpu.IsGroupClustered(groupIndex)) continue;
		if(!IsPacketRangeValid(group, packetIndices, packetBuffer.Packets().size())) continue;
		const int layerIndex = static_cast<int>(group.key.layer);
		if(static_cast<unsigned>(layerIndex) >= static_cast<unsigned>(RenderLayer::MaxRenderLayer) ||
			!layerVisibility[layerIndex]){
			continue;
		}
		const StaticBatchD3D11GeometryBinding* geometry =
			uploadSystem->GetGeometryBindingCache().FindByGroupIndex(groupIndex);
		if(!geometry || !geometry->IsReady() ||
			geometry->GeometryResourceKey() != group.key.geometryKey ||
			!gpu.IsGroupDrawable(groupIndex)){
			continue;
		}
		const StaticBatchModelMaterialResolveResult material =
			StaticBatchModelMaterialResolver::Resolve(group, packetBuffer.Packets());
		if(!material.IsEligible()) continue;
		m_frame.draws.push_back({groupIndex, group.sceneContextID, geometry, material.state});
	}
	if(m_frame.draws.empty()) return;

	RenderPacketCullingView cullingView;
	cullingView.camera = passContext.cameraData.ref.GetEntityID();
	cullingView.kind = passContext.cullingViewKind;
	cullingView.instanceID = passContext.cullingViewInstanceID;
	cullingView.viewProjection = passContext.viewMatrix * passContext.projectionMatrix;
	StaticBatchGpuCulling::FillView(
		m_frame.dispatch,
		RenderPacketViewCulling::BuildFrustum(cullingView),
		cullingView.viewProjection
	);
	// ISSUE-064: LOD は GPU でも Hard switch (CPU 経路の Dominant と同じ閾値)。
	m_frame.dispatch.lod = LodRuntime::MakeView(passContext.CameraPosition, passContext.projectionMatrix);

	m_frame.occlusion = settings.occlusionCulling &&
		m_state.EnsureVisibility(device, gpu.SourceRevision(), gpu.InstanceCount());
	if(!settings.occlusionCulling){
		m_state.InvalidateHistory();
	}
	m_state.Counters().Ensure(device);
	m_state.Counters().Clear(deviceContext);

	gpu.ResetFrameTelemetry();
	gpu.ResetArgs(deviceContext);
	gpu.ArmShadowFrame(packetBuffer.Generation());
	m_frame.dispatch.mode = m_frame.occlusion
		? StaticBatchGpuCullMode::OcclusionPhase1
		: StaticBatchGpuCullMode::FrustumOnly;
	m_frame.dispatch.argsRegion = 0;
	m_frame.dispatch.visibilityUav = m_frame.occlusion ? m_state.VisibilityUav() : nullptr;
	m_frame.dispatch.countersUav = m_state.Counters().Uav();
	if(m_frame.occlusion && m_state.hzbHistory){
		m_frame.dispatch.previousHzb = &m_state.Hzb();
		m_frame.dispatch.previousViewProjection = m_state.hzbViewProjection;
	}
	m_state.hzbHistory = false;                                  // この Frame の HZB ができたら立てる
	gpu.Dispatch(deviceContext, m_frame.dispatch);

	m_frame.uploadSystem = uploadSystem;
	m_frame.rhiDevice = rhiDevice;
	m_frame.generation = packetBuffer.Generation();
	m_frame.armed = true;
	m_frame.cpuMilliseconds += ElapsedMilliseconds(cpuStart);
}

void StaticBatchGpuDrivenView::DrawRegion(
	std::uint32_t region,
	ID3D11RenderTargetView* const* targets,
	std::uint32_t targetCount,
	ID3D11DepthStencilView* depth,
	ID3D11DepthStencilState* stencilState
){
	StaticBatchUploadSystem* uploadSystem = m_frame.uploadSystem;
	RHI::IRHIDevice* rhiDevice = m_frame.rhiDevice;
	if(!uploadSystem || !rhiDevice || !targets || !depth) return;
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();
	StaticBatchGpuCullingResources& gpu = uploadSystem->GetGpuCullingResources();

	RHI::CommandListCreateDesc commandDesc;
	commandDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> commandList = rhiDevice->CreateCommandList(commandDesc);
	RHI::IRHICommandQueue* queue = rhiDevice->GetQueue(RHI::CommandQueueType::Graphics);
	if(!commandList || !queue) return;

	// Same MRT set as the builtin GBuffer pass (slot 6 = Velocity when present).
	deviceContext->OMSetRenderTargets(targetCount, targets, depth);

	commandList->Begin();
	const bool pipelineBound = commandList->SetPipelineState(
		uploadSystem->GetPipelineResources().PipelineState()
	);
	Microsoft::WRL::ComPtr<ID3D11PixelShader> standardShader;
	bool graphShader = false;
	for(const DrawEntry& entry : m_frame.draws){
		if(!pipelineBound) break;
		if(!commandList->SetVertexBuffer(
				0, entry.geometry->VertexBuffer(), entry.geometry->VertexStride(), 0) ||
			!commandList->SetIndexBuffer(
				entry.geometry->IndexBuffer(), entry.geometry->IndexFormat(), 0)){
			continue;
		}
		ObjectInfo objectInfo{};
		objectInfo.SceneID = entry.sceneContextID;
		objectInfo.ObjectID = 0;
		objectInfo.ShaderID = entry.material.shaderID;
		graphics->SetStaticBatchObjectConstants(entry.material.material, entry.material.uv, objectInfo);
		deviceContext->OMSetDepthStencilState(
			stencilState,
			GBufferMaterialStencilRef(entry.material.shaderID)
		);
		ID3D11ShaderResourceView* diffuseTexture = entry.material.diffuseTexture;
		deviceContext->PSSetShaderResources(TextureSlot_Albedo, 1, &diffuseTexture);
		entry.material.surface.Apply(*graphics);
		if(entry.material.graph){
			if(!standardShader) deviceContext->PSGetShader(standardShader.GetAddressOf(), nullptr, nullptr);
			graphShader = MaterialGraphRuntime::Instance().Bind(*graphics, *entry.material.graph, materialgraphbase::StaticBatch);
		}
		if(!graphShader && standardShader && !entry.material.graph) deviceContext->PSSetShader(standardShader.Get(), nullptr, 0);
		gpu.DrawGroupIndirect(deviceContext, entry.groupIndex, region);
		if(graphShader){
			deviceContext->PSSetShader(standardShader.Get(), nullptr, 0);
			graphShader = false;
		}
	}
	gpu.UnbindInstanceStream(deviceContext);
	commandList->End();
	std::array<RHI::IRHICommandList*, 1> commandLists{commandList.get()};
	RHI::QueueSubmitDesc submitDesc;
	submitDesc.commandLists = commandLists;
	(void)queue->Submit(submitDesc);
}

bool StaticBatchGpuDrivenView::SubmitStaticBatches(const GBufferStaticBatchSubmitContext& context){
	if(!m_frame.armed || !context.packets || !context.replacements ||
		m_frame.generation != context.packets->Generation()){
		m_frame.armed = false;
		m_state.lastFrameUsedGpuPath = false;
		m_state.lastFrameUsedOcclusion = false;
		m_state.lastIndirectDrawCount = 0;
		return false;
	}
	const auto cpuStart = Clock::now();
	DrawRegion(0, context.targets, context.targetCount, context.depth, context.materialStencilWriteState);

	// Every instance of a GPU-managed group is owned by the GPU path, visible
	// or not; ordinary packets must skip all of them.
	m_stats = {};
	m_stats.eligibleGroupCount = m_frame.draws.size();
	const StaticBatchInstanceDataBuffer& source = context.packets->StaticBatchInstances();
	const std::span<const std::size_t> packetIndices =
		context.packets->StaticBatchCache().PacketIndices();
	for(const DrawEntry& entry : m_frame.draws){
		const StaticBatchInstanceGroup& group = source.Groups()[entry.groupIndex];
		if(context.replacements->AddGroup(group, packetIndices)){
			++m_stats.submittedGroupCount;
			m_stats.submittedInstanceCount += group.instanceCount;
		}
	}
	m_frame.cpuMilliseconds += ElapsedMilliseconds(cpuStart);
	if(!m_frame.occlusion && !StaticBatchGpuCullingConfig::Settings().visualizeHzb){
		Finish();
	}
	return true;
}

void StaticBatchGpuDrivenView::BuildHzb(
	ID3D11ShaderResourceView* depthSrv,
	ID3D11Texture2D* hzbTexture,
	std::uint32_t viewWidth,
	std::uint32_t viewHeight
){
	m_frame.hzbBuilt = false;
	if(!m_frame.armed || !m_frame.uploadSystem || !hzbTexture || !depthSrv) return;
	const auto cpuStart = Clock::now();
	ID3D11Device* device = m_context->graphics->GetDevice();
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	StaticBatchHzb& hzb = m_state.Hzb();
	if(hzb.Attach(device, hzbTexture, viewWidth, viewHeight)){
		m_frame.uploadSystem->GetGpuCullingResources().BuildHzb(deviceContext, depthSrv, hzb);
		m_frame.hzbBuilt = true;
		m_state.hzbHistory = true;
		m_state.hzbViewProjection = m_frame.dispatch.viewProjection;
	}
	m_frame.cpuMilliseconds += ElapsedMilliseconds(cpuStart);
	if(!m_frame.occlusion){
		// Visualization only (frustum-only mode).
		Finish();
	}
}

void StaticBatchGpuDrivenView::Phase2(
	ID3D11RenderTargetView* const* targets,
	std::uint32_t targetCount,
	ID3D11DepthStencilView* depth
){
	if(!m_frame.armed || !m_frame.occlusion) return;
	const auto cpuStart = Clock::now();
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	if(m_frame.hzbBuilt && m_gBuffer){
		StaticBatchGpuCullingResources& gpu = m_frame.uploadSystem->GetGpuCullingResources();
		m_frame.dispatch.mode = StaticBatchGpuCullMode::OcclusionPhase2;
		m_frame.dispatch.argsRegion = 1;
		m_frame.dispatch.hzb = &m_state.Hzb();
		gpu.Dispatch(deviceContext, m_frame.dispatch);
		DrawRegion(1, targets, targetCount, depth, m_gBuffer->MaterialStencilWriteState());
		RestoreGBufferPipeline(deviceContext);
		m_state.lastFrameUsedOcclusion = true;
	}else{
		// No HZB this frame: nothing can be proven visible, so the history
		// must not keep marking instances invisible.
		m_state.InvalidateHistory();
	}
	m_frame.cpuMilliseconds += ElapsedMilliseconds(cpuStart);
	Finish();
}

void StaticBatchGpuDrivenView::RestoreGBufferPipeline(ID3D11DeviceContext* context){
	// Leave the state the builtin GBuffer pass leaves behind: later passes
	// (shadow ordinary casters) rely on the regular VS / input layout rather
	// than the StaticBatch instanced ones.
	if(m_gBuffer->m_GBufferVertexShader){
		context->VSSetShader(m_gBuffer->m_GBufferVertexShader->m_VertexShader.Get(), nullptr, 0);
		context->IASetInputLayout(m_gBuffer->m_GBufferVertexShader->m_VertexLayout.Get());
	}
	if(m_gBuffer->m_GBufferPixelShader){
		context->PSSetShader(m_gBuffer->m_GBufferPixelShader->m_PixelShader.Get(), nullptr, 0);
	}
	if(m_gBuffer->sampler){
		context->PSSetSamplers(0, 1, &m_gBuffer->sampler);
	}
	context->OMSetDepthStencilState(m_gBuffer->MaterialStencilWriteState(), 0);
	m_context->renderer->GetGraphicsContext()->SetDepthMode(DepthMode::Write);
}

void StaticBatchGpuDrivenView::Finish(){
	if(!m_frame.armed) return;
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	StaticBatchGpuCullingResources& gpu = m_frame.uploadSystem->GetGpuCullingResources();
	const StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	if(settings.visualizeHzb && m_frame.hzbBuilt){
		gpu.VisualizeHzb(
			deviceContext,
			m_state.Hzb(),
			static_cast<std::uint32_t>((std::max)(0, settings.visualizeHzbMip))
		);
	}
	m_state.Counters().Resolve(deviceContext, m_frame.generation);
	gpu.Clusters().ReadCounters(deviceContext);
	m_state.lastFrameUsedGpuPath = true;
	m_state.lastIndirectDrawCount = gpu.Telemetry().indirectDrawCount;
	m_state.lastCpuSubmitMilliseconds = m_frame.cpuMilliseconds;
	m_frame.armed = false;
	LogStats();
}

void StaticBatchGpuDrivenView::LogStats(){
	if(!StaticBatchGpuCullingConfig::StatsLoggingEnabled()) return;
	m_statsCpuAccumulator += m_state.lastCpuSubmitMilliseconds;
	if(++m_statsFrameCount % 30 != 0) return;
	const StaticBatchGpuCullCounters& counters = m_state.Counters().Latest();
	std::fprintf(
		stderr,
		"[StaticBatchCulling] view=%s path=gpu occlusion=%d frames=%llu "
		"staticCpuMsAvg=%.4f submittedInstances=%zu indirectDraws=%zu "
		"gpuTested=%u gpuFrustumCulled=%u gpuOcclusionCulled=%u gpuDrawn=%u\n",
		m_name.c_str(),
		m_state.lastFrameUsedOcclusion ? 1 : 0,
		static_cast<unsigned long long>(m_statsFrameCount),
		m_statsCpuAccumulator / 30.0,
		m_stats.submittedInstanceCount,
		m_state.lastIndirectDrawCount,
		counters.tested,
		counters.frustumCulled,
		counters.occlusionCulled,
		counters.Drawn()
	);
	if(const StaticBatchClusterCounters& c = m_frame.uploadSystem->GetGpuCullingResources().Clusters().Counters(); c.clusters > 0){
		std::fprintf(stderr, "[MeshClusters] view=%s pages=%u clusters=%u triangles=%u hiddenFirst=%u%s\n",
			m_name.c_str(), c.pages, c.clusters, c.triangles, c.hiddenClusters, c.overflowed ? " OVERFLOW" : "");
	}
	std::fflush(stderr);
	m_statsCpuAccumulator = 0.0;
}

void StaticBatchGpuDrivenView::Release() noexcept {
	m_frame = {};
	m_state.Release();
}

namespace StaticBatchGpuDriven {

StaticBatchGpuDrivenView* AcquireView(
	const std::string& name,
	SceneManagerContext* context,
	RenderSystem* renderSystem,
	GBufferPass* gBuffer
){
	auto& views = Views();
	auto found = views.find(name);
	if(found == views.end()){
		found = views.emplace(
			name,
			std::make_unique<StaticBatchGpuDrivenView>(name, context, renderSystem, gBuffer)
		).first;
	}else{
		found->second->Rebind(context, renderSystem, gBuffer);
	}
	return found->second.get();
}

const StaticBatchGpuDrivenView* FindView(const std::string& name) noexcept {
	auto& views = Views();
	auto found = views.find(name);
	return found == views.end() ? nullptr : found->second.get();
}

void ReleaseViews() noexcept {
	for(auto& [name, view] : Views()){
		if(view) view->Release();
	}
	Views().clear();
}

} // namespace StaticBatchGpuDriven
