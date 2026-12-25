// =======================================================================
//
// TemporalAAFeature.cpp
//
// =======================================================================
#include "TemporalAAFeature.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string_view>
#include <utility>

#include <windows.h>
#include <shellapi.h>

#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketTransformDX11.h"
#include "sceneManager.h"
#include "scene.h"
#include "Graphics/graphicsContext.h"
#include "Resources/resourceService.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Data/pixelShaderData.h"
#include "Service/Config/configSystem.h"
#include "Shader/TemporalAA/TemporalCommon.h"
#include "System/Render/PostGraph/PostGraphRenderer.h"

using namespace DirectX;

namespace {

constexpr UINT TemporalConstantSlot = 6;
constexpr UINT TemporalSamplerSlot = 6;
// カメラがこれ以上一気に動いたら履歴を捨てる（カメラカット扱い）。
constexpr float CameraCutDistance = 25.0f;
constexpr float CameraCutCosAngle = 0.866f; // 30度
constexpr const char* PlayerViewName = "Player";

bool MatricesDiffer(const RenderPacketMatrix4x4& lhs, const RenderPacketMatrix4x4& rhs) noexcept {
	for(int index = 0; index < 16; ++index){
		if(std::fabs(lhs.values[index] - rhs.values[index]) > 1e-6f) return true;
	}
	return false;
}

void ParseLaunchOverride(int& launchOverride, bool& verifyMotion) {
	const wchar_t* commandLine = GetCommandLineW();
	if(!commandLine) return;
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(commandLine, &argc);
	if(!argv) return;
	for(int index = 0; index < argc; ++index){
		const std::wstring_view option = argv[index];
		if(option == L"--taa" && index + 1 < argc){
			const std::wstring_view value = argv[++index];
			if(value == L"off" || value == L"0" || value == L"false") launchOverride = 0;
			else if(value == L"on" || value == L"1" || value == L"true") launchOverride = 1;
		} else if(option == L"--taa-verify-motion"){
			verifyMotion = true;
		}
	}
	LocalFree(argv);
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

// 行ベクトル規約 (v * M) の4x4倍精度行列。
struct Matrix4d { double m[4][4]; };

Matrix4d ToMatrix4d(FXMMATRIX matrix) noexcept {
	XMFLOAT4X4 f{};
	XMStoreFloat4x4(&f, matrix);
	Matrix4d result{};
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.m[r][c] = f.m[r][c];
	return result;
}

XMMATRIX ToXMMatrix(const Matrix4d& matrix) noexcept {
	XMFLOAT4X4 f{};
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) f.m[r][c] = static_cast<float>(matrix.m[r][c]);
	return XMLoadFloat4x4(&f);
}

Matrix4d MultiplyMatrix(const Matrix4d& a, const Matrix4d& b) noexcept {
	Matrix4d result{};
	for(int r = 0; r < 4; ++r){
		for(int c = 0; c < 4; ++c){
			double sum = 0.0;
			for(int k = 0; k < 4; ++k) sum += a.m[r][k] * b.m[k][c];
			result.m[r][c] = sum;
		}
	}
	return result;
}

// Gauss-Jordan（部分ピボット）。特異なら単位行列を返す。
Matrix4d InverseMatrix(const Matrix4d& input) noexcept {
	double a[4][8]{};
	for(int r = 0; r < 4; ++r){
		for(int c = 0; c < 4; ++c) a[r][c] = input.m[r][c];
		a[r][4 + r] = 1.0;
	}
	for(int col = 0; col < 4; ++col){
		int pivot = col;
		for(int r = col + 1; r < 4; ++r){
			if(std::fabs(a[r][col]) > std::fabs(a[pivot][col])) pivot = r;
		}
		if(std::fabs(a[pivot][col]) < 1e-300){
			Matrix4d identity{};
			for(int i = 0; i < 4; ++i) identity.m[i][i] = 1.0;
			return identity;
		}
		if(pivot != col){
			for(int c = 0; c < 8; ++c) std::swap(a[pivot][c], a[col][c]);
		}
		const double inv = 1.0 / a[col][col];
		for(int c = 0; c < 8; ++c) a[col][c] *= inv;
		for(int r = 0; r < 4; ++r){
			if(r == col) continue;
			const double factor = a[r][col];
			if(factor == 0.0) continue;
			for(int c = 0; c < 8; ++c) a[r][c] -= factor * a[col][c];
		}
	}
	Matrix4d result{};
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.m[r][c] = a[r][4 + c];
	return result;
}

XMFLOAT3 CameraForward(FXMMATRIX view) noexcept {
	XMFLOAT4X4 inverse{};
	XMStoreFloat4x4(&inverse, XMMatrixInverse(nullptr, view));
	XMFLOAT3 forward{};
	XMStoreFloat3(&forward, XMVector3Normalize(XMVectorSet(inverse._31, inverse._32, inverse._33, 0.0f)));
	return forward;
}

void SetViewport(ID3D11DeviceContext* context, uint32_t width, uint32_t height){
	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(width);
	viewport.Height = static_cast<float>(height);
	viewport.MaxDepth = 1.0f;
	context->RSSetViewports(1, &viewport);
}

} // namespace

