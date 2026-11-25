// =======================================================================
// 
// LightingPass.cpp
// 
// =======================================================================
#include "LightingPass.h"
#include "Shader/commonDefine.h"

#include <algorithm>

#include "System/Render/Lighting/PackedLightEntryTraversal.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "../RenderPassContext.h"
#include "../../renderPhase.h"

#include "../GBuffer/GBufferPass.h"
#include "../ShadowMap/ShadowMapPass.h"

#include "scene.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"
#include "Component/transformComponent.h"
#include "Registry/componentRegistry.h"

#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"

#include <System/Render/RenderSystem/Renderable/Model/RenderableModel.h>
#include <System/Render/RenderSystem/Renderable/Terrain/RenderableTerrain.h>
#include <System/Render/RenderSystem/Renderable/Wave/RenderableWave.h>

#include "Resources/resourceService.h"
#include "Resources/Data/shaderData.h"
#include "Resources/Data/textureData.h"
#include <ImGui/imgui_impl_dx11.h>

namespace {
constexpr UINT MaterialStencilReadMask = 0xffu;

UINT ResolveMaterialStencilRef(std::size_t materialIndex) noexcept {
	return static_cast<UINT>(materialIndex & MaterialStencilReadMask);
}
} // namespace

void LightingPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context) {

	m_renderSystem = renderSystem;
	m_context = context;

	D3D11_SAMPLER_DESC desc{};
	desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	desc.MinLOD = 0;
	desc.MaxLOD = D3D11_FLOAT32_MAX;
	m_context->graphics->GetDevice()->CreateSamplerState(&desc, &m_LinearSampler);

	D3D11_SAMPLER_DESC envDesc{};
	envDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	envDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	envDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
	envDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	envDesc.MinLOD = 0;
	envDesc.MaxLOD = D3D11_FLOAT32_MAX;
	m_context->graphics->GetDevice()->CreateSamplerState(&envDesc, &m_EnvMapSampler);

	D3D11_DEPTH_STENCIL_DESC stencilDesc{};
	stencilDesc.DepthEnable = FALSE;
	stencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	stencilDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	stencilDesc.StencilEnable = TRUE;
	stencilDesc.StencilReadMask = MaterialStencilReadMask;
	stencilDesc.StencilWriteMask = 0x00;
	stencilDesc.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
	stencilDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
	stencilDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
	stencilDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
	stencilDesc.BackFace = stencilDesc.FrontFace;
	m_context->graphics->GetDevice()->CreateDepthStencilState(
		&stencilDesc,
		m_materialStencilTestState.ReleaseAndGetAddressOf()
	);

	D3D11_BUFFER_DESC debugBufferDesc{};
	debugBufferDesc.ByteWidth = sizeof(CbLightingDebug);
	debugBufferDesc.Usage = D3D11_USAGE_DEFAULT;
	debugBufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	debugBufferDesc.CPUAccessFlags = 0;
	debugBufferDesc.MiscFlags = 0;
	m_context->graphics->GetDevice()->CreateBuffer(
		&debugBufferDesc,
		nullptr,
		m_lightingDebugBuffer.ReleaseAndGetAddressOf()
	);

	Vector2 size = Vector2((float)context->graphics->m_width, (float)context->graphics->m_height);
	pRenderTarget = new RenderTarget(size, context->graphics, RENDERTARGET_TYPE_COLOR);
	m_LightingVertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\LightingVS.cso");
	m_clusteredLightCulling.Initialize(context);
}

void LightingPass::Finalize() {
	m_LightingVertexShader.reset();
	m_lightingDebugBuffer.Reset();
	m_materialStencilTestState.Reset();
	m_activeGBufferPass = nullptr;
	m_activeShadowMapPass = nullptr;
	m_clusteredLightCulling.Finalize();

	delete pRenderTarget;
	pRenderTarget = nullptr;

	if(m_LinearSampler){
		m_LinearSampler->Release();
		m_LinearSampler = nullptr;
	}
	if(m_EnvMapSampler){
		m_EnvMapSampler->Release();
		m_EnvMapSampler = nullptr;
	}
	m_EnvironmentMap.reset();
}

void LightingPass::SetTextureSlot(GBufferPass* gBufferPass, ShadowMapPass* shadowMapPass, GraphicsContext* gc) {
	m_activeGBufferPass = gBufferPass;
	m_activeShadowMapPass = shadowMapPass;
	ID3D11DeviceContext* dc = gc->GetDeviceContext();

	ID3D11ShaderResourceView* nullSRV[LightingSlot_Max] = {};
	dc->PSSetShaderResources(0, LightingSlot_Max, nullSRV);

	dc->PSSetShaderResources(LightingSlot_GAlbedo, 1, gBufferPass->pRenderTargets[GBufferSlot_Albedo]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_GNormal, 1, gBufferPass->pRenderTargets[GBufferSlot_Normal]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_GPosition, 1, gBufferPass->pRenderTargets[GBufferSlot_Position]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_GMaterial, 1, gBufferPass->pRenderTargets[GBufferSlot_Material]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_GEmissive, 1, gBufferPass->pRenderTargets[GBufferSlot_Emissive]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_GParam, 1, gBufferPass->pRenderTargets[GBufferSlot_Param]->srv.GetAddressOf());
	dc->PSSetShaderResources(LightingSlot_ShadowMap, 1, shadowMapPass->shadowRenderTarget->srv.GetAddressOf());

	if(m_EnvironmentMap && m_EnvironmentMap->pTexture){
		dc->PSSetShaderResources(LightingSlot_EnvironmentMap, 1, m_EnvironmentMap->pTexture.GetAddressOf());
	}

	ID3D11SamplerState* shadowComparisonSampler =
		shadowMapPass ? shadowMapPass->shadowSampler : nullptr;
	dc->PSSetSamplers(1, 1, &shadowComparisonSampler);

	ID3D11SamplerState* samplers[] = {m_LinearSampler};
	dc->PSSetSamplers(2, 1, samplers);
	if(m_EnvMapSampler){
		dc->PSSetSamplers(3, 1, &m_EnvMapSampler);
	}
}

