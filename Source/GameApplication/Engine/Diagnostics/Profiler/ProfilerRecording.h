// =======================================================================
//
// ProfilerRecording.h
//
// Profiler の記録データ (ISSUE-073)。Header only で Engine / Editor / Smoke Test から共有する。
//
//   ProfilerRecording   Frame の Ring Buffer (容量は可変) + 名前表
//   ProfilerFrame       1 Frame 分: CPU 内訳 (perf report と同じ定義)、Thread ごとの Marker、
//                       GPU Pass、メモリ
//   BuildCallTree       Marker (開始・終了・深さ) から呼び出し木 (total / self / calls) を作る
//   SaveRecordingJson / LoadRecordingJson   ファイル保存と読み込み (JSON)
//   SummarizeRecording  perf report と比較するための平均値
//
// CPU 時間の定義は LaunchDiagnostics (--perf-report) と同じにしてある:
//   cpuFrameMs = update + drawTotal - framePacingWait
//   renderMs   = frameSetup + imguiBegin + renderSchedule + debugDraw + editorUIBuild + imguiRender
//   presentMs  = present
// perf report は Frame N の BeforePresent で「前 Frame (serial N-1)」の値を集計するので、
// 同じ serial の Frame どうしを比べれば値は一致する (Tools/Verify/Compare-ProfilerRecording.ps1)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Backends/llama/vendor/nlohmann/json.hpp"

namespace profiler {

inline constexpr const char* kRecordingFormatName = "GameEngineProfilerRecording";
inline constexpr int kRecordingFormatVersion = 1;
inline constexpr std::size_t kDefaultRecordingCapacity = 600;
inline constexpr std::uint32_t kInvalidName = 0xFFFFFFFFu;

// Frame 内の Marker 1つ。時刻は Frame 開始からの ms。
struct ProfilerEvent {
	std::uint32_t name = kInvalidName;   // ProfilerRecording::names の添字
	std::uint32_t depth = 0;
	double startMs = 0.0;
	double endMs = 0.0;

	double DurationMs() const noexcept { return (std::max)(0.0, endMs - startMs); }
};

struct ProfilerThreadTrack {
	std::uint32_t threadId = 0;
	std::string name;
	std::vector<ProfilerEvent> events;   // 開始時刻順 (同時刻なら浅い方が先)
};

struct ProfilerGpuPass {
	std::uint32_t name = kInvalidName;
	double ms = 0.0;
};

struct ProfilerMemoryCategory {
	std::string name;
	std::uint64_t bytes = 0;
	std::uint64_t count = 0;   // Resource 数など (無ければ 0)
};

// TimeService の DrawTimingBreakdown を ms にしたもの (Engine 非依存の形)。
struct ProfilerCpuTiming {
	double updateMs = 0.0;
	double framePacingWaitMs = 0.0;
	double frameSetupMs = 0.0;
	double imguiBeginMs = 0.0;
	double renderScheduleMs = 0.0;
	double debugDrawMs = 0.0;
	double editorUIBuildMs = 0.0;
	double imguiRenderMs = 0.0;
	double presentMs = 0.0;
	double drawTotalMs = 0.0;

	// perf report の cpuMs.frame と同じ定義。
	double FrameMs() const noexcept { return updateMs + drawTotalMs - framePacingWaitMs; }
	// perf report の cpuMs.render と同じ定義。
	double RenderMs() const noexcept {
		return frameSetupMs + imguiBeginMs + renderScheduleMs + debugDrawMs + editorUIBuildMs + imguiRenderMs;
	}
};

struct ProfilerFrame {
	std::uint64_t serial = 0;            // Draw Frame serial (= Engine の launch frame 番号)
	double startMs = 0.0;                // 記録開始からの Frame 開始時刻
	double wallMs = 0.0;                 // Frame 開始 (BeginFrame) から EndFrame までの実時間
	ProfilerCpuTiming cpu;
	std::vector<ProfilerThreadTrack> threads;

	// GPU は数 Frame 遅れて Resolve されるので後から埋める。
	bool gpuResolved = false;
	double gpuFrameMs = 0.0;
	std::uint64_t gpuArrivalSerial = 0;  // GPU 結果が届いた Frame の serial (perf report の集計 Frame)
	std::vector<ProfilerGpuPass> gpuPasses;