bool TemporalAAFeature::IsVerifyMotionRequested(){
	static const bool requested = [](){
		int launchOverride = -1;
		bool verifyMotion = false;
		ParseLaunchOverride(launchOverride, verifyMotion);
		return verifyMotion;
	}();
	return requested;
}

TemporalAAFeature::TemporalAAFeature() = default;
TemporalAAFeature::~TemporalAAFeature() = default;

void TemporalAAFeature::Initialize(const RenderFeatureInitContext& init){
	m_renderSystem = init.renderSystem;
	m_context = init.context;
	ParseLaunchOverride(m_launchOverride, m_verifyMotion);

	ID3D11Device* device = init.device;
	if(!device || !m_context || !m_context->resource) return;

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
	device->CreateDepthStencilState(&depthDesc, m_velocityDepthState.ReleaseAndGetAddressOf());
	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	device->CreateDepthStencilState(&depthDesc, m_noDepthState.ReleaseAndGetAddressOf());

	auto fullscreenVS = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\PostEffectVS.cso");
	m_velocityCameraShader = MakeFullscreenShader(
		fullscreenVS, m_context->resource->Load<PixelShaderData>("Asset\\Shader\\VelocityCameraPS.cso"));
	m_resolveShader = MakeFullscreenShader(
		fullscreenVS, m_context->resource->Load<PixelShaderData>("Asset\\Shader\\TemporalAAResolvePS.cso"));
	m_sharpenShader = MakeFullscreenShader(
		fullscreenVS, m_context->resource->Load<PixelShaderData>("Asset\\Shader\\TemporalAASharpenPS.cso"));
	m_velocityObjectVS = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\VelocityObjectVS.cso");
	m_velocityObjectPS = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\VelocityObjectPS.cso");
}

void TemporalAAFeature::Finalize(){
	m_views.clear();
	m_velocityObjectPS.reset();
	m_velocityObjectVS.reset();
	m_sharpenShader.reset();
	m_resolveShader.reset();
	m_velocityCameraShader.reset();
	m_noDepthState.Reset();
	m_velocityDepthState.Reset();
	m_linearClampSampler.Reset();
	m_constantBuffer.Reset();
}

bool TemporalAAFeature::ResourcesReady() const noexcept {
	return m_constantBuffer && m_linearClampSampler && m_velocityDepthState && m_noDepthState &&
		m_velocityCameraShader && m_resolveShader && m_sharpenShader &&
		m_velocityObjectVS && m_velocityObjectVS->m_VertexShader &&
		m_velocityObjectPS && m_velocityObjectPS->m_PixelShader;
}

TemporalAAFeature::Settings TemporalAAFeature::ResolveSettings() const {
	EngineTemporalAAConfig config;
	if(m_context && m_context->config){
		config = ClampTemporalAAConfig(m_context->config->engineConfig.graphics.temporalAA);
	}
	Settings settings;
	settings.enabled = config.enabled;
	settings.feedback = config.feedback;
	settings.sharpness = config.sharpness;
	if(m_launchOverride >= 0) settings.enabled = m_launchOverride == 1;
	return settings;
}

