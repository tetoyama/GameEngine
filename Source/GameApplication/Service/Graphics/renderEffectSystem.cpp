// =======================================================================
//
// renderEffectSystem.cpp
//
// =======================================================================
#include "renderEffectSystem.h"

#include "Service/Graphics/RHI/RHIInterfaces.h"

#include <Effekseer/Effekseer.DefaultEffectLoader.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#if defined(_DEBUG) && defined(_MSC_VER)
#include <crtdbg.h>
#endif

namespace {

constexpr int32_t kInstanceMax = 9999;
constexpr int32_t kSquareMax = 9999;

EffekseerLaunchOptions g_launchOptions;

Effekseer::Matrix44 ToEffekseer(const EffekseerMatrix& matrix){
	Effekseer::Matrix44 result;
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.Values[r][c] = matrix.m[r][c];
	return result;
}

EffekseerMatrix Multiply(const EffekseerMatrix& a, const EffekseerMatrix& b){
	EffekseerMatrix result;
	for(int r = 0; r < 4; ++r){
		for(int c = 0; c < 4; ++c){
			result.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c] + a.m[r][3] * b.m[3][c];
		}
	}
	return result;
}

} // namespace

void RenderEffectSystem::SetLaunchOptions(const EffekseerLaunchOptions& options){
	g_launchOptions = options;
}

const EffekseerLaunchOptions& RenderEffectSystem::LaunchOptions(){
	return g_launchOptions;
}

