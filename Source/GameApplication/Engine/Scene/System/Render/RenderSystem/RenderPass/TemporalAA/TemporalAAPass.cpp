// =======================================================================
//
// TemporalAAPass.cpp
//
// =======================================================================
#include "TemporalAAPass.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>

#include <windows.h>
#include <shellapi.h>

#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "scene.h"
#include "../RenderPassContext.h"
#include "../GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketTransformDX11.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"
#include "Resources/resourceService.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Data/pixelShaderData.h"
#include "Service/Config/configSystem.h"
#include "Shader/TemporalAA/TemporalCommon.h"

using namespace DirectX;

namespace {

constexpr UINT TemporalConstantSlot = 6;
constexpr UINT TemporalSamplerSlot = 6;
// カメラがこれ以上一気に動いたら履歴を捨てる (カメラカット扱い)。
constexpr float CameraCutDistance = 25.0f;
constexpr float CameraCutCosAngle = 0.866f; // 30度

bool MatricesDiffer(const RenderPacketMatrix4x4& lhs, const RenderPacketMatrix4x4& rhs) noexcept {
	for(int index = 0; index < 16; ++index){
		if(std::fabs(lhs.values[index] - rhs.values[index]) > 1e-6f){
			return true;
		}
	}
	return false;
}

bool ParseLaunchOverride(int& launchOverride, bool& verifyMotion) {
	const wchar_t* commandLine = GetCommandLineW();
	if(!commandLine) return false;
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(commandLine, &argc);
	if(!argv) return false;
	for(int index = 0; index < argc; ++index){
		const std::wstring_view option = argv[index];
		if(option == L"--taa" && index + 1 < argc){
			const std::wstring_view value = argv[++index];
			if(value == L"off" || value == L"0" || value == L"false"){
				launchOverride = 0;
			} else if(value == L"on" || value == L"1" || value == L"true"){
				launchOverride = 1;
			}
		} else if(option == L"--taa-verify-motion"){
			verifyMotion = true;
		}
	}
	LocalFree(argv);
	return true;
}

std::unique_ptr<PostEffectShader> MakeFullscreenShader(
	const std::shared_ptr<VertexShaderData>& vertexShader,
	const std::shared_ptr<PixelShaderData>& pixelShader
) {
	if(!vertexShader || !pixelShader ||
		!vertexShader->m_VertexShader || !pixelShader->m_PixelShader){
		return nullptr;
	}
	auto shader = std::make_unique<PostEffectShader>();
	shader->m_VS = vertexShader->m_VertexShader;
	shader->m_PS = pixelShader->m_PixelShader;
	shader->m_InputLayout = vertexShader->m_VertexLayout;
	return shader;
}

void StoreTransposed(float4x4& destination, FXMMATRIX matrix) noexcept {
	XMStoreFloat4x4(&destination, XMMatrixTranspose(matrix));
}

} // namespace

bool TemporalAAPass::IsVerifyMotionRequested(){
	static const bool requested = [](){
		int launchOverride = -1;
		bool verifyMotion = false;
		ParseLaunchOverride(launchOverride, verifyMotion);
		return verifyMotion;
	}();
	return requested;
}

TemporalAAPass::TemporalAAPass() = default;
TemporalAAPass::~TemporalAAPass() = default;

void TemporalAAPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context){
	m_renderSystem = renderSystem;
	m_context = context;
	m_constants = std::make_unique<CbTemporal>();
	std::memset(m_constants.get(), 0, sizeof(CbTemporal));

	ParseLaunchOverride(m_launchOverride, m_verifyMotion);

	ID3D11Device* device = context && context->graphics
		? context->graphics->GetDevice()
		: nullptr;
	if(!device || !context->resource) return;

	D3D11_BUFFER_DESC bufferDesc{};
	bufferDesc.ByteWidth = sizeof(CbTemporal);
	bufferDesc.Usage = D3D11_USAGE_DEFAULT;
	bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	device->CreateBuffer(&bufferDesc, nullptr, m_constantBuffer.ReleaseAndGetAddressOf());

	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	device->CreateSamplerState(&samplerDesc, m_linearClampSampler.ReleaseAndGetAddressOf());

	// Object Velocity: GBuffer深度に対して手前/同一面だけ描き、深度は書かない。
	D3D11_DEPTH_STENCIL_DESC depthDesc{};
	depthDesc.DepthEnable = TRUE;
	depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
	depthDesc.StencilEnable = FALSE;
	device->CreateDepthStencilState(&depthDesc, m_velocityDepthState.ReleaseAndGetAddressOf());

	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	device->CreateDepthStencilState(&depthDesc, m_noDepthState.ReleaseAndGetAddressOf());

	auto fullscreenVS = context->resource->Load<VertexShaderData>("Asset\\Shader\\PostEffectVS.cso");
	m_velocityCameraShader = MakeFullscreenShader(
		fullscreenVS,
		context->resource->Load<PixelShaderData>("Asset\\Shader\\VelocityCameraPS.cso")
	);
	m_resolveShader = MakeFullscreenShader(
		fullscreenVS,
		context->resource->Load<PixelShaderData>("Asset\\Shader\\TemporalAAResolvePS.cso")
	);
	m_sharpenShader = MakeFullscreenShader(
		fullscreenVS,
		context->resource->Load<PixelShaderData>("Asset\\Shader\\TemporalAASharpenPS.cso")
	);
	m_velocityObjectVS = context->resource->Load<VertexShaderData>("Asset\\Shader\\VelocityObjectVS.cso");
	m_velocityObjectPS = context->resource->Load<PixelShaderData>("Asset\\Shader\\VelocityObjectPS.cso");
}

void TemporalAAPass::Finalize(){
	m_history[0].reset();
	m_history[1].reset();
	m_velocityObjectPS.reset();
	m_velocityObjectVS.reset();
	m_sharpenShader.reset();
	m_resolveShader.reset();
	m_velocityCameraShader.reset();
	m_noDepthState.Reset();
	m_velocityDepthState.Reset();
	m_linearClampSampler.Reset();
	m_constantBuffer.Reset();
	m_constants.reset();
	m_historyValid = false;
	m_hasPreviousViewProjection = false;
	m_historyWidth = 0;
	m_historyHeight = 0;
}

void TemporalAAPass::Execute(const RenderPassContext&){
	// PlayerPass から PrepareView / ResolveView を直接呼ぶ。
}

TemporalAAPass::ResolvedSettings TemporalAAPass::ResolveSettings() const {
	ResolvedSettings settings;
	EngineTemporalAAConfig config;
	if(m_context && m_context->config){
		config = ClampTemporalAAConfig(m_context->config->engineConfig.graphics.temporalAA);
	}
	settings.enabled = config.enabled;
	settings.feedback = config.feedback;
	settings.sharpness = config.sharpness;
	if(m_launchOverride >= 0){
		settings.enabled = m_launchOverride == 1;
	}
	return settings;
}

void TemporalAAPass::ApplyVerifyMotion(RenderPassContext& viewContext){
	// 自動検証用の決定的なカメラ運動 (時間ではなくFrame番号で決まる)。
	// 左右への平行移動 (視差と遮蔽の露出) と一定速度のパン (画面全体の再投影) を重ねる。
	const float t = static_cast<float>(m_verifyMotionFrame++);
	if(m_verifyMotionFrame % 30 == 1){
		// 自動検証ログ (Invoke-EngineCheck が stderr を記録する)。
		std::fprintf(
			stderr,
			"[taa] verify-motion view=%llu enabled=%d historyResets=%llu\n",
			static_cast<unsigned long long>(m_verifyMotionFrame),
			m_frameSettings.enabled ? 1 : 0,
			static_cast<unsigned long long>(m_historyResetCount)
		);
	}
	const float strafe = 1.5f * std::sin(t * 0.05f);
	const float yaw = 0.004f * t;
	const XMMATRIX motion =
		XMMatrixTranslation(-strafe, 0.0f, 0.0f) * XMMatrixRotationY(yaw);
	viewContext.viewMatrix = viewContext.viewMatrix * motion;

	const XMMATRIX inverseView = XMMatrixInverse(nullptr, viewContext.viewMatrix);
	XMFLOAT4X4 inverse{};
	XMStoreFloat4x4(&inverse, inverseView);
	viewContext.CameraPosition = XMFLOAT4(inverse._41, inverse._42, inverse._43, 1.0f);
}