bool TemporalAAFeature::IsEnabled(const RenderFrameView& view) const {
	if(view.name != PlayerViewName) return false;
	// 設定の有効/無効はOnBeginView / AddPassesで判定する（無効Frameで履歴を確実に捨てるため）。
	// 検証用のカメラ運動もTAA無効時に同じ経路で掛かる（off/on比較のため）。
	return ResourcesReady();
}

uint64_t TemporalAAFeature::ComputeSceneSignature() const {
	if(!m_context || !m_context->sceneManager) return 0;
	uint64_t signature = 0x51ed270b27f0a1c3ull;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		uint64_t value = std::hash<std::string>{}(name);
		if(scene){
			if(const SceneContext* sceneContext = scene->GetSceneContext()){
				value ^= static_cast<uint64_t>(sceneContext->contextID) * 0x9e3779b97f4a7c15ull;
			}
			value ^= reinterpret_cast<std::uintptr_t>(scene.get());
		}
		signature += value * 0xff51afd7ed558ccdull; // 順序に依存しない集約
	}
	return signature;
}

void TemporalAAFeature::ApplyVerifyMotion(RenderPassContext& context, ViewState& state){
	// 自動検証用の決定的なカメラ運動（時間ではなく描画回数で決まる）。
	// 左右の平行移動（視差・遮蔽の露出）と一定速度のパン（全画面の再投影）を重ねる。
	const float t = static_cast<float>(state.verifyMotionFrame++);
	if(state.verifyMotionFrame % 30 == 1){
		std::fprintf(stderr, "[taa] verify-motion view=%llu enabled=%d historyResets=%llu\n",
			static_cast<unsigned long long>(state.verifyMotionFrame),
			state.settings.enabled ? 1 : 0,
			static_cast<unsigned long long>(state.historyResetCount));
	}
	const float strafe = 1.5f * std::sin(t * 0.05f);
	const float yaw = 0.004f * t;
	context.viewMatrix = context.viewMatrix *
		XMMatrixTranslation(-strafe, 0.0f, 0.0f) * XMMatrixRotationY(yaw);
	XMFLOAT4X4 inverse{};
	XMStoreFloat4x4(&inverse, XMMatrixInverse(nullptr, context.viewMatrix));
	context.CameraPosition = XMFLOAT4(inverse._41, inverse._42, inverse._43, 1.0f);
}

void TemporalAAFeature::OnBeginView(RenderFrameView& view){
	if(!view.passContext) return;
	ViewState& state = m_views[view.name];
	state.settings = ResolveSettings();
	state.jittered = false;
	if(m_verifyMotion) ApplyVerifyMotion(*view.passContext, state);

	XMStoreFloat4x4(&state.unjitteredProjection, view.unjitteredProjection);
	state.jitteredProjection = state.unjitteredProjection;
	state.jitter = {};
	if(!state.settings.enabled) return;

	state.jitter = temporal::HaltonJitter(++state.jitterIndex);
	const XMMATRIX jittered = temporal::ApplyProjectionJitter(
		view.unjitteredProjection, state.jitter,
		static_cast<float>(view.width), static_cast<float>(view.height));
	XMStoreFloat4x4(&state.jitteredProjection, jittered);
	view.passContext->projectionMatrix = jittered;
	state.jittered = true;
}

void TemporalAAFeature::UploadConstants(ID3D11DeviceContext* context, const CbTemporal& constants){
	context->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, &constants, 0, 0);
	ID3D11Buffer* buffer = m_constantBuffer.Get();
	context->VSSetConstantBuffers(TemporalConstantSlot, 1, &buffer);
	context->PSSetConstantBuffers(TemporalConstantSlot, 1, &buffer);
}

