// =======================================================================
//
// DecalFeature.cpp
//
// デカール (Render Feature 契約: Rendering_Roadmap.md §4)。Player / Editor の両 View で動く。
//
//   AfterGBuffer : Decal.NormalCopy  法線を変える時だけ。塗り替える前の法線を読むための写し
//                  Decal             DecalComponent の箱を 1 つずつ描き、GBuffer の色・法線・材質を塗り替える
//
//   影・AO・ライト・霧は、この後の Pass がいつも通り計算する。箱が無い Scene では何も足さない。
//
// =======================================================================
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Graphics/graphicsContext.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/textureData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/resourceService.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/decalComponent.h"
#include "Scene/Component/transformComponent.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "scene.h"
#include "sceneManager.h"

using namespace DirectX;

namespace {

constexpr UINT kConstantSlot = 8;   // Decal.hlsli

struct CbDecal {
	XMFLOAT4X4 world, inverseWorld, viewProjection, inverseViewProjection;
	XMFLOAT4 color, surface, shape, axisX, axisY, axisZ, camera, screen;
};
static_assert(sizeof(CbDecal) % 16 == 0);

struct DecalDraw {
	CbDecal constants{};
	std::shared_ptr<TextureData> texture, normalMap;
	int order = 0;
	bool mirrored = false;
};

XMFLOAT4X4 Transposed(FXMMATRIX matrix){
	XMFLOAT4X4 result;
	XMStoreFloat4x4(&result, XMMatrixTranspose(matrix));
	return result;
}

XMFLOAT4 Axis(FXMVECTOR row){
	XMFLOAT4 result;
	XMStoreFloat4(&result, XMVectorSetW(XMVector3Normalize(row), 0.0f));
	return result;
}

// 箱の角が全部、画面の同じ側の外にある。
bool Outside(FXMMATRIX worldViewProjection){
	int outside[6] = {};
	for(int corner = 0; corner < 8; ++corner){
		XMFLOAT4 clip;
		XMStoreFloat4(&clip, XMVector4Transform(XMVectorSet((corner & 1) - 0.5f, ((corner >> 1) & 1) - 0.5f, ((corner >> 2) & 1) - 0.5f, 1.0f), worldViewProjection));
		outside[0] += clip.x < -clip.w;
		outside[1] += clip.x > clip.w;
		outside[2] += clip.y < -clip.w;
		outside[3] += clip.y > clip.w;
		outside[4] += clip.z < 0.0f;
		outside[5] += clip.z > clip.w;
	}
	return std::any_of(std::begin(outside), std::end(outside), [](int count){ return count == 8; });
}

} // namespace

class DecalFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "Decal"; }
	RenderStageMask Stages() const override { return RenderStageBit(RenderStage::AfterGBuffer); }
	// 位置の速度 (TAA) や深度の階層は変えないので、同じ Stage のどれとも順序を選ばない。
	bool IsEnabled(const RenderFrameView& view) const override {
		return view.passContext && view.passContext->renderLayerVisibility[RenderLayer::Opaque3D];
	}

	void Initialize(const RenderFeatureInitContext& context) override { m_context = context.context; }
	void Finalize() override {
		m_vertexShader.reset();
		m_pixelShader.reset();
		m_constants.Reset();
		m_sampler.Reset();
		m_blend.Reset();
		m_depth.Reset();
		m_rasterizer[0].Reset();
		m_rasterizer[1].Reset();
		m_ready = m_failed = false;
	}

	void AddPasses(RenderStage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		auto draws = std::make_shared<std::vector<DecalDraw>>();
		Collect(view, *draws);
		if(draws->empty() || !EnsureResources()) return;

		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		const FrameResourceHandle normal = view.Get(FrameResource::GBufferNormal);
		FrameResourceHandle normalCopy;
		if(std::any_of(draws->begin(), draws->end(), [](const DecalDraw& draw){ return draw.constants.surface.w > 0.0f || draw.constants.surface.z > 0.0f; })){
			normalCopy = graph.CreateTexture("Decal.Normal", RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float));
			graph.AddCopyPass("Decal.NormalCopy", normal, normalCopy);
		}
		const FrameResourceHandle targets[4] = { view.Get(FrameResource::GBufferAlbedo), normal,
			view.Get(FrameResource::GBufferMaterial), view.Get(FrameResource::GBufferEmissive) };
		graph.AddPass("Decal",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(depth);
				builder.ReadTexture(normalCopy);
				for(const FrameResourceHandle target : targets) builder.WriteRenderTarget(target);
			},
			[this, draws, depth, normalCopy, targets = std::vector<FrameResourceHandle>(std::begin(targets), std::end(targets)),
				width = view.width, height = view.height](RenderFramePassContext& pass){
				ID3D11RenderTargetView* rtvs[4];
				for(int i = 0; i < 4; ++i) rtvs[i] = pass.RTV(targets[i]);
				Draw(pass.Context(), *draws, rtvs, pass.SRV(depth), normalCopy ? pass.SRV(normalCopy) : nullptr, width, height);
			});
	}