void TemporalAAPass::PrepareView(RenderPassContext& viewContext){
	m_frameSettings = ResolveSettings();
	if(m_verifyMotion){
		ApplyVerifyMotion(viewContext);
	}

	m_unjitteredProjection = viewContext.projectionMatrix;
	m_jitteredProjection = viewContext.projectionMatrix;
	m_currentJitter = {};

	const bool resourcesReady = m_constantBuffer && m_linearClampSampler &&
		m_velocityDepthState && m_noDepthState &&
		m_velocityCameraShader && m_resolveShader && m_sharpenShader &&
		m_velocityObjectVS && m_velocityObjectVS->m_VertexShader &&
		m_velocityObjectPS && m_velocityObjectPS->m_PixelShader;
	m_activeThisFrame = m_frameSettings.enabled && resourcesReady &&
		viewContext.cameraData.cameraComponent != nullptr &&
		viewContext.screenSize.x >= 1.0f && viewContext.screenSize.y >= 1.0f;
	if(!m_activeThisFrame){
		// 無効Frameを挟んだら履歴は使えない。
		m_historyValid = false;
		m_hasPreviousViewProjection = false;
		return;
	}

	++m_frameIndex;
	m_currentJitter = temporal::HaltonJitter(m_frameIndex);
	m_jitteredProjection = temporal::ApplyProjectionJitter(
		m_unjitteredProjection,
		m_currentJitter,
		viewContext.screenSize.x,
		viewContext.screenSize.y
	);
	viewContext.projectionMatrix = m_jitteredProjection;
}

bool TemporalAAPass::EnsureHistory(UINT width, UINT height){
	if(m_history[0] && m_history[1] &&
		m_historyWidth == width && m_historyHeight == height &&
		m_history[0]->tex && m_history[1]->tex){
		return false;
	}
	const Vector2 size(static_cast<float>(width), static_cast<float>(height));
	for(auto& history : m_history){
		if(!history){
			history = std::make_unique<RenderTarget>(
				size,
				m_context->graphics,
				RENDERTARGET_TYPE_COLOR_NO_DSV
			);
		} else {
			history->Resize(size, m_context->graphics);
		}
	}
	m_historyWidth = width;
	m_historyHeight = height;
	return true;
}

std::uint64_t TemporalAAPass::ComputeSceneSignature() const {
	if(!m_context || !m_context->sceneManager) return 0;
	std::uint64_t signature = 0x51ed270b27f0a1c3ull;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		std::uint64_t value = std::hash<std::string>{}(name);
		if(scene){
			if(const SceneContext* sceneContext = scene->GetSceneContext()){
				value ^= static_cast<std::uint64_t>(sceneContext->contextID) * 0x9e3779b97f4a7c15ull;
			}
			value ^= reinterpret_cast<std::uintptr_t>(scene.get());
		}
		// 順序に依存しない集約。
		signature += value * 0xff51afd7ed558ccdull;
	}
	return signature;
}

bool TemporalAAPass::DetectCameraCut(const RenderPassContext& viewContext) const {
	const std::uint64_t cameraEntity =
		viewContext.cameraData.ref.GetEntityID().GetPackedValue();
	if(cameraEntity != m_previousCameraEntity) return true;

	const XMFLOAT4& position = viewContext.CameraPosition;
	const float dx = position.x - m_previousCameraPosition.x;
	const float dy = position.y - m_previousCameraPosition.y;
	const float dz = position.z - m_previousCameraPosition.z;
	if(dx * dx + dy * dy + dz * dz > CameraCutDistance * CameraCutDistance){
		return true;
	}

	XMFLOAT4X4 inverse{};
	XMStoreFloat4x4(&inverse, XMMatrixInverse(nullptr, viewContext.viewMatrix));
	const XMVECTOR forward = XMVector3Normalize(XMVectorSet(inverse._31, inverse._32, inverse._33, 0.0f));
	const XMVECTOR previousForward = XMLoadFloat3(&m_previousCameraForward);
	return XMVectorGetX(XMVector3Dot(forward, previousForward)) < CameraCutCosAngle;
}

