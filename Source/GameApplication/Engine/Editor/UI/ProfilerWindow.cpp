// =======================================================================
//
// ProfilerWindow.cpp
//
// =======================================================================
#include "ProfilerWindow.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Diagnostics/Profiler/EngineProfiler.h"
#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Project/ProjectPaths.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/systemRegistry.h"

using namespace profiler;

namespace {

const ImVec4 kWarningColor(1.0f, 0.75f, 0.3f, 1.0f);
const ImVec4 kErrorColor(1.0f, 0.4f, 0.4f, 1.0f);
const ImVec4 kOkColor(0.5f, 0.9f, 0.5f, 1.0f);

constexpr double kBytesPerMB = 1024.0 * 1024.0;

std::string PathToUtf8(const std::filesystem::path& path) {
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::filesystem::path Utf8ToPath(const char* text) {
	const std::string value = text ? text : "";
	return std::filesystem::path(std::u8string(value.begin(), value.end()));
}

// 名前から安定した色を作る (同じ Marker は Frame を跨いで同じ色)。
ImU32 ColorForName(std::uint32_t nameIndex) {
	std::uint32_t hash = nameIndex * 2654435761u;
	const float hue = static_cast<float>(hash % 360u) / 360.0f;
	float r = 0.0f, g = 0.0f, b = 0.0f;
	ImGui::ColorConvertHSVtoRGB(hue, 0.55f, 0.85f, r, g, b);
	return ImGui::GetColorU32(ImVec4(r, g, b, 1.0f));
}

FrameProfiler& Profiler() {
	return EngineProfiler();
}

} // namespace

void ProfilerWindow::Initialize(EditorService* editor) {
	m_editor = editor;
	m_capacity = static_cast<int>(Profiler().Capacity());
	const std::string defaultPath = PathToUtf8(project::ResolveProjectPath("Asset/Temp/Profiler/recording.json"));
	std::snprintf(m_path, sizeof(m_path), "%s", defaultPath.c_str());
}

const ProfilerRecording& ProfilerWindow::ActiveRecording() const {
	return m_showFile && Profiler().HasLoaded() ? Profiler().Loaded() : Profiler().Live();
}

void ProfilerWindow::Draw(const EditorDrawContext) {
	MenuBar* menu = m_editor ? m_editor->GetUI<MenuBar>() : nullptr;
	if(!menu || !menu->showProfiler) return;

	ImGui::SetNextWindowSize(ImVec2(960.0f, 640.0f), ImGuiCond_FirstUseEver);
	if(!ImGui::Begin("Profiler", &menu->showProfiler)){
		ImGui::End();
		return;
	}

	DrawToolbar();

	const ProfilerRecording& recording = ActiveRecording();
	if(!recording.Empty()){
		// 記録中で Follow なら最新、選択中の Frame が Ring から押し出された / 未選択なら最新へ。
		const bool liveRecording = !m_showFile && Profiler().IsRecording();
		if((m_followLatest && liveRecording) || !recording.FindFrame(m_selectedSerial)){
			m_selectedSerial = recording.Frames().back().serial;
		}
	}
	const ProfilerFrame* frame = recording.FindFrame(m_selectedSerial);

	DrawSummary(recording, frame);
	DrawFrameStrip(recording);

	if(ImGui::BeginTabBar("ProfilerTabs")){
		if(ImGui::BeginTabItem("Timeline")){
			if(frame) DrawTimeline(recording, *frame);
			else ImGui::TextDisabled("No frame recorded. Press Record.");
			ImGui::EndTabItem();
		}
		if(ImGui::BeginTabItem("Call Tree")){
			if(frame) DrawCallTree(recording, *frame);
			else ImGui::TextDisabled("No frame recorded.");
			ImGui::EndTabItem();
		}
		if(ImGui::BeginTabItem("GPU")){
			if(frame) DrawGpu(recording, *frame);
			else ImGui::TextDisabled("No frame recorded.");
			ImGui::EndTabItem();
		}
		if(ImGui::BeginTabItem("Memory")){
			if(frame) DrawMemory(recording, *frame);
			else ImGui::TextDisabled("No frame recorded.");
			ImGui::EndTabItem();
		}
		if(ImGui::BeginTabItem("Schedule")){
			DrawSchedule();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}

	ImGui::End();
}

void ProfilerWindow::DrawToolbar() {
	FrameProfiler& profiler = Profiler();
	if(profiler.IsRecording()){
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.2f, 0.2f, 1.0f));
		if(ImGui::Button("Stop")){
			profiler.StopRecording();
			m_followLatest = false;
		}
		ImGui::PopStyleColor();
		ImGui::SetItemTooltip("Stop recording (pause). Frames stay in the buffer.");
	} else{
		if(ImGui::Button("Record")){
			profiler.StartRecording(true);
			m_followLatest = true;
			m_showFile = false;
		}
		ImGui::SetItemTooltip("Start a new recording (clears the buffer)");
		ImGui::SameLine();
		ImGui::BeginDisabled(profiler.Live().Empty());
		if(ImGui::Button("Resume")){
			profiler.StartRecording(false);
			m_followLatest = true;
			m_showFile = false;
		}
		ImGui::EndDisabled();
		ImGui::SetItemTooltip("Continue recording into the current buffer");
	}
	ImGui::SameLine();
	if(ImGui::Button("Clear")){
		profiler.Clear();
		m_selectedSerial = 0;
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(110.0f);
	ImGui::InputInt("Frames", &m_capacity, 60, 600);
	if(ImGui::IsItemDeactivatedAfterEdit()){
		m_capacity = std::clamp(m_capacity, 16, 100000);
		profiler.SetCapacity(static_cast<std::size_t>(m_capacity));
	}
	ImGui::SetItemTooltip("Ring buffer length (frames). Older frames are dropped.");

	ImGui::SameLine();
	ImGui::TextDisabled("|");
	ImGui::SameLine();
	if(ImGui::RadioButton("Live", !m_showFile)) m_showFile = false;
	ImGui::SameLine();
	ImGui::BeginDisabled(!profiler.HasLoaded());
	if(ImGui::RadioButton("File", m_showFile)) m_showFile = true;
	ImGui::EndDisabled();

	ImGui::SetNextItemWidth((std::max)(200.0f, ImGui::GetContentRegionAvail().x - 220.0f));
	ImGui::InputText("##ProfilerPath", m_path, sizeof(m_path));
	ImGui::SameLine();
	ImGui::BeginDisabled(profiler.Live().Empty());
	if(ImGui::Button("Save")){
		std::string error;
		const std::filesystem::path path = Utf8ToPath(m_path);
		if(profiler.Save(path, &error)){
			m_status = "Saved " + std::to_string(profiler.Live().FrameCount()) + " frames to " + PathToUtf8(path);
			m_statusIsError = false;
		} else{
			m_status = "Save failed: " + error;
			m_statusIsError = true;
		}
	}
	ImGui::EndDisabled();
	ImGui::SetItemTooltip("Save the live recording as JSON");
	ImGui::SameLine();
	if(ImGui::Button("Load")){
		std::string error;
		const std::filesystem::path path = Utf8ToPath(m_path);
		if(profiler.Load(path, &error)){
			m_showFile = true;
			m_followLatest = false;
			m_selectedSerial = profiler.Loaded().Empty() ? 0 : profiler.Loaded().Frames().front().serial;
			m_status = "Loaded " + std::to_string(profiler.Loaded().FrameCount()) + " frames from " + PathToUtf8(path);
			m_statusIsError = false;
		} else{
			m_status = "Load failed: " + error;
			m_statusIsError = true;
		}
	}
	ImGui::SetItemTooltip("Load a saved recording and show it (Source: File)");

	if(!m_status.empty()){
		ImGui::TextColored(m_statusIsError ? kErrorColor : kOkColor, "%s", m_status.c_str());
	}
}

void ProfilerWindow::DrawSummary(const ProfilerRecording& recording, const ProfilerFrame* frame) {
	const RecordingSummary summary = SummarizeRecording(recording);
	ImGui::Text("%s  %zu / %zu frames", m_showFile ? "File" : (Profiler().IsRecording() ? "Recording" : "Paused"),
		recording.FrameCount(), recording.Capacity());
	ImGui::SameLine();
	ImGui::TextDisabled("| avg CPU %.3f ms (p95 %.3f)  GPU %.3f ms (p95 %.3f, %zu resolved)",
		summary.cpuFrame.avg, summary.cpuFrame.p95, summary.gpuFrame.avg, summary.gpuFrame.p95, summary.gpuFrame.samples);
	if(frame){
		ImGui::Text("Frame %llu: CPU %.3f ms (update %.3f, render %.3f, present %.3f, pacing wait %.3f)",
			static_cast<unsigned long long>(frame->serial), frame->cpu.FrameMs(), frame->cpu.updateMs,
			frame->cpu.RenderMs(), frame->cpu.presentMs, frame->cpu.framePacingWaitMs);
		ImGui::SameLine();
		if(frame->gpuResolved) ImGui::Text("GPU %.3f ms", frame->gpuFrameMs);
		else ImGui::TextColored(kWarningColor, "GPU %s", frame->gpuArrivalSerial ? "dropped" : "pending");
	}
	ImGui::SameLine();
	ImGui::Checkbox("Follow latest", &m_followLatest);
}

void ProfilerWindow::DrawFrameStrip(const ProfilerRecording& recording) {
	const float height = 70.0f;
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float width = (std::max)(ImGui::GetContentRegionAvail().x, 50.0f);
	ImGui::InvisibleButton("##FrameStrip", ImVec2(width, height));
	const bool hovered = ImGui::IsItemHovered();
	const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
		(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left));

	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg));
	const std::size_t count = recording.FrameCount();
	if(count == 0) return;

	double maxMs = 16.7;
	for(const ProfilerFrame& frame : recording.Frames()){
		maxMs = (std::max)({ maxMs, frame.cpu.FrameMs(), frame.gpuFrameMs });
	}
	// 表示は capacity 幅で固定し、記録が溜まると左から埋まる。
	const std::size_t slots = (std::max)(count, recording.Capacity());
	const float barWidth = width / static_cast<float>(slots);
	const ImU32 cpuColor = ImGui::GetColorU32(ImVec4(0.35f, 0.65f, 0.95f, 1.0f));
	const ImU32 gpuColor = ImGui::GetColorU32(ImVec4(0.95f, 0.6f, 0.25f, 0.9f));
	const ImU32 selectedColor = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 0.35f));
	// 16.7ms / 33.3ms の目安線。
	for(const double guide : { 16.7, 33.3 }){
		if(guide > maxMs) continue;
		const float y = origin.y + height - static_cast<float>(guide / maxMs) * height;
		draw->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + width, y), ImGui::GetColorU32(ImVec4(1, 1, 1, 0.15f)));
	}
	std::size_t index = 0;
	for(const ProfilerFrame& frame : recording.Frames()){
		const float x0 = origin.x + barWidth * static_cast<float>(index);
		const float x1 = x0 + (std::max)(barWidth - 1.0f, 1.0f);
		const float cpuHeight = static_cast<float>(frame.cpu.FrameMs() / maxMs) * height;
		if(frame.serial == m_selectedSerial){
			draw->AddRectFilled(ImVec2(x0, origin.y), ImVec2(x0 + (std::max)(barWidth, 2.0f), origin.y + height), selectedColor);
		}
		draw->AddRectFilled(ImVec2(x0, origin.y + height - cpuHeight), ImVec2(x1, origin.y + height), cpuColor);
		if(frame.gpuResolved){
			const float gpuY = origin.y + height - static_cast<float>(frame.gpuFrameMs / maxMs) * height;
			draw->AddLine(ImVec2(x0, gpuY), ImVec2(x1 + 1.0f, gpuY), gpuColor, 2.0f);
		}
		++index;
	}

	if(hovered || clicked){
		const float mouseX = ImGui::GetIO().MousePos.x - origin.x;
		const std::size_t hoveredIndex = static_cast<std::size_t>((std::max)(0.0f, mouseX) / barWidth);
		if(hoveredIndex < count){
			const ProfilerFrame& frame = recording.Frames()[hoveredIndex];
			if(clicked){
				m_selectedSerial = frame.serial;
				m_followLatest = false;
			}
			ImGui::SetTooltip("Frame %llu\nCPU %.3f ms\nGPU %s",
				static_cast<unsigned long long>(frame.serial), frame.cpu.FrameMs(),
				frame.gpuResolved ? (std::to_string(frame.gpuFrameMs) + " ms").c_str() : "-");
		}
	}
	ImGui::TextDisabled("CPU frame (blue) / GPU frame (orange), max %.1f ms. Click a bar to select a frame.", maxMs);
}

