// =======================================================================
// 
// graphicsContext.cpp
// 
// =======================================================================
#include "graphicsContext.h"
#include "Project/ProjectAssetPaths.h"


#include <algorithm>
#include <stdexcept>
#include <cstdio> // sprintf_s (H2 デバイスロストログ整形)
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <windows.h> // GetDpiForWindowを使用するために必要
#include <dxgi1_5.h> // [FIX] IDXGIFactory5 / DXGI_FEATURE_PRESENT_ALLOW_TEARING のために必要

#include <Effekseer.h>
#include "renderEffectSystem.h"
#include "Effekseer/EffekseerEditorBackend.h"
#include "DebugTools/DebugSystem.h"

#include <io.h>

#pragma warning(push)			//警告の抑制の範囲の開始地点
#pragma warning(disable:4005)	//マクロの再定義の警告をなくす？
// Direct3Dの型・クラス・関数などを呼べるようにする
#include <d3dcompiler.h>
#define DIRECTINPUT_VERSION 0x0800
#include "dinput.h"
#include "mmsystem.h"
#pragma warning(pop)			//警告の抑制の範囲の終了地点

//テクスチャサポートライブラリ
#include "Backends/DirectX11/DirectXTex.h"

//リンカーを使ってライブラリのリンクをしている
// 2D
#pragma comment(lib,"d2d1.lib")
#pragma comment(lib,"dwrite.lib")
// 3D
#pragma comment (lib, "d3d11.lib")
#pragma comment (lib, "d3dcompiler.lib")

// 固有IDライブラリ
#pragma comment (lib, "dxguid.lib")
#pragma comment (lib, "dxgi.lib")
// DirectInput
#pragma comment (lib, "dinput8.lib")

#define SAFE_RELEASE(p) if(p){ p->Release(); p = nullptr;}
#define GRAPHICS_LOG(level, msg) do { if(m_DebugLog) { m_DebugLog->Log(level, msg, __FUNCTION__, __FILE__, __LINE__); } } while(0)

bool GraphicsContext::Initialize(HWND hwnd, UINT width, UINT height){
	GRAPHICS_LOG(LogLevel::Info, "GraphicsContext の初期化を開始します");

	if(!CreateDeviceAndSwapChain(hwnd, width, height)){
		return false;
	}

	if(!CreateRasterizerState()){
		return false;
	}

	if(!CreateBlendState()){
		return false;
	}

	if(!CreateDepthStencilState()){
		return false;
	}

	if(!CreateSamplerState()){
		return false;
	}

	if(!CreateConstantBuffers()){
		return false;
	}

	if(!CreateRenderTargetView()){
		return false;
	}

	if(!CreateDepthStencilBufferAndView(width, height)){
		return false;
	}

	if(!CreateD2DResources(hwnd)){
		return false;
	}

	if(!CreateComputeSkinningShader()){
		return false;
	}

	if(!CreateEffectSystem()){
		return false;
	}

	if(!CreateFullScreenQuad()){
		return false;
	}

	if(!CreateGpuFrameTimingQueries()){
		GRAPHICS_LOG(LogLevel::Warning, "GPU Timestamp Queryの初期化に失敗したためGPU Frame Time計測を無効化します");
	}

	Resize(width, height);

	m_DeviceContext->OMSetRenderTargets(1, &m_RenderTargetView, m_DepthStencilView);
	GRAPHICS_LOG(LogLevel::Info, "GraphicsContext の初期化が完了しました");

	return true;
}

void GraphicsContext::Shutdown(){
	GRAPHICS_LOG(LogLevel::Info, "GraphicsContext を終了します");
	m_PostEffectSampler.Reset();

	if(m_EffectSystem){
		m_EffectSystem->Shutdown();
		delete m_EffectSystem;
		m_EffectSystem = nullptr;
	}

	SAFE_RELEASE(m_CbPerFrame);
	SAFE_RELEASE(m_CbPerCamera);
	SAFE_RELEASE(m_CbPerObject);
	SAFE_RELEASE(m_CbSurface);

	SAFE_RELEASE(m_RenderTargetView);
	SAFE_RELEASE(m_DepthStencilView);
	for(int i = 0; i < (int)DepthMode::COUNT; i++){
		SAFE_RELEASE(m_DepthStates[i]);
	}
	SAFE_RELEASE(csSkinning);

	if(m_DeviceContext){
		m_DeviceContext->ClearState();  // すべてのバインドリソースを解除
		m_DeviceContext->Flush();       // GPU キューを空にする
	}

	for(auto& timing : m_GpuTimingQueries){
		timing.disjoint.Reset();
		timing.beginTimestamp.Reset();
		timing.endTimestamp.Reset();
		timing.pending = false;
	}
	m_GpuTimingAvailable = false;
	m_ResolvedGpuFrameTimings.clear();
	m_ActiveGpuTimingIndex = -1;

	m_d2dFactory.Reset();
	m_dwriteFactory.Reset();

	if(m_FrameLatencyWaitableObject){
		CloseHandle(m_FrameLatencyWaitableObject);
		m_FrameLatencyWaitableObject = nullptr;
	}
	m_FrameLatencyWaitableObjectEnabled = false;
	m_FrameLatencyWaitTimeoutCount = 0;

	m_DeviceContext.Reset();
	m_SwapChain.Reset();
	m_Device.Reset();
	GRAPHICS_LOG(LogLevel::Info, "GraphicsContext の終了が完了しました");

}

Effekseer::ManagerRef GraphicsContext::GetEffectManager(){
	if(m_EffectSystem){
		m_EffectSystem->EnsureRenderer();
		return m_EffectSystem->manager;
	}
	return nullptr;
}

void GraphicsContext::SetDepthMode(const DepthMode& mode){
	ID3D11DepthStencilState* state = m_DepthStates[(int)mode];
	m_DeviceContext->OMSetDepthStencilState(state, 0);
}

void GraphicsContext::SetBlendMode(const BlendMode& mode){
	if(m_CurrentBlendMode == mode){
		return;
	}
	m_CurrentBlendMode = mode;
	float blendFactor[4] = {0, 0, 0, 0};
	m_DeviceContext->OMSetBlendState(m_BlendStates[(int)mode].Get(), blendFactor, 0xffffffff);
}

