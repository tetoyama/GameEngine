// =======================================================================
//
// graphicsContext.h
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1.h>
#include <DirectXMath.h>
#include <dwrite.h>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "Service/IService.h"
#include "GpuFrameTiming.h"
#include "D3D11ConstantBufferUpload.h"
#include "Service/Graphics/RHI/RHIService.h"
#include "Shader/Common.hlsl"

// Effekseer の型は前方宣言だけにする（graphicsContext.h を含むだけの翻訳単位に vendored Effekseer の
// include path を要求しない。CI Smoke Test など）。GetEffectManager() を呼ぶ側が <Effekseer.h> を include する。
namespace Effekseer {
class Manager;
template <typename T> class RefPtr;
using ManagerRef = RefPtr<Manager>;
}

class RenderEffectSystem;
class DebugLogService;

enum class BlendMode {
	None,
	Alpha,
	Additive,
	Subtract,
	Multiply,
	Screen,
	COUNT
};

enum class DepthMode {
	Write,
	ReadOnly,
	Disable,
	COUNT
};

enum class CullMode {
	Back,
	Front,
	None
};

class PostEffectShader {
public:
	Microsoft::WRL::ComPtr<ID3D11VertexShader> m_VS;
	Microsoft::WRL::ComPtr<ID3D11PixelShader> m_PS;
	Microsoft::WRL::ComPtr<ID3D11InputLayout> m_InputLayout;

	void Bind(ID3D11DeviceContext* context){
		context->VSSetShader(m_VS.Get(), nullptr, 0);
		context->PSSetShader(m_PS.Get(), nullptr, 0);
		context->IASetInputLayout(m_InputLayout.Get());
	}
};

struct PostProcessNode {
	int id;
	std::string shaderPath;
	float resolutionScale = 1.0f;
	UINT outputWidth = 0;
	UINT outputHeight = 0;
	int mipLevels = 1;
	DirectX::XMFLOAT4 param = {0,0,0,0};
	std::vector<int> inputs;
	std::unordered_map<std::string, float> parameters;
	PostEffectShader shader;
	ID3D11Texture2D* tex;
	ID3D11RenderTargetView** rtv;
	ID3D11ShaderResourceView* srv;
};

struct CameraPostEffect;

enum class PostProcessBufferID {
	BufferA,
	BufferB
};

class GraphicsContext : public IService {
public:
	// ドット絵を描く間だけ、画像の拡大 (Pixel Shader の s0) をぼかさない設定にする。
	class PixelSamplerScope {
	public:
		PixelSamplerScope(GraphicsContext& graphics, bool enabled)
			: m_context(enabled && graphics.m_PixelSampler ? graphics.GetDeviceContext() : nullptr){
			if(!m_context) return;
			m_context->PSGetSamplers(0, 1, m_previous.GetAddressOf());
			m_context->PSSetSamplers(0, 1, graphics.m_PixelSampler.GetAddressOf());
		}
		~PixelSamplerScope(){ if(m_context) m_context->PSSetSamplers(0, 1, m_previous.GetAddressOf()); }
		PixelSamplerScope(const PixelSamplerScope&) = delete;
		PixelSamplerScope& operator=(const PixelSamplerScope&) = delete;
	private:
		ID3D11DeviceContext* m_context;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_previous;
	};

	// M-5 Phase 2: 共有定数バッファ(b0/b1/b2)のUpload戦略。
	// 生成(CreateConstantBuffers)と全Upload経路がこの1定数を共有するため、
	// 問題発生時はUpdateSubresourceへ戻すだけでロールバックできる。
	// DynamicMapはDYNAMIC + Map(WRITE_DISCARD)でCPUミラー全体を書き込む。
	static constexpr D3D11ConstantBufferUploadStrategy
		kConstantBufferUploadStrategy =
			D3D11ConstantBufferUploadStrategy::DynamicMap;