private:
	void Collect(const RenderFrameView& view, std::vector<DecalDraw>& draws) const {
		if(!m_context || !m_context->sceneManager) return;
		const RenderPassContext& pass = *view.passContext;
		const XMMATRIX viewProjection = pass.viewMatrix * pass.projectionMatrix;
		for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
			if(!context || !context->component) continue;
			ComponentRegistry& components = *context->component;
			for(const Entity entity : components.FindEntitiesWithComponent<DecalComponent>()){
				const DecalComponent* decal = components.GetComponent<DecalComponent>(entity);
				const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
				if(!decal || !transform || !decal->enabled || decal->color[3] <= 0.0f) continue;
				if(components.HasComponent<DisabledComponent>(entity) || components.HasComponent<HiddenComponent>(entity)) continue;
				// 画像の指定があるのに読めていなければ、色の板を出さない。
				if(!decal->texturePath.empty() && (!decal->texture || !decal->texture->pTexture)) continue;

				const XMMATRIX world = transform->CalculateWorldMatrix(transform, &components);
				XMVECTOR determinant;
				const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
				if(std::fabs(XMVectorGetX(determinant)) < 1.0e-12f || Outside(world * viewProjection)) continue;

				DecalDraw draw;
				draw.texture = decal->texture;
				if(decal->normalMap && decal->normalMap->pTexture) draw.normalMap = decal->normalMap;
				draw.order = decal->order;
				draw.mirrored = XMVectorGetX(determinant) < 0.0f;
				CbDecal& c = draw.constants;
				c.world = Transposed(world);
				c.inverseWorld = Transposed(inverse);
				c.viewProjection = Transposed(viewProjection);
				c.inverseViewProjection = Transposed(XMMatrixInverse(nullptr, viewProjection));
				c.color = { decal->color[0], decal->color[1], decal->color[2], (std::min)(decal->color[3], 1.0f) };
				c.surface = { decal->metallic, decal->roughness, std::clamp(decal->surfaceStrength, 0.0f, 1.0f),
					draw.normalMap ? (std::max)(decal->normalStrength, 0.0f) : 0.0f };
				c.shape = { decal->tilingX, decal->tilingY, std::cos(XMConvertToRadians(std::clamp(decal->maxAngle, 0.0f, 90.0f))),
					draw.texture ? 1.0f : 0.0f };
				c.axisX = Axis(world.r[0]);
				c.axisY = Axis(world.r[1]);
				c.axisZ = Axis(world.r[2]);
				c.camera = pass.CameraPosition;
				c.screen = { 1.0f / static_cast<float>(view.width), 1.0f / static_cast<float>(view.height),
					static_cast<float>(view.width), static_cast<float>(view.height) };
				draws.push_back(std::move(draw));
			}
		}
		std::stable_sort(draws.begin(), draws.end(), [](const DecalDraw& a, const DecalDraw& b){ return a.order < b.order; });
	}

	bool EnsureResources(){
		if(m_ready) return true;
		if(m_failed || !m_context || !m_context->graphics || !m_context->resource) return false;
		m_failed = true;   // 失敗したら毎 Frame 作り直さない
		ID3D11Device* device = m_context->graphics->GetDevice();
		m_vertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\DecalVS.cso");
		m_pixelShader = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\DecalPS.cso");
		if(!device || !m_vertexShader || !m_vertexShader->m_VertexShader || !m_pixelShader || !m_pixelShader->m_PixelShader) return false;

		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = sizeof(CbDecal);
		buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if(FAILED(device->CreateBuffer(&buffer, nullptr, m_constants.ReleaseAndGetAddressOf()))) return false;

		D3D11_SAMPLER_DESC sampler{};
		sampler.Filter = D3D11_FILTER_ANISOTROPIC;
		sampler.MaxAnisotropy = 8;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sampler.MaxLOD = D3D11_FLOAT32_MAX;
		if(FAILED(device->CreateSamplerState(&sampler, m_sampler.ReleaseAndGetAddressOf()))) return false;

		// 4 枚とも RGB だけを混ぜる。A (発光の強さなど) は下の面のまま。
		D3D11_BLEND_DESC blend{};
		D3D11_RENDER_TARGET_BLEND_DESC& target = blend.RenderTarget[0];
		target.BlendEnable = TRUE;
		target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
		target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		target.BlendOp = D3D11_BLEND_OP_ADD;
		target.SrcBlendAlpha = D3D11_BLEND_ZERO;
		target.DestBlendAlpha = D3D11_BLEND_ONE;
		target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		if(FAILED(device->CreateBlendState(&blend, m_blend.ReleaseAndGetAddressOf()))) return false;

		D3D11_DEPTH_STENCIL_DESC depth{};
		depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
		if(FAILED(device->CreateDepthStencilState(&depth, m_depth.ReleaseAndGetAddressOf()))) return false;

		// 箱の裏の面だけを描く。カメラが箱の中にあっても欠けない。
		D3D11_RASTERIZER_DESC rasterizer{};
		rasterizer.FillMode = D3D11_FILL_SOLID;
		rasterizer.DepthClipEnable = FALSE;
		for(int mirrored = 0; mirrored < 2; ++mirrored){
			rasterizer.CullMode = mirrored ? D3D11_CULL_BACK : D3D11_CULL_FRONT;
			if(FAILED(device->CreateRasterizerState(&rasterizer, m_rasterizer[mirrored].ReleaseAndGetAddressOf()))) return false;
		}
		m_failed = false;
		m_ready = true;
		return true;
	}

	void Draw(ID3D11DeviceContext* dc, const std::vector<DecalDraw>& draws, ID3D11RenderTargetView* const (&targets)[4],
		ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal, uint32_t width, uint32_t height) const {
		// 後の Pass は、混ぜ方などが前のままだと思っている。
		Microsoft::WRL::ComPtr<ID3D11BlendState> oldBlend;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> oldDepth;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> oldRasterizer;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> oldSampler;
		float oldFactor[4];
		UINT oldMask = 0, oldStencil = 0;
		dc->OMGetBlendState(oldBlend.GetAddressOf(), oldFactor, &oldMask);
		dc->OMGetDepthStencilState(oldDepth.GetAddressOf(), &oldStencil);
		dc->RSGetState(oldRasterizer.GetAddressOf());
		dc->PSGetSamplers(0, 1, oldSampler.GetAddressOf());

		dc->OMSetRenderTargets(4, targets, nullptr);
		const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
		dc->RSSetViewports(1, &viewport);
		dc->OMSetBlendState(m_blend.Get(), nullptr, 0xffffffff);
		dc->OMSetDepthStencilState(m_depth.Get(), 0);
		dc->IASetInputLayout(nullptr);
		dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		dc->VSSetShader(m_vertexShader->m_VertexShader.Get(), nullptr, 0);
		dc->PSSetShader(m_pixelShader->m_PixelShader.Get(), nullptr, 0);
		dc->VSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
		dc->PSSetConstantBuffers(kConstantSlot, 1, m_constants.GetAddressOf());
		dc->PSSetSamplers(0, 1, m_sampler.GetAddressOf());
		for(const DecalDraw& draw : draws){
			dc->UpdateSubresource(m_constants.Get(), 0, nullptr, &draw.constants, 0, 0);
			ID3D11ShaderResourceView* const srvs[4] = { draw.texture ? draw.texture->pTexture.Get() : nullptr,
				draw.normalMap ? draw.normalMap->pTexture.Get() : nullptr, depth, normal };
			dc->PSSetShaderResources(0, 4, srvs);
			dc->RSSetState(m_rasterizer[draw.mirrored ? 1 : 0].Get());
			dc->Draw(36, 0);
		}

		ID3D11ShaderResourceView* const none[4] = {};
		dc->PSSetShaderResources(0, 4, none);
		dc->OMSetRenderTargets(0, nullptr, nullptr);
		dc->PSSetSamplers(0, 1, oldSampler.GetAddressOf());
		dc->RSSetState(oldRasterizer.Get());
		dc->OMSetDepthStencilState(oldDepth.Get(), oldStencil);
		dc->OMSetBlendState(oldBlend.Get(), oldFactor, oldMask);
	}

	SceneManagerContext* m_context = nullptr;
	std::shared_ptr<VertexShaderData> m_vertexShader;
	std::shared_ptr<PixelShaderData> m_pixelShader;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_blend;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depth;
	Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizer[2];
	bool m_ready = false;
	bool m_failed = false;
};

RENDER_FEATURE_REGISTER(DecalFeature);
