// =======================================================================
//
// LaunchDiagnostics.cpp
//
// =======================================================================
#include "Diagnostics/LaunchDiagnostics.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <fstream>
#include <sstream>
#include <string>

#include <windows.h>
#include <psapi.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "Diagnostics/PerfCounters.h"
#include "Diagnostics/StartupTimeline.h"
#include "Project/ProjectPaths.h"
#include "Graphics/graphicsContext.h"
#include "Runtime/TimeService/timeService.h"
#include "Scene/sceneManager.h"
#include "Registry/systemRegistry.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/PlayerView/PlayerPass.h"
#include "System/Render/RenderSystem/RenderPass/EditorView/EditorPass.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "psapi.lib")

using Microsoft::WRL::ComPtr;

namespace diagnostics {

namespace {

// stderr へ出す (Invoke-EngineCheck.ps1 がログへ残す)。
void Log(const std::string& message) {
	std::fprintf(stderr, "[diagnostics] %s\n", message.c_str());
	std::fflush(stderr);
	OutputDebugStringA(("[diagnostics] " + message + "\n").c_str());
}

std::string Narrow(const std::filesystem::path& path) {
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

// ---------------------------------------------------------------- capture

float HalfToFloat(std::uint16_t h) {
	const std::uint32_t sign = (h & 0x8000u) << 16;
	std::uint32_t exponent = (h >> 10) & 0x1Fu;
	std::uint32_t mantissa = h & 0x3FFu;
	std::uint32_t bits;
	if(exponent == 0){
		if(mantissa == 0){
			bits = sign;
		} else {
			exponent = 127 - 15 + 1;
			while((mantissa & 0x400u) == 0){ mantissa <<= 1; --exponent; }
			mantissa &= 0x3FFu;
			bits = sign | (exponent << 23) | (mantissa << 13);
		}
	} else if(exponent == 31){
		bits = sign | 0x7F800000u | (mantissa << 13);
	} else {
		bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
	}
	float value;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

// 11 / 10 bit の符号なし小数 (R11G11B10_FLOAT)。
float SmallFloatToFloat(std::uint32_t value, int mantissaBits) {
	const std::uint32_t exponent = value >> mantissaBits;
	const std::uint32_t mantissa = value & ((1u << mantissaBits) - 1);
	if(exponent == 0) return std::ldexp(static_cast<float>(mantissa), -14 - mantissaBits);
	if(exponent == 31) return 65504.0f;
	return std::ldexp(1.0f + static_cast<float>(mantissa) / static_cast<float>(1u << mantissaBits),
		static_cast<int>(exponent) - 15);
}

std::uint8_t ToByte(float value) {
	if(!(value > 0.0f)) return 0; // NaN / negative
	if(value >= 1.0f) return 255;
	return static_cast<std::uint8_t>(value * 255.0f + 0.5f);
}

DXGI_FORMAT TypedFormat(DXGI_FORMAT format) {
	switch(format){
	case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
	case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
	case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
	case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
	case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
	case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
	default: return format;
	}
}

// 1行分を RGBA8 へ変換する。未対応フォーマットなら false。
bool ConvertRow(DXGI_FORMAT format, const std::uint8_t* src, std::uint8_t* dst, UINT width) {
	for(UINT x = 0; x < width; ++x){
		std::uint8_t* out = dst + x * 4;
		switch(format){
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: {
			const std::uint8_t* in = src + x * 4;
			out[0] = in[0]; out[1] = in[1]; out[2] = in[2];
			break;
		}
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8X8_UNORM:
		case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: {
			const std::uint8_t* in = src + x * 4;
			out[0] = in[2]; out[1] = in[1]; out[2] = in[0];
			break;
		}
		case DXGI_FORMAT_R10G10B10A2_UNORM: {
			std::uint32_t v; std::memcpy(&v, src + x * 4, 4);
			out[0] = static_cast<std::uint8_t>(((v >> 0) & 0x3FF) >> 2);
			out[1] = static_cast<std::uint8_t>(((v >> 10) & 0x3FF) >> 2);
			out[2] = static_cast<std::uint8_t>(((v >> 20) & 0x3FF) >> 2);
			break;
		}
		case DXGI_FORMAT_R16G16B16A16_FLOAT: {
			std::uint16_t h[4]; std::memcpy(h, src + x * 8, 8);
			out[0] = ToByte(HalfToFloat(h[0])); out[1] = ToByte(HalfToFloat(h[1])); out[2] = ToByte(HalfToFloat(h[2]));
			break;
		}
		case DXGI_FORMAT_R32G32B32A32_FLOAT: {
			float f[4]; std::memcpy(f, src + x * 16, 16);
			out[0] = ToByte(f[0]); out[1] = ToByte(f[1]); out[2] = ToByte(f[2]);
			break;
		}
		case DXGI_FORMAT_R11G11B10_FLOAT: {
			std::uint32_t v; std::memcpy(&v, src + x * 4, 4);
			out[0] = ToByte(SmallFloatToFloat(v & 0x7FF, 6));
			out[1] = ToByte(SmallFloatToFloat((v >> 11) & 0x7FF, 6));
			out[2] = ToByte(SmallFloatToFloat((v >> 22) & 0x3FF, 5));
			break;
		}
		default:
			return false;
		}
		out[3] = 255; // 画面の見た目を残すため alpha は常に不透明にする
	}
	return true;
}

bool WritePng(const std::filesystem::path& path, UINT width, UINT height, const std::vector<std::uint8_t>& rgba, std::string* error) {
	HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	const bool uninit = SUCCEEDED(init);

	auto fail = [&](const char* what, HRESULT hr){
		char buffer[128];
		std::snprintf(buffer, sizeof(buffer), "%s failed (hr=0x%08X)", what, static_cast<unsigned>(hr));
		*error = buffer;
		return false;
	};

	bool ok = false;
	do{
		ComPtr<IWICImagingFactory> factory;
		HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if(FAILED(hr)){ fail("CoCreateInstance(WICImagingFactory)", hr); break; }

		std::error_code ec;
		if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);

		ComPtr<IWICStream> stream;
		if(FAILED(hr = factory->CreateStream(&stream))){ fail("CreateStream", hr); break; }
		if(FAILED(hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))){ fail("InitializeFromFilename", hr); break; }
		ComPtr<IWICBitmapEncoder> encoder;
		if(FAILED(hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))){ fail("CreateEncoder", hr); break; }
		if(FAILED(hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))){ fail("Encoder::Initialize", hr); break; }
		ComPtr<IWICBitmapFrameEncode> frame;
		if(FAILED(hr = encoder->CreateNewFrame(&frame, nullptr))){ fail("CreateNewFrame", hr); break; }
		if(FAILED(hr = frame->Initialize(nullptr))){ fail("Frame::Initialize", hr); break; }
		if(FAILED(hr = frame->SetSize(width, height))){ fail("SetSize", hr); break; }
		// PNG encoder のネイティブ形式は 32bppBGRA (RGBA を指定しても BGRA に交渉される)。
		WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
		if(FAILED(hr = frame->SetPixelFormat(&pixelFormat))){ fail("SetPixelFormat", hr); break; }
		if(pixelFormat != GUID_WICPixelFormat32bppBGRA){ *error = "WIC PNG encoder rejected 32bppBGRA"; break; }
		std::vector<std::uint8_t> bgra(rgba);
		for(size_t i = 0; i + 3 < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
		if(FAILED(hr = frame->WritePixels(height, width * 4, static_cast<UINT>(bgra.size()), bgra.data()))){ fail("WritePixels", hr); break; }
		if(FAILED(hr = frame->Commit())){ fail("Frame::Commit", hr); break; }
		if(FAILED(hr = encoder->Commit())){ fail("Encoder::Commit", hr); break; }
		ok = true;
	} while(false);