	// プロセス全体 (毎 Frame) と分類別 (サンプリングした Frame のみ。空なら直前の値を使う)。
	std::uint64_t processPrivateBytes = 0;
	std::uint64_t processWorkingSetBytes = 0;
	std::vector<ProfilerMemoryCategory> memory;
};

// -----------------------------------------------------------------------
// Ring Buffer + 名前表
// -----------------------------------------------------------------------
class ProfilerRecording {
public:
	explicit ProfilerRecording(std::size_t capacity = kDefaultRecordingCapacity)
		: m_capacity((std::max)(capacity, std::size_t{ 1 })) {
	}

	std::size_t Capacity() const noexcept { return m_capacity; }

	void SetCapacity(std::size_t capacity) {
		m_capacity = (std::max)(capacity, std::size_t{ 1 });
		while(m_frames.size() > m_capacity) m_frames.pop_front();
	}

	std::uint32_t InternName(std::string_view name) {
		auto it = m_nameLookup.find(std::string(name));
		if(it != m_nameLookup.end()) return it->second;
		const std::uint32_t index = static_cast<std::uint32_t>(m_names.size());
		m_names.emplace_back(name);
		m_nameLookup.emplace(m_names.back(), index);
		return index;
	}

	const std::string& Name(std::uint32_t index) const {
		static const std::string unknown = "(unknown)";
		return index < m_names.size() ? m_names[index] : unknown;
	}

	const std::vector<std::string>& Names() const noexcept { return m_names; }

	// 容量を超えたら最古の Frame を捨てる。
	ProfilerFrame& PushFrame(ProfilerFrame frame) {
		if(m_frames.size() >= m_capacity) m_frames.pop_front();
		m_frames.push_back(std::move(frame));
		++m_totalPushed;
		return m_frames.back();
	}

	ProfilerFrame* FindFrame(std::uint64_t serial) {
		// serial は単調増加なので二分探索できる。
		auto it = std::lower_bound(
			m_frames.begin(), m_frames.end(), serial,
			[](const ProfilerFrame& frame, std::uint64_t value){ return frame.serial < value; });
		return it != m_frames.end() && it->serial == serial ? &*it : nullptr;
	}

	const ProfilerFrame* FindFrame(std::uint64_t serial) const {
		return const_cast<ProfilerRecording*>(this)->FindFrame(serial);
	}

	const std::deque<ProfilerFrame>& Frames() const noexcept { return m_frames; }
	std::deque<ProfilerFrame>& Frames() noexcept { return m_frames; }
	std::size_t FrameCount() const noexcept { return m_frames.size(); }
	bool Empty() const noexcept { return m_frames.empty(); }
	// 容量超過で捨てた分も含めた累計。
	std::uint64_t TotalPushed() const noexcept { return m_totalPushed; }

	void Clear() {
		m_frames.clear();
		m_names.clear();
		m_nameLookup.clear();
		m_totalPushed = 0;
	}

