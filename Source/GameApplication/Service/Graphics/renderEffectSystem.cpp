// =======================================================================
//
// renderEffectSystem.cpp
//
// =======================================================================
#include "buildSetting.h"
#include "renderEffectSystem.h"
#include "graphicsContext.h"
#include "Project/ProjectPaths.h"
#include "Service/Graphics/Effekseer/EffekseerRHIRenderer.h"

#include <EffekseerRendererDX11.h>
#include <EffekseerRendererDX11/GraphicsDevice.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <crtdbg.h>
#include <cwctype>
#include <fstream>
#include <string>

// Effekseer は Source/GameApplication/Backends/Effekseer/Effekseer.vcxproj（ソースからビルド）をProjectReferenceでリンクする。

namespace {

constexpr int32_t kInstanceMax = 9999;
constexpr int32_t kSquareMax = 9999;

// 起動引数 `<name> <value>` の値（無ければ空）。ProjectLaunchOptions を増やさずに済むよう、ここで直接読む。
std::wstring LaunchArgument(const wchar_t* name){
	const std::wstring commandLine = GetCommandLineW();
	const size_t at = commandLine.find(name);
	if(at == std::wstring::npos) return {};
	size_t begin = at + wcslen(name);
	while(begin < commandLine.size() && commandLine[begin] == L' ') ++begin;
	size_t end = begin;
	while(end < commandLine.size() && commandLine[end] != L' ') ++end;
	std::wstring value = commandLine.substr(begin, end - begin);
	for(wchar_t& c : value) c = static_cast<wchar_t>(std::towlower(c));
	return value;
}

void Report(const std::wstring& message){
	OutputDebugStringW((message + L"\n").c_str());
	if(!project::IsInteractiveLaunch()) fwprintf(stderr, L"[log] %ls\n", message.c_str());
}

bool LoadShaderBytecode(const char* name, std::vector<std::byte>& out){
	const std::filesystem::path path = project::ResolveEnginePath(std::string("Asset/Shader/Effekseer/") + name + ".cso");
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if(!file) return false;
	const std::streamsize size = file.tellg();
	file.seekg(0, std::ios::beg);
	out.resize(static_cast<size_t>(size));
	return size > 0 && file.read(reinterpret_cast<char*>(out.data()), size).good();
}

// Engine Shader Pipeline（GameEngine.vcxproj の FxCompile、出力 Asset/Shader/Effekseer/）で作った組み込みShader。
bool LoadBuiltinShaders(EffekseerRendererRHI::BuiltinShaderSet& set){
	struct Names { const char* spriteVS; const char* modelVS; const char* pixel; };
	static constexpr Names kNames[] = {
		{"sprite_unlit_vs", "model_unlit_vs", "model_unlit_ps"},
		{"sprite_lit_vs", "model_lit_vs", "model_lit_ps"},
		{"sprite_distortion_vs", "model_distortion_vs", "model_distortion_ps"},
		{"ad_sprite_unlit_vs", "ad_model_unlit_vs", "ad_model_unlit_ps"},
		{"ad_sprite_lit_vs", "ad_model_lit_vs", "ad_model_lit_ps"},
		{"ad_sprite_distortion_vs", "ad_model_distortion_vs", "ad_model_distortion_ps"},
	};
	for(size_t i = 0; i < std::size(kNames); ++i){
		if(!LoadShaderBytecode(kNames[i].spriteVS, set.standard[i].vertex) ||
			!LoadShaderBytecode(kNames[i].pixel, set.standard[i].pixel) ||
			!LoadShaderBytecode(kNames[i].modelVS, set.model[i].vertex) ||
			!LoadShaderBytecode(kNames[i].pixel, set.model[i].pixel)){
			return false;
		}
	}
	return true;
}

Effekseer::Matrix44 ToEffekseer(const DirectX::XMMATRIX& matrix){
	DirectX::XMFLOAT4X4 m;
	DirectX::XMStoreFloat4x4(&m, matrix);
	Effekseer::Matrix44 result;
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.Values[r][c] = m.m[r][c];
	return result;
}

} // namespace

bool RenderEffectSystem::UpdateOnWorkerThread(){
	static const bool worker = LaunchArgument(L"--effekseer-update") != L"main";
	return worker;
}

bool RenderEffectSystem::CullingEnabled(){
	static const bool enabled = LaunchArgument(L"--effekseer-cull") != L"off";
	return enabled;
}

bool RenderEffectSystem::BatchingEnabled(){
	static const bool enabled = LaunchArgument(L"--effekseer-batch") != L"off";
	return enabled;
}