	if(uninit) CoUninitialize();
	if(!ok){
		std::error_code removeError;
		std::filesystem::remove(path, removeError); // 0バイトの壊れたPNGを残さない
	}
	return ok;
}

// GPUリソースを読み戻してPNGへ書く。
bool CaptureResource(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Resource* resource,
	const std::filesystem::path& path, std::string* summary, std::string* error) {
	ComPtr<ID3D11Texture2D> texture;
	if(!resource || FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture)))){
		*error = "capture source is not a Texture2D";
		return false;
	}
	D3D11_TEXTURE2D_DESC desc{};
	texture->GetDesc(&desc);
	const DXGI_FORMAT format = TypedFormat(desc.Format);

	ComPtr<ID3D11Texture2D> source = texture;
	if(desc.SampleDesc.Count > 1){
		D3D11_TEXTURE2D_DESC resolvedDesc = desc;
		resolvedDesc.SampleDesc = { 1, 0 };
		resolvedDesc.Format = format;
		resolvedDesc.BindFlags = 0;
		resolvedDesc.MiscFlags = 0;
		resolvedDesc.MipLevels = 1;
		resolvedDesc.ArraySize = 1;
		ComPtr<ID3D11Texture2D> resolved;
		if(FAILED(device->CreateTexture2D(&resolvedDesc, nullptr, &resolved))){
			*error = "failed to create MSAA resolve texture";
			return false;
		}
		context->ResolveSubresource(resolved.Get(), 0, texture.Get(), 0, format);
		source = resolved;
	}

	D3D11_TEXTURE2D_DESC stagingDesc = desc;
	stagingDesc.SampleDesc = { 1, 0 };
	stagingDesc.MipLevels = 1;
	stagingDesc.ArraySize = 1;
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.BindFlags = 0;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	stagingDesc.MiscFlags = 0;
	if(desc.SampleDesc.Count > 1) stagingDesc.Format = format;
	ComPtr<ID3D11Texture2D> staging;
	if(FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &staging))){
		*error = "failed to create staging texture";
		return false;
	}
	context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))){
		*error = "failed to map staging texture";
		return false;
	}
	std::vector<std::uint8_t> rgba(static_cast<size_t>(desc.Width) * desc.Height * 4);
	bool converted = true;
	for(UINT y = 0; y < desc.Height && converted; ++y){
		converted = ConvertRow(format, static_cast<const std::uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
			rgba.data() + static_cast<size_t>(y) * desc.Width * 4, desc.Width);
	}
	context->Unmap(staging.Get(), 0);
	if(!converted){
		*error = "unsupported texture format " + std::to_string(static_cast<int>(desc.Format));
		return false;
	}
	if(!WritePng(path, desc.Width, desc.Height, rgba, error)) return false;

	*summary = std::to_string(desc.Width) + "x" + std::to_string(desc.Height) +
		" dxgiFormat=" + std::to_string(static_cast<int>(desc.Format)) +
		(desc.SampleDesc.Count > 1 ? " msaa=" + std::to_string(desc.SampleDesc.Count) : std::string{});
	return true;
}

