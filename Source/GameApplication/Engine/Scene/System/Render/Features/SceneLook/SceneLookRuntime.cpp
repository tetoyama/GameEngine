// =======================================================================
//
// SceneLookRuntime.cpp
//
// =======================================================================
#include "SceneLookRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "Graphics/graphicsContext.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/textureData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/resourceService.h"
#include "Scene/Component/CameraComponent.h"
#include "Scene/Component/LightComponent.h"
#include "Scene/Component/environmentMapComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Component/transformComponent.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "sceneManager.h"
#include "scene.h"

using namespace DirectX;

namespace {

constexpr UINT RadianceWidth = 512;
constexpr UINT RadianceHeight = 256;
constexpr UINT RadianceMips = 9;
constexpr UINT SpecularWidth = 256;
constexpr UINT SpecularHeight = 128;
constexpr UINT SpecularMips = 6;
constexpr UINT IrradianceWidth = 64;
constexpr UINT IrradianceHeight = 32;
constexpr float SunCosAngle = 0.99985f;    // 実物 (0.53°) より少し大きい円盤

float ToLinear(float value) noexcept {
	value = (std::max)(value, 0.0f);
	return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

XMFLOAT4 ToLinear(const XMFLOAT3& color, float w) noexcept {
	return {ToLinear(color.x), ToLinear(color.y), ToLinear(color.z), w};
}

void StoreTransposed(float4x4& destination, FXMMATRIX matrix) noexcept {
	XMStoreFloat4x4(&destination, XMMatrixTranspose(matrix));
}

std::unique_ptr<PostEffectShader> LoadFullscreen(ResourceService& resources, const char* pixelShader){
	auto vs = resources.Load<VertexShaderData>("Asset\\Shader\\PostEffectVS.cso");
	auto ps = resources.Load<PixelShaderData>(std::string("Asset\\Shader\\") + pixelShader);
	if(!vs || !ps || !vs->m_VertexShader || !ps->m_PixelShader) return nullptr;
	auto shader = std::make_unique<PostEffectShader>();
	shader->m_VS = vs->m_VertexShader;
	shader->m_PS = ps->m_PixelShader;
	shader->m_InputLayout = vs->m_VertexLayout;
	return shader;
}

// 旧 Post Effect Graph で同じ効果を組んでいる Scene では、内蔵の側を止めて二重に掛けない。
bool GraphUses(const CameraComponent& camera, const char* shaderName){
	for(const CameraPostEffect& effect : camera.postEffects){
		if(effect.enabled && effect.ps && effect.ps->FilePath.find(shaderName) != std::string::npos) return true;
	}
	return false;
}

} // namespace

SceneLookRuntime::SceneLookRuntime() = default;
SceneLookRuntime::~SceneLookRuntime() = default;

SceneLookRuntime& SceneLookRuntime::Instance(){
	static SceneLookRuntime instance;
	return instance;
}

void SceneLookRuntime::Release(){
	m_active = m_drawsSky = m_resourcesReady = m_resourcesFailed = m_environmentReady = false;
	m_skyTexture.reset();
	m_builtTexture = nullptr;
	m_constantBuffer.Reset();
	m_disabledBuffer.Reset();
	m_linearClamp.Reset();
	m_linearWrap.Reset();
	m_shadowCompare.Reset();
	m_skyBlend.Reset();
	m_noDepth.Reset();
	for(auto& shader : m_shaders) shader.reset();
	m_sourceShader.reset();
	m_prefilterShader.reset();
	m_skyShader.reset();
	m_radiance = {};
	m_specular = {};
	m_irradiance = {};
}

bool SceneLookRuntime::CreateEnvironmentTexture(ID3D11Device* device, std::uint32_t width, std::uint32_t height,
	std::uint32_t mips, bool generateMips, EnvironmentTexture& target){
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = mips;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
	desc.MiscFlags = generateMips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
	return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, target.texture.ReleaseAndGetAddressOf())) &&
		SUCCEEDED(device->CreateShaderResourceView(target.texture.Get(), nullptr, target.srv.ReleaseAndGetAddressOf()));
}

