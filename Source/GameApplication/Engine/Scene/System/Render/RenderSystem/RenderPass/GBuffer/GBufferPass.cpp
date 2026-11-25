#include "GBufferPass.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "../RenderPassContext.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"
#include "Graphics/RHI/RHIService.h"
#include "Registry/systemRegistry.h"
#include "Resources/resourceService.h"
#include "Resources/Data/shaderData.h"
#include "Component/materialComponent.h"
#include "System/Render/Culling/CullingVisibilityBuilder.h"
#include "System/Render/Culling/RenderPacketViewCulling.h"
#include "System/Render/RenderSystem/Renderable/Model/RenderableModel.h"
#include "System/Render/RenderSystem/Renderable/Terrain/RenderableTerrain.h"
#include "System/Render/RenderSystem/Renderable/Wave/RenderableWave.h"
#include "System/Render/RenderSystem/Renderable/BillBoard/RenderableBillBoard.h"
#include "Config/configSystem.h"
#include "System/Render/StaticBatch/StaticBatchD3D11GBufferTargetBinding.h"
#include "System/Render/StaticBatch/StaticBatchDrawSubmission.h"
#include "System/Render/StaticBatch/StaticBatchModelMaterialResolver.h"
#include "System/Render/StaticBatch/StaticBatchPacketReplacementSet.h"
#include "System/Render/StaticBatch/StaticBatchUploadSystem.h"

namespace {

constexpr UINT MaterialStencilReadWriteMask = 0xffu;

UINT ResolveMaterialStencilRef(std::uint64_t materialKey) noexcept {
	return static_cast<UINT>(materialKey & MaterialStencilReadWriteMask);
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

void HashViewRevision(std::uint64_t& hash, std::uint64_t value) noexcept {
	hash ^= value + 0x9e3779b97f4a7c15ull +
		(hash << 6) + (hash >> 2);
}

std::uint64_t MakeStaticBatchViewRevision(
	const CullingVisibilitySet& visibility,
	const RenderPacketCullingView& view
) noexcept {
	std::uint64_t hash = visibility.FrameSerial();
	HashViewRevision(hash, view.camera.GetPackedValue());
	HashViewRevision(hash, static_cast<std::uint64_t>(view.kind));
	HashViewRevision(hash, view.instanceID);
	return hash == 0 ? 1 : hash;
}

struct StaticBatchVisibleStoragePolicy {
	std::size_t reserveCount = 0;
	bool allowRuntimeGrowth = true;
	bool valid = true;
};

StaticBatchVisibleStoragePolicy ResolveVisibleStoragePolicy(
	std::span<const StaticBatchInstanceGroup> groups,
	std::span<const RenderPacket> packets
) noexcept {
	StaticBatchVisibleStoragePolicy policy;
	std::vector<SceneContext*> scenes;
	scenes.reserve(groups.size());

	for(const StaticBatchInstanceGroup& group : groups){
		if(group.representativePacketIndex >= packets.size()){
			policy.valid = false;
			return policy;
		}

		SceneContext* context =
			packets[group.representativePacketIndex].bindings.sceneContext;
		if(!context){
			policy.valid = false;
			return policy;
		}
		if(std::find(scenes.begin(), scenes.end(), context) != scenes.end()){
			continue;
		}
		scenes.push_back(context);

		const std::size_t reserve =
			static_cast<std::size_t>(context->storageConfig.staticBatchReserve);
		if(reserve >
			(std::numeric_limits<std::size_t>::max)() - policy.reserveCount){
			policy.valid = false;
			return policy;
		}
		policy.reserveCount += reserve;
		policy.allowRuntimeGrowth =
			policy.allowRuntimeGrowth &&
			context->storageConfig.allowRuntimeGrowth;
	}
	return policy;
}

} // namespace

void GBufferPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context){
	m_renderSystem = renderSystem;
	m_context = context;
	m_GBufferVertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\commonVS.cso");
	m_GBufferPixelShader = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\GBufferPS.cso");

	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	context->graphics->GetDevice()->CreateSamplerState(&samplerDesc, &sampler);

	D3D11_DEPTH_STENCIL_DESC stencilDesc{};
	stencilDesc.DepthEnable = TRUE;
	stencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	stencilDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
	stencilDesc.StencilEnable = TRUE;
	stencilDesc.StencilReadMask = MaterialStencilReadWriteMask;
	stencilDesc.StencilWriteMask = MaterialStencilReadWriteMask;
	stencilDesc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
	stencilDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
	stencilDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
	stencilDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
	stencilDesc.BackFace = stencilDesc.FrontFace;
	context->graphics->GetDevice()->CreateDepthStencilState(
		&stencilDesc,
		m_materialStencilWriteState.ReleaseAndGetAddressOf()
	);

	const Vector2 size(
		static_cast<float>(context->graphics->m_width),
		static_cast<float>(context->graphics->m_height)
	);
	pRenderTargets.clear();
	pRenderTargets.resize(GBufferSlot_Max);
	pRenderTargets[GBufferSlot_Albedo] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR_NO_DSV);
	pRenderTargets[GBufferSlot_Normal] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR_NO_DSV);
	pRenderTargets[GBufferSlot_Position] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR_NO_DSV);
	pRenderTargets[GBufferSlot_Material] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR_NO_DSV);
	pRenderTargets[GBufferSlot_Emissive] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR_NO_DSV);
	pRenderTargets[GBufferSlot_Param] = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_UINT4);
	pDepthTarget = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_DEPTH);

	renderables.clear();
	renderables.push_back(renderSystem->GetRenderable<RenderableModel>());
	renderables.push_back(renderSystem->GetRenderable<RenderableTerrain>());
	renderables.push_back(renderSystem->GetRenderable<RenderableWave>());
	renderables.push_back(renderSystem->GetRenderable<RenderableBillBoard>());
}

