// =======================================================================
//
// EngineProfiler.cpp
//
// =======================================================================
#include "Diagnostics/Profiler/EngineProfiler.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <windows.h>
#include <psapi.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "Project/ProjectPaths.h"
#include "Graphics/graphicsContext.h"
#include "Runtime/TimeService/timeService.h"
#include "Resources/resourceService.h"
#include "Resources/Data/textureData.h"
#include "Resources/Data/modelData.h"
#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Registry/componentRegistry.h"
#include "Registry/systemRegistry.h"
#include "System/Script/ScriptSystem.h"

#pragma comment(lib, "psapi.lib")

using Microsoft::WRL::ComPtr;

namespace profiler {

namespace {

void Log(const std::string& message) {
	std::fprintf(stderr, "[diagnostics] %s\n", message.c_str());
	std::fflush(stderr);
	OutputDebugStringA(("[diagnostics] " + message + "\n").c_str());
}

std::string Narrow(const std::filesystem::path& path) {
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

// 1 Texel (Block 圧縮は 4x4 Block) あたりの Byte 数。不明な形式は 4 Byte とみなす。
struct FormatSize { std::uint32_t bytes = 4; bool block = false; };

FormatSize GetFormatSize(DXGI_FORMAT format) {
	switch(format){
	case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
	case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM:
		return { 8, true };
	case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
	case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
	case DXGI_FORMAT_BC5_TYPELESS: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
	case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
	case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
		return { 16, true };
	case DXGI_FORMAT_R32G32B32A32_TYPELESS: case DXGI_FORMAT_R32G32B32A32_FLOAT:
	case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32A32_SINT:
		return { 16, false };
	case DXGI_FORMAT_R32G32B32_TYPELESS: case DXGI_FORMAT_R32G32B32_FLOAT:
	case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R32G32B32_SINT:
		return { 12, false };
	case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT:
	case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_UINT:
	case DXGI_FORMAT_R16G16B16A16_SNORM: case DXGI_FORMAT_R16G16B16A16_SINT:
	case DXGI_FORMAT_R32G32_TYPELESS: case DXGI_FORMAT_R32G32_FLOAT:
	case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R32G32_SINT:
		return { 8, false };
	case DXGI_FORMAT_R8G8_TYPELESS: case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R8G8_UINT:
	case DXGI_FORMAT_R8G8_SNORM: case DXGI_FORMAT_R8G8_SINT:
	case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_D16_UNORM:
	case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R16_SNORM: case DXGI_FORMAT_R16_SINT:
		return { 2, false };
	case DXGI_FORMAT_R8_TYPELESS: case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_UINT:
	case DXGI_FORMAT_R8_SNORM: case DXGI_FORMAT_R8_SINT: case DXGI_FORMAT_A8_UNORM:
		return { 1, false };
	default:
		return { 4, false };
	}
}

std::uint64_t EstimateTexture2DBytes(const D3D11_TEXTURE2D_DESC& desc) {
	const FormatSize size = GetFormatSize(desc.Format);
	std::uint64_t total = 0;
	std::uint32_t width = desc.Width;
	std::uint32_t height = desc.Height;
	const std::uint32_t mips = (std::max)(desc.MipLevels, 1u);
	for(std::uint32_t mip = 0; mip < mips; ++mip){
		if(size.block){
			total += static_cast<std::uint64_t>((std::max)(1u, (width + 3) / 4)) * (std::max)(1u, (height + 3) / 4) * size.bytes;
		} else{
			total += static_cast<std::uint64_t>(width) * height * size.bytes;
		}
		width = (std::max)(width / 2, 1u);
		height = (std::max)(height / 2, 1u);
	}
	return total * (std::max)(desc.ArraySize, 1u) * (std::max)(desc.SampleDesc.Count, 1u);
}

std::uint64_t EstimateTextureBytes(ID3D11ShaderResourceView* view) {
	if(!view) return 0;
	ComPtr<ID3D11Resource> resource;
	view->GetResource(&resource);
	if(!resource) return 0;
	ComPtr<ID3D11Texture2D> texture;
	if(SUCCEEDED(resource.As(&texture))){
		D3D11_TEXTURE2D_DESC desc{};
		texture->GetDesc(&desc);
		return EstimateTexture2DBytes(desc);
	}
	return 0;
}

std::uint64_t BufferBytes(ID3D11Buffer* buffer) {
	if(!buffer) return 0;
	D3D11_BUFFER_DESC desc{};
	buffer->GetDesc(&desc);
	return desc.ByteWidth;
}

template<typename Range>
std::uint64_t SumBufferBytes(const Range& buffers) {
	std::uint64_t total = 0;
	for(ID3D11Buffer* buffer : buffers) total += BufferBytes(buffer);
	return total;
}

struct MemorySources {
	GraphicsContext* graphics = nullptr;
	ResourceService* resources = nullptr;
	SceneManager* scenes = nullptr;
};

void SampleMemory(const MemorySources& sources, ProfilerMemorySample& sample, bool includeCategories) {
	PROCESS_MEMORY_COUNTERS_EX counters{};
	counters.cb = sizeof(counters);
	if(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))){
		sample.processPrivateBytes = counters.PrivateUsage;
		sample.processWorkingSetBytes = counters.WorkingSetSize;
	}
	if(!includeCategories) return;