bool SceneLookRuntime::EnsureResources(SceneManagerContext& context){
	if(m_resourcesReady) return true;
	if(m_resourcesFailed || !context.graphics || !context.resource) return false;
	ID3D11Device* device = context.graphics->GetDevice();
	if(!device) return false;
	// 失敗した場合は毎 Frame 作り直さず、従来の描画に戻る。
	m_resourcesFailed = true;

	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth = sizeof(CbSceneLook);
	buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	const CbSceneLook zero{};
	D3D11_SUBRESOURCE_DATA zeroData{&zero, 0, 0};
	if(FAILED(device->CreateBuffer(&buffer, nullptr, m_constantBuffer.ReleaseAndGetAddressOf())) ||
		FAILED(device->CreateBuffer(&buffer, &zeroData, m_disabledBuffer.ReleaseAndGetAddressOf()))) return false;

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	if(FAILED(device->CreateSamplerState(&sampler, m_linearClamp.ReleaseAndGetAddressOf()))) return false;
	sampler.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	if(FAILED(device->CreateSamplerState(&sampler, m_linearWrap.ReleaseAndGetAddressOf()))) return false;
	sampler.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
	if(FAILED(device->CreateSamplerState(&sampler, m_shadowCompare.ReleaseAndGetAddressOf()))) return false;

	D3D11_BLEND_DESC blend{};
	auto& target = blend.RenderTarget[0];
	target.BlendEnable = TRUE;
	target.SrcBlend = D3D11_BLEND_ONE;
	target.DestBlend = D3D11_BLEND_SRC_ALPHA;
	target.BlendOp = D3D11_BLEND_OP_ADD;
	target.SrcBlendAlpha = D3D11_BLEND_ZERO;
	target.DestBlendAlpha = D3D11_BLEND_ONE;
	target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	if(FAILED(device->CreateBlendState(&blend, m_skyBlend.ReleaseAndGetAddressOf()))) return false;

	D3D11_DEPTH_STENCIL_DESC depth{};
	depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
	if(FAILED(device->CreateDepthStencilState(&depth, m_noDepth.ReleaseAndGetAddressOf()))) return false;

	static constexpr const char* kShaderFiles[static_cast<int>(Shader::Count)] = {
		"AmbientOcclusionPS.cso", "AmbientOcclusionBlurPS.cso", "FogLightPS.cso",
		"IndirectLightPS.cso", "IndirectLightBlurPS.cso", "IndirectLightApplyPS.cso"
	};
	for(int index = 0; index < static_cast<int>(Shader::Count); ++index){
		m_shaders[index] = LoadFullscreen(*context.resource, kShaderFiles[index]);
		if(!m_shaders[index]) return false;
	}
	m_sourceShader = LoadFullscreen(*context.resource, "EnvironmentSourcePS.cso");
	m_prefilterShader = LoadFullscreen(*context.resource, "EnvironmentPrefilterPS.cso");
	m_skyShader = LoadFullscreen(*context.resource, "SkyFogPS.cso");
	if(!m_sourceShader || !m_prefilterShader || !m_skyShader) return false;

	if(!CreateEnvironmentTexture(device, RadianceWidth, RadianceHeight, RadianceMips, true, m_radiance) ||
		!CreateEnvironmentTexture(device, SpecularWidth, SpecularHeight, SpecularMips, false, m_specular) ||
		!CreateEnvironmentTexture(device, IrradianceWidth, IrradianceHeight, 1, false, m_irradiance)) return false;

	m_resourcesFailed = false;
	m_resourcesReady = true;
	return true;
}