	explicit GraphicsContext(
		DebugLogService* debugLog = nullptr,
		RHI::RenderHardwareInterfaceService* rhiService = nullptr
	)
		: m_DebugLog(debugLog),
		  m_RHIService(rhiService)
	{}

	bool Initialize(HWND hwnd, UINT width, UINT height);
	void Shutdown() override;

	void Clear(const float clearColor[4]);
	void WaitForFrameLatency();
	void Present(bool vsync);
	bool SetMaximumFrameLatency(UINT frameCount){
		frameCount = (std::max)(1u, (std::min)(5u, frameCount));

		if(!m_SwapChain || !m_Device){
			m_MaximumFrameLatency = frameCount;
			return false;
		}

		HRESULT hr = E_FAIL;
		Microsoft::WRL::ComPtr<IDXGISwapChain2> swapChain2;
		if(SUCCEEDED(m_SwapChain.As(&swapChain2))){
			hr = swapChain2->SetMaximumFrameLatency(frameCount);
		}else{
			Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDevice1;
			if(SUCCEEDED(m_Device.As(&dxgiDevice1))){
				hr = dxgiDevice1->SetMaximumFrameLatency(frameCount);
			}
		}

		if(SUCCEEDED(hr)){
			m_MaximumFrameLatency = frameCount;
			return true;
		}
		return false;
	}
	UINT GetMaximumFrameLatency() const noexcept {
		return m_MaximumFrameLatency;
	}
	bool IsFrameLatencyWaitableObjectEnabled() const noexcept {
		return m_FrameLatencyWaitableObjectEnabled;
	}
	uint64_t GetFrameLatencyWaitTimeoutCount() const noexcept {
		return m_FrameLatencyWaitTimeoutCount;
	}

	void BeginGpuFrameTiming(uint64_t frameSerial);
	void EndGpuFrameTiming();
	std::vector<GpuFrameTimingResult> ConsumeResolvedGpuFrameTimings();
	bool IsTearingSupported() const noexcept { return m_TearingSupported; }

	RHI::BackendType GetBackendType() const noexcept {
		return m_RHIService
			? m_RHIService->GetSelectedBackend()
			: RHI::BackendType::Direct3D11;
	}

	RHI::RenderHardwareInterfaceService* GetRHIService() const noexcept {
		return m_RHIService;
	}

	ID3D11Device* GetDevice() const{return m_Device.Get();}
	ID3D11DeviceContext* GetDeviceContext() const{return m_DeviceContext.Get();}
	IDXGISwapChain* GetSwapChain() const{return m_SwapChain.Get();}

	// H2: デバイスロスト検出。Present/ResizeBuffersがDEVICE_REMOVED/RESETを返した場合にtrueとなる。
	// メインループはこれを検出して制御された終了へ移る(null参照Crash/黒画面固定を避ける)。
	bool IsDeviceLost() const { return m_DeviceLost; }

	// H2 Phase 2a-1: 実TDRを伴わないデバイスロスト検証用フック。
	// 検出ログ→m_DeviceLost→メインループ側の処理、という経路の順序検証に使う。
	// 実デバイスは無効化されないため、リソース無効化を伴う本番検証は
	// dxcap -forcetdr で行うこと（Docs/StepH2_Device_Lost_Recovery_Design.md）。
	void MarkDeviceLostForTest();
	ID3D11RenderTargetView* GetRenderTargetView() {return m_RenderTargetView;}
	ID3D11RenderTargetView** GetpRenderTargetView(){return &m_RenderTargetView;}
	ID3D11ShaderResourceView* GetRenderTargetSRV() { return m_SRV.Get(); }
	ID3D11DepthStencilView* GetDepthStencilView() {return m_DepthStencilView;}
	ID2D1Factory* GetD2DFactory() const{return m_d2dFactory.Get();}
	IDWriteFactory* GetDWriteFactory() const{return m_dwriteFactory.Get();}
	ID3D11Buffer* GetWorldConstantBuffer() { return m_CbPerObject; }