// ---------------------------------------------------------------- perf

struct Series {
	std::vector<double> values;
	void Add(double value){ values.push_back(value); }
	double Avg() const {
		if(values.empty()) return 0.0;
		double sum = 0.0;
		for(double v : values) sum += v;
		return sum / static_cast<double>(values.size());
	}
	double Percentile(double p) const {
		if(values.empty()) return 0.0;
		std::vector<double> sorted = values;
		std::sort(sorted.begin(), sorted.end());
		const size_t index = (std::min)(sorted.size() - 1,
			static_cast<size_t>(std::ceil(p * static_cast<double>(sorted.size())) - 1.0));
		return sorted[index];
	}
	double Max() const { return values.empty() ? 0.0 : *std::max_element(values.begin(), values.end()); }
};

std::string JsonEscape(const std::string& text) {
	std::string out;
	for(char c : text){
		switch(c){
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		default:
			if(static_cast<unsigned char>(c) < 0x20){
				char buffer[8];
				std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
				out += buffer;
			} else{
				out += c;
			}
		}
	}
	return out;
}

std::string Number(double value) {
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.4f", std::isfinite(value) ? value : 0.0);
	return buffer;
}

std::string SeriesJson(const Series& series) {
	return "{\"avg\": " + Number(series.Avg()) + ", \"p10\": " + Number(series.Percentile(0.1)) + ", \"p50\": " + Number(series.Percentile(0.5)) + ", \"p95\": " + Number(series.Percentile(0.95)) +
		", \"max\": " + Number(series.Max()) + ", \"samples\": " + std::to_string(series.values.size()) + "}";
}

} // namespace

// =======================================================================

struct LaunchDiagnostics::Impl {
	// capture
	bool captureRequested = false;
	bool captureDone = false;
	std::uint64_t captureFrame = 0;
	std::filesystem::path capturePath;
	std::string captureView = "final";

