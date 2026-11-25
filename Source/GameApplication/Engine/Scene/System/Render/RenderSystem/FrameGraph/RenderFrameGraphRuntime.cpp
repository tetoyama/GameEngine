// =======================================================================
// RenderFrameGraphRuntime.cpp
// =======================================================================
#include "RenderFrameGraphRuntime.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include <Windows.h>
#include <shellapi.h>

#include "Backends/DirectX11/DirectXTex.h"
#include "Backends/ImGui/ImGui.h"

#include "sceneManager.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"
#include "Service/Graphics/GpuPassTimingProfiler.h"

namespace {

std::string Narrow(const std::wstring& text){
	if(text.empty()) return {};
	const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string result(static_cast<size_t>(size), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
	return result;
}

std::vector<std::string> CommandLineArguments(){
	std::vector<std::string> arguments;
	int count = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
	if(!argv) return arguments;
	for(int index = 0; index < count; ++index) arguments.push_back(Narrow(argv[index]));
	LocalFree(argv);
	return arguments;
}

std::string JsonEscape(const std::string& text){
	std::string out;
	for(char c : text){
		if(c == '"' || c == '\\'){ out.push_back('\\'); out.push_back(c); }
		else if(static_cast<unsigned char>(c) < 0x20){ out += ' '; }
		else out.push_back(c);
	}
	return out;
}

std::string FormatBytes(uint64_t bytes){
	char buffer[64];
	if(bytes >= (1ull << 30)) std::snprintf(buffer, sizeof(buffer), "%.2f GiB", bytes / double(1ull << 30));
	else if(bytes >= (1ull << 20)) std::snprintf(buffer, sizeof(buffer), "%.1f MiB", bytes / double(1ull << 20));
	else std::snprintf(buffer, sizeof(buffer), "%.1f KiB", bytes / 1024.0);
	return buffer;
}

const char* OriginName(FrameResourceOrigin origin){
	switch(origin){
		case FrameResourceOrigin::Transient: return "transient";
		case FrameResourceOrigin::Imported: return "imported";
		case FrameResourceOrigin::Persistent: return "persistent";
	}
	return "?";
}

std::filesystem::path Utf8Path(const std::string& text){
	return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

constexpr uint64_t kStatisticsWarmupFrames = 30;
constexpr uint64_t kPersistentRetainFrames = 300;

} // namespace

void RenderFrameGraphRuntime::Initialize(RenderSystem* renderSystem, SceneManagerContext* context){
	m_renderSystem = renderSystem;
	m_context = context;
	m_frameIndex = 0;

	const std::vector<std::string> arguments = CommandLineArguments();
	for(size_t index = 0; index < arguments.size(); ++index){
		const std::string& argument = arguments[index];
		const bool hasValue = index + 1 < arguments.size();
		if(argument == "--legacy-frame") m_useFrameGraph = false;
		else if(argument == "--player-view-realtime"){
			m_playerViewRealtime = true;
			unsigned width = 0, height = 0;
			if(hasValue && std::sscanf(arguments[index + 1].c_str(), "%ux%u", &width, &height) == 2 &&
				width > 0 && height > 0){
				m_playerViewWidth = width;
				m_playerViewHeight = height;
				++index;
			}
		}
		else if(argument == "--render-graph-report" && hasValue) m_reportPath = arguments[++index];
		else if(argument == "--render-graph-capture" && hasValue) m_captureDirectory = arguments[++index];
		else if(argument == "--render-graph-capture-frame" && hasValue){
			m_captureFrame = std::strtoull(arguments[++index].c_str(), nullptr, 10);
		}
	}

	m_features.clear();
	RenderFeatureInitContext initContext;
	initContext.renderSystem = renderSystem;
	initContext.context = context;
	initContext.device = Device();
	for(const RenderFeatureRegistry::Entry& entry : RenderFeatureRegistry::Entries()){
		if(!entry.factory) continue;
		std::unique_ptr<IRenderFeature> feature = entry.factory();
		if(!feature) continue;
		feature->Initialize(initContext);
		m_features.push_back(std::move(feature));
	}
}

void RenderFrameGraphRuntime::Finalize(){
	if(m_context && m_context->renderer){
		WriteReport(&m_context->renderer->GetGpuPassTimingProfiler());
	}
	for(auto& feature : m_features){
		if(feature) feature->Finalize();
	}
	m_features.clear();
	m_persistent.clear();
	m_persistentLastUsed.clear();
	m_pool.Clear();
	m_debug.clear();
	m_debugTextures.clear();
}

ID3D11Device* RenderFrameGraphRuntime::Device() const noexcept {
	return m_context && m_context->graphics ? m_context->graphics->GetDevice() : nullptr;
}

RHI::D3D11FramePhysicalResource* RenderFrameGraphRuntime::AcquirePersistent(
	const std::string& viewName,
	const std::string& name,
	const RHI::FrameResourceDesc& desc,
	bool* createdThisFrame
){
	const std::string key = viewName + "/" + name;
	if(createdThisFrame) *createdThisFrame = false;
	auto& slot = m_persistent[key];
	if(!slot || !(slot->desc == desc)){
		const std::string debugName = "FrameGraph.Persistent." + key;
		slot = RHI::CreateD3D11FrameResource(Device(), desc, debugName.c_str());
		if(createdThisFrame) *createdThisFrame = static_cast<bool>(slot);
	}
	m_persistentLastUsed[key] = m_frameIndex;
	return slot.get();
}

void RenderFrameGraphRuntime::PublishDebug(RenderFrameGraphDebugSnapshot snapshot){
	snapshot.frame = m_frameIndex;
	m_debug[snapshot.viewName] = std::move(snapshot);
}

void RenderFrameGraphRuntime::EndFrame(GpuPassTimingProfiler* profiler){
	m_pool.EndFrame();
	if(m_pool.GetStats().releasedThisFrame != 0){
		// 解放された物理資源を指すDebug表示用SRVを残さない。
		m_debugTextures.clear();
	}
	for(auto it = m_persistentLastUsed.begin(); it != m_persistentLastUsed.end();){
		if(m_frameIndex - it->second > kPersistentRetainFrames){
			m_persistent.erase(it->first);
			it = m_persistentLastUsed.erase(it);
		}
		else ++it;
	}
	++m_frameIndex;

	if(profiler && m_frameIndex == kStatisticsWarmupFrames){
		// 起動直後（Shader / Pool生成）を除外して集計する。
		profiler->ResetStatistics();
	}
	if(profiler && !m_reportPath.empty() && m_frameIndex > kStatisticsWarmupFrames &&
		m_frameIndex % 60 == 0){
		// 強制終了でも直近の集計が残るよう定期的に書き出す。
		WriteReport(profiler);
	}
}

void RenderFrameGraphRuntime::WriteReport(const GpuPassTimingProfiler* profiler) const {
	if(m_reportPath.empty() || !profiler) return;
	const auto& statistics = profiler->GetStatistics();
	std::ostringstream out;
	out << std::fixed << std::setprecision(4);
	out << "{\n  \"mode\": \"" << (m_useFrameGraph ? "frame-graph" : "legacy") << "\",\n";
	out << "  \"frames\": " << m_frameIndex << ",\n";
	out << "  \"resolvedFrames\": " << statistics.frame.count << ",\n";
	out << "  \"droppedOrInvalid\": " << statistics.droppedOrInvalid << ",\n";
	out << "  \"gpuFrameMs\": {\"avg\": " << statistics.frame.Average() * 1000.0
		<< ", \"min\": " << statistics.frame.min * 1000.0
		<< ", \"max\": " << statistics.frame.max * 1000.0 << "},\n";
	out << "  \"scopes\": {";
	bool first = true;
	for(std::size_t index = 0; index < GpuPassTimingScopeCount; ++index){
		const auto& scope = statistics.scopes[index];
		if(scope.count == 0) continue;
		out << (first ? "\n" : ",\n") << "    \""
			<< GpuPassTimingScopeName(static_cast<GpuPassTimingScope>(index))
			<< "\": {\"avgMs\": " << scope.Average() * 1000.0 << ", \"count\": " << scope.count << "}";
		first = false;
	}
	out << "\n  },\n  \"passes\": {";
	first = true;
	for(const auto& [name, timing] : statistics.named){
		out << (first ? "\n" : ",\n") << "    \"" << JsonEscape(name)
			<< "\": {\"avgMs\": " << timing.Average() * 1000.0
			<< ", \"minMs\": " << timing.min * 1000.0
			<< ", \"maxMs\": " << timing.max * 1000.0
			<< ", \"count\": " << timing.count << "}";
		first = false;
	}
	out << "\n  },\n  \"graphs\": {";
	first = true;
	for(const auto& [viewName, snapshot] : m_debug){
		out << (first ? "\n" : ",\n") << "    \"" << JsonEscape(viewName) << "\": {\"passes\": [";
		bool firstPass = true;
		for(const auto& pass : snapshot.passes){
			out << (firstPass ? "" : ", ") << "\"" << JsonEscape(pass.name) << (pass.culled ? " (culled)" : "") << "\"";
			firstPass = false;
		}
		out << "], \"transientBytesRequested\": " << snapshot.transientBytesRequested
			<< ", \"transientBytesPhysical\": " << snapshot.transientBytesPhysical
			<< ", \"error\": \"" << JsonEscape(snapshot.error) << "\"}";
		first = false;
	}
	const auto& poolStats = m_pool.GetStats();
	out << "\n  },\n  \"pool\": {\"physical\": " << poolStats.physicalCount
		<< ", \"aliasedLastGraph\": " << poolStats.aliasedCount << "},\n";
	out << "  \"capturedViews\": [";
	for(size_t index = 0; index < m_capturedViews.size(); ++index){
		out << (index ? ", " : "") << "\"" << JsonEscape(m_capturedViews[index]) << "\"";
	}
	out << "]\n}\n";

	std::error_code error;
	const std::filesystem::path path = Utf8Path(m_reportPath);
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	file << out.str();
}

void RenderFrameGraphRuntime::CaptureViewResult(const std::string& viewName, ID3D11ShaderResourceView* result){
	if(m_captureDirectory.empty() || !result || m_frameIndex != m_captureFrame) return;
	if(std::find(m_capturedViews.begin(), m_capturedViews.end(), viewName) != m_capturedViews.end()) return;
	if(!m_context || !m_context->graphics) return;

	Microsoft::WRL::ComPtr<ID3D11Resource> resource;
	result->GetResource(resource.GetAddressOf());
	if(!resource) return;

	DirectX::ScratchImage captured;
	if(FAILED(DirectX::CaptureTexture(Device(), m_context->graphics->GetDeviceContext(), resource.Get(), captured))) return;
	const DirectX::Image* image = captured.GetImage(0, 0, 0);
	if(!image) return;

	DirectX::ScratchImage converted;
	const DirectX::Image* output = image;
	if(image->format != DXGI_FORMAT_R8G8B8A8_UNORM){
		if(FAILED(DirectX::Convert(*image, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT,
			DirectX::TEX_THRESHOLD_DEFAULT, converted))) return;
		output = converted.GetImage(0, 0, 0);
		if(!output) return;
	}

	std::error_code error;
	const std::filesystem::path directory = Utf8Path(m_captureDirectory);
	std::filesystem::create_directories(directory, error);
	const std::filesystem::path pngPath = directory / (viewName + ".png");
	DirectX::SaveToWICFile(*output, DirectX::WIC_FLAGS_NONE,
		DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), pngPath.wstring().c_str());

	// 比較用の生RGBA8（ヘッダ: width height 各uint32）。
	std::ofstream raw(directory / (viewName + ".rgba"), std::ios::binary | std::ios::trunc);
	const uint32_t header[2] = {static_cast<uint32_t>(output->width), static_cast<uint32_t>(output->height)};
	raw.write(reinterpret_cast<const char*>(header), sizeof(header));
	for(size_t row = 0; row < output->height; ++row){
		raw.write(reinterpret_cast<const char*>(output->pixels + row * output->rowPitch),
			static_cast<std::streamsize>(output->width * 4));
	}
	m_capturedViews.push_back(viewName);
}

void RenderFrameGraphRuntime::DrawDebugUI(const GpuPassTimingProfiler* profiler){
	bool useFrameGraph = m_useFrameGraph;
	if(ImGui::Checkbox("Use Frame Graph (off = legacy fixed frame)", &useFrameGraph)){
		m_useFrameGraph = useFrameGraph;
	}

	const auto& poolStats = m_pool.GetStats();
	ImGui::Text("Transient pool: %zu physical, %zu aliased in last graph, frame %llu",
		poolStats.physicalCount, poolStats.aliasedCount,
		static_cast<unsigned long long>(m_frameIndex));
	ImGui::Text("Persistent resources: %zu", m_persistent.size());
	if(profiler){
		ImGui::Text("Last resolved GPU frame: %.3f ms", profiler->LastResolvedFrameSeconds() * 1000.0);
	}

	if(ImGui::TreeNode("Render Features")){
		if(m_features.empty()) ImGui::TextDisabled("No registered features.");
		for(const auto& feature : m_features){
			const std::string name = feature->Name();
			auto it = std::find(m_disabledFeatures.begin(), m_disabledFeatures.end(), name);
			bool enabled = it == m_disabledFeatures.end();
			if(ImGui::Checkbox(name.c_str(), &enabled)){
				if(enabled && it != m_disabledFeatures.end()) m_disabledFeatures.erase(it);
				else if(!enabled) m_disabledFeatures.push_back(name);
			}
			ImGui::SameLine();
			std::string stages;
			for(uint32_t stage = 0; stage < static_cast<uint32_t>(RenderStage::Count); ++stage){
				if(feature->Stages() & (1u << stage)){
					if(!stages.empty()) stages += ", ";
					stages += RenderStageName(static_cast<RenderStage>(stage));
				}
			}
			ImGui::TextDisabled("[%s]", stages.c_str());
		}
		ImGui::TreePop();
	}

	const std::vector<GpuNamedPassTiming>* timings = profiler ? &profiler->LastResolvedNamedPasses() : nullptr;
	auto findMs = [timings](const std::string& name) -> double {
		if(!timings) return -1.0;
		for(const auto& timing : *timings){
			if(timing.name == name) return timing.valid ? timing.seconds * 1000.0 : -1.0;
		}
		return -1.0;
	};

	for(const auto& [viewName, snapshot] : m_debug){
		const std::string header = viewName + " graph (frame " + std::to_string(snapshot.frame) + ")";
		if(!ImGui::TreeNode(header.c_str())) continue;
		if(!snapshot.error.empty()) ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "Error: %s", snapshot.error.c_str());
		ImGui::Text("Transient: requested %s, physical %s",
			FormatBytes(snapshot.transientBytesRequested).c_str(),
			FormatBytes(snapshot.transientBytesPhysical).c_str());

		if(ImGui::BeginTable("passes", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)){
			ImGui::TableSetupColumn("#");
			ImGui::TableSetupColumn("Pass");
			ImGui::TableSetupColumn("GPU ms");
			ImGui::TableSetupColumn("Access");
			ImGui::TableSetupColumn("Hazards (unbound)");
			ImGui::TableHeadersRow();
			for(const auto& pass : snapshot.passes){
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if(pass.culled) ImGui::TextDisabled("culled");
				else ImGui::Text("%u", pass.executionIndex);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(pass.name.c_str());
				if(!pass.dependencies.empty() && ImGui::IsItemHovered()){
					ImGui::SetTooltip("depends on: %s", pass.dependencies.c_str());
				}
				ImGui::TableNextColumn();
				const double ms = findMs(viewName + "/" + pass.name);
				if(ms >= 0.0) ImGui::Text("%.3f", ms);
				else ImGui::TextDisabled("-");
				ImGui::TableNextColumn();
				ImGui::TextWrapped("%s", pass.accesses.c_str());
				ImGui::TableNextColumn();
				ImGui::TextWrapped("%s (%u)", pass.hazards.c_str(), pass.hazardUnbinds);
			}
			ImGui::EndTable();
		}

		if(ImGui::BeginTable("resources", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)){
			ImGui::TableSetupColumn("Resource");
			ImGui::TableSetupColumn("Origin");
			ImGui::TableSetupColumn("Desc");
			ImGui::TableSetupColumn("Size");
			ImGui::TableSetupColumn("Lifetime");
			ImGui::TableSetupColumn("Physical");
			ImGui::TableHeadersRow();
			for(const auto& resource : snapshot.resources){
				ImGui::TableNextRow();
				ImGui::TableNextColumn(); ImGui::TextUnformatted(resource.name.c_str());
				ImGui::TableNextColumn(); ImGui::TextUnformatted(OriginName(resource.origin));
				ImGui::TableNextColumn(); ImGui::TextUnformatted(resource.desc.c_str());
				ImGui::TableNextColumn();
				if(resource.bytes) ImGui::TextUnformatted(FormatBytes(resource.bytes).c_str());
				ImGui::TableNextColumn();
				if(resource.firstExecution == FrameResourceHandle::Invalid) ImGui::TextDisabled("unused");
				else ImGui::Text("%u..%u", resource.firstExecution, resource.lastExecution);
				ImGui::TableNextColumn();
				if(resource.physicalSlot == FrameResourceHandle::Invalid) ImGui::TextDisabled("-");
				else ImGui::Text("pool#%u%s", resource.physicalSlot, resource.aliased ? " (aliased)" : "");
			}
			ImGui::EndTable();
		}
		ImGui::TreePop();
	}
}