	// Effekseer Manager（初回呼び出しでRendererを作る）。Managerの操作は GetEffectSystem()->Mutex() の下で行う。
	Effekseer::ManagerRef GetEffectManager();
	RenderEffectSystem* GetEffectSystem() noexcept { return m_EffectSystem; }
	LightBuffer* GetLight() { return &m_CbPerFrameData; }

	void SetDepthMode(const DepthMode& mode);
	void SetBlendMode(const BlendMode& mode);
	void SetWorldMatrix(const DirectX::XMMATRIX& WorldMatrix);
	void SetViewMatrix(const DirectX::XMMATRIX& ViewMatrix);
	void SetProjectionMatrix(const DirectX::XMMATRIX& ProjectionMatrix);
	void SetUVMatrixBuffer(const UVMatrixBuffer& uv);
	void SetMaterial(const MATERIAL& Material);
	void SetLight(LightBuffer* Light);
	void SetCameraPosition(const float4& cameraPosition);
	void SetParameter(const float4& param);
	void SetObjectInfo(const ObjectInfo& ObjectInfo);

	void StageObjectInfo(const ObjectInfo& objectInfo) noexcept {
		m_CbPerObjectData.SceneID = objectInfo.SceneID;
		m_CbPerObjectData.ObjectID = objectInfo.ObjectID;
		m_CbPerObjectData.ShaderID = objectInfo.ShaderID;
	}

	// ISSUE-064: GBuffer の LOD Cross-fade Dither 符号を CPU ミラーへ置く (次の SetPerObjectConstants で転送)。
	void StageLodFade(uint32_t code) noexcept {
		m_CbPerObjectData.LodFade = code;
	}

	// M-5 Phase 1: 関連フィールドをCPUミラーへまとめて反映し、
	// 定数バッファ全体のUploadを1回に集約する。
	// 既存の個別Setterは即時Upload契約を維持する。
	void SetPerCameraConstants(
		const float4& cameraPosition,
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& projection
	){
		m_CbPerCameraData.CameraPosition = cameraPosition;
		DirectX::XMStoreFloat4x4(
			&m_CbPerCameraData.View,
			DirectX::XMMatrixTranspose(view)
		);
		DirectX::XMStoreFloat4x4(
			&m_CbPerCameraData.Projection,
			DirectX::XMMatrixTranspose(projection)
		);
		D3D11ConstantBufferUpload::Upload(
			m_DeviceContext.Get(),
			m_CbPerCamera,
			m_CbPerCameraData,
			kConstantBufferUploadStrategy
		);
	}

	void SetPerCameraConstants(
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& projection
	){
		SetPerCameraConstants(
			m_CbPerCameraData.CameraPosition,
			view,
			projection
		);
	}

	void SetPerObjectConstants(
		const DirectX::XMMATRIX& world,
		const MATERIAL& material,
		const UVMatrixBuffer& uv
	){
		DirectX::XMStoreFloat4x4(
			&m_CbPerObjectData.World,
			DirectX::XMMatrixTranspose(world)
		);
		m_CbPerObjectData.Material = material;
		m_CbPerObjectData.UVStart = uv.UVStart;
		m_CbPerObjectData.UVEnd = uv.UVEnd;
		D3D11ConstantBufferUpload::Upload(
			m_DeviceContext.Get(),
			m_CbPerObject,
			m_CbPerObjectData,
			kConstantBufferUploadStrategy
		);
	}

	// Static BatchのWorldはInstance Bufferから供給されるため、CPUミラー内の
	// Worldを維持したままMaterial / UV / ObjectInfoだけを一括更新する。
	void SetStaticBatchObjectConstants(
		const MATERIAL& material,
		const UVMatrixBuffer& uv,
		const ObjectInfo& objectInfo
	){
		m_CbPerObjectData.Material = material;
		m_CbPerObjectData.UVStart = uv.UVStart;
		m_CbPerObjectData.UVEnd = uv.UVEnd;
		StageObjectInfo(objectInfo);
		D3D11ConstantBufferUpload::Upload(
			m_DeviceContext.Get(),
			m_CbPerObject,
			m_CbPerObjectData,
			kConstantBufferUploadStrategy
		);
	}