	// perf
	bool perfRequested = false;
	bool perfDone = false;
	std::filesystem::path perfPath;
	std::uint64_t perfFrames = 300;
	std::uint64_t perfWarmup = 120;
	std::uint64_t firstMeasuredSerial = 0; // GPU結果はFrame serialで窓に入れる
	std::uint64_t lastMeasuredSerial = 0;
	std::uint64_t measuredFrames = 0;
	std::uint64_t measuredFrameStart = 0;
	Series cpuFrameMs, cpuUpdateMs, cpuRenderMs, cpuPresentMs, gpuFrameMs;
	std::array<Series, GpuPassTimingScopeCount> gpuPassMs;
	// Frame GraphのPass別（"View/Pass"）とFeatureのカウンタ（PerfCounters.h）。
	std::map<std::string, Series> gpuNamedMs;
	std::map<std::string, Series> featureCounters;
	// CPU内訳 (ISSUE-030): Draw区間 ("cpu.<section>") とSchedule Task ("task.<domain>.<name>")。
	std::map<std::string, Series> cpuSectionMs;
	std::array<std::uint64_t, 4> lastScheduleCapture{};
	bool scheduleProfilerEnabled = false;
	std::uint64_t gpuFramesResolved = 0;
	std::uint64_t gpuFramesDropped = 0;
	Series iaPrimitives, vsInvocations, psInvocations, cPrimitives;
	static constexpr int kStatQueries = 4;
	std::array<ComPtr<ID3D11Query>, kStatQueries> statQueries;
	std::array<std::uint64_t, kStatQueries> statFrame{};
	int statActive = -1;
	std::uint64_t peakPrivateBytes = 0;
	std::uint64_t peakVramBytes = 0;
	std::string adapterName;
	unsigned width = 0, height = 0;
	std::chrono::steady_clock::time_point measureStart;
	double measureSeconds = 0.0;

	// startup
	bool startupRequested = false;
	bool startupDone = false;
	std::filesystem::path startupPath;

	void WriteStartup(bool reachedInteractive);
	void WritePerf(GraphicsContext* graphics);
	void SamplePipelineStats(ID3D11Device* device, ID3D11DeviceContext* context, std::uint64_t frameIndex);
	void SampleMemory(ID3D11Device* device);
};

LaunchDiagnostics::LaunchDiagnostics(const project::ProjectLaunchOptions& options)
	: m_impl(std::make_unique<Impl>()) {
	Impl& s = *m_impl;
	if(options.captureFrame > 0 && !options.capturePath.empty()){
		s.captureRequested = true;
		s.captureFrame = options.captureFrame;
		s.capturePath = options.capturePath;
		if(!options.captureView.empty()) s.captureView = options.captureView;
		if(s.captureView != "final" && s.captureView != "editor" && s.captureView != "player"){
			Log("capture: unknown --capture-view '" + s.captureView + "', using final");
			s.captureView = "final";
		}
	}
	if(!options.perfReportPath.empty()){
		s.perfRequested = true;
		s.perfPath = options.perfReportPath;
		if(options.perfFrames > 0) s.perfFrames = options.perfFrames;
		s.perfWarmup = options.perfWarmupFrames;
	}
	if(!options.startupReportPath.empty()){
		s.startupRequested = true;
		s.startupPath = options.startupReportPath;
	}
}

LaunchDiagnostics::~LaunchDiagnostics() = default;

bool LaunchDiagnostics::Enabled() const noexcept {
	return m_impl->captureRequested || m_impl->perfRequested || m_impl->startupRequested;
}

bool LaunchDiagnostics::WantsUncappedFrames() const noexcept {
	return m_impl->perfRequested && !m_impl->perfDone;
}

bool LaunchDiagnostics::Completed() const noexcept {
	const Impl& s = *m_impl;
	if(!Enabled()) return false;
	return (!s.captureRequested || s.captureDone) && (!s.perfRequested || s.perfDone) &&
		(!s.startupRequested || s.startupDone);
}