	std::uint64_t gpuAttributed = 0;

	if(sources.resources){
		ProfilerMemoryCategory textures{ "Textures (GPU)", 0, 0 };
		sources.resources->ForEachCached<TextureData>([&](const TextureData& texture){
			textures.bytes += EstimateTextureBytes(texture.pTexture.Get());
			++textures.count;
		});
		gpuAttributed += textures.bytes;
		sample.categories.push_back(textures);

		ProfilerMemoryCategory meshGpu{ "Mesh buffers (GPU)", 0, 0 };
		ProfilerMemoryCategory meshCpu{ "Mesh data (CPU)", 0, 0 };
		sources.resources->ForEachCached<ModelData>([&](const ModelData& model){
			++meshGpu.count;
			++meshCpu.count;
			meshGpu.bytes += SumBufferBytes(model.VertexBuffer) + SumBufferBytes(model.IndexBuffer) +
				SumBufferBytes(model.m_SkinInputBuffer) + SumBufferBytes(model.m_SkinOutputUAVBuffer) +
				SumBufferBytes(model.m_SkinOutputVB);
			for(const ModelMeshGeometryCpuData& geometry : model.MeshGeometry){
				meshCpu.bytes += geometry.vertices.capacity() * sizeof(geometry.vertices[0]) +
					geometry.indices.capacity() * sizeof(geometry.indices[0]);
			}
		});
		gpuAttributed += meshGpu.bytes;
		sample.categories.push_back(meshGpu);
		sample.categories.push_back(meshCpu);
	}

	if(sources.scenes){
		ProfilerMemoryCategory components{ "ECS components", 0, 0 };
		for(const auto& [name, scene] : sources.scenes->GetActiveScenes()){
			(void)name;
			if(!scene) continue;
			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component) continue;
			for(const ComponentStorageTelemetryEntry& entry : context->component->GetAllComponentStorageTelemetry()){
				components.bytes += entry.approximateBytes;
				components.count += entry.telemetry.currentSize;
			}
		}
		sample.categories.push_back(components);

		ProfilerMemoryCategory scripts{ "Scripts (module image)", 0, 0 };
		if(SystemRegistry* registry = sources.scenes->GetSystemRegistry()){
			if(ScriptSystem* scriptSystem = registry->GetSystem<ScriptSystem>()){
				if(HMODULE module = scriptSystem->GetScriptModule()){
					MODULEINFO info{};
					if(GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))){
						scripts.bytes = info.SizeOfImage;
						scripts.count = 1;
					}
				}
			}
		}
		sample.categories.push_back(scripts);
	}

	// VRAM のうち上で分類できなかった分 (Render Target / Constant Buffer / Effect など)。
	if(sources.graphics && sources.graphics->GetDevice()){
		ComPtr<IDXGIDevice> dxgiDevice;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIAdapter3> adapter3;
		if(SUCCEEDED(sources.graphics->GetDevice()->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
			SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&adapter3))){
			DXGI_QUERY_VIDEO_MEMORY_INFO info{};
			if(SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))){
				const std::uint64_t other = info.CurrentUsage > gpuAttributed ? info.CurrentUsage - gpuAttributed : 0;
				sample.categories.push_back({ "Other GPU (render targets, buffers)", other, 0 });
				sample.categories.push_back({ "VRAM total (DXGI local)", info.CurrentUsage, 0 });
			}
		}
	}
}

// ---- Script C ABI ----
std::uint8_t ScriptBeginScope(void* owner, const char* name) {
	auto* collector = static_cast<MarkerCollector*>(owner);
	if(!collector || !name) return 0;
	return collector->BeginDynamic(name) ? 1 : 0;
}

void ScriptEndScope(void* owner) {
	if(auto* collector = static_cast<MarkerCollector*>(owner)) collector->End();
}

std::uint8_t ScriptIsRecording(void* owner) {
	auto* collector = static_cast<MarkerCollector*>(owner);
	return collector && collector->IsCapturing() ? 1 : 0;
}

} // namespace