namespace {
[[maybe_unused]] thread_local bool t_countAllocations = false;
thread_local uint64_t t_allocationCount = 0;
thread_local uint64_t t_allocationBytes = 0;
#if defined(_DEBUG) && defined(_MSC_VER)
_CRT_ALLOC_HOOK g_previousAllocHook = nullptr;
int __cdecl CountingAllocHook(int type, void* data, size_t size, int blockType, long request, const unsigned char* file, int line){
	if(t_countAllocations && (type == _HOOK_ALLOC || type == _HOOK_REALLOC)){ ++t_allocationCount; t_allocationBytes += size; }
	return g_previousAllocHook ? g_previousAllocHook(type, data, size, blockType, request, file, line) : 1;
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

void RenderEffectSystem::Log(const std::string& message) const {
	if(m_desc.log) m_desc.log(message);
}

bool RenderEffectSystem::Initialize(EffekseerSystemDesc desc){
	m_desc = std::move(desc);
	manager = nullptr; //エフェクトの管理クラス
	renderer = nullptr;  //エフェクトの描画クラス
	m_kind = LaunchOptions().dx11Renderer && m_desc.fallback ? EffekseerRendererKind::D3D11 : EffekseerRendererKind::RHI;

	manager = Effekseer::Manager::Create(kInstanceMax);
	if(manager == nullptr){
		Log("Effekseer: manager creation failed");
		return false;
	}
	// Play 毎の Instance Seed（既定の CRT rand() は Thread 毎・共有の状態なので実行毎に変わる）。
	ResetRandomSeed();
	manager->SetRandFunc([this]() -> int {
		// splitmix32: 連番を混ぜて 31bit の非負値にする（RandObject::SetSeed の LCG は int32 の非負域で回る）。
		uint32_t z = m_randomBase.load(std::memory_order_relaxed) +
			m_randomCounter.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B9u;
		z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
		z = (z ^ (z >> 13)) * 0xC2B2AE35u;
		z ^= z >> 16;
		return static_cast<int>(z & 0x7FFFFFFFu);
	});
	manager->SetCurveLoader(Effekseer::MakeRefPtr<Effekseer::CurveLoader>(m_desc.fileInterface));
	if(m_desc.fileInterface != nullptr){
		manager->SetEffectLoader(Effekseer::MakeRefPtr<Effekseer::DefaultEffectLoader>(m_desc.fileInterface));
	}
	return true;
}

void RenderEffectSystem::ResetRandomSeed(uint32_t seed) noexcept {
	m_randomBase.store(seed, std::memory_order_relaxed);
	m_randomCounter.store(0, std::memory_order_relaxed);
}

bool RenderEffectSystem::EnsureRenderer(){
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(renderer != nullptr) return true;
	if(m_rendererFailed || manager == nullptr) return false;

	auto fallBack = [this](const char* reason){
		Log(std::string("Effekseer: ") + reason + (m_desc.fallback ? "; falling back to the DX11 renderer" : ""));
		m_kind = EffekseerRendererKind::D3D11;
	};
	if(m_kind == EffekseerRendererKind::RHI){
		RHI::IRHIDevice* device = m_desc.device ? m_desc.device() : nullptr;
		EffekseerRendererRHI::BuiltinShaderSet shaders;
		if(!device){
			fallBack("RHI device is not available");
		} else if(!m_desc.loadShaders || !m_desc.loadShaders(*device, shaders)){
			fallBack("built-in shaders are missing");
		} else{
			EffekseerRendererRHI::RendererSettings settings;
			settings.squareMaxCount = kSquareMax;
			settings.colorFormat = RHI::Format::RGBA16_Float;   // Scene Color（Lighting RT / TAA Output）
			settings.depthFormat = RHI::Format::D32_Float;      // GBuffer Depth
			if(device->GetBackendType() != RHI::BackendType::Direct3D11){
				// Portable Shader（EffekseerPortable.hlsli）: Fragment Uniform slot 0、Vertex Texture なし。
				settings.pixelConstantSlot = 0;
				settings.bindVertexTextures = false;
				settings.declareResourceCounts = true;
				settings.nearestDepthSampler = true;
			}
			renderer = EffekseerRendererRHI::Renderer::Create(device, shaders, settings);
			if(renderer == nullptr) fallBack("RHI renderer creation failed");
		}
	}
	if(m_kind == EffekseerRendererKind::D3D11 && m_desc.fallback){
		renderer = m_desc.fallback->Create(kSquareMax);
	}
	if(renderer == nullptr){
		m_rendererFailed = true;
		return false;
	}
	Log(m_kind == EffekseerRendererKind::RHI ? "Effekseer: renderer = engine RHI" : "Effekseer: renderer = EffekseerRendererDX11 (fallback)");

	//描画モジュールの設定
	manager->SetSpriteRenderer(renderer->CreateSpriteRenderer());
	manager->SetRibbonRenderer(renderer->CreateRibbonRenderer());
	manager->SetRingRenderer(renderer->CreateRingRenderer());
	manager->SetTrackRenderer(renderer->CreateTrackRenderer());
	manager->SetModelRenderer(renderer->CreateModelRenderer());

	//テクスチャ、モデル、マテリアルローダーの設定
	manager->SetTextureLoader(renderer->CreateTextureLoader(m_desc.fileInterface));
	manager->SetModelLoader(renderer->CreateModelLoader(m_desc.fileInterface));
	manager->SetMaterialLoader(renderer->CreateMaterialLoader(m_desc.fileInterface));
	return true;
}

void RenderEffectSystem::Shutdown() {
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(m_desc.fallback) m_desc.fallback->Release();
	m_instances.clear();
	if(manager != nullptr){
		manager->StopAllEffects();
		manager->Update(0.0f);
	}
	manager.Reset();
	renderer = nullptr;
}

// ---------------------------------------------------------------- culling

RenderEffectSystem::Frustum RenderEffectSystem::MakeFrustum(const EffekseerMatrix& viewProjection){
	// 行ベクトル規約（v * M）。Gribb-Hartmann: 列から平面を取り出す。
	const auto& m = viewProjection.m;
	auto column = [&](int c, float* out){ for(int r = 0; r < 4; ++r) out[r] = m[r][c]; };
	float c0[4], c1[4], c2[4], c3[4];
	column(0, c0); column(1, c1); column(2, c2); column(3, c3);
	Frustum frustum;
	for(int i = 0; i < 4; ++i){
		frustum.planes[0][i] = c3[i] + c0[i];
		frustum.planes[1][i] = c3[i] - c0[i];
		frustum.planes[2][i] = c3[i] + c1[i];
		frustum.planes[3][i] = c3[i] - c1[i];
		frustum.planes[4][i] = c2[i];
		frustum.planes[5][i] = c3[i] - c2[i];
	}
	for(auto& plane : frustum.planes){
		const float length = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
		if(length > 0.0f) for(float& value : plane) value /= length;
	}
	return frustum;
}

bool RenderEffectSystem::Intersects(const Frustum& frustum, const EffekseerFloat3& center, float radius){
	for(const auto& plane : frustum.planes){
		if(plane[0] * center.x + plane[1] * center.y + plane[2] * center.z + plane[3] < -radius) return false;
	}
	return true;
}

bool RenderEffectSystem::IsVisible(const EffekseerFloat3& center, float radius) const {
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

EffekseerDrawStats RenderEffectSystem::RecordView(const EffekseerViewDraw& draw){
	EffekseerDrawStats stats;
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	m_recordedDraws = false;
	const EffekseerMatrix viewProjection = Multiply(draw.view, draw.projection);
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
		// 上の並びは Key（Heap上のアドレス）順なので Effect 同士の描画順が実行毎に変わり、重なった半透明 /
		// Distortion の結果が揺れる（ISSUE-051）。まとまりはそのままに、各まとまりを先頭 Instance の登録順
		// （= EffectSystem の Entity 走査順で決定的）に並べ直す。Buffer は再利用する。
		m_drawGroups.clear();
		const uint32_t total = static_cast<uint32_t>(m_drawOrder.size());
		for(uint32_t i = 0; i < total; ++i){
			if(i == 0 || m_instances[m_drawOrder[i]].effectKey != m_instances[m_drawOrder[i - 1]].effectKey){
				if(!m_drawGroups.empty()) m_drawGroups.back().end = i;
				// first: まとまり内の最小 Index（同じ Key の中は Index 順なので先頭）。
				m_drawGroups.push_back({m_drawOrder[i], i, total});
			}
		}
		if(m_drawGroups.size() > 1){
			std::sort(m_drawGroups.begin(), m_drawGroups.end(), [](const DrawGroup& a, const DrawGroup& b){ return a.first < b.first; });
			m_drawOrderScratch.clear();
			for(const DrawGroup& group : m_drawGroups){
				m_drawOrderScratch.insert(m_drawOrderScratch.end(), m_drawOrder.begin() + group.begin, m_drawOrder.begin() + group.end);
			}
			m_drawOrder.swap(m_drawOrderScratch);
		}
	}
	if(m_drawOrder.empty()) return stats;

	const Effekseer::Matrix44 projection = ToEffekseer(draw.projection);
	const Effekseer::Matrix44 view = ToEffekseer(draw.view);
	renderer->SetProjectionMatrix(projection);
	renderer->SetCameraMatrix(view);
	renderer->SetMaintainGammaColorInLinearColorSpace(draw.linearColor);

	EffekseerRenderer::DepthReconstructionParameter depthParameter;
	depthParameter.ProjectionMatrix33 = projection.Values[2][2];
	depthParameter.ProjectionMatrix43 = projection.Values[2][3];
	depthParameter.ProjectionMatrix34 = projection.Values[3][2];
	depthParameter.ProjectionMatrix44 = projection.Values[3][3];

	auto* rhiRenderer = m_kind == EffekseerRendererKind::RHI ? static_cast<EffekseerRendererRHI::Renderer*>(renderer.Get()) : nullptr;
	if(rhiRenderer){
		rhiRenderer->SetDepthView(draw.depthView, static_cast<int32_t>(draw.width), static_cast<int32_t>(draw.height), depthParameter);
		rhiRenderer->SetBackgroundView(draw.backgroundView, static_cast<int32_t>(draw.width), static_cast<int32_t>(draw.height));
	} else{
		m_desc.fallback->BeginView(*renderer.Get(), draw, depthParameter);
	}

	Effekseer::Manager::DrawParameter parameter;
	parameter.ViewProjectionMatrix = ToEffekseer(viewProjection);
	parameter.CameraPosition = Effekseer::Vector3D(draw.cameraPosition.x, draw.cameraPosition.y, draw.cameraPosition.z);
	parameter.CameraFrontDirection = Effekseer::Vector3D(draw.view.m[0][2], draw.view.m[1][2], draw.view.m[2][2]);   // View行列の第3列 = 前方

	renderer->ResetDrawCallCount();
	renderer->BeginRendering();
	for(uint32_t index : m_drawOrder){
		manager->DrawHandle(m_instances[index].handle, parameter);
		++stats.drawnHandles;
	}
	renderer->EndRendering();
	stats.drawCalls = static_cast<uint32_t>(renderer->GetDrawCallCount());

	if(rhiRenderer){
		// 記録した Draw は Handle を保持しているので、ここで外してよい。
		rhiRenderer->SetDepthView({}, 0, 0, depthParameter);
		rhiRenderer->SetBackgroundView({}, 0, 0);
		m_recordedDraws = stats.drawCalls > 0;
	} else{
		m_desc.fallback->EndView(*renderer.Get(), depthParameter);
	}
	stats.cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	return stats;
}

void RenderEffectSystem::SubmitUploads(RHI::IRHICommandList& commandList){
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(m_kind != EffekseerRendererKind::RHI || renderer == nullptr) return;
	static_cast<EffekseerRendererRHI::Renderer*>(renderer.Get())->SubmitUploads(commandList);
}

void RenderEffectSystem::SubmitDraws(RHI::IRHICommandList& commandList){
	std::lock_guard<std::recursive_mutex> lock(m_mutex);
	if(m_kind != EffekseerRendererKind::RHI || renderer == nullptr) return;
	static_cast<EffekseerRendererRHI::Renderer*>(renderer.Get())->SubmitDraws(commandList);
}