void TemporalAAFeature::DrawObjectVelocity(
	const RenderPassContext& viewContext,
	ID3D11DeviceContext* deviceContext,
	const XMMATRIX& jitteredProjection,
	CbTemporal constants
){
	if(!m_renderSystem || !m_context || !m_context->graphics) return;
	GraphicsContext* graphics = m_context->graphics;
	const RenderPacketFrameBuffer& packetBuffer = m_renderSystem->GetRenderPacketBuffer();
	if(!packetBuffer.IsReady()) return;

	RenderPassContext passContext = viewContext;
	passContext.passPhase = RenderPhase::PHASE_FORWARD;

	bool pipelineBound = false;
	for(const RenderPacket& packet : packetBuffer.Packets()){
		// Model / Terrain / Wave はPass側のVS/PSで描かれる (Renderableは自前Shaderを持たない)。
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
			deviceContext->VSSetShader(m_velocityObjectVS->m_VertexShader.Get(), nullptr, 0);
			deviceContext->IASetInputLayout(m_velocityObjectVS->m_VertexLayout.Get());
			deviceContext->PSSetShader(m_velocityObjectPS->m_PixelShader.Get(), nullptr, 0);
			graphics->SetBlendMode(BlendMode::None);
			graphics->SetPerCameraConstants(viewContext.CameraPosition, viewContext.viewMatrix, jitteredProjection);
			pipelineBound = true;
		}
		StoreTransposed(constants.TemporalPrevWorld,
			LoadRenderPacketMatrix(packet.transform.previousWorldMatrix));
		UploadConstants(deviceContext, constants);
		deviceContext->OMSetDepthStencilState(m_velocityDepthState.Get(), 0);
		renderable->Execute(passContext, packet);
	}
}