FrameProfiler& EngineProfiler() {
	static FrameProfiler instance;
	return instance;
}

ProfilerCpuTiming ToProfilerCpuTiming(const DrawTimingBreakdown& timing) {
	ProfilerCpuTiming cpu;
	cpu.updateMs = timing.update * 1000.0;
	cpu.framePacingWaitMs = timing.framePacingWait * 1000.0;
	cpu.frameSetupMs = timing.frameSetup * 1000.0;
	cpu.imguiBeginMs = timing.imguiBegin * 1000.0;
	cpu.renderScheduleMs = timing.renderSchedule * 1000.0;
	cpu.debugDrawMs = timing.debugDraw * 1000.0;
	cpu.editorUIBuildMs = timing.editorUIBuild * 1000.0;
	cpu.imguiRenderMs = timing.imguiRender * 1000.0;
	cpu.presentMs = timing.present * 1000.0;
	cpu.drawTotalMs = timing.total * 1000.0;
	return cpu;
}

void InstallEngineMemorySampler(GraphicsContext* graphics, ResourceService* resources, SceneManager* scenes) {
	const MemorySources sources{ graphics, resources, scenes };
	EngineProfiler().SetMemorySampler([sources](ProfilerMemorySample& sample, bool includeCategories){
		SampleMemory(sources, sample, includeCategories);
	}, 30);
}

void InstallScriptProfilerAPI(SceneContext* context) {
	if(!context) return;
	context->scriptProfiler = ScriptProfilerAPI{
		&MarkerCollector::Instance(),
		&ScriptBeginScope,
		&ScriptEndScope,
		&ScriptIsRecording,
	};
}

// ---- --profile-record ----

LaunchProfileRecorder::LaunchProfileRecorder(const project::ProjectLaunchOptions& options) {
	if(options.profileRecordPath.empty()) return;
	m_enabled = true;
	m_path = options.profileRecordPath;
	const bool perf = !options.perfReportPath.empty();
	// perf report の窓: frame (warmup + 1) .. (warmup + perfFrames)。
	// GPU 結果は数 Frame 遅れて届くので 8 Frame 前から記録し、窓の最後の Frame まで取る。
	constexpr std::uint64_t kLead = 8;
	const std::uint64_t perfFrames = options.perfFrames > 0 ? options.perfFrames : 300;
	const std::uint64_t windowStart = options.perfWarmupFrames + 1;
	if(options.profileStartFrame > 0){
		m_startFrame = options.profileStartFrame;
	} else{
		m_startFrame = perf ? (windowStart > kLead ? windowStart - kLead : 1) : 1;
	}
	if(options.profileFrames > 0){
		m_frames = options.profileFrames;
	} else{
		m_frames = perf ? (windowStart + perfFrames - m_startFrame) : 300;
	}
	FrameProfiler& profiler = EngineProfiler();
	profiler.SetCapacity((std::max<std::size_t>)(profiler.Capacity(), static_cast<std::size_t>(m_frames)));
	profiler.SetAutoSaveCallback([this](const std::filesystem::path& path, bool ok, const std::string& error){
		m_done = true;
		const ProfilerRecording& live = EngineProfiler().Live();
		if(ok){
			Log("profile: " + std::to_string(live.FrameCount()) + " frames (serial " +
				std::to_string(live.Empty() ? 0 : live.Frames().front().serial) + ".." +
				std::to_string(live.Empty() ? 0 : live.Frames().back().serial) + ") -> " + Narrow(path));
		} else{
			Log("profile FAILED: cannot write " + Narrow(path) + ": " + error);
		}
	});
	Log("profile: recording " + std::to_string(m_frames) + " frames from frame " + std::to_string(m_startFrame) +
		" -> " + Narrow(m_path));
}

void LaunchProfileRecorder::OnFrameStart(std::uint64_t frameIndex) {
	if(!m_enabled || m_started || frameIndex < m_startFrame) return;
	m_started = true;
	EngineProfiler().RecordFrames(m_frames, m_path);
}

void LaunchProfileRecorder::Finish() {
	if(!m_enabled || m_done) return;
	FrameProfiler& profiler = EngineProfiler();
	if(m_started && profiler.IsRecording()){
		Log("profile: the engine exited before the recording finished; saving " +
			std::to_string(profiler.Live().FrameCount()) + " frames");
		profiler.StopRecording();   // 自動保存が走る
	} else if(!m_started){
		Log("profile FAILED: the engine exited before frame " + std::to_string(m_startFrame));
		m_done = true;
	}
	profiler.SetAutoSaveCallback(nullptr);
}

} // namespace profiler