// --- CbPerObject セッター ---
// 各セッターは CPU ミラーの該当フィールドを更新してから CbPerObject 全体をアップロードする。
// 同一フレーム内で複数フィールドを変更する場合は呼び出し順に注意すること。
void GraphicsContext::SetWorldMatrix(const DirectX::XMMATRIX& world){
	XMStoreFloat4x4(&m_CbPerObjectData.World, XMMatrixTranspose(world));
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerObject,
		m_CbPerObjectData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetViewMatrix(const DirectX::XMMATRIX& view){
	XMStoreFloat4x4(&m_CbPerCameraData.View, XMMatrixTranspose(view));
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerCamera,
		m_CbPerCameraData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetProjectionMatrix(const DirectX::XMMATRIX& proj){
	XMStoreFloat4x4(&m_CbPerCameraData.Projection, XMMatrixTranspose(proj));
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerCamera,
		m_CbPerCameraData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetUVMatrixBuffer(const UVMatrixBuffer& uv){
	m_CbPerObjectData.UVStart = uv.UVStart;
	m_CbPerObjectData.UVEnd = uv.UVEnd;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerObject,
		m_CbPerObjectData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetMaterial(const MATERIAL& material){
	m_CbPerObjectData.Material = material;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerObject,
		m_CbPerObjectData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetLight(LightBuffer* light){
	m_CbPerFrameData = *light;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerFrame,
		m_CbPerFrameData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetCameraPosition(const float4& cameraPosition){
	m_CbPerCameraData.CameraPosition = cameraPosition;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerCamera,
		m_CbPerCameraData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetParameter(const float4& param){
	m_CbPerObjectData.Parameter = param;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerObject,
		m_CbPerObjectData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::SetObjectInfo(const ObjectInfo& objectInfo){
	m_CbPerObjectData.SceneID = objectInfo.SceneID;
	m_CbPerObjectData.ObjectID = objectInfo.ObjectID;
	m_CbPerObjectData.ShaderID = objectInfo.ShaderID;
	D3D11ConstantBufferUpload::Upload(
		m_DeviceContext.Get(),
		m_CbPerObject,
		m_CbPerObjectData,
		kConstantBufferUploadStrategy
	);
}

void GraphicsContext::ResetViewport(){
	D3D11_VIEWPORT vp{};
	vp.TopLeftX = 0;
	vp.TopLeftY = 0;
	vp.Width = static_cast<float>(m_width);
	vp.Height = static_cast<float>(m_height);
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	m_DeviceContext->RSSetViewports(1, &vp);
}

void GraphicsContext::SetWorldViewProjection2D(){
	SetWorldMatrix(DirectX::XMMatrixIdentity());
	SetViewMatrix(DirectX::XMMatrixIdentity());

	DirectX::XMMATRIX projection;
	projection = DirectX::XMMatrixOrthographicOffCenterLH(0.0f, (float)m_width, (float)m_height, 0, 0.0f, 1.0f);
	SetProjectionMatrix(projection);
	SetDepthMode(DepthMode::Disable);
}

bool GraphicsContext::CreateDeviceAndSwapChain(HWND hwnd, UINT width, UINT height){
	IDXGIFactory* pFactory = nullptr;
	HRESULT hr = CreateDXGIFactory(__uuidof(IDXGIFactory), (void**)&pFactory);
	if(FAILED(hr)){
		GRAPHICS_LOG(LogLevel::Error, "DXGIFactory の作成に失敗しました");
		OutputDebugStringA("DXGIFactoryの作成に失敗しました。\n");
		return false;
	}

	// DXGI_PRESENT_ALLOW_TEARING / DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING を使う前に、
	// 実行環境がティアリング表示に対応しているかを必ず確認する。
	// 未確認のままフラグを立てると、非対応環境では黙ってフラグが無視され、
	// Present(0, DXGI_PRESENT_ALLOW_TEARING) が SyncInterval=1 相当(リフレッシュレート同期)に
	// フォールバックする。これが「VSyncオフでもFPSがリフレッシュレート固定になる」原因。
	{
		Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
		if(SUCCEEDED(pFactory->QueryInterface(IID_PPV_ARGS(&factory5)))){
			BOOL allowTearing = FALSE;
			HRESULT hrTearing = factory5->CheckFeatureSupport(
				DXGI_FEATURE_PRESENT_ALLOW_TEARING,
				&allowTearing,
				sizeof(allowTearing)
			);
			m_TearingSupported = SUCCEEDED(hrTearing) && allowTearing;
		} else{
			m_TearingSupported = false;
		}

		if(!m_TearingSupported){
			GRAPHICS_LOG(LogLevel::Warning, "ティアリング表示(DXGI_PRESENT_ALLOW_TEARING)に非対応の環境です。");
		}
	}

	IDXGIAdapter* pSelectedAdapter = nullptr;
	SIZE_T maxDedicatedVideoMemory = 0;
	UINT i = 0;
	IDXGIAdapter* pAdapter = nullptr;

	while(pFactory->EnumAdapters(i, &pAdapter) != DXGI_ERROR_NOT_FOUND){
		DXGI_ADAPTER_DESC desc;
		if(SUCCEEDED(pAdapter->GetDesc(&desc))){
			if(desc.DedicatedVideoMemory > maxDedicatedVideoMemory){
				if(pSelectedAdapter){
					pSelectedAdapter->Release();
				}
				pSelectedAdapter = pAdapter; // 新しい最大メモリアダプタ
				maxDedicatedVideoMemory = desc.DedicatedVideoMemory;
				// pAdapterはpSelectedAdapterに保持されるのでReleaseしない
			} else{
				pAdapter->Release();
			}
		} else{
			pAdapter->Release();
		}
		++i;
	}

	if(!pSelectedAdapter){
		// fallback: use default adapter
		if(SUCCEEDED(pFactory->EnumAdapters(0, &pSelectedAdapter))){
			// ok
		} else{
			GRAPHICS_LOG(LogLevel::Error, "アダプタの取得に失敗しました");
			OutputDebugStringA("アダプタの取得に失敗しました。\n");
			return false;
		}
	}

	DXGI_SWAP_CHAIN_DESC desc = {};
	desc.BufferCount = 2;
	desc.BufferDesc.Width = width;
	desc.BufferDesc.Height = height;
	desc.BufferDesc.Format = m_backBufferFormat;
	desc.BufferDesc.RefreshRate.Numerator = 60;
	desc.BufferDesc.RefreshRate.Denominator = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.OutputWindow = hwnd;
	desc.SampleDesc.Count = 1;
	desc.Windowed = TRUE;

	// ティアリング対応環境ではFlip Modelを使用し、Frame Latency Waitable Objectで
	// CPUの先行投入量を1フレームへ制限する。これによりQueueが満杯になった時の
	// 不定期なPresentブロックをFrame開始前の明示的な待機へ移す。
	desc.SwapEffect = m_TearingSupported ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
	m_SwapChainFlags = m_TearingSupported
		? (DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING | DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
		: 0;
	desc.Flags = m_SwapChainFlags;

	UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
	flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

	D3D_FEATURE_LEVEL featureLevels[] = {
		D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
	};
	D3D_FEATURE_LEVEL featureLevel;
	auto releaseFactoryResources = [&](){
		if(pSelectedAdapter){
			pSelectedAdapter->Release();
			pSelectedAdapter = nullptr;
		}
		if(pFactory){
			pFactory->Release();
			pFactory = nullptr;
		}
		};

	hr = D3D11CreateDeviceAndSwapChain(
		pSelectedAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
		featureLevels, _countof(featureLevels),
		D3D11_SDK_VERSION, &desc, m_SwapChain.GetAddressOf(),
		m_Device.GetAddressOf(), &featureLevel, m_DeviceContext.GetAddressOf()
	);

	// 古いDXGI RuntimeやDriverではWaitable Object flagを拒否する場合がある。
	// その場合はALLOW_TEARINGを維持したまま、Waitable flagだけを外して再試行する。
	if(FAILED(hr) && (m_SwapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0){
		m_SwapChain.Reset();
		m_DeviceContext.Reset();
		m_Device.Reset();
		m_SwapChainFlags &= ~DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
		desc.Flags = m_SwapChainFlags;
		hr = D3D11CreateDeviceAndSwapChain(
			pSelectedAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
			featureLevels, _countof(featureLevels),
			D3D11_SDK_VERSION, &desc, m_SwapChain.GetAddressOf(),
			m_Device.GetAddressOf(), &featureLevel, m_DeviceContext.GetAddressOf()
		);
		if(SUCCEEDED(hr)){
			GRAPHICS_LOG(LogLevel::Warning, "Frame Latency Waitable Object非対応のため通常SwapChainへフォールバックしました");
		}
	}

	if(FAILED(hr)){
		releaseFactoryResources();
		GRAPHICS_LOG(LogLevel::Error, "スワップチェーンの作成に失敗しました");
		return false;
	}

	if((m_SwapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0){
		Microsoft::WRL::ComPtr<IDXGISwapChain2> swapChain2;
		if(SUCCEEDED(m_SwapChain.As(&swapChain2)) &&
		   SUCCEEDED(swapChain2->SetMaximumFrameLatency(1))){
			m_FrameLatencyWaitableObject = swapChain2->GetFrameLatencyWaitableObject();
			m_FrameLatencyWaitableObjectEnabled = m_FrameLatencyWaitableObject != nullptr;
		}
	}

	const bool usesWaitableFlag =
		(m_SwapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0;

	if(!usesWaitableFlag){
		Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDevice1;
		if(SUCCEEDED(m_Device.As(&dxgiDevice1))){
			dxgiDevice1->SetMaximumFrameLatency(1);
		}
	} else if(!m_FrameLatencyWaitableObjectEnabled){
		GRAPHICS_LOG(LogLevel::Warning, "Frame latency wait handle is unavailable");
	}

	releaseFactoryResources();

	// ALT+ENTERで排他的フルスクリーンモード切り替えを無効にする
	IDXGIFactory* pfac = nullptr;
	hr = m_SwapChain->GetParent(__uuidof(IDXGIFactory), (void**)&pfac);
	if(SUCCEEDED(hr) && pfac){
		pfac->MakeWindowAssociation(hwnd, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
		pfac->Release();
	} else{
		GRAPHICS_LOG(LogLevel::Warning, "IDXGIFactory 親オブジェクトの取得に失敗したため ALT+ENTER の無効化をスキップします");
	}
	GRAPHICS_LOG(LogLevel::Debug, "デバイスとスワップチェーンの初期化が完了しました");
	return true;
}

bool GraphicsContext::CreateDepthStencilState(){
	HRESULT hr;
	D3D11_DEPTH_STENCIL_DESC desc{};
	desc.StencilEnable = FALSE;

	// =========================
	// Write : 不透明
	// =========================
	desc.DepthEnable = TRUE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	desc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;

	hr = m_Device->CreateDepthStencilState(
		&desc,
		&m_DepthStates[(int)DepthMode::Write]
	);
	if(FAILED(hr)) return false;

	// =========================
	// ReadOnly : 半透明
	// =========================
	desc.DepthEnable = TRUE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;

	hr = m_Device->CreateDepthStencilState(
		&desc,
		&m_DepthStates[(int)DepthMode::ReadOnly]
	);
	if(FAILED(hr)) return false;

	// =========================
	// Disable : UI / Fullscreen
	// =========================
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;

	hr = m_Device->CreateDepthStencilState(
		&desc,
		&m_DepthStates[(int)DepthMode::Disable]
	);
	if(FAILED(hr)) return false;

	return true;
}

bool GraphicsContext::CreateSamplerState(){
	// サンプラーステート設定
	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_ANISOTROPIC;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.MaxAnisotropy = 4;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

	Microsoft::WRL::ComPtr<ID3D11SamplerState> samplerState;
	HRESULT hr = m_Device->CreateSamplerState(&samplerDesc, &samplerState);
	m_DeviceContext->PSSetSamplers(0, 1, samplerState.GetAddressOf());
	samplerState.Reset();

	if(SUCCEEDED(hr)){
		D3D11_SAMPLER_DESC postDesc{};
		postDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		postDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		postDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		postDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		postDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
		postDesc.MaxLOD = D3D11_FLOAT32_MAX;
		hr = m_Device->CreateSamplerState(&postDesc, m_PostEffectSampler.ReleaseAndGetAddressOf());
	}
	if(SUCCEEDED(hr)){
		D3D11_SAMPLER_DESC pixelDesc{};
		pixelDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		pixelDesc.AddressU = pixelDesc.AddressV = pixelDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		pixelDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
		pixelDesc.MaxLOD = 0.0f;   // 縮めた画像では隣のタイルが混ざるので、いつも元の画像から
		hr = m_Device->CreateSamplerState(&pixelDesc, m_PixelSampler.ReleaseAndGetAddressOf());
	}

	if(FAILED(hr)){
		GRAPHICS_LOG(LogLevel::Error, "サンプラーステートの作成に失敗しました");
		OutputDebugStringA("サンプラーステートの作成に失敗しました。\n");
		return false;
	}

	return SUCCEEDED(hr);
}

bool GraphicsContext::CreateConstantBuffers(){
	// M-5 Phase 2: 生成もUpload戦略と同じポリシーを使用する。
	// DynamicMap戦略ではDYNAMIC + CPU_ACCESS_WRITEで生成される。
	// 注意: DYNAMICバッファへのUpdateSubresourceは不正のため、
	// 生成とUploadは必ずkConstantBufferUploadStrategyを共有すること。
	bool created = false;

	// b0: CbPerFrame — フレームごとに更新 (ライト情報)
	created = D3D11ConstantBufferUpload::Create(
		m_Device.Get(),
		sizeof(CbPerFrame),
		kConstantBufferUploadStrategy,
		&m_CbPerFrame
	);
	assert(created && "CreateConstantBuffers: CbPerFrame creation failed");
	if(!created) return false;
	m_DeviceContext->VSSetConstantBuffers(0, 1, &m_CbPerFrame);
	m_DeviceContext->PSSetConstantBuffers(0, 1, &m_CbPerFrame);

	// b1: CbPerCamera — カメラ/パスごとに更新 (View・Projection・CameraPosition)
	created = D3D11ConstantBufferUpload::Create(
		m_Device.Get(),
		sizeof(CbPerCamera),
		kConstantBufferUploadStrategy,
		&m_CbPerCamera
	);
	assert(created && "CreateConstantBuffers: CbPerCamera creation failed");
	if(!created) return false;
	m_DeviceContext->VSSetConstantBuffers(1, 1, &m_CbPerCamera);
	m_DeviceContext->PSSetConstantBuffers(1, 1, &m_CbPerCamera);

	// b2: CbPerObject — オブジェクトごとに更新 (World・Material・UV・Parameter・ObjectInfo)
	created = D3D11ConstantBufferUpload::Create(
		m_Device.Get(),
		sizeof(CbPerObject),
		kConstantBufferUploadStrategy,
		&m_CbPerObject
	);
	assert(created && "CreateConstantBuffers: CbPerObject creation failed");
	if(!created) return false;
	m_DeviceContext->VSSetConstantBuffers(2, 1, &m_CbPerObject);
	m_DeviceContext->PSSetConstantBuffers(2, 1, &m_CbPerObject);

	// b10: CbSurface — 重ね貼りを使う描画だけが更新する
	created = D3D11ConstantBufferUpload::Create(m_Device.Get(), sizeof(CbSurface), kConstantBufferUploadStrategy, &m_CbSurface);
	assert(created && "CreateConstantBuffers: CbSurface creation failed");
	if(!created) return false;

	// ライト初期化
	LightBuffer light{};
	light.Lights[0].Enable = true;
	light.Lights[0].Direction = DirectX::XMFLOAT4(0.0f, -1.0f, 0.0f, 0.0f);
	light.Lights[0].Ambient = DirectX::XMFLOAT4(0.1f, 0.1f, 0.1f, 1.0f);
	light.Lights[0].Diffuse = DirectX::XMFLOAT4(1.5f, 1.5f, 1.5f, 1.0f);
	light.Lights[0].Position = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
	SetLight(&light);

	// マテリアル初期化
	MATERIAL material{};
	material.BaseColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
	SetMaterial(material);

	// UV 初期化 (フルテクスチャ範囲)
	UVMatrixBuffer uv{};
	uv.UVEnd = DirectX::XMFLOAT2(1.0f, 1.0f);
	SetUVMatrixBuffer(uv);

	// カメラ初期化
	SetCameraPosition(DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f));

	return true;
}

bool GraphicsContext::CreateRasterizerState(){
	// ラスタライザステート設定
	D3D11_RASTERIZER_DESC rasterizerDesc{};
	rasterizerDesc.FillMode = D3D11_FILL_SOLID;
	rasterizerDesc.CullMode = D3D11_CULL_BACK;
	//rasterizerDesc.CullMode = D3D11_CULL_NONE;
	rasterizerDesc.DepthClipEnable = TRUE;
	rasterizerDesc.MultisampleEnable = FALSE;

	Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs;
	HRESULT hr = m_Device->CreateRasterizerState(&rasterizerDesc, &rs);

	m_DeviceContext->RSSetState(rs.Get());

	rs.Reset();

	return SUCCEEDED(hr);
}

void GraphicsContext::SetCullMode(CullMode set){
	// ラスタライザステート設定
	D3D11_RASTERIZER_DESC rasterizerDesc{};
	switch(set){
		case CullMode::Back:
			rasterizerDesc.CullMode = D3D11_CULL_BACK;
			break;
		case CullMode::Front:
			rasterizerDesc.CullMode = D3D11_CULL_FRONT;
			break;
		case CullMode::None:
			rasterizerDesc.CullMode = D3D11_CULL_NONE;
			break;
		default:
			rasterizerDesc.CullMode = D3D11_CULL_BACK;
			break;
	}
	rasterizerDesc.FillMode = D3D11_FILL_SOLID;

	rasterizerDesc.DepthClipEnable = TRUE;
	rasterizerDesc.MultisampleEnable = FALSE;

	Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs;
	HRESULT hr = m_Device->CreateRasterizerState(&rasterizerDesc, &rs);

	m_DeviceContext->RSSetState(rs.Get());

	rs.Reset();

	assert(SUCCEEDED(hr));
}

bool GraphicsContext::CreateRenderTargetView(){
	Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
	if(FAILED(m_SwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;
	HRESULT hr = (m_Device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_RenderTargetView));
	backBuffer.Reset();
	return SUCCEEDED(hr);
}

bool GraphicsContext::CreateBlendState(){
	HRESULT hr = S_OK;

	// -------------------------
	// 共通初期化
	// -------------------------
	D3D11_BLEND_DESC desc{};
	desc.AlphaToCoverageEnable = FALSE;
	desc.IndependentBlendEnable = TRUE;

	// =========================
	// None（GBuffer / Shadow）
	// =========================
	for(int i = 0; i < 8; i++){
		auto& rt = desc.RenderTarget[i];
		rt.BlendEnable = FALSE;
		rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	}

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::None].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// =========================
	// Alpha / Add / etc
	// =========================
	for(int i = 1; i < 8; i++){
		desc.RenderTarget[i].BlendEnable = FALSE;
		desc.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	}

	auto& rt0 = desc.RenderTarget[0];

	// ---- Alpha ----
	rt0.BlendEnable = TRUE;
	rt0.SrcBlend = D3D11_BLEND_SRC_ALPHA;
	rt0.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	rt0.BlendOp = D3D11_BLEND_OP_ADD;
	rt0.SrcBlendAlpha = D3D11_BLEND_ZERO;
	rt0.DestBlendAlpha = D3D11_BLEND_ONE;
	rt0.BlendOpAlpha = D3D11_BLEND_OP_ADD;

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::Alpha].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// ---- Additive ----
	rt0.SrcBlend = D3D11_BLEND_SRC_ALPHA;
	rt0.DestBlend = D3D11_BLEND_ONE;

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::Additive].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// ---- Subtract ----
	rt0.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT;

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::Subtract].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// ---- Multiply ----
	rt0.BlendOp = D3D11_BLEND_OP_ADD;
	rt0.SrcBlend = D3D11_BLEND_DEST_COLOR;
	rt0.DestBlend = D3D11_BLEND_ZERO;

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::Multiply].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// ---- Screen ----
	rt0.SrcBlend = D3D11_BLEND_ONE;
	rt0.DestBlend = D3D11_BLEND_INV_DEST_COLOR;

	hr = m_Device->CreateBlendState(
		&desc,
		m_BlendStates[(int)BlendMode::Screen].ReleaseAndGetAddressOf()
	);
	if(FAILED(hr)) return false;

	// 初期状態
	SetBlendMode(BlendMode::None);

	return true;
}

bool GraphicsContext::CreateDepthStencilBufferAndView(UINT width, UINT height){

	// デプスステンシルバッファ作成
	ID3D11Texture2D* depthStencile{};
	D3D11_TEXTURE2D_DESC textureDesc{};
	textureDesc.Width = (UINT)width;
	textureDesc.Height = (UINT)height;
	textureDesc.MipLevels = 1;
	textureDesc.ArraySize = 1;
	textureDesc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
	textureDesc.SampleDesc.Count = 1;
	textureDesc.SampleDesc.Quality = 0;
	textureDesc.Usage = D3D11_USAGE_DEFAULT;
	textureDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	textureDesc.CPUAccessFlags = 0;
	textureDesc.MiscFlags = 0;
	HRESULT hr = m_Device->CreateTexture2D(&textureDesc, NULL, &depthStencile);
	if(FAILED(hr)){
		return false;
	}

	// デプスステンシルビュー作成
	D3D11_DEPTH_STENCIL_VIEW_DESC depthStencilViewDesc{};
	depthStencilViewDesc.Format = textureDesc.Format;
	depthStencilViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
	depthStencilViewDesc.Flags = 0;
	if(depthStencile){
		hr = m_Device->CreateDepthStencilView(depthStencile, &depthStencilViewDesc, &m_DepthStencilView);
		depthStencile->Release();

		if(FAILED(hr)){
			return false;
		}
		m_DeviceContext->OMSetRenderTargets(1, &m_RenderTargetView, m_DepthStencilView);

	} else{
		return false;
	}
	return true;
}

bool GraphicsContext::CreateComputeSkinningShader(){
	ID3DBlob* csBlob = nullptr;
	HRESULT hr = D3DReadFileToBlob(
		project::ResolveAssetFsPath("Asset/Shader/SkinningCS.cso").c_str(), &csBlob);
	if(FAILED(hr)){
		GRAPHICS_LOG(LogLevel::Error, "SkinningCS.cso の読み込みに失敗しました");
		OutputDebugStringA("Failed to load SkinningCS.cso\n");
		return false;
	}

	hr = m_Device->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(), nullptr, &csSkinning);
	csBlob->Release();
	if(FAILED(hr)){
		GRAPHICS_LOG(LogLevel::Error, "スキニング用コンピュートシェーダーの生成に失敗しました");
		OutputDebugStringA("Failed to create compute shader\n");
		return false;
	}

	GRAPHICS_LOG(LogLevel::Debug, "スキニング用コンピュートシェーダーの生成が完了しました");
	return true;
}


bool GraphicsContext::CreateD2DResources(HWND hwnd){
	// D2Dファクトリ生成（初回のみ）
	if(!m_d2dFactory){
		HRESULT hr = D2D1CreateFactory(
			D2D1_FACTORY_TYPE_SINGLE_THREADED,
			IID_PPV_ARGS(&m_d2dFactory)
		);
		if(FAILED(hr)) return false;
	}

	// DWriteファクトリ生成（初回のみ）
	if(!m_dwriteFactory){
		HRESULT hr = DWriteCreateFactory(
			DWRITE_FACTORY_TYPE_SHARED,
			__uuidof(IDWriteFactory),
			reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf())
		);
		if(FAILED(hr)) return false;
	}

	return true;
}

bool GraphicsContext::CreateFullScreenQuad(){
	VERTEX_3D fullscreenVertices[] = {
	{ {-1,-1,0}, {0,0,0}, {0,0,0}, {1,1,1,1}, {0,1} },
	{ {-1, 3,0}, {0,0,0}, {0,0,0}, {1,1,1,1}, {0,-1} },
	{ { 3,-1,0}, {0,0,0}, {0,0,0}, {1,1,1,1}, {2,1} },
	};
	UINT fullscreenIndices[] = {0,1,2};

	// VB
	D3D11_BUFFER_DESC vbDesc = {};
	vbDesc.Usage = D3D11_USAGE_DEFAULT;
	vbDesc.ByteWidth = sizeof(fullscreenVertices);
	vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	D3D11_SUBRESOURCE_DATA vbData = {fullscreenVertices};
	if(FAILED(m_Device->CreateBuffer(&vbDesc, &vbData, &m_FullScreenVB))) return false;

	// IB
	D3D11_BUFFER_DESC ibDesc = {};
	ibDesc.Usage = D3D11_USAGE_DEFAULT;
	ibDesc.ByteWidth = sizeof(fullscreenIndices);
	ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
	D3D11_SUBRESOURCE_DATA ibData = {fullscreenIndices};
	if(FAILED(m_Device->CreateBuffer(&ibDesc, &ibData, &m_FullScreenIB))) return false;

	return true;
}

bool GraphicsContext::CreateEffectSystem(){

	m_EffectSystem = new RenderEffectSystem();

	ApplyEditorEffekseerLaunchOptions();
	bool result = m_EffectSystem->Initialize(MakeEditorEffekseerDesc(this));

	return result;
}

bool GraphicsContext::ReadFileToBuffer(const char* fileName, std::vector<char>& buffer){
	// ShaderはEngine同梱資産。Projectに無ければEngine Rootから読む。
	std::ifstream file(project::ResolveAssetFsPath(fileName ? fileName : ""), std::ios::binary | std::ios::ate);
	if(!file) return false;
	std::streamsize size = file.tellg();
	file.seekg(0, std::ios::beg);
	buffer.resize(static_cast<size_t>(size));
	return file.read(buffer.data(), size).good();
}

void GraphicsContext::Clear(const float clearColor[4]){

	m_DeviceContext->ClearRenderTargetView(m_RenderTargetView, clearColor);
	m_DeviceContext->ClearDepthStencilView(m_DepthStencilView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

	m_DeviceContext->OMSetRenderTargets(1, &m_RenderTargetView, m_DepthStencilView);
}

void GraphicsContext::WaitForFrameLatency(){
	if(!m_FrameLatencyWaitableObjectEnabled || !m_FrameLatencyWaitableObject){
		return;
	}

	const DWORD waitResult = WaitForSingleObject(
		m_FrameLatencyWaitableObject,
		kFrameLatencyWaitTimeoutMilliseconds
	);
	if(waitResult == WAIT_OBJECT_0){
		return;
	}

	if(waitResult == WAIT_TIMEOUT){
		++m_FrameLatencyWaitTimeoutCount;
		if(!m_FrameLatencyWaitWarningLogged){
			m_FrameLatencyWaitWarningLogged = true;
			GRAPHICS_LOG(LogLevel::Warning, "Frame Latency Waitが100msでTimeoutしました。Device/GPU stallを確認してください");
		}
		return;
	}

	if(!m_FrameLatencyWaitWarningLogged){
		m_FrameLatencyWaitWarningLogged = true;
		GRAPHICS_LOG(LogLevel::Warning, "Frame Latency Waitable Objectの待機に失敗しました");
	}
}

void GraphicsContext::Present(bool vsync){
	// 引数を実際に使う。
	// vsync == true  -> SyncInterval=1 で確実に垂直同期させる。
	// vsync == false -> ティアリング対応環境のみ ALLOW_TEARING を使って無制限FPSにする。
	//                   非対応環境では SyncInterval=0, flags=0 にする
	//                   (Flip Modelではこの場合も実質リフレッシュレート上限になるが、
	//                    これはAPI/ドライバ側の制約であり、フラグの誤指定による
	//                    暗黙のフォールバックとは区別する)。
	UINT syncInterval = vsync ? 1 : 0;
	UINT presentFlags = 0;
	if(!vsync && m_TearingSupported){
		presentFlags = DXGI_PRESENT_ALLOW_TEARING;
	}

	// H2: Presentの戻り値を破棄せず確認する。
	// DXGI_ERROR_DEVICE_REMOVED / RESET はTDR・ドライバ更新・GPU切替で発生し、
	// 放置すると以降のGPU呼び出しがnull/無効参照でCrashするため検出してGraceful終了へ回す。
	HRESULT hr = m_SwapChain->Present(syncInterval, presentFlags);
	if(FAILED(hr)){
		HandleDeviceLostHResult(hr, "Present");
	}
}

bool GraphicsContext::HandleDeviceLostHResult(long hr, const char* where){
	if(hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET){
		return false;
	}

	// DEVICE_REMOVEDの場合は実際の除去理由を取得する(TDR / Hung / InternalError等の切り分け用)。
	HRESULT reason = (hr == DXGI_ERROR_DEVICE_REMOVED && m_Device)
		? m_Device->GetDeviceRemovedReason()
		: hr;

	char message[256];
	sprintf_s(
		message,
		"デバイスロストを検出しました (%s): hr=0x%08lX, RemovedReason=0x%08lX",
		where ? where : "unknown",
		static_cast<unsigned long>(hr),
		static_cast<unsigned long>(reason)
	);
	GRAPHICS_LOG(LogLevel::Error, message);
	OutputDebugStringA(message);
	OutputDebugStringA("\n");

	m_DeviceLost = true;
	return true;
}

void GraphicsContext::MarkDeviceLostForTest(){
	// H2 Phase 2a-1: シミュレーションフック。既存の検出処理をそのまま通す。
	HandleDeviceLostHResult(
		static_cast<long>(DXGI_ERROR_DEVICE_REMOVED),
		"SimulatedDeviceLost"
	);
}


bool GraphicsContext::CreateGpuFrameTimingQueries(){
	if(!m_Device || GetBackendType() != RHI::BackendType::Direct3D11){
		return false;
	}

	D3D11_QUERY_DESC desc{};
	for(auto& timing : m_GpuTimingQueries){
		desc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
		if(FAILED(m_Device->CreateQuery(&desc, timing.disjoint.ReleaseAndGetAddressOf()))){
			return false;
		}

		desc.Query = D3D11_QUERY_TIMESTAMP;
		if(FAILED(m_Device->CreateQuery(&desc, timing.beginTimestamp.ReleaseAndGetAddressOf()))){
			return false;
		}
		if(FAILED(m_Device->CreateQuery(&desc, timing.endTimestamp.ReleaseAndGetAddressOf()))){
			return false;
		}
		timing.submittedFrameSerial = 0;
		timing.pending = false;
	}

	m_GpuTimingWriteIndex = 0;
	m_ActiveGpuTimingIndex = -1;
	m_ResolvedGpuFrameTimings.clear();
	m_GpuTimingAvailable = true;
	return true;
}

void GraphicsContext::ResolveGpuFrameTimingQueries(){
	if(!m_GpuTimingAvailable || !m_DeviceContext){
		return;
	}

	for(auto& timing : m_GpuTimingQueries){
		if(!timing.pending){
			continue;
		}

		auto complete = [&](GpuFrameTimingStatus status, double seconds = 0.0){
			m_ResolvedGpuFrameTimings.push_back({
				timing.submittedFrameSerial,
				seconds,
				status
			});
			timing.pending = false;
			timing.submittedFrameSerial = 0;
		};

		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
		const HRESULT disjointResult = m_DeviceContext->GetData(
			timing.disjoint.Get(),
			&disjoint,
			sizeof(disjoint),
			D3D11_ASYNC_GETDATA_DONOTFLUSH
		);
		if(disjointResult == S_FALSE){
			continue;
		}
		if(FAILED(disjointResult)){
			complete(GpuFrameTimingStatus::Invalid);
			continue;
		}

		UINT64 beginTimestamp = 0;
		const HRESULT beginResult = m_DeviceContext->GetData(
			timing.beginTimestamp.Get(),
			&beginTimestamp,
			sizeof(beginTimestamp),
			D3D11_ASYNC_GETDATA_DONOTFLUSH
		);
		if(beginResult == S_FALSE){
			continue;
		}
		if(FAILED(beginResult)){
			complete(GpuFrameTimingStatus::Invalid);
			continue;
		}

		UINT64 endTimestamp = 0;
		const HRESULT endResult = m_DeviceContext->GetData(
			timing.endTimestamp.Get(),
			&endTimestamp,
			sizeof(endTimestamp),
			D3D11_ASYNC_GETDATA_DONOTFLUSH
		);
		if(endResult == S_FALSE){
			continue;
		}
		if(FAILED(endResult)){
			complete(GpuFrameTimingStatus::Invalid);
			continue;
		}

		if(disjoint.Disjoint || disjoint.Frequency == 0 ||
		   endTimestamp < beginTimestamp){
			complete(GpuFrameTimingStatus::Invalid);
			continue;
		}

		const double seconds =
			static_cast<double>(endTimestamp - beginTimestamp) /
			static_cast<double>(disjoint.Frequency);
		complete(GpuFrameTimingStatus::Resolved, seconds);
	}
}

std::vector<GpuFrameTimingResult>
GraphicsContext::ConsumeResolvedGpuFrameTimings(){
	ResolveGpuFrameTimingQueries();
	std::stable_sort(
		m_ResolvedGpuFrameTimings.begin(),
		m_ResolvedGpuFrameTimings.end(),
		[](const GpuFrameTimingResult& lhs, const GpuFrameTimingResult& rhs){
			return lhs.frameSerial < rhs.frameSerial;
		}
	);

	std::vector<GpuFrameTimingResult> results;
	results.swap(m_ResolvedGpuFrameTimings);
	return results;
}

void GraphicsContext::BeginGpuFrameTiming(uint64_t frameSerial){
	ResolveGpuFrameTimingQueries();
	if(!m_GpuTimingAvailable || !m_DeviceContext){
		m_ResolvedGpuFrameTimings.push_back({
			frameSerial,
			0.0,
			GpuFrameTimingStatus::Dropped
		});
		m_ActiveGpuTimingIndex = -1;
		return;
	}

	auto& timing = m_GpuTimingQueries[m_GpuTimingWriteIndex];
	if(timing.pending){
		// GPUがリング長以上遅れてもCPUを待機させない。
		// 計測できなかったFrameは明示的にDroppedとして返す。
		m_ResolvedGpuFrameTimings.push_back({
			frameSerial,
			0.0,
			GpuFrameTimingStatus::Dropped
		});
		m_ActiveGpuTimingIndex = -1;
		return;
	}

	timing.submittedFrameSerial = frameSerial;
	m_ActiveGpuTimingIndex = static_cast<int>(m_GpuTimingWriteIndex);
	m_DeviceContext->Begin(timing.disjoint.Get());
	m_DeviceContext->End(timing.beginTimestamp.Get());
}

void GraphicsContext::EndGpuFrameTiming(){
	if(!m_GpuTimingAvailable || !m_DeviceContext || m_ActiveGpuTimingIndex < 0){
		return;
	}

	auto& timing = m_GpuTimingQueries[static_cast<size_t>(m_ActiveGpuTimingIndex)];
	m_DeviceContext->End(timing.endTimestamp.Get());
	m_DeviceContext->End(timing.disjoint.Get());
	timing.pending = true;

	m_GpuTimingWriteIndex =
		(m_GpuTimingWriteIndex + 1) % kGpuTimingBufferedFrames;
	m_ActiveGpuTimingIndex = -1;
}

bool GraphicsContext::CreateVertexShader(const char* fileName, ID3D11VertexShader** vertexShader, ID3D11InputLayout** inputLayout){
	std::vector<char> buffer;
	if(!ReadFileToBuffer(fileName, buffer)) return false;
	return CreateVertexShaderFromBytecode(buffer.data(), buffer.size(), vertexShader, inputLayout);
}

bool GraphicsContext::CreateVertexShaderFromBytecode(const void* bytecode, size_t size, ID3D11VertexShader** vertexShader, ID3D11InputLayout** inputLayout){
	if(!m_Device || !bytecode || size == 0) return false;
	HRESULT hr = m_Device->CreateVertexShader(bytecode, size, nullptr, vertexShader);
	if(FAILED(hr)) return false;

	D3D11_INPUT_ELEMENT_DESC layout[] =
	{
		{ "POSITION",	0, DXGI_FORMAT_R32G32B32_FLOAT,		0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL",		0, DXGI_FORMAT_R32G32B32_FLOAT,		0, 4 * 3, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TANGENT",	0, DXGI_FORMAT_R32G32B32_FLOAT,		0, 4 * 6, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",		0, DXGI_FORMAT_R32G32B32A32_FLOAT,	0, 4 * 9, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD",	0, DXGI_FORMAT_R32G32_FLOAT,		0, 4 * 13, D3D11_INPUT_PER_VERTEX_DATA, 0 }
	};
	UINT numElements = ARRAYSIZE(layout);

	hr = m_Device->CreateInputLayout(
		layout, numElements,
		bytecode, size,
		inputLayout);

	return SUCCEEDED(hr);
}

bool GraphicsContext::CreatePixelShader(const char* fileName, ID3D11PixelShader** pixelShader){
	std::vector<char> buffer;
	if(!ReadFileToBuffer(fileName, buffer)) return false;

	HRESULT hr = m_Device->CreatePixelShader(buffer.data(), buffer.size(), nullptr, pixelShader);
	return SUCCEEDED(hr);
}

void GraphicsContext::Resize(UINT width, UINT height){
	GRAPHICS_LOG(LogLevel::Trace, ("GraphicsContext をリサイズします: width=" + std::to_string(width) + " height=" + std::to_string(height)));

	if(m_SwapChain){
		m_DeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		if(m_RenderTargetView){
			m_RenderTargetView->Release();
			m_RenderTargetView = nullptr;
		}
		if(m_DepthStencilView){
			m_DepthStencilView->Release();
			m_DepthStencilView = nullptr;
		}

		// 作成時と同じ条件でのみ ALLOW_TEARING を指定する。
		// 作成時に立てていないフラグをリサイズ時に立てる/逆に外すと不整合になるため統一する。
		// 作成時に実際に使用したflagを完全に維持する。
		HRESULT hr = m_SwapChain->ResizeBuffers(
			0,
			width,
			height,
			DXGI_FORMAT_UNKNOWN,
			m_SwapChainFlags
		);
		if(FAILED(hr)){
			GRAPHICS_LOG(LogLevel::Error, "スワップチェーンのリサイズに失敗しました");
			OutputDebugStringA("スワップチェーンのリサイズに失敗しました。\n");
			// H2: リサイズ失敗がデバイスロスト起因なら検出してGraceful終了へ回す。
			HandleDeviceLostHResult(hr, "ResizeBuffers");
			return;
		}
		if(!CreateRenderTargetView()){
			GRAPHICS_LOG(LogLevel::Error, "リサイズ後のレンダーターゲット生成に失敗しました");
			OutputDebugStringA("スワップチェーンのリサイズに失敗しました。\n");
			return;
		}
		if(!CreateDepthStencilBufferAndView(width, height)){
			GRAPHICS_LOG(LogLevel::Error, "リサイズ後のデプスステンシル生成に失敗しました");
			OutputDebugStringA("スワップチェーンのリサイズに失敗しました。\n");
			return;
		}

		CreateBuffer(width, height);

		m_DeviceContext->OMSetRenderTargets(1, &m_RenderTargetView, m_DepthStencilView);

		m_width = width;
		m_height = height;

		// ビューポートの設定
		ResetViewport();
		GRAPHICS_LOG(LogLevel::Debug, "GraphicsContext のリサイズが完了しました");
	}
}

void GraphicsContext::ResetBuffer(const float clearColor[4]){
	m_DeviceContext->ClearRenderTargetView(m_RTV.Get(), clearColor);
	m_DeviceContext->ClearDepthStencilView(m_DepthStencilView,
										   D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
										   1.0f, 0);
	m_DeviceContext->OMSetRenderTargets(1, m_RTV.GetAddressOf(), m_DepthStencilView);
}

void GraphicsContext::ApplyPostProcessChain(std::vector<PostProcessNode>& effects, ID3D11ShaderResourceView* initialSRV,
											ID3D11ShaderResourceView* const* gbufferSRVs, int gbufferCount){
	ID3D11DeviceContext* deviceContext = m_DeviceContext.Get();

	// s0 はMaterial描画のWRAPサンプラーが残っているため、Chain中だけCLAMPへ差し替え、終了時に戻す。
	Microsoft::WRL::ComPtr<ID3D11SamplerState> previousSampler;
	deviceContext->PSGetSamplers(0, 1, previousSampler.GetAddressOf());
	if(m_PostEffectSampler){
		deviceContext->PSSetSamplers(0, 1, m_PostEffectSampler.GetAddressOf());
	}
	struct RestoreSampler {
		ID3D11DeviceContext* context;
		Microsoft::WRL::ComPtr<ID3D11SamplerState>& sampler;
		~RestoreSampler(){ context->PSSetSamplers(0, 1, sampler.GetAddressOf()); }
	} restoreSampler{deviceContext, previousSampler};

	ID3D11ShaderResourceView* boundSRVs[PostEffectTextureSlot_Max] = {nullptr};
	ID3D11RenderTargetView* boundRTV = nullptr;
	UINT currentViewportWidth = 0;
	UINT currentViewportHeight = 0;
	UINT previousInputSlotCount = 0;

	auto BindShaderResource = [&](UINT slot, ID3D11ShaderResourceView* srv){
		if(slot >= PostEffectTextureSlot_Max || boundSRVs[slot] == srv) return;
		deviceContext->PSSetShaderResources(slot, 1, &srv);
		boundSRVs[slot] = srv;
		};

	int boundGBufferCount = 0;
	if(gbufferSRVs && gbufferCount > 0){
		boundGBufferCount = (gbufferCount < PostEffectGBufferSlot_Count) ? gbufferCount : PostEffectGBufferSlot_Count;
		for(int g = 0; g < boundGBufferCount; ++g){
			BindShaderResource(PostEffectGBufferSlot_Start + g, gbufferSRVs[g]);
		}
	}

	for(auto& node : effects){
		for(UINT slot = 0; slot < previousInputSlotCount && slot < PostEffectGBufferSlot_Start; ++slot){
			if(boundSRVs[slot] == node.srv){
				BindShaderResource(slot, nullptr);
			}
		}

		ID3D11RenderTargetView* nextRTV = (node.rtv) ? node.rtv[0] : nullptr;
		if(boundRTV != nextRTV){
			deviceContext->OMSetRenderTargets(1, node.rtv, nullptr);
			boundRTV = nextRTV;
		}

		if(node.outputWidth != 0 && node.outputHeight != 0 &&
		   (node.outputWidth != currentViewportWidth || node.outputHeight != currentViewportHeight)){
			D3D11_VIEWPORT vp{};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = static_cast<float>(node.outputWidth);
			vp.Height = static_cast<float>(node.outputHeight);
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			deviceContext->RSSetViewports(1, &vp);
			currentViewportWidth = node.outputWidth;
			currentViewportHeight = node.outputHeight;
		}

		UINT inputSlotCount = static_cast<UINT>(node.inputs.size());
		if(inputSlotCount > PostEffectGBufferSlot_Start){
			OutputDebugStringA("PostProcess input slot count exceeds available texture slots\n");
			inputSlotCount = PostEffectGBufferSlot_Start;
		}

		for(UINT i = 0; i < inputSlotCount; ++i){
			ID3D11ShaderResourceView* inputSRV = nullptr;
			if(node.inputs[i] == -2){
				inputSRV = initialSRV;
			} else if(node.inputs[i] >= 0 && node.inputs[i] < static_cast<int>(effects.size())){
				inputSRV = effects[node.inputs[i]].srv;
			}
			BindShaderResource(i, inputSRV);
		}

		for(UINT i = inputSlotCount; i < previousInputSlotCount && i < PostEffectGBufferSlot_Start; ++i){
			BindShaderResource(i, nullptr);
		}
		previousInputSlotCount = inputSlotCount;

		SetParameter(node.param);

		DrawQuad(&node.shader, nullptr); // SRV はすでに PSSetShaderResources でセット済み

		// ミップマップが複数の場合、RTV をアンバインドしてからミップを自動生成する
		if(node.mipLevels > 1 && node.srv){
			ID3D11RenderTargetView* nullRTV[1] = {nullptr};
			deviceContext->OMSetRenderTargets(1, nullRTV, nullptr);
			boundRTV = nullptr;
			deviceContext->GenerateMips(node.srv);
		}
	}

	for(UINT i = 0; i < previousInputSlotCount && i < PostEffectGBufferSlot_Start; ++i){
		BindShaderResource(i, nullptr);
	}

	if(boundGBufferCount > 0){
		for(int g = 0; g < boundGBufferCount; ++g){
			BindShaderResource(PostEffectGBufferSlot_Start + g, nullptr);
		}
	}

	if(boundRTV){
		ID3D11RenderTargetView* nullRTV[1] = {nullptr};
		deviceContext->OMSetRenderTargets(1, nullRTV, nullptr);
	}

	if(!effects.empty()){
		m_CurrentSRV = effects.back().srv;
		m_CurrentRTV = effects.back().rtv;
	}

	// ポストプロセス後にビューポートをフルスクリーンに戻す
	ResetViewport();
}





bool GraphicsContext::CreateBuffer(UINT width, UINT height){
	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

	m_Device->CreateTexture2D(&desc, nullptr, &m_Buffer);
	m_Device->CreateRenderTargetView(m_Buffer.Get(), nullptr, &m_RTV);
	m_Device->CreateShaderResourceView(m_Buffer.Get(), nullptr, &m_SRV);

	return true;
}

ID3D11ShaderResourceView* GraphicsContext::GetCurrentSRV() const{
	return m_SRV.Get();
}

void GraphicsContext::DrawQuad(PostEffectShader* shader, ID3D11ShaderResourceView* inputSRV){
	auto* context = m_DeviceContext.Get();

	shader->Bind(context);

	UINT stride = sizeof(VERTEX_3D);
	UINT offset = 0;
	context->IASetVertexBuffers(0, 1, m_FullScreenVB.GetAddressOf(), &stride, &offset);
	context->IASetIndexBuffer(m_FullScreenIB.Get(), DXGI_FORMAT_R32_UINT, 0);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	if(inputSRV){
		context->PSSetShaderResources(0, 1, &inputSRV);
	}
	context->DrawIndexed(3, 0, 0);

	if(inputSRV){
		ID3D11ShaderResourceView* nullSRV[1] = {nullptr};
		context->PSSetShaderResources(0, 1, nullSRV);
	}
}


void GraphicsContext::DrawQuad(){
	auto* context = m_DeviceContext.Get();

	UINT stride = sizeof(VERTEX_3D);
	UINT offset = 0;
	context->IASetVertexBuffers(0, 1, m_FullScreenVB.GetAddressOf(), &stride, &offset);
	context->IASetIndexBuffer(m_FullScreenIB.Get(), DXGI_FORMAT_R32_UINT, 0);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	context->DrawIndexed(3, 0, 0);
}

#undef GRAPHICS_LOG