namespace {
thread_local bool t_countAllocations = false;
thread_local uint64_t t_allocationCount = 0;
thread_local uint64_t t_allocationBytes = 0;
#if defined(_DEBUG) && defined(_MSC_VER)
_CRT_ALLOC_HOOK g_previousAllocHook = nullptr;
int __cdecl CountingAllocHook(int type, void* data, size_t size, int blockType, long request, const unsigned char* file, int line){
	if(t_countAllocations && (type == _HOOK_ALLOC || type == _HOOK_REALLOC)){ ++t_allocationCount; t_allocationBytes += size; }
	return g_previousAllocHook ? g_previousAllocHook(type, data, size, blockType, request, file, line) : TRUE;
}
#endif
void InstallAllocationHook(){
#if defined(_DEBUG) && defined(_MSC_VER)
	static std::once_flag once;
	std::call_once(once, []{ g_previousAllocHook = _CrtSetAllocHook(CountingAllocHook); });
#endif
}
} // namespace

void RenderEffectSystem::BeginAllocationCount(){
	InstallAllocationHook();
	t_allocationCount = 0;
	t_allocationBytes = 0;
	t_countAllocations = true;
}

uint64_t RenderEffectSystem::EndAllocationCount(){
	t_countAllocations = false;
	return t_allocationCount;
}

uint64_t RenderEffectSystem::CurrentAllocationCount(){
	return t_allocationCount;
}

uint64_t RenderEffectSystem::LastAllocationBytes(){
	return t_allocationBytes;
}

bool RenderEffectSystem::Initialize(GraphicsContext* graphics) {
	m_graphics = graphics;
	manager = nullptr; //エフェクトの管理クラス
	renderer = nullptr;  //エフェクトの描画クラス
	m_kind = LaunchArgument(L"--effekseer-renderer") == L"dx11" ? EffekseerRendererKind::D3D11 : EffekseerRendererKind::RHI;

	manager = Effekseer::Manager::Create(kInstanceMax);
	if (manager == nullptr) {
		if(project::IsInteractiveLaunch()) MessageBox(NULL, L"マネージャーがNULLです", L"エラー", MB_OK);
		else OutputDebugStringW(L"Effekseer: マネージャーがNULLです\n");
		return false;
	}
	manager->SetCurveLoader(Effekseer::MakeRefPtr<Effekseer::CurveLoader>());
	return true;
}

bool RenderEffectSystem::EnsureRenderer(){
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(renderer != nullptr) return true;
	if(m_rendererFailed || manager == nullptr || !m_graphics) return false;

	if(m_kind == EffekseerRendererKind::RHI){
		RHI::IRHIDevice* device = m_graphics->GetRHIService() ? m_graphics->GetRHIService()->GetDevice() : nullptr;
		EffekseerRendererRHI::BuiltinShaderSet shaders;
		if(!device){
			Report(L"Effekseer: RHI device is not available; falling back to the DX11 renderer");
			m_kind = EffekseerRendererKind::D3D11;
		} else if(!LoadBuiltinShaders(shaders)){
			Report(L"Effekseer: Asset/Shader/Effekseer/*.cso is missing; falling back to the DX11 renderer");
			m_kind = EffekseerRendererKind::D3D11;
		} else{
			EffekseerRendererRHI::RendererSettings settings;
			settings.squareMaxCount = kSquareMax;
			settings.colorFormat = RHI::Format::RGBA16_Float;   // Scene Color（Lighting RT / TAA Output）
			settings.depthFormat = RHI::Format::D32_Float;      // GBuffer Depth
			renderer = EffekseerRendererRHI::Renderer::Create(device, shaders, settings);
			if(renderer == nullptr){
				Report(L"Effekseer: RHI renderer creation failed; falling back to the DX11 renderer");
				m_kind = EffekseerRendererKind::D3D11;
			}
		}
	}
	if(m_kind == EffekseerRendererKind::D3D11){
		auto graphicsDevice = ::EffekseerRendererDX11::CreateGraphicsDevice(m_graphics->GetDevice(), m_graphics->GetDeviceContext());
		renderer = EffekseerRendererDX11::Renderer::Create(graphicsDevice, kSquareMax);
	}
	if(renderer == nullptr){
		m_rendererFailed = true;
		return false;
	}
	Report(m_kind == EffekseerRendererKind::RHI ? L"Effekseer: renderer = engine RHI" : L"Effekseer: renderer = EffekseerRendererDX11 (fallback)");

	//描画モジュールの設定
	manager->SetSpriteRenderer(renderer->CreateSpriteRenderer());
	manager->SetRibbonRenderer(renderer->CreateRibbonRenderer());
	manager->SetRingRenderer(renderer->CreateRingRenderer());
	manager->SetTrackRenderer(renderer->CreateTrackRenderer());
	manager->SetModelRenderer(renderer->CreateModelRenderer());

	//テクスチャ、モデル、マテリアルローダーの設定
	manager->SetTextureLoader(renderer->CreateTextureLoader());
	manager->SetModelLoader(renderer->CreateModelLoader());
	manager->SetMaterialLoader(renderer->CreateMaterialLoader());
	return true;
}