	// b10。重ね貼りや法線の強さを使う描画の直前に呼ぶ。
	void SetSurfaceConstants(const CbSurface& data){
		D3D11ConstantBufferUpload::Upload(m_DeviceContext.Get(), m_CbSurface, data, kConstantBufferUploadStrategy);
		m_DeviceContext->PSSetConstantBuffers(10, 1, &m_CbSurface);
	}

	void ResetViewport();
	void ResetBuffer(const float clearColor[4]);
	void SetWorldViewProjection2D();
	void SetCullMode(CullMode set);
	void Resize(UINT width, UINT height);

	bool CreateVertexShader(
		const char* fileName,
		ID3D11VertexShader** vertexShader,
		ID3D11InputLayout** inputLayout
	);

	// CreateVertexShader と同じ Input Layout で、コンパイル済み bytecode から作る (ISSUE-054 Shader Hot Reload)。
	bool CreateVertexShaderFromBytecode(
		const void* bytecode,
		size_t size,
		ID3D11VertexShader** vertexShader,
		ID3D11InputLayout** inputLayout
	);

	bool CreatePixelShader(
		const char* fileName,
		ID3D11PixelShader** pixelShader
	);

	ID3D11ComputeShader* GetSkinningShader() {
		return csSkinning;
	}

	void ApplyPostProcessChain(
		std::vector<PostProcessNode>& effects,
		ID3D11ShaderResourceView* initialSRV,
		ID3D11ShaderResourceView* const* gbufferSRVs = nullptr,
		int gbufferCount = 0
	);

	ID3D11ShaderResourceView* GetPostProcessResultSRV() const{
		return GetCurrentSRV();
	}

	void BlitToBackBuffer(PostEffectShader* copyShader){
		m_DeviceContext->OMSetRenderTargets(1, &m_RenderTargetView, nullptr);
		ID3D11ShaderResourceView* inputSRV = GetCurrentSRV();
		DrawQuad(copyShader, inputSRV);
	}

	void DrawQuad(PostEffectShader* shader, ID3D11ShaderResourceView* inputSRV);
	void DrawQuad();
	ID3D11ShaderResourceView* GetCurrentSRV() const;

	UINT m_width = 0;
	UINT m_height = 0;
	ID3D11ShaderResourceView* m_CurrentSRV = nullptr;
	ID3D11RenderTargetView** m_CurrentRTV = nullptr;

private:
	HRESULT CreateSelectedD3D11DeviceAndSwapChain(
		IDXGIAdapter* adapter,
		D3D_DRIVER_TYPE driverType,
		HMODULE software,
		UINT flags,
		const D3D_FEATURE_LEVEL* featureLevels,
		UINT featureLevelsCount,
		UINT sdkVersion,
		const DXGI_SWAP_CHAIN_DESC* swapChainDesc,
		IDXGISwapChain** swapChain,
		ID3D11Device** device,
		D3D_FEATURE_LEVEL* featureLevel,
		ID3D11DeviceContext** immediateContext
	){
		if(GetBackendType() != RHI::BackendType::Direct3D11){
			return DXGI_ERROR_UNSUPPORTED;
		}
		return ::D3D11CreateDeviceAndSwapChain(
			adapter,
			driverType,
			software,
			flags,
			featureLevels,
			featureLevelsCount,
			sdkVersion,
			swapChainDesc,
			swapChain,
			device,
			featureLevel,
			immediateContext
		);
	}