void LaunchDiagnostics::BeforePresent(
	std::uint64_t frameIndex,
	GraphicsContext& graphics,
	SceneManager* scenes,
	const std::vector<GpuFrameTimingResult>& resolvedGpuTimings,
	const DrawTimingBreakdown& previousFrameTiming) {
	if(!Enabled()) return;
	Impl& s = *m_impl;
	ID3D11Device* device = graphics.GetDevice();
	ID3D11DeviceContext* context = graphics.GetDeviceContext();
	if(!device || !context || graphics.IsDeviceLost()) return;

	// ---- capture ----
	if(s.captureRequested && !s.captureDone && frameIndex >= s.captureFrame){
		s.captureDone = true;
		std::string summary;
		std::string error;
		if(CaptureView(graphics, scenes, s.captureView, s.capturePath, &summary, &error)){
			Log("capture: frame=" + std::to_string(frameIndex) + " view=" + s.captureView + " " + summary + " -> " + Narrow(s.capturePath));
		} else{
			Log("capture FAILED: frame=" + std::to_string(frameIndex) + " view=" + s.captureView + ": " + error);
		}
	}

	// ---- perf ----
	if(!s.perfRequested || s.perfDone) return;
	if(!s.scheduleProfilerEnabled){
		if(SystemRegistry* registry = scenes ? scenes->GetSystemRegistry() : nullptr){
			registry->GetScheduleProfiler().SetEnabled(true);
			s.scheduleProfilerEnabled = true;
		}
	}
	if(s.width == 0){
		if(IDXGISwapChain* swapChain = graphics.GetSwapChain()){
			DXGI_SWAP_CHAIN_DESC desc{};
			if(SUCCEEDED(swapChain->GetDesc(&desc))){ s.width = desc.BufferDesc.Width; s.height = desc.BufferDesc.Height; }
		}
	}
	const std::uint64_t windowStart = s.perfWarmup + 1;
	if(frameIndex < windowStart) return;
	if(frameIndex == windowStart){
		s.measureStart = std::chrono::steady_clock::now();
		s.measuredFrameStart = frameIndex;
	}

	if(frameIndex > windowStart){
		// 前Frame (完了済み) のCPU内訳。hidden時の60fps制限sleepとframe latency待ちは含めない。
		const DrawTimingBreakdown& t = previousFrameTiming;
		const double renderSeconds = t.frameSetup + t.imguiBegin + t.renderSchedule + t.debugDraw + t.editorUIBuild + t.imguiRender;
		s.cpuUpdateMs.Add(t.update * 1000.0);
		s.cpuRenderMs.Add(renderSeconds * 1000.0);
		s.cpuPresentMs.Add(t.present * 1000.0);
		s.cpuFrameMs.Add((t.update + t.total - t.framePacingWait) * 1000.0);
	}

	for(const GpuFrameTimingResult& result : resolvedGpuTimings){
		if(result.frameSerial == 0) continue;
		if(s.firstMeasuredSerial == 0) s.firstMeasuredSerial = result.frameSerial;
		if(result.status != GpuFrameTimingStatus::Resolved){ ++s.gpuFramesDropped; continue; }
		++s.gpuFramesResolved;
		s.gpuFrameMs.Add(result.seconds * 1000.0);
		for(size_t i = 0; i < GpuPassTimingScopeCount; ++i){
			if(result.IsPassResolved(static_cast<GpuPassTimingScope>(i))) s.gpuPassMs[i].Add(result.passSeconds[i] * 1000.0);
		}
		for(const GpuNamedPassTiming& named : result.namedPasses){
			if(named.valid) s.gpuNamedMs[named.name].Add(named.seconds * 1000.0);
		}
	}
	for(const auto& [name, value] : diagnostics::ReadPerfCounters()){
		s.featureCounters[name].Add(value);
	}
	if(frameIndex > windowStart){
		const DrawTimingBreakdown& t = previousFrameTiming;
		s.cpuSectionMs["cpu.update"].Add(t.update * 1000.0);
		s.cpuSectionMs["cpu.frameSetup"].Add(t.frameSetup * 1000.0);
		s.cpuSectionMs["cpu.imguiBegin"].Add(t.imguiBegin * 1000.0);
		s.cpuSectionMs["cpu.renderSchedule"].Add(t.renderSchedule * 1000.0);
		s.cpuSectionMs["cpu.debugDraw"].Add(t.debugDraw * 1000.0);
		s.cpuSectionMs["cpu.editorUIBuild"].Add(t.editorUIBuild * 1000.0);
		s.cpuSectionMs["cpu.imguiRender"].Add(t.imguiRender * 1000.0);
	}
	if(SystemRegistry* registry = scenes ? scenes->GetSystemRegistry() : nullptr){
		static const char* const kDomainNames[] = {"fixed", "frame", "editor", "render"};
		for(std::size_t domain = 0; domain < s.lastScheduleCapture.size(); ++domain){
			const auto snapshot = registry->GetScheduleProfiler().GetLatestSnapshot(static_cast<SystemTaskDomain>(domain));
			if(!snapshot || snapshot->samples.empty() || snapshot->captureIndex == s.lastScheduleCapture[domain]) continue;
			s.lastScheduleCapture[domain] = snapshot->captureIndex;
			std::map<std::string, double> perTask;
			for(const SystemTaskProfileSample& sample : snapshot->samples){
				perTask[sample.taskName] += sample.durationMilliseconds;
			}
			for(const auto& [name, ms] : perTask){
				s.cpuSectionMs[std::string("task.") + kDomainNames[domain] + "." + name].Add(ms);
			}
			s.cpuSectionMs[std::string("schedule.") + kDomainNames[domain]].Add(snapshot->totalMilliseconds);
		}
	}

	s.SamplePipelineStats(device, context, frameIndex);
	s.SampleMemory(device);

	++s.measuredFrames;
	if(s.measuredFrames >= s.perfFrames){
		s.measureSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.measureStart).count();
		s.WritePerf(&graphics);
	}
}