void ProfilerWindow::DrawTimeline(const ProfilerRecording& recording, const ProfilerFrame& frame) {
	ImGui::SetNextItemWidth(200.0f);
	ImGui::SliderFloat("Zoom", &m_timelineZoom, 1.0f, 64.0f, "%.1fx", ImGuiSliderFlags_Logarithmic);
	ImGui::SameLine();
	ImGui::TextDisabled("Ctrl+Wheel to zoom. Lanes are threads; nested bars are PROFILE_SCOPE / scheduler tasks / script scopes.");

	double frameMs = (std::max)(frame.wallMs, 0.001);
	for(const ProfilerThreadTrack& track : frame.threads){
		for(const ProfilerEvent& event : track.events) frameMs = (std::max)(frameMs, event.endMs);
	}

	const float rowHeight = ImGui::GetTextLineHeight() + 4.0f;
	const float laneLabelWidth = 120.0f;
	if(!ImGui::BeginChild("##TimelineScroll", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)){
		ImGui::EndChild();
		return;
	}
	if(ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f){
		m_timelineZoom = std::clamp(m_timelineZoom * (ImGui::GetIO().MouseWheel > 0 ? 1.25f : 0.8f), 1.0f, 64.0f);
	}
	const float visibleWidth = (std::max)(ImGui::GetContentRegionAvail().x - laneLabelWidth, 100.0f);
	const float contentWidth = visibleWidth * m_timelineZoom;
	const double pixelsPerMs = contentWidth / frameMs;

	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImVec2 start = ImGui::GetCursorScreenPos();
	float y = start.y;

	// 時間軸の目盛り。
	{
		const double step = frameMs * m_timelineZoom > 0 ? std::pow(10.0, std::floor(std::log10(frameMs / m_timelineZoom / 4.0))) : 1.0;
		for(double t = 0.0; t <= frameMs; t += step){
			const float x = start.x + laneLabelWidth + static_cast<float>(t * pixelsPerMs);
			draw->AddLine(ImVec2(x, y), ImVec2(x, y + 4.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled));
			char label[32];
			std::snprintf(label, sizeof(label), "%.*f ms", step < 1.0 ? 2 : 0, t);
			draw->AddText(ImVec2(x + 2.0f, y), ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
		}
		y += rowHeight;
	}

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const ProfilerEvent* hoveredEvent = nullptr;
	for(const ProfilerThreadTrack& track : frame.threads){
		std::uint32_t maxDepth = 0;
		for(const ProfilerEvent& event : track.events) maxDepth = (std::max)(maxDepth, event.depth);
		const float laneHeight = rowHeight * static_cast<float>(maxDepth + 1);
		draw->AddText(ImVec2(start.x, y + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), track.name.c_str());
		draw->AddLine(ImVec2(start.x, y + laneHeight + 1.0f), ImVec2(start.x + laneLabelWidth + contentWidth, y + laneHeight + 1.0f),
			ImGui::GetColorU32(ImGuiCol_Separator));
		for(const ProfilerEvent& event : track.events){
			const float x0 = start.x + laneLabelWidth + static_cast<float>(event.startMs * pixelsPerMs);
			const float x1 = (std::max)(x0 + 1.0f, start.x + laneLabelWidth + static_cast<float>(event.endMs * pixelsPerMs));
			const float y0 = y + rowHeight * static_cast<float>(event.depth);
			const float y1 = y0 + rowHeight - 1.0f;
			draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ColorForName(event.name), 2.0f);
			if(x1 - x0 > 30.0f){
				const std::string& name = recording.Name(event.name);
				draw->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
				draw->AddText(ImVec2(x0 + 3.0f, y0 + 2.0f), IM_COL32(0, 0, 0, 255), name.c_str());
				draw->PopClipRect();
			}
			if(mouse.x >= x0 && mouse.x <= x1 && mouse.y >= y0 && mouse.y <= y1) hoveredEvent = &event;
		}
		y += laneHeight + 4.0f;
	}
	ImGui::Dummy(ImVec2(laneLabelWidth + contentWidth, (std::max)(y - start.y, 10.0f)));
	if(hoveredEvent && ImGui::IsWindowHovered()){
		ImGui::SetTooltip("%s\n%.4f ms  (start %.4f ms, depth %u)", recording.Name(hoveredEvent->name).c_str(),
			hoveredEvent->DurationMs(), hoveredEvent->startMs, hoveredEvent->depth);
	}
	if(frame.threads.empty()){
		ImGui::TextDisabled("No markers in this frame.");
	}
	ImGui::EndChild();
}