void GBufferPass::Finalize(){
	if(m_context && m_context->graphics){
		RHI::RenderHardwareInterfaceService* rhiService =
			m_context->graphics->GetRHIService();
		RHI::IRHIDevice* rhiDevice = rhiService
			? rhiService->GetDevice()
			: nullptr;
		if(rhiDevice){
			m_staticBatchVisibleGpuInstances.Release(*rhiDevice);
		}
	}
	m_staticBatchGpuView.Release();
	m_materialStencilWriteState.Reset();
	m_staticBatchVisibleInstances.Reset();
	m_staticBatchTelemetry.Reset();
	m_GBufferPixelShader.reset();
	m_GBufferVertexShader.reset();
	if(sampler){ sampler->Release(); sampler = nullptr; }
	for(RenderTarget* target : pRenderTargets){ delete target; }
	pRenderTargets.clear();
	delete pDepthTarget;
	pDepthTarget = nullptr;
}

void GBufferPass::Execute(const RenderPassContext& context){
	m_staticBatchTelemetry.Reset();

	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();

	auto bindRegularPipeline = [&](){
		deviceContext->VSSetShader(m_GBufferVertexShader->m_VertexShader.Get(), nullptr, 0);
		deviceContext->IASetInputLayout(m_GBufferVertexShader->m_VertexLayout.Get());
		deviceContext->PSSetShader(m_GBufferPixelShader->m_PixelShader.Get(), nullptr, 0);
		if(sampler){
			deviceContext->PSSetSamplers(0, 1, &sampler);
		}
	};
	bindRegularPipeline();
	graphics->SetBlendMode(BlendMode::None);

	float clearColor[4] = {0, 0, 0, 0};

	// [M-1修正] Param(UINT4)のSceneID / ObjectIDチャンネルは0ではなく
	// 無効ID sentinelでClearし、背景PixelのPickを明示的な無効値で弾く。
	// （0は「Entity index 0 / SceneContext ID 0が予約済み」という暗黙依存だった）
	// ShaderID / MaterialFlagsは既存契約（0 = 無効）を維持する。
	// 整数フォーマットへのClearRenderTargetViewはfloat値が変換・クランプされるため、
	// float(0xFFFFFFFF) = 2^32はUINT最大値0xFFFFFFFFへ確定する。
	const float paramClearColor[4] = {
		static_cast<float>(GBufferParam_InvalidID), // SceneID
		static_cast<float>(GBufferParam_InvalidID), // ObjectID
		0.0f,                                       // ShaderID (0 = 無効)
		0.0f                                        // MaterialFlags
	};
	for(int index = 0; index < GBufferSlot_Max; ++index){
		pRenderTargets[index]->Resize(context.screenSize, m_context->graphics);
		const float* slotClearColor =
			(index == GBufferSlot_Param) ? paramClearColor : clearColor;
		deviceContext->ClearRenderTargetView(
			pRenderTargets[index]->rtv.Get(),
			slotClearColor
		);
	}
	pDepthTarget->Resize(context.screenSize, m_context->graphics);
	deviceContext->ClearDepthStencilView(
		pDepthTarget->dsv.Get(),
		D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
		1.0f,
		0
	);

	ID3D11RenderTargetView* targets[GBufferSlot_Max];
	for(int index = 0; index < GBufferSlot_Max; ++index){
		targets[index] = pRenderTargets[index]->rtv.Get();
	}
	deviceContext->OMSetRenderTargets(GBufferSlot_Max, targets, pDepthTarget->dsv.Get());
	deviceContext->OMSetDepthStencilState(m_materialStencilWriteState.Get(), 0);

	RenderPassContext passContext = context;
	passContext.passPhase = RenderPhase::PHASE_GBUFFER;
	passContext.renderLayerVisibility[RenderLayer::SortTransparent3D] = false;
	passContext.renderLayerVisibility[RenderLayer::Transparent3D] = false;
	passContext.renderLayerVisibility[RenderLayer::OverlayUI] = false;

	graphics->SetPerCameraConstants(
		context.CameraPosition,
		context.viewMatrix,
		context.projectionMatrix
	);

	D3D11_VIEWPORT viewport{};
	viewport.Width = context.screenSize.x;
	viewport.Height = context.screenSize.y;
	viewport.MinDepth = 0.0f;
	viewport.MaxDepth = 1.0f;
	deviceContext->RSSetViewports(1, &viewport);

	const RenderPacketFrameBuffer& packetBuffer = m_renderSystem->GetRenderPacketBuffer();
	if(!packetBuffer.IsReady()) return;

	const StaticBatchInstanceDataBuffer& staticSource =
		packetBuffer.StaticBatchInstances();
	m_staticBatchTelemetry.sourceRevision = staticSource.SourceRevision();
	m_staticBatchTelemetry.candidateGroupCount = staticSource.Groups().size();

	StaticBatchPacketReplacementSet replacements;
	replacements.Begin(packetBuffer.Packets().size());

	auto submitStaticGroups = [&](){
		if(!m_context->sceneManager || !m_context->graphics ||
			pRenderTargets.size() !=
				StaticBatchD3D11GBufferTargetBinding::ColorTargetCount ||
			!pDepthTarget){
			++m_staticBatchTelemetry.targetBindingFailureCount;
			return;
		}

		SystemRegistry* registry =
			m_context->sceneManager->GetSystemRegistry();
		StaticBatchUploadSystem* uploadSystem = registry
			? registry->GetSystem<StaticBatchUploadSystem>()
			: nullptr;
		if(!uploadSystem || !uploadSystem->IsPipelineReady()){
			return;
		}

		RHI::RenderHardwareInterfaceService* rhiService =
			m_context->graphics->GetRHIService();
		RHI::IRHIDevice* rhiDevice = rhiService
			? rhiService->GetDevice()
			: nullptr;
		if(!rhiDevice ||
			rhiDevice->GetBackendType() != RHI::BackendType::Direct3D11){
			return;
		}

		const StaticBatchPacketCache& packetCache =
			packetBuffer.StaticBatchCache();
		if(!staticSource.IsValid() || staticSource.IsOverflowed() ||
			!packetCache.IsValid() || packetCache.IsOverflowed()){
			return;
		}

		const StaticBatchVisibleStoragePolicy storagePolicy =
			ResolveVisibleStoragePolicy(
				staticSource.Groups(),
				packetBuffer.Packets()
			);
		if(!storagePolicy.valid){
			++m_staticBatchTelemetry.visibilitySelectionFailureCount;
			return;
		}

		RenderPacketCullingView cullingView;
		cullingView.camera = passContext.cameraData.ref.GetEntityID();
		cullingView.kind = passContext.cullingViewKind;
		cullingView.instanceID = passContext.cullingViewInstanceID;
		cullingView.viewProjection =
			passContext.viewMatrix * passContext.projectionMatrix;

		const CullingVisibilitySet& visibility =
			m_renderSystem->GetCullingVisibility();
		const std::uint64_t viewRevision =
			MakeStaticBatchViewRevision(visibility, cullingView);
		m_staticBatchVisibleInstances.Reserve(
			storagePolicy.reserveCount,
			storagePolicy.reserveCount
		);
		if(!m_staticBatchVisibleInstances.Build(
			staticSource.Groups(),
			staticSource.Instances(),
			packetCache.PacketIndices(),
			staticSource.SourceRevision(),
			viewRevision,
			storagePolicy.allowRuntimeGrowth,
			[&](
				const StaticBatchInstanceData& instance,
				std::size_t
			){
				SceneContext* sceneContext =
					m_context->sceneManager->GetContextFromID(
						instance.sceneContextID
					);
				if(!sceneContext || !sceneContext->component ||
					instance.entityIndex == 0){
					return false;
				}
				const Entity entity(
					instance.entityIndex,
					instance.entityGeneration
				);
				const CullingViewKey viewKey =
					RenderPacketViewCulling::MakeViewKey(
						instance.sceneContextID,
						cullingView
					);
				return CullingVisibilityBuilder::ShouldRender(
					visibility,
					viewKey,
					entity,
					*sceneContext->component
				);
			}
		)){
			++m_staticBatchTelemetry.visibilitySelectionFailureCount;
			return;
		}

		const StaticBatchVisibleInstanceBufferTelemetry visibilityTelemetry =
			m_staticBatchVisibleInstances.Telemetry();
		m_staticBatchTelemetry.visibleInstanceCount =
			visibilityTelemetry.visibleInstanceCount;
		m_staticBatchTelemetry.culledInstanceCount =
			visibilityTelemetry.culledInstanceCount;
		m_staticBatchTelemetry.culledGroupCount =
			visibilityTelemetry.allCulledGroupCount;
		m_staticBatchTelemetry.compactedMixedGroupCount =
			visibilityTelemetry.mixedGroupCount;
		if(m_staticBatchVisibleInstances.Instances().empty()) return;
		if(!m_staticBatchVisibleGpuInstances.Reserve(
			*rhiDevice,
			storagePolicy.reserveCount
		)){
			++m_staticBatchTelemetry.drawFailureCount;
			return;
		}

		std::array<
			ID3D11RenderTargetView*,
			StaticBatchD3D11GBufferTargetBinding::ColorTargetCount
		> staticTargets{};
		for(std::size_t index = 0; index < staticTargets.size(); ++index){
			staticTargets[index] = pRenderTargets[index]->rtv.Get();
		}

		StaticBatchD3D11GBufferTargetBinding targetBinding;
		if(!targetBinding.Resolve(
			m_context->graphics->GetDevice(),
			staticTargets,
			pDepthTarget->dsv.Get()
		) || !targetBinding.Bind(deviceContext)){
			++m_staticBatchTelemetry.targetBindingFailureCount;
			return;
		}
		deviceContext->OMSetDepthStencilState(m_materialStencilWriteState.Get(), 0);

		RHI::CommandListCreateDesc commandDesc;
		commandDesc.queueType = RHI::CommandQueueType::Graphics;
		std::unique_ptr<RHI::IRHICommandList> commandList =
			rhiDevice->CreateCommandList(commandDesc);
		if(!commandList){
			++m_staticBatchTelemetry.drawFailureCount;
			return;
		}

		const std::span<const StaticBatchInstanceGroup> groups =
			m_staticBatchVisibleInstances.Groups();
		const std::span<const std::size_t> sourceGroupIndices =
			m_staticBatchVisibleInstances.SourceGroupIndices();
		const std::span<const std::size_t> packetIndices =
			m_staticBatchVisibleInstances.PacketIndices();
		if(sourceGroupIndices.size() != groups.size()){
			++m_staticBatchTelemetry.visibilitySelectionFailureCount;
			return;
		}

		std::vector<std::size_t> submittedGroups;
		submittedGroups.reserve(groups.size());

		commandList->Begin();
		const bool uploadSucceeded =
			m_staticBatchVisibleGpuInstances.Upload(
				*rhiDevice,
				*commandList,
				m_staticBatchVisibleInstances.Instances(),
				m_staticBatchVisibleInstances.SelectionRevision(),
				storagePolicy.allowRuntimeGrowth
			);
		if(!uploadSucceeded){
			commandList->End();
			++m_staticBatchTelemetry.drawFailureCount;
			return;
		}
		m_staticBatchTelemetry.instanceUploadReady = true;

		for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
			const StaticBatchInstanceGroup& group = groups[groupIndex];
			if(group.instanceCount < 2){
				++m_staticBatchTelemetry.singleInstanceFallbackCount;
				continue;
			}
			if(group.instanceCount >
					static_cast<std::size_t>((std::numeric_limits<std::uint32_t>::max)()) ||
				group.firstInstance >
					static_cast<std::size_t>((std::numeric_limits<std::uint32_t>::max)()) ||
				!IsPacketRangeValid(
					group,
					packetIndices,
					packetBuffer.Packets().size()
				)){
				++m_staticBatchTelemetry.packetRangeFallbackCount;
				continue;
			}

			const int layerIndex = static_cast<int>(group.key.layer);
			if(static_cast<unsigned>(layerIndex) >=
				static_cast<unsigned>(RenderLayer::MaxRenderLayer) ||
				!passContext.renderLayerVisibility[layerIndex]){
				++m_staticBatchTelemetry.layerFallbackCount;
				continue;
			}

			const std::size_t sourceGroupIndex = sourceGroupIndices[groupIndex];
			const StaticBatchD3D11GeometryBinding* geometry =
				uploadSystem->GetGeometryBindingCache().FindByGroupIndex(
					sourceGroupIndex
				);
			if(!geometry || !geometry->IsReady() ||
				geometry->GeometryResourceKey() != group.key.geometryKey){
				++m_staticBatchTelemetry.geometryFallbackCount;
				continue;
			}

			const StaticBatchModelMaterialResolveResult material =
				StaticBatchModelMaterialResolver::Resolve(
					group,
					packetBuffer.Packets()
				);
			if(!material.IsEligible()){
				++m_staticBatchTelemetry.materialFallbackCount;
				continue;
			}

			ObjectInfo objectInfo{};
			objectInfo.SceneID = group.sceneContextID;
			objectInfo.ObjectID = 0;
			objectInfo.ShaderID = material.state.shaderID;
			graphics->SetStaticBatchObjectConstants(
				material.state.material,
				material.state.uv,
				objectInfo
			);
			deviceContext->OMSetDepthStencilState(
				m_materialStencilWriteState.Get(),
				ResolveMaterialStencilRef(material.state.shaderID)
			);

			ID3D11ShaderResourceView* diffuseTexture =
				material.state.diffuseTexture;
			deviceContext->PSSetShaderResources(
				TextureSlot_Albedo,
				1,
				&diffuseTexture
			);

			StaticBatchDrawSubmissionDesc draw;
			draw.pipeline =
				uploadSystem->GetPipelineResources().PipelineState();
			draw.vertexBuffer = geometry->VertexBuffer();
			draw.indexBuffer = geometry->IndexBuffer();
			draw.instanceBuffer = m_staticBatchVisibleGpuInstances.Buffer();
			draw.vertexStride = geometry->VertexStride();
			draw.indexFormat = geometry->IndexFormat();
			draw.indexCount = geometry->IndexCount();
			draw.instanceCount =
				static_cast<std::uint32_t>(group.instanceCount);
			draw.firstInstance =
				static_cast<std::uint32_t>(group.firstInstance);
			if(!SubmitStaticBatchDraw(*commandList, draw)){
				++m_staticBatchTelemetry.drawFailureCount;
				continue;
			}

			submittedGroups.push_back(groupIndex);
		}
		commandList->End();

		if(submittedGroups.empty()) return;
		RHI::IRHICommandQueue* queue =
			rhiDevice->GetQueue(RHI::CommandQueueType::Graphics);
		if(!queue){
			++m_staticBatchTelemetry.queueFailureCount;
			return;
		}

		std::array<RHI::IRHICommandList*, 1> commandLists{
			commandList.get()
		};
		RHI::QueueSubmitDesc submitDesc;
		submitDesc.commandLists = commandLists;
		if(!queue->Submit(submitDesc)){
			++m_staticBatchTelemetry.queueFailureCount;
			return;
		}

		for(const std::size_t groupIndex : submittedGroups){
			const StaticBatchInstanceGroup& group = groups[groupIndex];
			if(replacements.AddGroup(group, packetIndices)){
				++m_staticBatchTelemetry.submittedGroupCount;
				m_staticBatchTelemetry.submittedInstanceCount +=
					group.instanceCount;
			}
		}
	};

	auto restoreOrdinaryState = [&](){
		bindRegularPipeline();
		deviceContext->OMSetRenderTargets(GBufferSlot_Max, targets, pDepthTarget->dsv.Get());
		deviceContext->OMSetDepthStencilState(m_materialStencilWriteState.Get(), 0);
	};

	auto drawOrdinaryPackets = [&](){
		for(std::size_t packetIndex = 0;
			packetIndex < packetBuffer.Packets().size();
			++packetIndex){
			if(replacements.Contains(packetIndex)) continue;
			const RenderPacket& packet = packetBuffer.Packets()[packetIndex];
			if(!HasRenderPacketPass(packet.passMask, RenderPacketPassMask::GBuffer)) continue;
			if(!m_renderSystem->ShouldRenderPacket(passContext, packet)) continue;
			if(packet.bindings.material &&
				packet.bindings.material->Material.BaseColor.w < 0.999f){
				continue;
			}

			const int layerIndex = static_cast<int>(packet.layer);
			if(static_cast<unsigned>(layerIndex) >=
				static_cast<unsigned>(RenderLayer::MaxRenderLayer)){
				continue;
			}
			if(!passContext.renderLayerVisibility[layerIndex]) continue;

			IRenderable* renderable =
				m_renderSystem->GetRenderableForPacketKind(packet.kind);
			if(!renderable) continue;

			ObjectInfo objectInfo;
			objectInfo.SceneID = packet.sceneContextID;
			objectInfo.ObjectID = packet.entity;
			objectInfo.ShaderID = static_cast<int>(packet.materialKey);
			m_context->graphics->StageObjectInfo(objectInfo);
			deviceContext->OMSetDepthStencilState(
				m_materialStencilWriteState.Get(),
				ResolveMaterialStencilRef(packet.materialKey)
			);
			renderable->Execute(passContext, packet);
		}
	};

	// ===================================================================
	// [GPU-driven StaticBatch] isolated insertion point (gpu-culling).
	// GPU path: phase-1 static draws -> ordinary packets -> HZB -> phase-2
	// static draws, all inside ExecuteGpuDrivenStaticBatch. When it returns
	// false (toggle off, shaders/pipeline unavailable) the CPU path below
	// runs unchanged. Move to the render-graph pass registration contract
	// once it lands on feature/hub-platform.
	// ===================================================================
	if(!ExecuteGpuDrivenStaticBatch(
		passContext,
		packetBuffer,
		replacements,
		restoreOrdinaryState,
		drawOrdinaryPackets
	)){
		const auto cpuStart = std::chrono::steady_clock::now();
		submitStaticGroups();
		m_staticBatchCpuMilliseconds = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - cpuStart
		).count();
		restoreOrdinaryState();
		drawOrdinaryPackets();
	}

	if(StaticBatchGpuCullingConfig::StatsLoggingEnabled()){
		m_statsCpuAccumulator += m_staticBatchCpuMilliseconds;
		if(++m_statsFrameCount % 120 == 0){
			const StaticBatchGpuCullCounters& counters =
				m_staticBatchGpuView.Counters().Latest();
			std::fprintf(
				stderr,
				"[StaticBatchCulling] view=%s path=%s occlusion=%d frames=%llu "
				"staticCpuMsAvg=%.4f submittedInstances=%zu indirectDraws=%zu "
				"gpuTested=%u gpuFrustumCulled=%u gpuOcclusionCulled=%u gpuDrawn=%u\n",
				context.cullingViewKind == CullingViewKind::Editor ? "editor" : "player",
				m_staticBatchGpuView.lastFrameUsedGpuPath ? "gpu" : "cpu",
				m_staticBatchGpuView.lastFrameUsedOcclusion ? 1 : 0,
				static_cast<unsigned long long>(m_statsFrameCount),
				m_statsCpuAccumulator / 120.0,
				m_staticBatchTelemetry.submittedInstanceCount,
				m_staticBatchGpuView.lastIndirectDrawCount,
				counters.tested,
				counters.frustumCulled,
				counters.occlusionCulled,
				counters.Drawn()
			);
			std::fflush(stderr);
			m_statsCpuAccumulator = 0.0;
		}
	}

	graphics->SetDepthMode(DepthMode::Write);
}