void LightingPass::Execute(const RenderPassContext& ctx){
	pRenderTarget->Resize(ctx.screenSize, m_context->graphics);

	float clearColor[4] = {0, 0, 0, 0};
	pRenderTarget->Clear(m_context->graphics->GetDeviceContext(), clearColor);

	ID3D11DeviceContext* dc = m_context->graphics->GetDeviceContext();
	GraphicsContext* gc = m_context->renderer->GetGraphicsContext();

	ID3D11DepthStencilView* materialStencilView =
		m_activeGBufferPass && m_activeGBufferPass->pDepthTarget
		? m_activeGBufferPass->pDepthTarget->dsv.Get()
		: nullptr;

	dc->OMSetRenderTargets(
		1,
		pRenderTarget->rtv.GetAddressOf(),
		materialStencilView
	);
	dc->VSSetShader(m_LightingVertexShader->m_VertexShader.Get(), nullptr, 0);
	dc->IASetInputLayout(m_LightingVertexShader->m_VertexLayout.Get());

	D3D11_VIEWPORT vp{};
	vp.Width = ctx.screenSize.x;
	vp.Height = ctx.screenSize.y;
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	dc->RSSetViewports(1, &vp);

	const CbLightingDebug settings = m_renderSystem
		? m_renderSystem->GetLightingDebugSettings()
		: CbLightingDebug{};
	if(m_lightingDebugBuffer){
		dc->UpdateSubresource(
			m_lightingDebugBuffer.Get(),
			0,
			nullptr,
			&settings,
			0,
			0
		);
		ID3D11Buffer* debugBuffer = m_lightingDebugBuffer.Get();
		dc->PSSetConstantBuffers(3, 1, &debugBuffer);
	}

	LightBuffer originalLights{};
	bool lightBufferOverridden = false;
	if(gc && gc->GetLight()){
		originalLights = *gc->GetLight();
		LightBuffer diagnosticLights = originalLights;

		if(settings.LightingDebugMaxActiveLights > 0){
			diagnosticLights.ActiveLightCount =
				PackedLightEntryTraversal::ResolveEntryCountForLogicalLimit(
					diagnosticLights,
					settings.LightingDebugMaxActiveLights
				);
			lightBufferOverridden = true;
		}

		if((settings.LightingDebugFlags &
			LIGHTING_DEBUG_FLAG_DISABLE_SHADOWS) != 0u){
			for(int index = 0; index < LIGHT_MAX_COUNT; ++index){
				diagnosticLights.Lights[index].CastShadow = 0;
			}
			lightBufferOverridden = true;
		}

		if(lightBufferOverridden){
			gc->SetLight(&diagnosticLights);
		}
	}

	// ================================================================
	// [ClusteredLighting] Light culling pass insertion point.
	// Builds this view's froxel light lists (compute shader, or CPU in debug
	// mode) and binds b4 / t20-t22 for the deferred and forward material shaders.
	// Kept here, at one call site, until the render-graph pass registration
	// contract lands; then it moves to a registered compute pass before Lighting.
	// ================================================================
	{
		static const std::vector<CLUSTER_LIGHT> kNoClusterLights;
		const ClusteredLightingSettings clusterSettings = m_renderSystem
			? m_renderSystem->GetClusteredLightingSettings()
			: ClusteredLightingSettings{};
		m_clusteredLightCulling.Build(
			dc,
			clusterSettings,
			m_activeShadowMapPass ? m_activeShadowMapPass->GetClusterLights() : kNoClusterLights,
			m_activeShadowMapPass ? m_activeShadowMapPass->GetDroppedClusterLights() : 0u,
			ctx.viewMatrix,
			ctx.projectionMatrix,
			ctx.cullingViewKind == CullingViewKind::Player ? "Player"
				: ctx.cullingViewKind == CullingViewKind::Editor ? "Editor" : "View"
		);
	}

	const auto& deferredPixelShaders = m_renderSystem->GetDeferredPSList();
	for(std::size_t materialIndex = 0;
		materialIndex < deferredPixelShaders.size();
		++materialIndex){
		const auto& ps = deferredPixelShaders[materialIndex];
		if(!ps) continue;
		dc->OMSetDepthStencilState(
			m_materialStencilTestState.Get(),
			ResolveMaterialStencilRef(materialIndex)
		);
		dc->PSSetShader(ps->m_PixelShader.Get(), nullptr, 0);
		gc->DrawQuad();
	}

	if(m_renderSystem && m_renderSystem->GetClusteredLightingSettings().showHeatmap){
		m_clusteredLightCulling.DrawHeatmap(dc, gc, pRenderTarget->rtv.Get());
	}

	if(lightBufferOverridden){
		gc->SetLight(&originalLights);
	}

	ID3D11Buffer* nullConstantBuffer = nullptr;
	dc->PSSetConstantBuffers(3, 1, &nullConstantBuffer);

	ID3D11ShaderResourceView* nullSRV[LightingSlot_Max] = {};
	dc->PSSetShaderResources(0, LightingSlot_Max, nullSRV);

	ID3D11SamplerState* nullSamplers[3] = {nullptr, nullptr, nullptr};
	dc->PSSetSamplers(1, 3, nullSamplers);
	dc->OMSetDepthStencilState(nullptr, 0);
	dc->OMSetRenderTargets(1, pRenderTarget->rtv.GetAddressOf(), nullptr);
}