	// 指定 Frame 以前で最後にサンプリングした分類別メモリ (無ければ nullptr)。
	const std::vector<ProfilerMemoryCategory>* LatestMemoryAtOrBefore(std::uint64_t serial) const {
		for(auto it = m_frames.rbegin(); it != m_frames.rend(); ++it){
			if(it->serial <= serial && !it->memory.empty()) return &it->memory;
		}
		return nullptr;
	}

private:
	std::size_t m_capacity = kDefaultRecordingCapacity;
	std::deque<ProfilerFrame> m_frames;
	std::vector<std::string> m_names;
	std::unordered_map<std::string, std::uint32_t> m_nameLookup;
	std::uint64_t m_totalPushed = 0;
};

// Marker を開始時刻順 (同時刻は浅い順) に並べる。Collector は完了順に積むので親が子より後に来る。
inline void SortEvents(std::vector<ProfilerEvent>& events) {
	std::stable_sort(events.begin(), events.end(), [](const ProfilerEvent& a, const ProfilerEvent& b){
		if(a.startMs != b.startMs) return a.startMs < b.startMs;
		return a.depth < b.depth;
	});
}

// -----------------------------------------------------------------------
// Call Tree
// -----------------------------------------------------------------------
struct CallTreeNode {
	std::uint32_t name = kInvalidName;   // root は kInvalidName
	double totalMs = 0.0;
	double selfMs = 0.0;
	std::uint32_t calls = 0;
	std::vector<CallTreeNode> children;
};

namespace detail {

struct CallTreeArenaNode {
	std::uint32_t name = kInvalidName;
	double totalMs = 0.0;
	std::uint32_t calls = 0;
	std::vector<std::uint32_t> children;
};

inline CallTreeNode ConvertArena(const std::vector<CallTreeArenaNode>& arena, std::uint32_t index) {
	const CallTreeArenaNode& source = arena[index];
	CallTreeNode node;
	node.name = source.name;
	node.totalMs = source.totalMs;
	node.calls = source.calls;
	double childrenMs = 0.0;
	node.children.reserve(source.children.size());
	for(std::uint32_t child : source.children){
		node.children.push_back(ConvertArena(arena, child));
		childrenMs += node.children.back().totalMs;
	}
	node.selfMs = (std::max)(0.0, node.totalMs - childrenMs);
	// 重い順に並べる (同値なら名前の添字順で安定させる)。
	std::sort(node.children.begin(), node.children.end(), [](const CallTreeNode& a, const CallTreeNode& b){
		if(a.totalMs != b.totalMs) return a.totalMs > b.totalMs;
		return a.name < b.name;
	});
	return node;
}

} // namespace detail

// 複数の Event 列 (例: 選択範囲の各 Frame の同じ Thread) を1つの木へ合算する。
// 同じ親の下の同名 Scope は1つの Node にまとめ、calls に回数を数える。
// 親が記録されていない Event (記録開始時に既に開いていた Scope の子など) は、深さが合う最も近い祖先へ付ける。
class CallTreeBuilder {
public:
	CallTreeBuilder() { m_arena.emplace_back(); }

	void Add(const std::vector<ProfilerEvent>& events) {
		std::vector<const ProfilerEvent*> sorted;
		sorted.reserve(events.size());
		for(const ProfilerEvent& event : events) sorted.push_back(&event);
		std::stable_sort(sorted.begin(), sorted.end(), [](const ProfilerEvent* a, const ProfilerEvent* b){
			if(a->startMs != b->startMs) return a->startMs < b->startMs;
			return a->depth < b->depth;
		});

		// stack[i] = 深さ i-1 の Scope の Node (stack[0] = root)。終了時刻も持って範囲外を外す。
		struct Open { std::uint32_t node; std::uint32_t depth; double endMs; };
		std::vector<Open> stack;
		stack.push_back({ 0, 0, 0.0 });
		for(const ProfilerEvent* event : sorted){
			while(stack.size() > 1){
				const Open& top = stack.back();
				// 深さが同じか深い、または時間的に外側に無いなら閉じる。
				if(top.depth >= event->depth + 1 || top.endMs <= event->startMs) stack.pop_back();
				else break;
			}
			const std::uint32_t parent = stack.back().node;
			std::uint32_t child = kInvalidName;
			for(std::uint32_t candidate : m_arena[parent].children){
				if(m_arena[candidate].name == event->name){ child = candidate; break; }
			}
			if(child == kInvalidName){
				child = static_cast<std::uint32_t>(m_arena.size());
				m_arena.emplace_back();
				m_arena.back().name = event->name;
				m_arena[parent].children.push_back(child);
			}
			m_arena[child].totalMs += event->DurationMs();
			m_arena[child].calls += 1;
			if(stack.size() == 1) m_arena[0].totalMs += event->DurationMs();
			stack.push_back({ child, event->depth + 1, event->endMs });
		}
		++m_arena[0].calls;
	}