bool LaunchDiagnostics::CaptureView(GraphicsContext& graphics, SceneManager* scenes, const std::string& view,
	const std::filesystem::path& path, std::string* summary, std::string* error) {
	ID3D11Device* device = graphics.GetDevice();
	ID3D11DeviceContext* context = graphics.GetDeviceContext();
	if(!device || !context || graphics.IsDeviceLost()){
		if(error) *error = "graphics device unavailable";
		return false;
	}
	ComPtr<ID3D11Resource> resource;
	if(view == "final"){
		if(IDXGISwapChain* swapChain = graphics.GetSwapChain()){
			ComPtr<ID3D11Texture2D> backBuffer;
			if(SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) resource = backBuffer;
		}
		if(!resource){
			if(error) *error = "swap chain back buffer unavailable";
			return false;
		}
	} else if(view == "player" || view == "editor"){
		SystemRegistry* registry = scenes ? scenes->GetSystemRegistry() : nullptr;
		RenderSystem* render = registry ? registry->GetSystem<RenderSystem>() : nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		if(render && view == "player" && render->m_PlayerPass) srv = render->m_PlayerPass->result;
		if(render && view == "editor" && render->m_EditorPass) srv = render->m_EditorPass->result;
		if(srv) srv->GetResource(&resource);
		if(!resource){
			if(error) *error = view + " view has no output this frame (no RenderSystem, or no camera for the player view)";
			return false;
		}
	} else{
		if(error) *error = "unknown view '" + view + "' (expected final, player or editor)";
		return false;
	}
	std::string localSummary;
	const bool ok = CaptureResource(device, context, resource.Get(), path, summary ? summary : &localSummary, error);
	return ok;
}

bool LaunchDiagnostics::CheckStartScene(const std::string& scenePath) {
	const std::filesystem::path resolved = project::ResolveProjectPath(scenePath);
	std::error_code ec;
	if(std::filesystem::is_regular_file(resolved, ec)){
		Log("scene: --scene " + scenePath + " -> " + Narrow(resolved));
		return true;
	}
	Log("scene FAILED: --scene '" + scenePath + "' not found (resolved to " + Narrow(resolved) +
		"); falling back to the default start scene");
	return false;
}

void LaunchDiagnostics::OnStartupInteractive() {
	Impl& s = *m_impl;
	if(s.startupRequested && !s.startupDone) s.WriteStartup(true);
}

void LaunchDiagnostics::Impl::WriteStartup(bool reachedInteractive) {
	startupDone = true;
	std::string error;
	if(!startup::WriteReport(startupPath, &error)){
		Log("startup FAILED: " + error + " " + Narrow(startupPath));
		return;
	}
	if(reachedInteractive){
		Log("startup: interactive " + Number(startup::MilestoneMs("interactive")) + " ms -> " + Narrow(startupPath));
	} else{
		// Invoke-EngineCheck.ps1 は FAILED 行で exit 127 にする。
		Log("startup FAILED: the engine exited before the first interactive frame; wrote a partial report -> " + Narrow(startupPath));
	}
}