void SceneLookRuntime::Synchronize(SceneManagerContext& context, const CameraComponent* mainCamera, bool active){
	m_look = mainCamera ? mainCamera->look : CameraLook{};
	m_active = active && m_look.enabled && context.sceneManager && EnsureResources(context);
	m_drawsSky = false;
	m_skyTexture.reset();
	if(!m_active) return;
	if(mainCamera){
		if(GraphUses(*mainCamera, "SSAO")) m_look.aoIntensity = 0.0f;
	}

	// ---- Scene から空と太陽を集める ----
	const EnvironmentMapComponent* environment = nullptr;
	float skyYaw = 0.0f;
	XMFLOAT4 skyMaterial{1.0f, 1.0f, 1.0f, 1.0f};
	XMFLOAT3 sunDirection{0.32f, 0.78f, -0.54f};
	XMFLOAT3 sunColor{1.0f, 0.96f, 0.9f};
	bool foundSun = false;
	for(auto& [sceneName, scene] : context.sceneManager->GetActiveScenes()){
		SceneContext* sceneContext = scene ? scene->GetSceneContext() : nullptr;
		if(!sceneContext || !sceneContext->component) continue;
		ComponentRegistry& components = *sceneContext->component;
		if(!environment){
			for(const Entity entity : components.FindEntitiesWithComponent<EnvironmentMapComponent>()){
				const auto* candidate = components.GetComponent<EnvironmentMapComponent>(entity);
				if(!candidate || !candidate->enabled) continue;
				if(candidate->sky == EnvironmentMapComponent::Sky::Texture){
					const auto* texture = components.GetComponent<TextureComponent>(entity);
					if(!texture || !texture->m_TextureData || !texture->m_TextureData->pTexture) continue;
					m_skyTexture = texture->m_TextureData;
				}
				environment = candidate;
				m_skyScene = sceneContext->contextID;
				m_skyEntity = entity.GetPackedValue();
				// 空の球の材質色 (夜空の暗さなど) も引き継ぐ。
				if(const auto* material = components.GetComponent<MaterialComponent>(entity);
					material && candidate->sky == EnvironmentMapComponent::Sky::Texture){
					skyMaterial = material->Material.BaseColor;
				}
				if(auto* transform = components.GetComponent<TransformComponent>(entity)){
					const auto front = transform->front();
					skyYaw = std::atan2(front.x, front.z);
				}
				break;
			}
		}
		if(!foundSun){
			for(const Entity entity : components.FindEntitiesWithComponent<LightComponent>()){
				const auto* light = components.GetComponent<LightComponent>(entity);
				auto* transform = components.GetComponent<TransformComponent>(entity);
				if(!light || !transform || !light->light.Enable) continue;
				if(light->light.LightType != LIGHT_TYPE_DIRECTIONAL &&
					light->light.LightType != LIGHT_TYPE_DIRECTIONAL_CSM) continue;
				const auto front = transform->front();
				XMStoreFloat3(&sunDirection, XMVector3Normalize(XMVectorSet(-front.x, -front.y, -front.z, 0.0f)));
				sunColor = {light->light.Diffuse.x, light->light.Diffuse.y, light->light.Diffuse.z};
				foundSun = true;
				break;
			}
		}
	}

	m_hasSun = foundSun;

	// ---- 定数 ----
	CbSceneLook c{};
	c.SceneLookFlags = SCENE_LOOK_FLAG_LINEAR;
	c.SceneLookSpecularMips = static_cast<float>(SpecularMips);
	c.SceneLookSunDirection = {sunDirection.x, sunDirection.y, sunDirection.z, 0.0f};
	c.SceneLookSunColor = {sunColor.x, sunColor.y, sunColor.z, SunCosAngle};
	c.SceneLookAO = {m_look.aoRadius, m_look.aoIntensity, 150.0f, 0.0f};
	c.SceneLookIndirect = {m_look.giRadius, m_look.giIntensity, m_look.contactLength, m_look.contactShadow};
	if(environment){
		const bool procedural = environment->sky == EnvironmentMapComponent::Sky::Procedural;
		m_drawsSky = true;
		c.SceneLookFlags |= SCENE_LOOK_FLAG_ENVIRONMENT | SCENE_LOOK_FLAG_SKY;
		if(procedural) c.SceneLookFlags |= SCENE_LOOK_FLAG_SKY_PROCEDURAL;
		c.SceneLookAmbient = environment->ambientIntensity;
		c.SceneLookReflection = environment->reflectionIntensity;
		c.SceneLookSkyTint = ToLinear(environment->tint, environment->intensity);
		c.SceneLookSkyTint.x *= ToLinear(skyMaterial.x);
		c.SceneLookSkyTint.y *= ToLinear(skyMaterial.y);
		c.SceneLookSkyTint.z *= ToLinear(skyMaterial.z);
		if(m_skyTexture && m_skyTexture->linear) c.SceneLookFlags |= SCENE_LOOK_FLAG_SKY_LINEAR;
		c.SceneLookGroundColor = ToLinear(environment->groundColor, environment->cloudAmount);
		c.SceneLookSkyParams = {
			procedural ? 0.0f : -skyYaw, 0.0f, environment->haze, environment->cloudDensity};
		c.SceneLookSunDirection.w = procedural && foundSun ? environment->sunDisc * 60.0f : 0.0f;
		if(environment->fog && environment->fogDensity > 0.0f){
			c.SceneLookFlags |= SCENE_LOOK_FLAG_FOG;
			if(environment->fogUseSkyColor) c.SceneLookFlags |= SCENE_LOOK_FLAG_FOG_SKY_COLOR;
			c.SceneLookFogColor = ToLinear(environment->fogColor, environment->fogMaxOpacity);
			c.SceneLookFogParams = {environment->fogDensity, environment->fogHeightFalloff,
				environment->fogStart, environment->fogBaseHeight};
			if(environment->fogLight) c.SceneLookFogLight = {environment->fogSunLight, environment->fogLocalLight,
				environment->fogAnisotropy, environment->fogLightDistance};
		}
	}
	m_base = c;

	if(environment){
		// 空の見た目に関わる値だけを比べる。
		CbSceneLook key{};
		key.SceneLookFlags = c.SceneLookFlags & (SCENE_LOOK_FLAG_SKY | SCENE_LOOK_FLAG_SKY_PROCEDURAL | SCENE_LOOK_FLAG_SKY_LINEAR);
		key.SceneLookSkyTint = c.SceneLookSkyTint;
		key.SceneLookSkyParams = c.SceneLookSkyParams;
		if((c.SceneLookFlags & SCENE_LOOK_FLAG_SKY_PROCEDURAL) != 0u){
			key.SceneLookSunDirection = {sunDirection.x, sunDirection.y, sunDirection.z, 0.0f};
			key.SceneLookGroundColor = c.SceneLookGroundColor;
		}
		const void* texture = m_skyTexture ? m_skyTexture->pTexture.Get() : nullptr;
		if(!m_environmentReady || texture != m_builtTexture || std::memcmp(&key, &m_builtFrom, sizeof(key)) != 0){
			BuildEnvironment(context);
			m_builtFrom = key;
			m_builtTexture = texture;
			m_environmentReady = true;
		}
		m_base.SceneLookSkyParams.y = m_cloudTime * environment->cloudSpeed;
	}
}