void RenderEffectSystem::Shutdown() {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	m_dx11Depth = nullptr;
	m_dx11Background = nullptr;
	m_instances.clear();
	if(manager != nullptr){
		manager->StopAllEffects();
		manager->Update(0.0f);
	}
	manager.Reset();
	renderer = nullptr;
}

// ---------------------------------------------------------------- culling

RenderEffectSystem::Frustum RenderEffectSystem::MakeFrustum(const DirectX::XMMATRIX& viewProjection){
	// 行ベクトル規約（v * M）。Gribb-Hartmann: 列から平面を取り出す。
	DirectX::XMFLOAT4X4 m;
	DirectX::XMStoreFloat4x4(&m, viewProjection);
	auto column = [&](int c){ return DirectX::XMVectorSet(m.m[0][c], m.m[1][c], m.m[2][c], m.m[3][c]); };
	const DirectX::XMVECTOR c0 = column(0), c1 = column(1), c2 = column(2), c3 = column(3);
	const DirectX::XMVECTOR planes[6] = {
		DirectX::XMVectorAdd(c3, c0), DirectX::XMVectorSubtract(c3, c0),
		DirectX::XMVectorAdd(c3, c1), DirectX::XMVectorSubtract(c3, c1),
		c2, DirectX::XMVectorSubtract(c3, c2),
	};
	Frustum frustum;
	for(int i = 0; i < 6; ++i) DirectX::XMStoreFloat4(&frustum.planes[i], DirectX::XMPlaneNormalize(planes[i]));
	return frustum;
}

bool RenderEffectSystem::Intersects(const Frustum& frustum, const DirectX::XMFLOAT3& center, float radius){
	for(const DirectX::XMFLOAT4& plane : frustum.planes){
		if(plane.x * center.x + plane.y * center.y + plane.z * center.z + plane.w < -radius) return false;
	}
	return true;
}

bool RenderEffectSystem::IsVisible(const DirectX::XMFLOAT3& center, float radius) const {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(radius <= 0.0f || m_cullingViews.empty() || !CullingEnabled()) return true;
	for(const Frustum& frustum : m_cullingViews){
		if(Intersects(frustum, center, radius)) return true;
	}
	return false;
}

void RenderEffectSystem::PublishInstances(std::vector<EffekseerInstanceInfo>& instances){
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	m_instances.swap(instances);
	instances.clear();
	if(!m_recordedViews.empty()){
		m_cullingViews.swap(m_recordedViews);
		m_recordedViews.clear();
	}
}

bool RenderEffectSystem::HasInstances() const {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	return !m_instances.empty();
}

// ---------------------------------------------------------------- draw