void LaunchDiagnostics::Finish(GraphicsContext* graphics) {
	Impl& s = *m_impl;
	if(s.startupRequested && !s.startupDone) s.WriteStartup(false);
	if(s.captureRequested && !s.captureDone){
		s.captureDone = true;
		Log("capture FAILED: the engine exited before frame " + std::to_string(s.captureFrame));
	}
	if(s.perfRequested && !s.perfDone){
		if(s.measuredFrames > 0){
			s.measureSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.measureStart).count();
			Log("perf: the engine exited after " + std::to_string(s.measuredFrames) + " of " + std::to_string(s.perfFrames) + " frames; writing a partial report");
		} else{
			Log("perf: the engine exited during warm-up; writing an empty report");
		}
		s.WritePerf(graphics);
	}
}

void LaunchDiagnostics::Impl::SamplePipelineStats(ID3D11Device* device, ID3D11DeviceContext* context, std::uint64_t frameIndex) {
	// Present直前から次のPresent直前まで = ほぼ1 Frame分のGPUパイプライン統計。
	// 結果はリングで数Frame遅れて回収し、GetDataで待たない。
	for(int i = 0; i < kStatQueries; ++i){
		if(i == statActive || !statQueries[i] || statFrame[i] == 0) continue;
		D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
		if(context->GetData(statQueries[i].Get(), &stats, sizeof(stats), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK){
			iaPrimitives.Add(static_cast<double>(stats.IAPrimitives));
			vsInvocations.Add(static_cast<double>(stats.VSInvocations));
			psInvocations.Add(static_cast<double>(stats.PSInvocations));
			cPrimitives.Add(static_cast<double>(stats.CPrimitives));
			statFrame[i] = 0;
		}
	}
	if(statActive >= 0){
		context->End(statQueries[statActive].Get());
		statFrame[statActive] = frameIndex;
		statActive = -1;
	}
	if(measuredFrames + 1 >= perfFrames) return; // 最後のFrameでは新しく始めない
	for(int i = 0; i < kStatQueries; ++i){
		if(statFrame[i] != 0) continue;
		if(!statQueries[i]){
			D3D11_QUERY_DESC desc{ D3D11_QUERY_PIPELINE_STATISTICS, 0 };
			if(FAILED(device->CreateQuery(&desc, &statQueries[i]))) return;
		}
		context->Begin(statQueries[i].Get());
		statActive = i;
		return;
	}
}

void LaunchDiagnostics::Impl::SampleMemory(ID3D11Device* device) {
	PROCESS_MEMORY_COUNTERS_EX counters{};
	counters.cb = sizeof(counters);
	if(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))){
		peakPrivateBytes = (std::max<std::uint64_t>)(peakPrivateBytes, counters.PrivateUsage);
	}
	ComPtr<IDXGIDevice> dxgiDevice;
	ComPtr<IDXGIAdapter> adapter;
	ComPtr<IDXGIAdapter3> adapter3;
	if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter))){
		if(adapterName.empty()){
			DXGI_ADAPTER_DESC desc{};
			if(SUCCEEDED(adapter->GetDesc(&desc))){
				char name[256]{};
				WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
				adapterName = name;
			}
		}
		if(SUCCEEDED(adapter.As(&adapter3))){
			DXGI_QUERY_VIDEO_MEMORY_INFO info{};
			if(SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))){
				peakVramBytes = (std::max<std::uint64_t>)(peakVramBytes, info.CurrentUsage);
			}
		}
	}
}

