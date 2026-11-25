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

	ID3D11RenderTargetView* targets[GBufferSlot_Max + 1] = {};
	for(int index = 0; index < GBufferSlot_Max; ++index){
		targets[index] = pRenderTargets[index]->rtv.Get();
	}
	UINT targetCount = GBufferSlot_Max;
	if(velocityRtv){
		const float zeroVelocity[4] = {0.0f, 0.0f, 0.0f, 0.0f};
		deviceContext->ClearRenderTargetView(velocityRtv, zeroVelocity);
		targets[kGBufferVelocitySlot] = velocityRtv;
		targetCount = GBufferSlot_Max + 1;
	}
	deviceContext->OMSetRenderTargets(targetCount, targets, pDepthTarget->dsv.Get());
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
		deviceContext->OMSetRenderTargets(targetCount, targets, pDepthTarget->dsv.Get());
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

	// [GPU-driven StaticBatch] Armed by the GpuCulling render feature
	// (Features/GpuCulling, BeforeGBuffer) for this view and frame. Phase-1
	// indirect draws replace the CPU StaticBatch submission; phase 2 runs in
	// the feature's AfterGBuffer pass. Not armed (legacy frame path, toggle
	// off, resources unavailable) => the CPU path runs unchanged.
	if(m_gpuFrame.armed && DrawGpuDrivenPhase1(passContext, packetBuffer, replacements)){
		restoreOrdinaryState();
		drawOrdinaryPackets();
		if(!m_gpuFrame.occlusion &&
			!StaticBatchGpuCullingConfig::Settings().visualizeHzb){
			FinishGpuDrivenFrame();
		}
	}else{
		m_gpuFrame.armed = false;
		m_staticBatchGpuView.lastFrameUsedGpuPath = false;
		m_staticBatchGpuView.lastFrameUsedOcclusion = false;
		m_staticBatchGpuView.lastIndirectDrawCount = 0;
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
		if(++m_statsFrameCount % 30 == 0){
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
				m_statsCpuAccumulator / 30.0,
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

// =======================================================================
// GPU-driven StaticBatch (driven by Features/GpuCulling/GpuCullingFeature)
// =======================================================================

void GBufferPass::BeginGpuDrivenStaticBatch(const RenderPassContext& context){
	m_gpuFrame = {};

	StaticBatchGpuCullingConfig::EnsureInitialized(m_context->config);
	const StaticBatchGpuCullingSettings& settings =
		StaticBatchGpuCullingConfig::Settings();
	if(!settings.gpuCulling) return;

	const auto cpuStart = std::chrono::steady_clock::now();

	if(!m_context->sceneManager || !m_context->graphics || !pDepthTarget ||
		pRenderTargets.size() != StaticBatchD3D11GBufferTargetBinding::ColorTargetCount){
		return;
	}
	SystemRegistry* registry = m_context->sceneManager->GetSystemRegistry();
	StaticBatchUploadSystem* uploadSystem = registry
		? registry->GetSystem<StaticBatchUploadSystem>()
		: nullptr;
	if(!uploadSystem || !uploadSystem->IsPipelineReady()) return;
	RHI::RenderHardwareInterfaceService* rhiService =
		m_context->graphics->GetRHIService();
	RHI::IRHIDevice* rhiDevice = rhiService ? rhiService->GetDevice() : nullptr;
	if(!rhiDevice || rhiDevice->GetBackendType() != RHI::BackendType::Direct3D11){
		return;
	}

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
		device,
		deviceContext,
		packetBuffer,
		*m_context->sceneManager,
		uploadSystem->GetGeometryBindingCache())){
		return;
	}

	// GBuffer excludes transparent / overlay layers (same as Execute).
	bool layerVisibility[RenderLayer::MaxRenderLayer];
	for(int layer = 0; layer < RenderLayer::MaxRenderLayer; ++layer){
		layerVisibility[layer] = context.renderLayerVisibility[layer];
	}
	layerVisibility[RenderLayer::SortTransparent3D] = false;
	layerVisibility[RenderLayer::Transparent3D] = false;
	layerVisibility[RenderLayer::OverlayUI] = false;

	const std::span<const StaticBatchInstanceGroup> groups = source.Groups();
	const std::span<const std::size_t> packetIndices = cache.PacketIndices();
	m_gpuFrame.draws.reserve(groups.size());
	for(std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex){
		const StaticBatchInstanceGroup& group = groups[groupIndex];
		if(group.instanceCount < 2) continue;
		if(!IsPacketRangeValid(group, packetIndices, packetBuffer.Packets().size())) continue;
		const int layerIndex = static_cast<int>(group.key.layer);
		if(static_cast<unsigned>(layerIndex) >=
				static_cast<unsigned>(RenderLayer::MaxRenderLayer) ||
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
		m_gpuFrame.draws.push_back({groupIndex, group.sceneContextID, geometry, material.state});
	}
	if(m_gpuFrame.draws.empty()) return;

	RenderPacketCullingView cullingView;
	cullingView.camera = context.cameraData.ref.GetEntityID();
	cullingView.kind = context.cullingViewKind;
	cullingView.instanceID = context.cullingViewInstanceID;
	cullingView.viewProjection = context.viewMatrix * context.projectionMatrix;
	StaticBatchGpuCulling::FillView(
		m_gpuFrame.dispatch,
		RenderPacketViewCulling::BuildFrustum(cullingView),
		cullingView.viewProjection
	);

	StaticBatchGpuDrivenViewState& view = m_staticBatchGpuView;
	m_gpuFrame.occlusion = settings.occlusionCulling &&
		view.EnsureVisibility(device, gpu.SourceRevision(), gpu.InstanceCount());
	if(!settings.occlusionCulling){
		view.InvalidateHistory();
	}
	view.Counters().Ensure(device);
	view.Counters().Clear(deviceContext);

	gpu.ResetFrameTelemetry();
	gpu.ResetArgs(deviceContext);
	gpu.ArmShadowFrame(packetBuffer.Generation());
	m_gpuFrame.dispatch.mode = m_gpuFrame.occlusion
		? StaticBatchGpuCullMode::OcclusionPhase1
		: StaticBatchGpuCullMode::FrustumOnly;
	m_gpuFrame.dispatch.argsRegion = 0;
	m_gpuFrame.dispatch.visibilityUav = m_gpuFrame.occlusion ? view.VisibilityUav() : nullptr;
	m_gpuFrame.dispatch.countersUav = view.Counters().Uav();
	gpu.Dispatch(deviceContext, m_gpuFrame.dispatch);

	m_gpuFrame.uploadSystem = uploadSystem;
	m_gpuFrame.rhiDevice = rhiDevice;
	m_gpuFrame.generation = packetBuffer.Generation();
	m_gpuFrame.armed = true;
	m_gpuFrame.cpuMilliseconds += std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - cpuStart
	).count();
}