void TemporalAAPass::UploadConstants(){
	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	deviceContext->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, m_constants.get(), 0, 0);
	ID3D11Buffer* buffer = m_constantBuffer.Get();
	deviceContext->VSSetConstantBuffers(TemporalConstantSlot, 1, &buffer);
	deviceContext->PSSetConstantBuffers(TemporalConstantSlot, 1, &buffer);
}

void TemporalAAPass::RenderVelocity(const RenderPassContext& viewContext, GBufferPass& gBufferPass){
	GraphicsContext* graphics = m_context->graphics;
	ID3D11DeviceContext* deviceContext = graphics->GetDeviceContext();
	RenderTarget* velocityTarget = gBufferPass.pVelocityTarget;
	RenderTarget* depthTarget = gBufferPass.pDepthTarget;
	if(!velocityTarget || !velocityTarget->rtv || !depthTarget || !depthTarget->srv) return;

	// 1. カメラ速度 (全画面)。深度はSRVとして読むためDSVは外す。
	ID3D11RenderTargetView* velocityRtv = velocityTarget->rtv.Get();
	deviceContext->OMSetRenderTargets(1, &velocityRtv, nullptr);
	deviceContext->OMSetDepthStencilState(m_noDepthState.Get(), 0);
	ID3D11ShaderResourceView* depthSrv = depthTarget->srv.Get();
	deviceContext->PSSetShaderResources(0, 1, &depthSrv);
	graphics->DrawQuad(m_velocityCameraShader.get(), nullptr);
	ID3D11ShaderResourceView* nullSrv = nullptr;
	deviceContext->PSSetShaderResources(0, 1, &nullSrv);

	// 2. 動いた Object (World行列が前Frameと異なる) を上書き。
	const RenderPacketFrameBuffer& packetBuffer = m_renderSystem->GetRenderPacketBuffer();
	if(!packetBuffer.IsReady()) return;

	RenderPassContext passContext = viewContext;
	passContext.passPhase = RenderPhase::PHASE_FORWARD;

	bool pipelineBound = false;
	for(const RenderPacket& packet : packetBuffer.Packets()){
		if(packet.kind != RenderPacketKind::Model &&
			packet.kind != RenderPacketKind::Terrain &&
			packet.kind != RenderPacketKind::Wave){
			continue;
		}
		if(!HasRenderPacketPass(packet.passMask, RenderPacketPassMask::GBuffer) &&
			!HasRenderPacketPass(packet.passMask, RenderPacketPassMask::Forward)){
			continue;
		}
		if(!packet.transform.hasPreviousWorld ||
			!MatricesDiffer(packet.transform.worldMatrix, packet.transform.previousWorldMatrix)){
			continue;
		}
		const int layerIndex = static_cast<int>(packet.layer);
		if(static_cast<unsigned>(layerIndex) >= static_cast<unsigned>(RenderLayer::MaxRenderLayer) ||
			!passContext.renderLayerVisibility[layerIndex]){
			continue;
		}
		if(!packet.bindings.sceneContext) continue;
		if(!m_renderSystem->ShouldRenderPacket(passContext, packet)) continue;
		IRenderable* renderable = m_renderSystem->GetRenderableForPacketKind(packet.kind);
		if(!renderable) continue;

		if(!pipelineBound){
			deviceContext->OMSetRenderTargets(1, &velocityRtv, depthTarget->dsv.Get());
			deviceContext->VSSetShader(m_velocityObjectVS->m_VertexShader.Get(), nullptr, 0);
			deviceContext->IASetInputLayout(m_velocityObjectVS->m_VertexLayout.Get());
			deviceContext->PSSetShader(m_velocityObjectPS->m_PixelShader.Get(), nullptr, 0);
			graphics->SetBlendMode(BlendMode::None);
			graphics->SetPerCameraConstants(
				viewContext.CameraPosition,
				viewContext.viewMatrix,
				m_jitteredProjection
			);
			pipelineBound = true;
		}

		StoreTransposed(
			m_constants->TemporalPrevWorld,
			LoadRenderPacketMatrix(packet.transform.previousWorldMatrix)
		);
		UploadConstants();
		deviceContext->OMSetDepthStencilState(m_velocityDepthState.Get(), 0);
		renderable->Execute(passContext, packet);
	}

	XMStoreFloat4x4(&m_constants->TemporalPrevWorld, XMMatrixIdentity());
	ID3D11RenderTargetView* nullRtv = nullptr;
	deviceContext->OMSetRenderTargets(1, &nullRtv, nullptr);
}