void SceneLookRuntime::BuildEnvironment(SceneManagerContext& context){
	GraphicsContext& graphics = *context.graphics;
	ID3D11Device* device = graphics.GetDevice();
	ID3D11DeviceContext* dc = graphics.GetDeviceContext();
	ID3D11ShaderResourceView* nullSrvs[2] = {};
	dc->PSSetShaderResources(SceneLookSlot_Irradiance, 1, nullSrvs);
	dc->PSSetShaderResources(SceneLookSlot_Specular, 1, nullSrvs);

	auto drawMip = [&](ID3D11Texture2D* texture, UINT mip, UINT width, UINT height,
		PostEffectShader& shader, ID3D11ShaderResourceView* input, CbSceneLook constants){
		D3D11_RENDER_TARGET_VIEW_DESC desc{};
		desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
		desc.Texture2D.MipSlice = mip;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
		if(FAILED(device->CreateRenderTargetView(texture, &desc, rtv.GetAddressOf()))) return;
		dc->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
		constants.SceneLookScreen = {static_cast<float>(width), static_cast<float>(height),
			1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
		Upload(dc, constants);
		BeginFullscreen(graphics, width, height);
		dc->PSSetShaderResources(0, 1, &input);
		graphics.DrawQuad(&shader, nullptr);
		dc->PSSetShaderResources(0, 1, nullSrvs);
		ID3D11RenderTargetView* nullRtv = nullptr;
		dc->OMSetRenderTargets(1, &nullRtv, nullptr);
	};

	drawMip(m_radiance.texture.Get(), 0, RadianceWidth, RadianceHeight, *m_sourceShader,
		m_skyTexture ? m_skyTexture->pTexture.Get() : nullptr, m_base);
	dc->GenerateMips(m_radiance.srv.Get());
	for(UINT mip = 0; mip < SpecularMips; ++mip){
		CbSceneLook constants = m_base;
		constants.SceneLookBloom = {static_cast<float>(mip) / static_cast<float>(SpecularMips - 1), 0.0f, 0.0f, 0.0f};
		drawMip(m_specular.texture.Get(), mip, SpecularWidth >> mip, SpecularHeight >> mip,
			*m_prefilterShader, m_radiance.srv.Get(), constants);
	}
	CbSceneLook constants = m_base;
	const bool procedural = (m_base.SceneLookFlags & (SCENE_LOOK_FLAG_SKY_PROCEDURAL | SCENE_LOOK_FLAG_SKY_LINEAR)) != 0u;
	constants.SceneLookBloom = {1.0f, procedural ? 0.75f : 0.45f, 0.0f, 1.0f};
	drawMip(m_irradiance.texture.Get(), 0, IrradianceWidth, IrradianceHeight,
		*m_prefilterShader, m_radiance.srv.Get(), constants);
	BindDisabled(dc);
}

CbSceneLook SceneLookRuntime::MakeViewConstants(const RenderPassContext& view, std::uint32_t width, std::uint32_t height,
	std::uint64_t frameIndex) const {
	CbSceneLook c = m_base;
	XMFLOAT4X4 rotation{};
	XMStoreFloat4x4(&rotation, view.viewMatrix);
	rotation._41 = rotation._42 = rotation._43 = 0.0f;
	StoreTransposed(c.SceneLookInvViewProj,
		XMMatrixInverse(nullptr, XMLoadFloat4x4(&rotation) * view.projectionMatrix));
	XMFLOAT4X4 projection{};
	XMStoreFloat4x4(&projection, view.projectionMatrix);
	const bool orthographic = projection._34 == 0.0f;
	c.SceneLookProjection = {projection._11, projection._22, projection._33, projection._43};
	c.SceneLookProjectionOffset = {
		orthographic ? projection._41 : projection._31,
		orthographic ? projection._42 : projection._32,
		orthographic ? 1.0f : 0.0f,
		static_cast<float>(frameIndex % 1024u)};
	c.SceneLookScreen = {static_cast<float>(width), static_cast<float>(height),
		1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
	return c;
}

void SceneLookRuntime::Upload(ID3D11DeviceContext* context, const CbSceneLook& constants){
	context->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, &constants, 0, 0);
	ID3D11Buffer* buffer = m_constantBuffer.Get();
	context->PSSetConstantBuffers(SceneLookSlot_ConstantBuffer, 1, &buffer);
}

void SceneLookRuntime::BindDisabled(ID3D11DeviceContext* context){
	ID3D11Buffer* buffer = m_disabledBuffer.Get();
	context->PSSetConstantBuffers(SceneLookSlot_ConstantBuffer, 1, &buffer);
}

void SceneLookRuntime::BeginFullscreen(GraphicsContext& graphics, std::uint32_t width, std::uint32_t height){
	ID3D11DeviceContext* dc = graphics.GetDeviceContext();
	graphics.SetBlendMode(BlendMode::None);
	graphics.SetCullMode(CullMode::None);
	dc->OMSetDepthStencilState(m_noDepth.Get(), 0);
	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(width);
	viewport.Height = static_cast<float>(height);
	viewport.MaxDepth = 1.0f;
	dc->RSSetViewports(1, &viewport);
	ID3D11SamplerState* wrap = m_linearWrap.Get();
	ID3D11SamplerState* clamp = m_linearClamp.Get();
	dc->PSSetSamplers(3, 1, &wrap);
	dc->PSSetSamplers(6, 1, &clamp);
}

void SceneLookRuntime::BeginAdd(GraphicsContext& graphics){
	const float factor[4] = {};
	graphics.GetDeviceContext()->OMSetBlendState(m_skyBlend.Get(), factor, 0xffffffffu);
}

void SceneLookRuntime::EndAdd(GraphicsContext& graphics){
	// 直接 Bind した Blend を GraphicsContext の記録と一致させる。
	graphics.SetBlendMode(BlendMode::Alpha);
	graphics.SetBlendMode(BlendMode::None);
	graphics.SetDepthMode(DepthMode::Write);
	ID3D11RenderTargetView* nullRtv = nullptr;
	graphics.GetDeviceContext()->OMSetRenderTargets(1, &nullRtv, nullptr);
}

void SceneLookRuntime::DrawSky(GraphicsContext& graphics, ID3D11RenderTargetView* color, ID3D11ShaderResourceView* depth,
	ID3D11ShaderResourceView* fogLight, std::uint32_t width, std::uint32_t height){
	if(!color || !depth || (!DrawsSky() && !HasFog())) return;
	ID3D11DeviceContext* dc = graphics.GetDeviceContext();
	dc->OMSetRenderTargets(1, &color, nullptr);
	BeginFullscreen(graphics, width, height);
	BeginAdd(graphics);
	ID3D11ShaderResourceView* inputs[3] = {depth, m_skyTexture ? m_skyTexture->pTexture.Get() : nullptr, fogLight};
	dc->PSSetShaderResources(0, 3, inputs);
	ID3D11ShaderResourceView* specular = m_specular.srv.Get();
	dc->PSSetShaderResources(SceneLookSlot_Specular, 1, &specular);
	graphics.DrawQuad(m_skyShader.get(), nullptr);
	ID3D11ShaderResourceView* nullInputs[3] = {};
	dc->PSSetShaderResources(0, 3, nullInputs);
	EndAdd(graphics);
}

void SceneLookRuntime::BeginCapture(GraphicsContext& graphics, const RenderPassContext& view){
	if(!m_active) return;
	ID3D11DeviceContext* dc = graphics.GetDeviceContext();
	Upload(dc, MakeViewConstants(view, static_cast<std::uint32_t>(view.screenSize.x),
		static_cast<std::uint32_t>(view.screenSize.y), 0));
	if(m_drawsSky){
		ID3D11ShaderResourceView* irradiance = m_irradiance.srv.Get();
		ID3D11ShaderResourceView* specular = m_specular.srv.Get();
		dc->PSSetShaderResources(SceneLookSlot_Irradiance, 1, &irradiance);
		dc->PSSetShaderResources(SceneLookSlot_Specular, 1, &specular);
	}
}

void SceneLookRuntime::EndCapture(GraphicsContext& graphics){
	if(!m_active) return;
	ID3D11DeviceContext* dc = graphics.GetDeviceContext();
	BindDisabled(dc);
	ID3D11ShaderResourceView* nullSrv = nullptr;
	dc->PSSetShaderResources(SceneLookSlot_Irradiance, 1, &nullSrv);
	dc->PSSetShaderResources(SceneLookSlot_Specular, 1, &nullSrv);
}