bool GBufferPass::DrawGpuDrivenRegion(std::uint32_t region){
	StaticBatchUploadSystem* uploadSystem = m_gpuFrame.uploadSystem;
	RHI::IRHIDevice* rhiDevice = m_gpuFrame.rhiDevice;
	if(!uploadSystem || !rhiDevice) return false;
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	GraphicsContext* graphics = m_context->renderer->GetGraphicsContext();
	StaticBatchGpuCullingResources& gpu = uploadSystem->GetGpuCullingResources();

	RHI::CommandListCreateDesc commandDesc;
	commandDesc.queueType = RHI::CommandQueueType::Graphics;
	std::unique_ptr<RHI::IRHICommandList> commandList =
		rhiDevice->CreateCommandList(commandDesc);
	RHI::IRHICommandQueue* queue = rhiDevice->GetQueue(RHI::CommandQueueType::Graphics);
	if(!commandList || !queue){
		++m_staticBatchTelemetry.drawFailureCount;
		return false;
	}

	// GBuffer MRT (+ Velocity when the frame graph provides it) and depth.
	ID3D11RenderTargetView* targets[GBufferSlot_Max + 1] = {};
	for(int index = 0; index < GBufferSlot_Max; ++index){
		targets[index] = pRenderTargets[index]->rtv.Get();
	}
	UINT targetCount = GBufferSlot_Max;
	if(velocityRtv){
		targets[kGBufferVelocitySlot] = velocityRtv;
		targetCount = GBufferSlot_Max + 1;
	}
	deviceContext->OMSetRenderTargets(targetCount, targets, pDepthTarget->dsv.Get());

	commandList->Begin();
	const bool pipelineBound = commandList->SetPipelineState(
		uploadSystem->GetPipelineResources().PipelineState()
	);
	for(const GpuDrawEntry& entry : m_gpuFrame.draws){
		if(!pipelineBound) break;
		if(!commandList->SetVertexBuffer(
				0, entry.geometry->VertexBuffer(), entry.geometry->VertexStride(), 0) ||
			!commandList->SetIndexBuffer(
				entry.geometry->IndexBuffer(), entry.geometry->IndexFormat(), 0)){
			++m_staticBatchTelemetry.drawFailureCount;
			continue;
		}
		ObjectInfo objectInfo{};
		objectInfo.SceneID = entry.sceneContextID;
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
	return pipelineBound;
}

bool GBufferPass::DrawGpuDrivenPhase1(
	const RenderPassContext&,
	const RenderPacketFrameBuffer& packetBuffer,
	StaticBatchPacketReplacementSet& replacements
){
	if(!m_gpuFrame.armed || m_gpuFrame.generation != packetBuffer.Generation()){
		return false;
	}
	const auto cpuStart = std::chrono::steady_clock::now();
	if(!DrawGpuDrivenRegion(0)){
		return false;
	}

	// Every instance of a GPU-managed group is owned by the GPU path,
	// visible or not; ordinary packets must skip all of them.
	const StaticBatchInstanceDataBuffer& source = packetBuffer.StaticBatchInstances();
	const std::span<const std::size_t> packetIndices =
		packetBuffer.StaticBatchCache().PacketIndices();
	for(const GpuDrawEntry& entry : m_gpuFrame.draws){
		const StaticBatchInstanceGroup& group = source.Groups()[entry.groupIndex];
		if(replacements.AddGroup(group, packetIndices)){
			++m_staticBatchTelemetry.submittedGroupCount;
			m_staticBatchTelemetry.submittedInstanceCount += group.instanceCount;
		}
	}
	m_staticBatchTelemetry.pipelineReady = true;
	m_staticBatchTelemetry.instanceUploadReady = true;
	m_gpuFrame.cpuMilliseconds += std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - cpuStart
	).count();
	return true;
}