void ProfilerWindow::DrawCallTreeNode(const ProfilerRecording& recording, const CallTreeNode& node,
	double scale, double frameMs, int depth) {
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	const bool leaf = node.children.empty();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | (depth < 2 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
	if(leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	ImGui::PushID(static_cast<int>(node.name));
	const bool open = ImGui::TreeNodeEx(recording.Name(node.name).c_str(), flags);
	ImGui::TableNextColumn();
	ImGui::Text("%.4f", node.totalMs * scale);
	ImGui::TableNextColumn();
	ImGui::Text("%.4f", node.selfMs * scale);
	ImGui::TableNextColumn();
	ImGui::Text("%.1f", static_cast<double>(node.calls) * scale);
	ImGui::TableNextColumn();
	ImGui::Text("%.1f%%", frameMs > 0.0 ? node.totalMs * scale / frameMs * 100.0 : 0.0);
	if(open && !leaf){
		for(const CallTreeNode& child : node.children) DrawCallTreeNode(recording, child, scale, frameMs, depth + 1);
		ImGui::TreePop();
	}
	ImGui::PopID();
}

void ProfilerWindow::DrawCallTree(const ProfilerRecording& recording, const ProfilerFrame& frame) {
	// Thread 名の一覧 (選択 Frame か全 Frame)。
	std::set<std::string> threadNames;
	if(m_callTreeAllFrames){
		for(const ProfilerFrame& f : recording.Frames()) for(const auto& t : f.threads) threadNames.insert(t.name);
	} else{
		for(const auto& t : frame.threads) threadNames.insert(t.name);
	}
	std::vector<std::string> threads(threadNames.begin(), threadNames.end());
	if(m_callTreeThread >= static_cast<int>(threads.size())) m_callTreeThread = -1;
	ImGui::SetNextItemWidth(200.0f);
	if(ImGui::BeginCombo("Thread", m_callTreeThread < 0 ? "All threads" : threads[static_cast<std::size_t>(m_callTreeThread)].c_str())){
		if(ImGui::Selectable("All threads", m_callTreeThread < 0)) m_callTreeThread = -1;
		for(std::size_t i = 0; i < threads.size(); ++i){
			if(ImGui::Selectable(threads[i].c_str(), m_callTreeThread == static_cast<int>(i))) m_callTreeThread = static_cast<int>(i);
		}
		ImGui::EndCombo();
	}
	ImGui::SameLine();
	ImGui::Checkbox("Average over all frames in buffer", &m_callTreeAllFrames);

	auto include = [&](const ProfilerThreadTrack& track){
		return m_callTreeThread < 0 || track.name == threads[static_cast<std::size_t>(m_callTreeThread)];
	};
	CallTreeBuilder builder;
	std::size_t frames = 0;
	double frameMsSum = 0.0;
	auto addFrame = [&](const ProfilerFrame& f){
		for(const ProfilerThreadTrack& track : f.threads) if(include(track)) builder.Add(track.events);
		frameMsSum += f.cpu.FrameMs();
		++frames;
	};
	if(m_callTreeAllFrames) for(const ProfilerFrame& f : recording.Frames()) addFrame(f);
	else addFrame(frame);
	const CallTreeNode root = builder.Build();
	const double scale = frames > 0 ? 1.0 / static_cast<double>(frames) : 1.0;
	const double frameMs = frames > 0 ? frameMsSum / static_cast<double>(frames) : 0.0;
	ImGui::TextDisabled("%s. Times in ms%s; %% is of the CPU frame time (%.3f ms). Calls are per frame.",
		m_callTreeAllFrames ? "Average over the buffer" : "Selected frame",
		m_callTreeAllFrames ? " per frame" : "", frameMs);

	const ImGuiTableFlags flags = ImGuiTableFlags_BordersV | ImGuiTableFlags_BordersOuterH | ImGuiTableFlags_Resizable |
		ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
	if(ImGui::BeginTable("##CallTree", 5, flags)){
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Total ms", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("Self ms", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_WidthFixed, 60.0f);
		ImGui::TableSetupColumn("% frame", ImGuiTableColumnFlags_WidthFixed, 70.0f);
		ImGui::TableHeadersRow();
		for(const CallTreeNode& child : root.children) DrawCallTreeNode(recording, child, scale, frameMs, 0);
		ImGui::EndTable();
	}
}

void ProfilerWindow::DrawGpu(const ProfilerRecording& recording, const ProfilerFrame& frame) {
	if(!frame.gpuResolved){
		ImGui::TextColored(kWarningColor, frame.gpuArrivalSerial
			? "GPU timing for this frame was dropped or invalid."
			: "GPU timing for this frame has not been resolved yet.");
		return;
	}
	ImGui::Text("GPU frame %.4f ms (resolved at frame %llu)", frame.gpuFrameMs,
		static_cast<unsigned long long>(frame.gpuArrivalSerial));
	ImGui::TextDisabled("Fixed scopes (Player / Editor / ImGui) and Frame Graph passes (\"View/Pass\") overlap; they are separate breakdowns.");
	const ImGuiTableFlags flags = ImGuiTableFlags_BordersV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
	if(ImGui::BeginTable("##GpuPasses", 3, flags)){
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Pass (sorted by time)", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("% of GPU frame", ImGuiTableColumnFlags_WidthFixed, 220.0f);
		ImGui::TableHeadersRow();
		std::vector<const ProfilerGpuPass*> passes;
		for(const ProfilerGpuPass& pass : frame.gpuPasses) passes.push_back(&pass);
		std::stable_sort(passes.begin(), passes.end(), [](const ProfilerGpuPass* a, const ProfilerGpuPass* b){ return a->ms > b->ms; });
		for(const ProfilerGpuPass* pass : passes){
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(recording.Name(pass->name).c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%.4f", pass->ms);
			ImGui::TableNextColumn();
			const float fraction = frame.gpuFrameMs > 0.0 ? static_cast<float>(pass->ms / frame.gpuFrameMs) : 0.0f;
			char label[32];
			std::snprintf(label, sizeof(label), "%.1f%%", fraction * 100.0f);
			ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f), label);
		}
		ImGui::EndTable();
	}
}

void ProfilerWindow::DrawMemory(const ProfilerRecording& recording, const ProfilerFrame& frame) {
	ImGui::Text("Process: private %.1f MB, working set %.1f MB",
		static_cast<double>(frame.processPrivateBytes) / kBytesPerMB,
		static_cast<double>(frame.processWorkingSetBytes) / kBytesPerMB);

	std::vector<float> history;
	history.reserve(recording.FrameCount());
	for(const ProfilerFrame& f : recording.Frames()) history.push_back(static_cast<float>(static_cast<double>(f.processPrivateBytes) / kBytesPerMB));
	if(!history.empty()){
		ImGui::PlotLines("##PrivateHistory", history.data(), static_cast<int>(history.size()), 0,
			"private MB over the buffer", FLT_MAX, FLT_MAX, ImVec2(-1.0f, 60.0f));
	}

	const std::vector<ProfilerMemoryCategory>* categories = recording.LatestMemoryAtOrBefore(frame.serial);
	if(!categories){
		ImGui::TextDisabled("No category sample yet (categories are sampled every 30 recorded frames).");
		return;
	}
	ImGui::TextDisabled("Categories are estimates from the resource caches, ECS storages and DXGI (sampled every 30 frames).");
	if(ImGui::BeginTable("##Memory", 3, ImGuiTableFlags_BordersV | ImGuiTableFlags_RowBg)){
		ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("MB", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 80.0f);
		ImGui::TableHeadersRow();
		for(const ProfilerMemoryCategory& category : *categories){
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(category.name.c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", static_cast<double>(category.bytes) / kBytesPerMB);
			ImGui::TableNextColumn();
			if(category.count > 0) ImGui::Text("%llu", static_cast<unsigned long long>(category.count));
			else ImGui::TextDisabled("-");
		}
		ImGui::EndTable();
	}
}

void ProfilerWindow::DrawSchedule() {
	SystemRegistry* registry = m_editor && m_editor->sceneManager ? m_editor->sceneManager->GetSystemRegistry() : nullptr;
	if(!registry){
		ImGui::TextDisabled("No SystemRegistry.");
		return;
	}
	ImGui::TextDisabled("Latest scheduler capture (live only; not part of the recording).");
	ScheduleProfilerView::Draw(*registry, m_scheduleState);
}