EffekseerDrawStats RenderEffectSystem::DrawView(const EffekseerViewDraw& draw){
	EffekseerDrawStats stats;
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	const DirectX::XMMATRIX viewProjection = DirectX::XMMatrixMultiply(draw.view, draw.projection);
	const Frustum frustum = MakeFrustum(viewProjection);
	m_recordedViews.push_back(frustum);
	if(manager == nullptr || !EnsureRenderer() || m_instances.empty()) return stats;
	const auto start = std::chrono::steady_clock::now();
	BeginAllocationCount();
	struct AllocationScope {
		EffekseerDrawStats& stats;
		~AllocationScope(){ stats.allocations = static_cast<uint32_t>(EndAllocationCount()); }
	} allocationScope{stats};

	// この View に入るものだけを、同じ Effect が連続するよう並べる（StandardRendererが連続する
	// 同一Stateの描画を1 Draw Callにまとめる）。Effekseerは元々Effect間の奥行き順を保証しない。
	m_drawOrder.clear();
	for(uint32_t i = 0; i < static_cast<uint32_t>(m_instances.size()); ++i){
		const EffekseerInstanceInfo& instance = m_instances[i];
		if(CullingEnabled() && instance.radius > 0.0f && !Intersects(frustum, instance.center, instance.radius)){
			++stats.culledHandles;
			continue;
		}
		m_drawOrder.push_back(i);
	}
	if(BatchingEnabled()){
		// stable_sort は32要素を超えると一時Bufferを確保するので、元の順番を第2Keyにした sort にする。
		std::sort(m_drawOrder.begin(), m_drawOrder.end(), [this](uint32_t a, uint32_t b){
			const void* ka = m_instances[a].effectKey;
			const void* kb = m_instances[b].effectKey;
			return ka != kb ? ka < kb : a < b;
		});
	}
	if(m_drawOrder.empty()) return stats;

	const Effekseer::Matrix44 projection = ToEffekseer(draw.projection);
	const Effekseer::Matrix44 view = ToEffekseer(draw.view);
	renderer->SetProjectionMatrix(projection);
	renderer->SetCameraMatrix(view);

	EffekseerRenderer::DepthReconstructionParameter depthParameter;
	depthParameter.ProjectionMatrix33 = projection.Values[2][2];
	depthParameter.ProjectionMatrix43 = projection.Values[2][3];
	depthParameter.ProjectionMatrix34 = projection.Values[3][2];
	depthParameter.ProjectionMatrix44 = projection.Values[3][3];

	if(m_kind == EffekseerRendererKind::RHI){
		auto* rhiRenderer = static_cast<EffekseerRendererRHI::Renderer*>(renderer.Get());
		if(!draw.commandList) return stats;
		rhiRenderer->SetRHICommandList(draw.commandList);
		rhiRenderer->SetDepthView(draw.depthView, static_cast<int32_t>(draw.width), static_cast<int32_t>(draw.height), depthParameter);
		rhiRenderer->SetBackgroundView(draw.backgroundView, static_cast<int32_t>(draw.width), static_cast<int32_t>(draw.height));
	} else{
		if(draw.backgroundSrv){
			if(m_dx11Background == nullptr){
				m_dx11Background = EffekseerRendererDX11::CreateTexture(renderer->GetGraphicsDevice(), draw.backgroundSrv, nullptr, nullptr);
			} else{
				static_cast<EffekseerRendererDX11::Backend::Texture*>(m_dx11Background.Get())->Init(draw.backgroundSrv, nullptr, nullptr);
			}
			renderer->SetBackground(m_dx11Background);
		} else{
			renderer->SetBackground(nullptr);
		}
		if(draw.depthSrv){
			if(m_dx11Depth == nullptr){
				m_dx11Depth = EffekseerRendererDX11::CreateTexture(renderer->GetGraphicsDevice(), draw.depthSrv, nullptr, nullptr);
			} else{
				static_cast<EffekseerRendererDX11::Backend::Texture*>(m_dx11Depth.Get())->Init(draw.depthSrv, nullptr, nullptr);
			}
			renderer->SetDepth(m_dx11Depth, depthParameter);
		} else{
			renderer->SetDepth(nullptr, depthParameter);
		}
	}

	Effekseer::Manager::DrawParameter parameter;
	parameter.ViewProjectionMatrix = ToEffekseer(viewProjection);
	parameter.CameraPosition = Effekseer::Vector3D(draw.cameraPosition.x, draw.cameraPosition.y, draw.cameraPosition.z);
	DirectX::XMFLOAT4X4 v;
	DirectX::XMStoreFloat4x4(&v, draw.view);
	parameter.CameraFrontDirection = Effekseer::Vector3D(v._13, v._23, v._33);   // View行列の第3列 = 前方

	renderer->ResetDrawCallCount();
	renderer->BeginRendering();
	for(uint32_t index : m_drawOrder){
		manager->DrawHandle(m_instances[index].handle, parameter);
		++stats.drawnHandles;
	}
	renderer->EndRendering();
	stats.drawCalls = static_cast<uint32_t>(renderer->GetDrawCallCount());

	if(m_kind == EffekseerRendererKind::RHI){
		auto* rhiRenderer = static_cast<EffekseerRendererRHI::Renderer*>(renderer.Get());
		rhiRenderer->SetDepthView({}, 0, 0, depthParameter);
		rhiRenderer->SetBackgroundView({}, 0, 0);
		rhiRenderer->SetRHICommandList(nullptr);
	} else{
		renderer->SetBackground(nullptr);
		renderer->SetDepth(nullptr, depthParameter);
	}
	stats.cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	return stats;
}