void TemporalAAPass::ResolveView(
	RenderPassContext& viewContext,
	GBufferPass& gBufferPass,
	RenderTarget& sceneColor
){
	if(!m_activeThisFrame || !sceneColor.tex || !sceneColor.srv || !sceneColor.rtv){
		viewContext.projectionMatrix = m_unjitteredProjection;
		m_historyValid = false;
		m_hasPreviousViewProjection = false;
		return;
	}

	GraphicsContext* graphics = m_context->graphics;
	ID3D11DeviceContext* deviceContext = graphics->GetDeviceContext();
	GpuPassTimingProfiler& profiler = m_context->renderer->GetGpuPassTimingProfiler();

	const UINT width = static_cast<UINT>(sceneColor.size.x);
	const UINT height = static_cast<UINT>(sceneColor.size.y);
	const bool resized = EnsureHistory(width, height);
	const std::uint64_t sceneSignature = ComputeSceneSignature();
	const bool reset = !m_historyValid || resized ||
		!m_hasPreviousViewProjection ||
		sceneSignature != m_previousSceneSignature ||
		DetectCameraCut(viewContext);
	if(reset){
		m_historyValid = false;
		++m_historyResetCount;
	}

	m_currentViewProjection = viewContext.viewMatrix * m_unjitteredProjection;
	const XMMATRIX previousViewProjection = reset
		? m_currentViewProjection
		: m_previousViewProjection;

	CbTemporal& constants = *m_constants;
	StoreTransposed(constants.TemporalCurViewProj, m_currentViewProjection);
	StoreTransposed(constants.TemporalPrevViewProj, previousViewProjection);
	StoreTransposed(
		constants.TemporalInvJitteredViewProj,
		XMMatrixInverse(nullptr, viewContext.viewMatrix * m_jitteredProjection)
	);
	XMStoreFloat4x4(&constants.TemporalPrevWorld, XMMatrixIdentity());
	constants.TemporalCameraPosition = viewContext.CameraPosition;
	constants.TemporalScreen = XMFLOAT4(
		static_cast<float>(width),
		static_cast<float>(height),
		1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height)
	);
	constants.TemporalJitter = XMFLOAT4(
		m_currentJitter.pixelX / static_cast<float>(width),
		m_currentJitter.pixelY / static_cast<float>(height),
		m_currentJitter.pixelX,
		m_currentJitter.pixelY
	);
	constants.TemporalParams = XMFLOAT4(
		m_frameSettings.feedback,
		m_frameSettings.sharpness,
		m_historyValid ? 1.0f : 0.0f,
		(std::max)(TemporalAAFeedbackMin, m_frameSettings.feedback - 0.1f)
	);
	UploadConstants();

	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(width);
	viewport.Height = static_cast<float>(height);
	viewport.MaxDepth = 1.0f;
	deviceContext->RSSetViewports(1, &viewport);
	graphics->SetBlendMode(BlendMode::None);
	graphics->SetCullMode(CullMode::None);

	{
		ScopedGpuPassTiming timing(profiler, deviceContext, GpuPassTimingScope::PlayerVelocity);
		RenderVelocity(viewContext, gBufferPass);
	}

	{
		ScopedGpuPassTiming timing(profiler, deviceContext, GpuPassTimingScope::PlayerTemporalAA);
		UploadConstants();
		deviceContext->OMSetDepthStencilState(m_noDepthState.Get(), 0);
		graphics->SetBlendMode(BlendMode::None);
		graphics->SetCullMode(CullMode::None);
		ID3D11SamplerState* sampler = m_linearClampSampler.Get();
		deviceContext->PSSetSamplers(TemporalSamplerSlot, 1, &sampler);

		RenderTarget& historyWrite = *m_history[m_historyWriteIndex];
		RenderTarget& historyRead = *m_history[m_historyWriteIndex ^ 1];

		// Resolve -> historyWrite
		ID3D11RenderTargetView* historyRtv = historyWrite.rtv.Get();
		deviceContext->OMSetRenderTargets(1, &historyRtv, nullptr);
		ID3D11ShaderResourceView* resolveInputs[4] = {
			sceneColor.srv.Get(),
			historyRead.srv.Get(),
			gBufferPass.pVelocityTarget ? gBufferPass.pVelocityTarget->srv.Get() : nullptr,
			gBufferPass.pDepthTarget ? gBufferPass.pDepthTarget->srv.Get() : nullptr
		};
		deviceContext->PSSetShaderResources(0, 4, resolveInputs);
		graphics->DrawQuad(m_resolveShader.get(), nullptr);
		ID3D11ShaderResourceView* nullInputs[4] = {};
		deviceContext->PSSetShaderResources(0, 4, nullInputs);

		// historyWrite -> sceneColor (Sharpen、または等倍コピー)
		if(m_frameSettings.sharpness > 0.001f){
			ID3D11RenderTargetView* sceneRtv = sceneColor.rtv.Get();
			deviceContext->OMSetRenderTargets(1, &sceneRtv, nullptr);
			ID3D11ShaderResourceView* resolved = historyWrite.srv.Get();
			deviceContext->PSSetShaderResources(0, 1, &resolved);
			graphics->DrawQuad(m_sharpenShader.get(), nullptr);
			deviceContext->PSSetShaderResources(0, 1, nullInputs);
		} else {
			ID3D11RenderTargetView* nullRtv = nullptr;
			deviceContext->OMSetRenderTargets(1, &nullRtv, nullptr);
			deviceContext->CopyResource(sceneColor.tex.Get(), historyWrite.tex.Get());
		}

		ID3D11SamplerState* nullSampler = nullptr;
		deviceContext->PSSetSamplers(TemporalSamplerSlot, 1, &nullSampler);
		ID3D11RenderTargetView* nullRtv = nullptr;
		deviceContext->OMSetRenderTargets(1, &nullRtv, nullptr);
	}

	m_historyWriteIndex ^= 1;
	m_historyValid = true;
	m_previousViewProjection = m_currentViewProjection;
	m_hasPreviousViewProjection = true;
	m_previousSceneSignature = sceneSignature;
	m_previousCameraEntity = viewContext.cameraData.ref.GetEntityID().GetPackedValue();
	m_previousCameraPosition = XMFLOAT3(
		viewContext.CameraPosition.x,
		viewContext.CameraPosition.y,
		viewContext.CameraPosition.z
	);
	{
		XMFLOAT4X4 inverse{};
		XMStoreFloat4x4(&inverse, XMMatrixInverse(nullptr, viewContext.viewMatrix));
		XMStoreFloat3(
			&m_previousCameraForward,
			XMVector3Normalize(XMVectorSet(inverse._31, inverse._32, inverse._33, 0.0f))
		);
	}

	// PostEffect / Overlay UI はジッターなしの画像と行列で動かす。
	viewContext.projectionMatrix = m_unjitteredProjection;
	graphics->SetPerCameraConstants(
		viewContext.CameraPosition,
		viewContext.viewMatrix,
		m_unjitteredProjection
	);
	// Forward終了時と同じ状態へ戻し、後段のPassの前提を変えない。
	graphics->SetBlendMode(BlendMode::Alpha);
	graphics->SetDepthMode(DepthMode::ReadOnly);
}