bool GBufferPass::ExecuteGpuDrivenStaticBatch(
	const RenderPassContext& passContext,
	const RenderPacketFrameBuffer& packetBuffer,
	StaticBatchPacketReplacementSet& replacements,
	const std::function<void()>& restoreOrdinaryState,
	const std::function<void()>& drawOrdinaryPackets
){
	m_staticBatchGpuView.lastFrameUsedGpuPath = false;
	m_staticBatchGpuView.lastFrameUsedOcclusion = false;
	m_staticBatchGpuView.lastIndirectDrawCount = 0;

	StaticBatchGpuCullingConfig::EnsureInitialized(m_context->config);
	const StaticBatchGpuCullingSettings& settings =
		StaticBatchGpuCullingConfig::Settings();
	if(!settings.gpuCulling) return false;

	const auto cpuStart = std::chrono::steady_clock::now();
	double ordinaryMilliseconds = 0.0;

	// --- Prerequisites (same as the CPU path) ------------------------------
	if(!m_context->sceneManager || !m_context->graphics || !pDepthTarget ||
		!pDepthTarget->srv ||
		pRenderTargets.size() != StaticBatchD3D11GBufferTargetBinding::ColorTargetCount){
		return false;
	}
	SystemRegistry* registry = m_context->sceneManager->GetSystemRegistry();
	StaticBatchUploadSystem* uploadSystem = registry
		? registry->GetSystem<StaticBatchUploadSystem>()
		: nullptr;
	if(!uploadSystem || !uploadSystem->IsPipelineReady()) return false;
	RHI::RenderHardwareInterfaceService* rhiService =
		m_context->graphics->GetRHIService();
	RHI::IRHIDevice* rhiDevice = rhiService ? rhiService->GetDevice() : nullptr;
	if(!rhiDevice || rhiDevice->GetBackendType() != RHI::BackendType::Direct3D11){
		return false;
	}

	const StaticBatchInstanceDataBuffer& source = packetBuffer.StaticBatchInstances();
	const StaticBatchPacketCache& cache = packetBuffer.StaticBatchCache();
	if(!source.IsValid() || source.IsOverflowed() ||
		!cache.IsValid() || cache.IsOverflowed() ||
		cache.SourceRevision() != source.SourceRevision() ||
		cache.PacketIndices().size() != source.Instances().size() ||
		source.Instances().empty()){
		return false;
	}

	ID3D11Device* device = m_context->graphics->GetDevice();
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();
	StaticBatchGpuCullingResources& gpu = uploadSystem->GetGpuCullingResources();
	if(!gpu.Synchronize(
		device,
		deviceContext,
		packetBuffer,
		*m_context->sceneManager,
		uploadSystem->GetGeometryBindingCache())){
		return false;
	}

	// --- Eligible groups (per source group, visibility decided on GPU) ----
	struct GpuDrawEntry {
		std::size_t groupIndex = 0;
		const StaticBatchD3D11GeometryBinding* geometry = nullptr;
		StaticBatchModelMaterialState material;
	};
	const std::span<const StaticBatchInstanceGroup> groups = source.Groups();
	const std::span<const std::size_t> packetIndices = cache.PacketIndices();
	std::vector<GpuDrawEntry> draws;
	draws.reserve(groups.size());
	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		if(group.instanceCount < 2){
			++m_staticBatchTelemetry.singleInstanceFallbackCount;
			continue;
		}
		if(!IsPacketRangeValid(group, packetIndices, packetBuffer.Packets().size())){
			++m_staticBatchTelemetry.packetRangeFallbackCount;
			continue;
		}
		const int layerIndex = static_cast<int>(group.key.layer);
		if(static_cast<unsigned>(layerIndex) >=
				static_cast<unsigned>(RenderLayer::MaxRenderLayer) ||
			!passContext.renderLayerVisibility[layerIndex]){
			++m_staticBatchTelemetry.layerFallbackCount;
			continue;
		}
		const StaticBatchD3D11GeometryBinding* geometry =
			uploadSystem->GetGeometryBindingCache().FindByGroupIndex(groupIndex);
		if(!geometry || !geometry->IsReady() ||
			geometry->GeometryResourceKey() != group.key.geometryKey ||
			!gpu.IsGroupDrawable(groupIndex)){
			++m_staticBatchTelemetry.geometryFallbackCount;
			continue;
		}
		const StaticBatchModelMaterialResolveResult material =
			StaticBatchModelMaterialResolver::Resolve(group, packetBuffer.Packets());
		if(!material.IsEligible()){
			++m_staticBatchTelemetry.materialFallbackCount;
			continue;
		}
		draws.push_back({groupIndex, geometry, material.state});
	}
	if(draws.empty()) return false;

	std::array<ID3D11RenderTargetView*, StaticBatchD3D11GBufferTargetBinding::ColorTargetCount> staticTargets{};
	for(std::size_t index = 0; index < staticTargets.size(); ++index){
		staticTargets[index] = pRenderTargets[index]->rtv.Get();
	}
	StaticBatchD3D11GBufferTargetBinding targetBinding;
	if(!targetBinding.Resolve(device, staticTargets, pDepthTarget->dsv.Get())){
		++m_staticBatchTelemetry.targetBindingFailureCount;
		return false;
	}

	RHI::CommandListCreateDesc commandDesc;
	commandDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> commandList =
		rhiDevice->CreateCommandList(commandDesc);
	RHI::IRHICommandQueue* queue = rhiDevice->GetQueue(RHI::CommandQueueType::Graphics);
	if(!commandList || !queue){
		++m_staticBatchTelemetry.drawFailureCount;
		return false;
	}

	// --- View --------------------------------------------------------------
	RenderPacketCullingView cullingView;
	cullingView.camera = passContext.cameraData.ref.GetEntityID();
	cullingView.kind = passContext.cullingViewKind;
	cullingView.instanceID = passContext.cullingViewInstanceID;
	cullingView.viewProjection = passContext.viewMatrix * passContext.projectionMatrix;

	StaticBatchGpuCullDispatchDesc dispatch;
	StaticBatchGpuCulling::FillView(
		dispatch,
		RenderPacketViewCulling::BuildFrustum(cullingView),
		cullingView.viewProjection
	);

	StaticBatchGpuDrivenViewState& view = m_staticBatchGpuView;
	const std::uint32_t viewportWidth = static_cast<std::uint32_t>(passContext.screenSize.x);
	const std::uint32_t viewportHeight = static_cast<std::uint32_t>(passContext.screenSize.y);
	bool occlusion = settings.occlusionCulling &&
		view.EnsureVisibility(device, gpu.SourceRevision(), gpu.InstanceCount()) &&
		view.Hzb().Ensure(device, viewportWidth, viewportHeight);
	if(!settings.occlusionCulling){
		// History would be stale when occlusion is re-enabled.
		view.InvalidateHistory();
	}
	view.Counters().Ensure(device);
	view.Counters().Clear(deviceContext);

	gpu.ResetFrameTelemetry();
	gpu.ResetArgs(deviceContext);
	dispatch.mode = occlusion
		? StaticBatchGpuCullMode::OcclusionPhase1
		: StaticBatchGpuCullMode::FrustumOnly;
	dispatch.argsRegion = 0;
	dispatch.visibilityUav = occlusion ? view.VisibilityUav() : nullptr;
	dispatch.countersUav = view.Counters().Uav();
	gpu.Dispatch(deviceContext, dispatch);

	// --- Static draws for one args region -----------------------------------
	const RHI::PipelineStateHandle pipeline =
		uploadSystem->GetPipelineResources().PipelineState();
	auto drawRegion = [&](std::uint32_t region){
		if(!targetBinding.Bind(deviceContext)){
			++m_staticBatchTelemetry.targetBindingFailureCount;
			return;
		}
		commandList->Begin();
		bool pipelineBound = commandList->SetPipelineState(pipeline);
		for(const GpuDrawEntry& entry : draws){
			if(!pipelineBound) break;
			if(!commandList->SetVertexBuffer(
					0, entry.geometry->VertexBuffer(), entry.geometry->VertexStride(), 0) ||
				!commandList->SetIndexBuffer(
					entry.geometry->IndexBuffer(), entry.geometry->IndexFormat(), 0)){
				++m_staticBatchTelemetry.drawFailureCount;
				continue;
			}
			ObjectInfo objectInfo{};
			objectInfo.SceneID = groups[entry.groupIndex].sceneContextID;
			objectInfo.ObjectID = 0;
			objectInfo.ShaderID = entry.material.shaderID;
			graphics->SetStaticBatchObjectConstants(
				entry.material.material,
				entry.material.uv,
				objectInfo
			);
			deviceContext->OMSetDepthStencilState(
				m_materialStencilWriteState.Get(),
				ResolveMaterialStencilRef(entry.material.shaderID)
			);
			ID3D11ShaderResourceView* diffuseTexture = entry.material.diffuseTexture;
			deviceContext->PSSetShaderResources(TextureSlot_Albedo, 1, &diffuseTexture);
			gpu.DrawGroupIndirect(deviceContext, entry.groupIndex, region);
		}
		gpu.UnbindInstanceStream(deviceContext);
		commandList->End();
		std::array<RHI::IRHICommandList*, 1> commandLists{commandList.get()};
		RHI::QueueSubmitDesc submitDesc;
		submitDesc.commandLists = commandLists;
		if(!queue->Submit(submitDesc)){
			++m_staticBatchTelemetry.queueFailureCount;
		}
	};

	// Phase 1 (or the single frustum-only pass).
	drawRegion(0);

	// Every instance of a GPU-managed group is now owned by the GPU path,
	// visible or not; ordinary packets must skip all of them.
	for(const GpuDrawEntry& entry : draws){
		const StaticBatchInstanceGroup& group = groups[entry.groupIndex];
		if(replacements.AddGroup(group, packetIndices)){
			++m_staticBatchTelemetry.submittedGroupCount;
			m_staticBatchTelemetry.submittedInstanceCount += group.instanceCount;
		}
	}
	m_staticBatchTelemetry.instanceUploadReady = true;

	// Ordinary packets also act as occluders for phase 2.
	restoreOrdinaryState();
	const auto ordinaryStart = std::chrono::steady_clock::now();
	drawOrdinaryPackets();
	ordinaryMilliseconds = std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - ordinaryStart
	).count();

	if(occlusion){
		// Depth is read by the HZB build: unbind it as DSV first.
		deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		gpu.BuildHzb(deviceContext, pDepthTarget->srv.Get(), view.Hzb());

		dispatch.mode = StaticBatchGpuCullMode::OcclusionPhase2;
		dispatch.argsRegion = 1;
		dispatch.hzb = &view.Hzb();
		gpu.Dispatch(deviceContext, dispatch);
		drawRegion(1);
		view.lastFrameUsedOcclusion = true;
	}

	if(settings.visualizeHzb &&
		view.Hzb().Ensure(device, viewportWidth, viewportHeight)){
		if(!occlusion){
			deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
			gpu.BuildHzb(deviceContext, pDepthTarget->srv.Get(), view.Hzb());
		}
		gpu.VisualizeHzb(
			deviceContext,
			view.Hzb(),
			static_cast<std::uint32_t>((std::max)(0, settings.visualizeHzbMip))
		);
	}

	view.Counters().Resolve(deviceContext, packetBuffer.Generation());
	{
		// GPU counters arrive with a few frames of latency.
		const StaticBatchGpuCullCounters& counters = view.Counters().Latest();
		m_staticBatchTelemetry.visibleInstanceCount = counters.Drawn();
		m_staticBatchTelemetry.culledInstanceCount =
			counters.frustumCulled + counters.occlusionCulled;
	}
	view.lastFrameUsedGpuPath = true;
	view.lastIndirectDrawCount = gpu.Telemetry().indirectDrawCount;
	m_staticBatchTelemetry.pipelineReady = true;

	restoreOrdinaryState();
	const double totalMilliseconds = std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - cpuStart
	).count();
	m_staticBatchCpuMilliseconds = totalMilliseconds - ordinaryMilliseconds;
	view.lastCpuSubmitMilliseconds = m_staticBatchCpuMilliseconds;
	return true;
}