void TemporalAAFeature::AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view){
	if(stage != RenderStage::AfterForward || !view.passContext) return;
	auto found = m_views.find(view.name);
	if(found == m_views.end()) return;
	ViewState& state = found->second;
	// TAA無効でも、動きのぼかしがあれば速度だけを作る。
	const bool resolves = state.jittered;
	if(!resolves && !PostGraphRenderer::Instance().WantsVelocity()){
		// 履歴は次に有効になった時に作り直す。
		state.hasPrevious = false;
		return;
	}

	RenderPassContext* context = view.passContext;
	const uint32_t width = view.width;
	const uint32_t height = view.height;

	// ---- 履歴（Persistent, ping-pong）----
	const RHI::FrameResourceDesc historyDesc =
		RHI::FrameResourceDesc::Texture(width, height, RHI::Format::RGBA16_Float);
	bool createdA = false;
	bool createdB = false;
	const FrameResourceHandle historyA = resolves ? graph.Persistent("TemporalAA.HistoryA", historyDesc, &createdA) : FrameResourceHandle{};
	const FrameResourceHandle historyB = resolves ? graph.Persistent("TemporalAA.HistoryB", historyDesc, &createdB) : FrameResourceHandle{};
	const FrameResourceHandle historyWrite = state.historyWriteIndex == 0 ? historyA : historyB;
	const FrameResourceHandle historyRead = state.historyWriteIndex == 0 ? historyB : historyA;

	// ---- 履歴リセット判定 ----
	const XMMATRIX viewMatrix = context->viewMatrix;
	const XMMATRIX unjittered = XMLoadFloat4x4(&state.unjitteredProjection);
	const XMMATRIX jittered = XMLoadFloat4x4(&state.jitteredProjection);
	const XMMATRIX currentViewProjection = viewMatrix * unjittered;
	const uint64_t sceneSignature = ComputeSceneSignature();
	const uint64_t cameraEntity = context->cameraData.ref.GetEntityID().GetPackedValue();
	const XMFLOAT3 cameraPosition(context->CameraPosition.x, context->CameraPosition.y, context->CameraPosition.z);
	const XMFLOAT3 cameraForward = CameraForward(viewMatrix);

	bool reset = !state.hasPrevious || createdA || createdB ||
		(resolves && (state.historyWidth != width || state.historyHeight != height)) ||
		sceneSignature != state.previousSceneSignature ||
		cameraEntity != state.previousCameraEntity;
	if(!reset){
		const float dx = cameraPosition.x - state.previousCameraPosition.x;
		const float dy = cameraPosition.y - state.previousCameraPosition.y;
		const float dz = cameraPosition.z - state.previousCameraPosition.z;
		const float dot = cameraForward.x * state.previousCameraForward.x +
			cameraForward.y * state.previousCameraForward.y +
			cameraForward.z * state.previousCameraForward.z;
		reset = dx * dx + dy * dy + dz * dz > CameraCutDistance * CameraCutDistance ||
			dot < CameraCutCosAngle;
	}
	if(reset){
		++state.historyResetCount;
		if(m_verifyMotion){
			// TAA-DEBUG: 履歴リセットの発生Frameと理由（決定性調査用）。
			std::fprintf(stderr, "[taa] reset view=%llu prev=%d A=%d B=%d size=%d scene=%d cam=%d\n",
				static_cast<unsigned long long>(state.verifyMotionFrame),
				state.hasPrevious ? 1 : 0, createdA ? 1 : 0, createdB ? 1 : 0,
				(state.historyWidth != width || state.historyHeight != height) ? 1 : 0,
				sceneSignature != state.previousSceneSignature ? 1 : 0,
				cameraEntity != state.previousCameraEntity ? 1 : 0);
		}
	}

	const XMMATRIX previousViewProjection = reset
		? currentViewProjection
		: XMLoadFloat4x4(&state.previousViewProjection);

	auto constants = std::make_shared<CbTemporal>();
	std::memset(constants.get(), 0, sizeof(CbTemporal));
	StoreTransposed(constants->TemporalCurViewProj, currentViewProjection);
	StoreTransposed(constants->TemporalPrevViewProj, previousViewProjection);
	{
		// 再投影行列を倍精度で合成する（GPUでの逆変換→再投影の2段計算は遠景で桁落ちし、
		// ドライバの命令最適化の差で丸めが揺れてRun間の非決定性になったため）。
		const Matrix4d inverseJitteredViewProjection =
			InverseMatrix(MultiplyMatrix(ToMatrix4d(viewMatrix), ToMatrix4d(jittered)));
		const Matrix4d previous = ToMatrix4d(previousViewProjection);
		StoreTransposed(constants->TemporalReprojectPoint,
			ToXMMatrix(MultiplyMatrix(inverseJitteredViewProjection, previous)));
		// (x, y, z, w) -> (x - cx w, y - cy w, z - cz w, 0): 同次座標のままカメラ位置を引き方向にする。
		Matrix4d toDirection{};
		toDirection.m[0][0] = 1.0; toDirection.m[1][1] = 1.0; toDirection.m[2][2] = 1.0;
		toDirection.m[3][0] = -static_cast<double>(context->CameraPosition.x);
		toDirection.m[3][1] = -static_cast<double>(context->CameraPosition.y);
		toDirection.m[3][2] = -static_cast<double>(context->CameraPosition.z);
		StoreTransposed(constants->TemporalReprojectDirection,
			ToXMMatrix(MultiplyMatrix(MultiplyMatrix(inverseJitteredViewProjection, toDirection), previous)));
	}
	XMStoreFloat4x4(&constants->TemporalPrevWorld, XMMatrixIdentity());
	constants->TemporalCameraPosition = context->CameraPosition;
	constants->TemporalScreen = XMFLOAT4(
		static_cast<float>(width), static_cast<float>(height),
		1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
	constants->TemporalJitter = XMFLOAT4(
		state.jitter.pixelX / static_cast<float>(width),
		state.jitter.pixelY / static_cast<float>(height),
		state.jitter.pixelX, state.jitter.pixelY);
	constants->TemporalParams = XMFLOAT4(
		state.settings.feedback,
		state.settings.sharpness,
		reset ? 0.0f : 1.0f,
		(std::max)(TemporalAAFeedbackMin, state.settings.feedback - 0.1f));

	// 次Frameのための状態更新（Graphは同Frame内に実行される）。
	XMStoreFloat4x4(&state.previousViewProjection, currentViewProjection);
	state.hasPrevious = true;
	state.historyWriteIndex ^= 1;
	state.historyWidth = resolves ? width : 0;   // 速度だけの間は履歴が古くなるので、次に使う時に捨てる
	state.historyHeight = height;
	state.previousSceneSignature = sceneSignature;
	state.previousCameraEntity = cameraEntity;
	state.previousCameraPosition = cameraPosition;
	state.previousCameraForward = cameraForward;

	const FrameResourceHandle sceneColor = view.Get(FrameResource::SceneColor);
	const FrameResourceHandle sceneDepth = view.Get(FrameResource::SceneDepth);
	const FrameResourceHandle velocity = view.Get(FrameResource::Velocity);
	// 出力はPlayerPassの最終結果（PostEffectなし時）になり得るため、View専用のPersistentにする
	// （Transientだと同Frameの別ViewのGraphに物理Textureを再利用される）。
	const FrameResourceHandle output = resolves ? graph.Persistent("TemporalAA.Output", historyDesc) : FrameResourceHandle{};
	const float sharpness = state.settings.sharpness;

	auto bindFullscreen = [this](RenderFramePassContext& pass, const CbTemporal& cb, uint32_t w, uint32_t h){
		ID3D11DeviceContext* dc = pass.Context();
		UploadConstants(dc, cb);
		dc->OMSetDepthStencilState(m_noDepthState.Get(), 0);
		pass.Graphics()->SetBlendMode(BlendMode::None);
		pass.Graphics()->SetCullMode(CullMode::None);
		SetViewport(dc, w, h);
	};

	// 1. カメラ速度（深度から全画面）。GBufferのVelocity（0クリア）を全画素上書きする。
	graph.AddPass("TemporalAA.CameraVelocity",
		[&](RenderFramePassBuilder& b){
			b.ReadTexture(sceneDepth);
			b.WriteRenderTarget(velocity);
			b.SetTimingGroup(GpuPassTimingScope::PlayerVelocity);
		},
		[this, constants, sceneDepth, velocity, width, height, bindFullscreen](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			ID3D11RenderTargetView* rtv = pass.RTV(velocity);
			dc->OMSetRenderTargets(1, &rtv, nullptr);
			bindFullscreen(pass, *constants, width, height);
			ID3D11ShaderResourceView* depth = pass.SRV(sceneDepth);
			dc->PSSetShaderResources(0, 1, &depth);
			pass.Graphics()->DrawQuad(m_velocityCameraShader.get(), nullptr);
			ID3D11ShaderResourceView* nullSrv = nullptr;
			dc->PSSetShaderResources(0, 1, &nullSrv);
		});

	// 2. 動いたObject（World行列が前Frameと異なる）を深度テスト付きで上書き。
	graph.AddPass("TemporalAA.ObjectVelocity",
		[&](RenderFramePassBuilder& b){
			b.ReadDepth(sceneDepth);
			b.WriteRenderTarget(velocity);
			b.SetTimingGroup(GpuPassTimingScope::PlayerVelocity);
		},
		[this, constants, context, sceneDepth, velocity, width, height, jittered](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			ID3D11RenderTargetView* rtv = pass.RTV(velocity);
			dc->OMSetRenderTargets(1, &rtv, pass.DSV(sceneDepth));
			SetViewport(dc, width, height);
			DrawObjectVelocity(*context, dc, jittered, *constants);
			ID3D11RenderTargetView* nullRtv = nullptr;
			dc->OMSetRenderTargets(1, &nullRtv, nullptr);
		});

	if(!resolves){
		// 後ろの Pass のために、TAA の後と同じ状態へ戻す。
		graph.AddPass("TemporalAA.Restore", [](RenderFramePassBuilder&){},
			[context](RenderFramePassContext& pass){
				pass.Graphics()->SetPerCameraConstants(context->CameraPosition, context->viewMatrix, context->projectionMatrix);
				pass.Graphics()->SetBlendMode(BlendMode::Alpha);
				pass.Graphics()->SetDepthMode(DepthMode::ReadOnly);
			});
		return;
	}

	// 3. Resolve → 履歴（シャープ化前の線形HDR）。
	graph.AddPass("TemporalAA.Resolve",
		[&](RenderFramePassBuilder& b){
			b.ReadTexture(sceneColor);
			b.ReadTexture(historyRead);
			b.ReadTexture(velocity);
			b.ReadTexture(sceneDepth);
			b.WriteRenderTarget(historyWrite);
			b.SetTimingGroup(GpuPassTimingScope::PlayerTemporalAA);
		},
		[this, constants, sceneColor, historyRead, velocity, sceneDepth, historyWrite, width, height, bindFullscreen](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			ID3D11RenderTargetView* rtv = pass.RTV(historyWrite);
			dc->OMSetRenderTargets(1, &rtv, nullptr);
			bindFullscreen(pass, *constants, width, height);
			ID3D11SamplerState* sampler = m_linearClampSampler.Get();
			dc->PSSetSamplers(TemporalSamplerSlot, 1, &sampler);
			ID3D11ShaderResourceView* inputs[4] = {
				pass.SRV(sceneColor), pass.SRV(historyRead), pass.SRV(velocity), pass.SRV(sceneDepth)
			};
			dc->PSSetShaderResources(0, 4, inputs);
			pass.Graphics()->DrawQuad(m_resolveShader.get(), nullptr);
			ID3D11ShaderResourceView* nullInputs[4] = {};
			dc->PSSetShaderResources(0, 4, nullInputs);
		});

	// 4. Sharpen（またはコピー）→ 新しいSceneColor。履歴にはシャープ化を累積しない。
	auto restoreUnjittered = [context, unjittered](RenderFramePassContext& pass){
		// PostEffect / Overlay UI はジッターなしの画像と行列で動かす。
		context->projectionMatrix = unjittered;
		pass.Graphics()->SetPerCameraConstants(context->CameraPosition, context->viewMatrix, unjittered);
		pass.Graphics()->SetBlendMode(BlendMode::Alpha);
		pass.Graphics()->SetDepthMode(DepthMode::ReadOnly);
	};
	if(sharpness > 0.001f){
		graph.AddPass("TemporalAA.Sharpen",
			[&](RenderFramePassBuilder& b){
				b.ReadTexture(historyWrite);
				b.WriteRenderTarget(output);
				b.SetTimingGroup(GpuPassTimingScope::PlayerTemporalAA);
			},
			[this, constants, historyWrite, output, width, height, bindFullscreen, restoreUnjittered](RenderFramePassContext& pass){
				ID3D11DeviceContext* dc = pass.Context();
				ID3D11RenderTargetView* rtv = pass.RTV(output);
				dc->OMSetRenderTargets(1, &rtv, nullptr);
				bindFullscreen(pass, *constants, width, height);
				ID3D11ShaderResourceView* resolved = pass.SRV(historyWrite);
				dc->PSSetShaderResources(0, 1, &resolved);
				pass.Graphics()->DrawQuad(m_sharpenShader.get(), nullptr);
				ID3D11ShaderResourceView* nullSrv = nullptr;
				dc->PSSetShaderResources(0, 1, &nullSrv);
				ID3D11SamplerState* nullSampler = nullptr;
				dc->PSSetSamplers(TemporalSamplerSlot, 1, &nullSampler);
				restoreUnjittered(pass);
			});
	} else {
		graph.AddPass("TemporalAA.Copy",
			[&](RenderFramePassBuilder& b){
				b.CopySource(historyWrite);
				b.CopyDest(output);
				b.SetTimingGroup(GpuPassTimingScope::PlayerTemporalAA);
			},
			[historyWrite, output, restoreUnjittered](RenderFramePassContext& pass){
				pass.Context()->CopyResource(pass.Resource(output), pass.Resource(historyWrite));
				restoreUnjittered(pass);
			});
	}
	view.Set(FrameResource::SceneColor, output);
}

RENDER_FEATURE_REGISTER(TemporalAAFeature);