void LaunchDiagnostics::Impl::WritePerf(GraphicsContext*) {
	perfDone = true;
	PROCESS_MEMORY_COUNTERS_EX counters{};
	counters.cb = sizeof(counters);
	GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters));
	const double mb = 1024.0 * 1024.0;

	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	std::ostringstream o;
	o << "{\n";
	o << "  \"formatVersion\": 1,\n";
	o << "  \"complete\": " << (measuredFrames >= perfFrames ? "true" : "false") << ",\n";
	o << "  \"warmupFrames\": " << perfWarmup << ",\n";
	o << "  \"requestedFrames\": " << perfFrames << ",\n";
	o << "  \"measuredFrames\": " << measuredFrames << ",\n";
	o << "  \"measureSeconds\": " << Number(measureSeconds) << ",\n";
	o << "  \"hidden\": " << (launch.windowMode == project::WindowLaunchMode::Hidden ? "true" : "false") << ",\n";
	o << "  \"frameCap\": \"none (perf window runs uncapped)\",\n";
	o << "  \"backBuffer\": {\"width\": " << width << ", \"height\": " << height << "},\n";
	o << "  \"adapter\": \"" << JsonEscape(adapterName) << "\",\n";
	o << "  \"project\": \"" << JsonEscape(Narrow(project::ProjectRoot())) << "\",\n";
	o << "  \"scene\": \"" << JsonEscape(launch.startScene) << "\",\n";
	o << "  \"cpuMs\": {\n";
	o << "    \"frame\": " << SeriesJson(cpuFrameMs) << ",\n";
	o << "    \"update\": " << SeriesJson(cpuUpdateMs) << ",\n";
	o << "    \"render\": " << SeriesJson(cpuRenderMs) << ",\n";
	o << "    \"present\": " << SeriesJson(cpuPresentMs) << "\n";
	o << "  },\n";
	o << "  \"gpuMs\": {\n";
	o << "    \"frame\": " << SeriesJson(gpuFrameMs);
	for(size_t i = 0; i < GpuPassTimingScopeCount; ++i){
		if(gpuPassMs[i].values.empty()) continue;
		o << ",\n    \"" << JsonEscape(GpuPassTimingScopeName(static_cast<GpuPassTimingScope>(i))) << "\": " << SeriesJson(gpuPassMs[i]);
	}
	o << "\n  },\n";
	// Frame Graph Pass別（"View/Pass"）。
	o << "  \"gpuNamedMs\": {";
	{
		bool first = true;
		for(const auto& [name, series] : gpuNamedMs){
			o << (first ? "\n" : ",\n") << "    \"" << JsonEscape(name) << "\": " << SeriesJson(series);
			first = false;
		}
		o << (first ? "},\n" : "\n  },\n");
	}
	// Feature側のFrame単位カウンタ（Diagnostics/PerfCounters.h）。
	o << "  \"counters\": {";
	{
		bool first = true;
		for(const auto& [name, series] : featureCounters){
			o << (first ? "\n" : ",\n") << "    \"" << JsonEscape(name) << "\": " << SeriesJson(series);
			first = false;
		}
		o << (first ? "},\n" : "\n  },\n");
	}
	o << "  \"cpuSectionsMs\": {";
	{
		bool first = true;
		for(const auto& [name, series] : cpuSectionMs){
			o << (first ? "\n" : ",\n") << "    \"" << JsonEscape(name) << "\": " << SeriesJson(series);
			first = false;
		}
		o << (first ? "},\n" : "\n  },\n");
	}
	o << "  \"gpuFramesResolved\": " << gpuFramesResolved << ",\n";
	o << "  \"gpuFramesDropped\": " << gpuFramesDropped << ",\n";
	o << "  \"drawCalls\": null,\n";
	o << "  \"pipelineStatsPerFrame\": {\n";
	o << "    \"iaPrimitives\": " << SeriesJson(iaPrimitives) << ",\n";
	o << "    \"vsInvocations\": " << SeriesJson(vsInvocations) << ",\n";
	o << "    \"psInvocations\": " << SeriesJson(psInvocations) << ",\n";
	o << "    \"clippedPrimitives\": " << SeriesJson(cPrimitives) << "\n";
	o << "  },\n";
	// 起動の内訳 (ISSUE-095)。perf窓の前に interactive へ達しているので、通常は Freeze 済みの完全な値。
	o << "  \"startup\": " << startup::ToJson(2) << ",\n";
	o << "  \"memoryMB\": {\"peakWorkingSet\": " << Number(counters.PeakWorkingSetSize / mb)
		<< ", \"peakPrivateSampled\": " << Number(peakPrivateBytes / mb)
		<< ", \"peakVramLocal\": " << Number(peakVramBytes / mb) << "}\n";
	o << "}\n";

	std::error_code ec;
	if(perfPath.has_parent_path()) std::filesystem::create_directories(perfPath.parent_path(), ec);
	std::ofstream stream(perfPath, std::ios::binary | std::ios::trunc);
	stream << o.str();
	if(stream){
		Log("perf: " + std::to_string(measuredFrames) + " frames, gpu frame avg " + Number(gpuFrameMs.Avg()) +
			" ms, cpu frame avg " + Number(cpuFrameMs.Avg()) + " ms -> " + Narrow(perfPath));
	} else{
		Log("perf FAILED: cannot write " + Narrow(perfPath));
	}
}

} // namespace diagnostics