	CallTreeNode Build() const { return detail::ConvertArena(m_arena, 0); }

private:
	std::vector<detail::CallTreeArenaNode> m_arena;
};

inline CallTreeNode BuildCallTree(const std::vector<ProfilerEvent>& events) {
	CallTreeBuilder builder;
	builder.Add(events);
	return builder.Build();
}

// 木を辿って同名 Node の合計 (total / self / calls) を出す ("Flat" 表示用)。
// 同名 Scope が入れ子 (再帰) になっている場合、total は重複して数える (self は重複しない)。
struct FlatProfileEntry {
	std::uint32_t name = kInvalidName;
	double totalMs = 0.0;
	double selfMs = 0.0;
	std::uint32_t calls = 0;
};

inline void FlattenCallTree(const CallTreeNode& node, std::map<std::uint32_t, FlatProfileEntry>& out) {
	for(const CallTreeNode& child : node.children){
		FlatProfileEntry& entry = out[child.name];
		entry.name = child.name;
		entry.totalMs += child.totalMs;
		entry.selfMs += child.selfMs;
		entry.calls += child.calls;
		FlattenCallTree(child, out);
	}
}

// -----------------------------------------------------------------------
// 集計 (perf report との比較用)
// -----------------------------------------------------------------------
struct SeriesSummary {
	std::size_t samples = 0;
	double avg = 0.0;
	double max = 0.0;
	double p50 = 0.0;
	double p95 = 0.0;
};

// LaunchDiagnostics の Series::Percentile と同じ定義 (ceil(p*n)-1 番目)。
inline SeriesSummary Summarize(std::vector<double> values) {
	SeriesSummary summary;
	summary.samples = values.size();
	if(values.empty()) return summary;
	double sum = 0.0;
	for(double v : values) sum += v;
	summary.avg = sum / static_cast<double>(values.size());
	std::sort(values.begin(), values.end());
	summary.max = values.back();
	auto percentile = [&](double p){
		const std::size_t index = (std::min)(values.size() - 1,
			static_cast<std::size_t>(std::ceil(p * static_cast<double>(values.size())) - 1.0));
		return values[index];
	};
	summary.p50 = percentile(0.5);
	summary.p95 = percentile(0.95);
	return summary;
}

struct RecordingSummary {
	SeriesSummary cpuFrame, cpuUpdate, cpuRender, cpuPresent, gpuFrame;
	std::uint64_t firstSerial = 0;
	std::uint64_t lastSerial = 0;
};

// serial が [firstSerial, lastSerial] の Frame の CPU と、arrival が [gpuFirstArrival, gpuLastArrival] の GPU を集計する。
// 0 を渡した境界は制限しない。
inline RecordingSummary SummarizeRecording(
	const ProfilerRecording& recording,
	std::uint64_t firstSerial = 0, std::uint64_t lastSerial = 0,
	std::uint64_t gpuFirstArrival = 0, std::uint64_t gpuLastArrival = 0
) {
	std::vector<double> frame, update, render, present, gpu;
	RecordingSummary summary;
	for(const ProfilerFrame& f : recording.Frames()){
		const bool cpuIn = (firstSerial == 0 || f.serial >= firstSerial) && (lastSerial == 0 || f.serial <= lastSerial);
		if(cpuIn){
			if(summary.firstSerial == 0) summary.firstSerial = f.serial;
			summary.lastSerial = f.serial;
			frame.push_back(f.cpu.FrameMs());
			update.push_back(f.cpu.updateMs);
			render.push_back(f.cpu.RenderMs());
			present.push_back(f.cpu.presentMs);
		}
		const bool gpuIn = f.gpuResolved &&
			(gpuFirstArrival == 0 || f.gpuArrivalSerial >= gpuFirstArrival) &&
			(gpuLastArrival == 0 || f.gpuArrivalSerial <= gpuLastArrival);
		if(gpuIn) gpu.push_back(f.gpuFrameMs);
	}
	summary.cpuFrame = Summarize(std::move(frame));
	summary.cpuUpdate = Summarize(std::move(update));
	summary.cpuRender = Summarize(std::move(render));
	summary.cpuPresent = Summarize(std::move(present));
	summary.gpuFrame = Summarize(std::move(gpu));
	return summary;
}

// -----------------------------------------------------------------------
// 保存 / 読み込み (JSON)
// -----------------------------------------------------------------------
//
// {
//   "format": "GameEngineProfilerRecording", "version": 1, "capacity": 600,
//   "names": ["Frame", "Update", ...],
//   "frames": [{
//     "serial": 121, "startMs": 0.0, "wallMs": 16.6,
//     "cpu": {"update":..,"framePacingWait":..,"frameSetup":..,"imguiBegin":..,"renderSchedule":..,
//             "debugDraw":..,"editorUIBuild":..,"imguiRender":..,"present":..,"drawTotal":..},
//     "gpu": {"resolved": true, "frameMs": 3.2, "arrival": 124, "passes": [[nameIndex, ms], ...]},
//     "memory": {"private": bytes, "workingSet": bytes, "categories": [[name, bytes, count], ...]},
//     "threads": [{"id": 0, "name": "Main", "events": [[nameIndex, depth, startMs, endMs], ...]}]
//   }]
// }
//
// 数値は nlohmann::json の最短往復表現で書くので、読み戻した double は保存前と一致する。

inline nlohmann::json RecordingToJson(const ProfilerRecording& recording) {
	using nlohmann::json;
	json root = json::object();
	root["format"] = kRecordingFormatName;
	root["version"] = kRecordingFormatVersion;
	root["capacity"] = recording.Capacity();
	root["names"] = recording.Names();
	json frames = json::array();
	for(const ProfilerFrame& frame : recording.Frames()){
		json f = json::object();
		f["serial"] = frame.serial;
		f["startMs"] = frame.startMs;
		f["wallMs"] = frame.wallMs;
		const ProfilerCpuTiming& c = frame.cpu;
		f["cpu"] = json{
			{ "update", c.updateMs }, { "framePacingWait", c.framePacingWaitMs },
			{ "frameSetup", c.frameSetupMs }, { "imguiBegin", c.imguiBeginMs },
			{ "renderSchedule", c.renderScheduleMs }, { "debugDraw", c.debugDrawMs },
			{ "editorUIBuild", c.editorUIBuildMs }, { "imguiRender", c.imguiRenderMs },
			{ "present", c.presentMs }, { "drawTotal", c.drawTotalMs },
		};
		json passes = json::array();
		for(const ProfilerGpuPass& pass : frame.gpuPasses) passes.push_back(json::array({ pass.name, pass.ms }));
		f["gpu"] = json{
			{ "resolved", frame.gpuResolved }, { "frameMs", frame.gpuFrameMs },
			{ "arrival", frame.gpuArrivalSerial }, { "passes", std::move(passes) },
		};
		json categories = json::array();
		for(const ProfilerMemoryCategory& category : frame.memory){
			categories.push_back(json::array({ category.name, category.bytes, category.count }));
		}
		f["memory"] = json{
			{ "private", frame.processPrivateBytes }, { "workingSet", frame.processWorkingSetBytes },
			{ "categories", std::move(categories) },
		};
		json threads = json::array();
		for(const ProfilerThreadTrack& track : frame.threads){
			json events = json::array();
			for(const ProfilerEvent& event : track.events){
				events.push_back(json::array({ event.name, event.depth, event.startMs, event.endMs }));
			}
			threads.push_back(json{ { "id", track.threadId }, { "name", track.name }, { "events", std::move(events) } });
		}
		f["threads"] = std::move(threads);
		frames.push_back(std::move(f));
	}
	root["frames"] = std::move(frames);
	return root;
}

inline bool RecordingFromJson(const nlohmann::json& root, ProfilerRecording& out, std::string* error) {
	auto fail = [&](const std::string& message){
		if(error) *error = message;
		return false;
	};
	try{
		if(!root.is_object() || root.value("format", std::string{}) != kRecordingFormatName){
			return fail("not a profiler recording (format mismatch)");
		}
		const int version = root.value("version", 0);
		if(version < 1 || version > kRecordingFormatVersion){
			return fail("unsupported recording version " + std::to_string(version));
		}
		ProfilerRecording recording((std::max)(root.value("capacity", std::size_t{ 0 }),
			root.contains("frames") ? root["frames"].size() : std::size_t{ 1 }));
		std::vector<std::uint32_t> remap;
		for(const auto& name : root.at("names")) remap.push_back(recording.InternName(name.get<std::string>()));
		auto mapName = [&](std::uint32_t index){
			return index < remap.size() ? remap[index] : kInvalidName;
		};
		for(const auto& f : root.at("frames")){
			ProfilerFrame frame;
			frame.serial = f.at("serial").get<std::uint64_t>();
			frame.startMs = f.value("startMs", 0.0);
			frame.wallMs = f.value("wallMs", 0.0);
			const auto& c = f.at("cpu");
			frame.cpu.updateMs = c.value("update", 0.0);
			frame.cpu.framePacingWaitMs = c.value("framePacingWait", 0.0);
			frame.cpu.frameSetupMs = c.value("frameSetup", 0.0);
			frame.cpu.imguiBeginMs = c.value("imguiBegin", 0.0);
			frame.cpu.renderScheduleMs = c.value("renderSchedule", 0.0);
			frame.cpu.debugDrawMs = c.value("debugDraw", 0.0);
			frame.cpu.editorUIBuildMs = c.value("editorUIBuild", 0.0);
			frame.cpu.imguiRenderMs = c.value("imguiRender", 0.0);
			frame.cpu.presentMs = c.value("present", 0.0);
			frame.cpu.drawTotalMs = c.value("drawTotal", 0.0);
			if(f.contains("gpu")){
				const auto& g = f["gpu"];
				frame.gpuResolved = g.value("resolved", false);
				frame.gpuFrameMs = g.value("frameMs", 0.0);
				frame.gpuArrivalSerial = g.value("arrival", std::uint64_t{ 0 });
				if(g.contains("passes")){
					for(const auto& pass : g["passes"]){
						frame.gpuPasses.push_back({ mapName(pass.at(0).get<std::uint32_t>()), pass.at(1).get<double>() });
					}
				}
			}
			if(f.contains("memory")){
				const auto& m = f["memory"];
				frame.processPrivateBytes = m.value("private", std::uint64_t{ 0 });
				frame.processWorkingSetBytes = m.value("workingSet", std::uint64_t{ 0 });
				if(m.contains("categories")){
					for(const auto& category : m["categories"]){
						ProfilerMemoryCategory entry;
						entry.name = category.at(0).get<std::string>();
						entry.bytes = category.at(1).get<std::uint64_t>();
						entry.count = category.size() > 2 ? category.at(2).get<std::uint64_t>() : 0;
						frame.memory.push_back(std::move(entry));
					}
				}
			}
			if(f.contains("threads")){
				for(const auto& t : f["threads"]){
					ProfilerThreadTrack track;
					track.threadId = t.value("id", std::uint32_t{ 0 });
					track.name = t.value("name", std::string{});
					for(const auto& e : t.at("events")){
						ProfilerEvent event;
						event.name = mapName(e.at(0).get<std::uint32_t>());
						event.depth = e.at(1).get<std::uint32_t>();
						event.startMs = e.at(2).get<double>();
						event.endMs = e.at(3).get<double>();
						track.events.push_back(event);
					}
					frame.threads.push_back(std::move(track));
				}
			}
			if(!recording.Empty() && frame.serial <= recording.Frames().back().serial){
				return fail("frame serials are not increasing (" + std::to_string(frame.serial) + ")");
			}
			recording.PushFrame(std::move(frame));
		}
		out = std::move(recording);
		return true;
	} catch(const std::exception& exception){
		return fail(std::string("invalid recording: ") + exception.what());
	}
}

inline std::string SaveRecordingJsonString(const ProfilerRecording& recording) {
	return RecordingToJson(recording).dump();
}

inline bool LoadRecordingJsonString(std::string_view text, ProfilerRecording& out, std::string* error) {
	const nlohmann::json root = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
	if(root.is_discarded()){
		if(error) *error = "JSON parse error";
		return false;
	}
	return RecordingFromJson(root, out, error);
}

inline bool SaveRecordingFile(const ProfilerRecording& recording, const std::filesystem::path& path, std::string* error) {
	std::error_code ec;
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	if(!stream){
		if(error) *error = "cannot open file for writing";
		return false;
	}
	stream << SaveRecordingJsonString(recording);
	if(!stream){
		if(error) *error = "write failed";
		return false;
	}
	return true;
}

inline bool LoadRecordingFile(const std::filesystem::path& path, ProfilerRecording& out, std::string* error) {
	std::ifstream stream(path, std::ios::binary);
	if(!stream){
		if(error) *error = "cannot open file";
		return false;
	}
	std::ostringstream buffer;
	buffer << stream.rdbuf();
	return LoadRecordingJsonString(buffer.str(), out, error);
}

} // namespace profiler