void GBufferPass::BuildGpuDrivenHzb(
	ID3D11ShaderResourceView* depthSrv,
	ID3D11Texture2D* hzbTexture,
	std::uint32_t viewWidth,
	std::uint32_t viewHeight
){
	m_gpuFrame.hzbBuilt = false;
	if(!m_gpuFrame.armed || !m_gpuFrame.uploadSystem || !hzbTexture) return;
	if(!depthSrv && pDepthTarget) depthSrv = pDepthTarget->srv.Get();
	if(!depthSrv) return;
	const auto cpuStart = std::chrono::steady_clock::now();
	ID3D11Device* device = m_context->graphics->GetDevice();
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	StaticBatchHzb& hzb = m_staticBatchGpuView.Hzb();
	if(hzb.Attach(device, hzbTexture, viewWidth, viewHeight)){
		m_gpuFrame.uploadSystem->GetGpuCullingResources().BuildHzb(deviceContext, depthSrv, hzb);
		m_gpuFrame.hzbBuilt = true;
	}
	m_gpuFrame.cpuMilliseconds += std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - cpuStart
	).count();
	if(!m_gpuFrame.occlusion){
		// Visualization only (frustum-only mode): finish now.
		FinishGpuDrivenFrame();
	}
}

void GBufferPass::ExecuteGpuDrivenPhase2(){
	if(!m_gpuFrame.armed || !m_gpuFrame.occlusion) return;
	const auto cpuStart = std::chrono::steady_clock::now();
	if(m_gpuFrame.hzbBuilt){
		ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
		StaticBatchGpuCullingResources& gpu =
			m_gpuFrame.uploadSystem->GetGpuCullingResources();
		m_gpuFrame.dispatch.mode = StaticBatchGpuCullMode::OcclusionPhase2;
		m_gpuFrame.dispatch.argsRegion = 1;
		m_gpuFrame.dispatch.hzb = &m_staticBatchGpuView.Hzb();
		gpu.Dispatch(deviceContext, m_gpuFrame.dispatch);
		DrawGpuDrivenRegion(1);
		m_staticBatchGpuView.lastFrameUsedOcclusion = true;
		// Leave the same pipeline state GBufferPass::Execute leaves behind:
		// later passes (Shadow ordinary casters) rely on the regular GBuffer
		// VS / input layout rather than the StaticBatch instanced ones.
		deviceContext->VSSetShader(m_GBufferVertexShader->m_VertexShader.Get(), nullptr, 0);
		deviceContext->IASetInputLayout(m_GBufferVertexShader->m_VertexLayout.Get());
		deviceContext->PSSetShader(m_GBufferPixelShader->m_PixelShader.Get(), nullptr, 0);
		if(sampler){
			deviceContext->PSSetSamplers(0, 1, &sampler);
		}
		deviceContext->OMSetDepthStencilState(m_materialStencilWriteState.Get(), 0);
		m_context->renderer->GetGraphicsContext()->SetDepthMode(DepthMode::Write);
	}else{
		// No HZB this frame: nothing can be proven visible in phase 2, so the
		// history must not keep marking instances invisible.
		m_staticBatchGpuView.InvalidateHistory();
	}
	m_gpuFrame.cpuMilliseconds += std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now() - cpuStart
	).count();
	FinishGpuDrivenFrame();
}

void GBufferPass::FinishGpuDrivenFrame(){
	if(!m_gpuFrame.armed) return;
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	StaticBatchGpuCullingResources& gpu = m_gpuFrame.uploadSystem->GetGpuCullingResources();
	const StaticBatchGpuCullingSettings& settings = StaticBatchGpuCullingConfig::Settings();
	if(settings.visualizeHzb && m_gpuFrame.hzbBuilt){
		gpu.VisualizeHzb(
			deviceContext,
			m_staticBatchGpuView.Hzb(),
			static_cast<std::uint32_t>((std::max)(0, settings.visualizeHzbMip))
		);
	}
	StaticBatchGpuDrivenViewState& view = m_staticBatchGpuView;
	view.Counters().Resolve(deviceContext, m_gpuFrame.generation);
	const StaticBatchGpuCullCounters& counters = view.Counters().Latest();
	m_staticBatchTelemetry.visibleInstanceCount = counters.Drawn();
	m_staticBatchTelemetry.culledInstanceCount =
		counters.frustumCulled + counters.occlusionCulled;
	view.lastFrameUsedGpuPath = true;
	view.lastIndirectDrawCount = gpu.Telemetry().indirectDrawCount;
	view.lastCpuSubmitMilliseconds = m_gpuFrame.cpuMilliseconds;
	m_staticBatchCpuMilliseconds = m_gpuFrame.cpuMilliseconds;
	m_gpuFrame.armed = false;
}