	bool CreateDeviceAndSwapChain(HWND hwnd, UINT width, UINT height);
	bool CreateDepthStencilState();
	bool CreateSamplerState();
	bool CreateConstantBuffers();
	bool CreateRasterizerState();
	bool CreateRenderTargetView();
	bool CreateBlendState();
	bool CreateDepthStencilBufferAndView(UINT width, UINT height);
	bool CreateComputeSkinningShader();
	bool CreateD2DResources(HWND hwnd);
	bool CreateFullScreenQuad();
	bool CreateBuffer(UINT width, UINT height);
	bool CreateEffectSystem();
	bool ReadFileToBuffer(const char* fileName, std::vector<char>& buffer);

	struct GpuFrameTimingQuerySet {
		Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
		Microsoft::WRL::ComPtr<ID3D11Query> beginTimestamp;
		Microsoft::WRL::ComPtr<ID3D11Query> endTimestamp;
		uint64_t submittedFrameSerial = 0;
		bool pending = false;
	};

	static constexpr size_t kGpuTimingBufferedFrames = 4;
	bool CreateGpuFrameTimingQueries();
	void ResolveGpuFrameTimingQueries();

	Microsoft::WRL::ComPtr<ID3D11Device> m_Device;
	Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_DeviceContext;
	Microsoft::WRL::ComPtr<IDXGISwapChain> m_SwapChain;
	ID3D11RenderTargetView* m_RenderTargetView = nullptr;
	ID3D11DepthStencilView* m_DepthStencilView = nullptr;

	ID3D11Buffer* m_CbPerFrame = nullptr;
	ID3D11Buffer* m_CbPerCamera = nullptr;
	ID3D11Buffer* m_CbPerObject = nullptr;
	ID3D11Buffer* m_CbSurface = nullptr;
	DebugLogService* m_DebugLog = nullptr;

	// H2: デバイスロスト状態。true以降はGraceful終了へ向かう。
	bool m_DeviceLost = false;
	// hrがDEVICE_REMOVED/RESETならGetDeviceRemovedReasonをログしm_DeviceLostを立てる。戻り値=デバイスロストか否か。
	bool HandleDeviceLostHResult(long hr, const char* where);
	RHI::RenderHardwareInterfaceService* m_RHIService = nullptr;

	CbPerFrame m_CbPerFrameData{};
	CbPerCamera m_CbPerCameraData{};
	CbPerObject m_CbPerObjectData{};

	ID3D11ComputeShader* csSkinning = nullptr;
	ID3D11DepthStencilState* m_DepthStates[(int)DepthMode::COUNT] = {};
	// Post Effect Chain専用（s0）: Linear + CLAMP。画面空間のBlur等が反対側の画面端を
	// 拾わないようにする。MaterialのUV Tiling用WRAPサンプラーとは分ける。
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_PostEffectSampler;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> m_PixelSampler;
	Microsoft::WRL::ComPtr<ID3D11BlendState> m_BlendStates[(int)BlendMode::COUNT];
	BlendMode m_CurrentBlendMode = BlendMode::COUNT;

	DXGI_FORMAT m_backBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	DXGI_FORMAT m_depthStencilFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;

	Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
	Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_Buffer;
	Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_RTV;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_SRV;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_FullScreenVB;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_FullScreenIB;

	std::array<GpuFrameTimingQuerySet, kGpuTimingBufferedFrames> m_GpuTimingQueries{};
	size_t m_GpuTimingWriteIndex = 0;
	int m_ActiveGpuTimingIndex = -1;
	bool m_GpuTimingAvailable = false;
	std::vector<GpuFrameTimingResult> m_ResolvedGpuFrameTimings;

	RenderEffectSystem* m_EffectSystem = nullptr;
	bool m_TearingSupported = false;

	UINT m_SwapChainFlags = 0;
	HANDLE m_FrameLatencyWaitableObject = nullptr;
	bool m_FrameLatencyWaitableObjectEnabled = false;
	bool m_FrameLatencyWaitWarningLogged = false;
	uint64_t m_FrameLatencyWaitTimeoutCount = 0;
	UINT m_MaximumFrameLatency = 1;
	static constexpr DWORD kFrameLatencyWaitTimeoutMilliseconds = 100;
};
