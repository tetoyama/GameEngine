// =======================================================================
//
// AutomationProfilerMethods.cpp
//
// profiler.* JSON-RPC メソッド (ISSUE-073)。Engine の FrameProfiler (Diagnostics/Profiler) を操作する。
//
//   profiler.start   {capacity?, frames?, path?, clear?}  記録開始 (frames 指定時は N フレームで自動停止し path へ保存)
//   profiler.stop    {}                                    記録停止 → 状態
//   profiler.status  {}                                    Live 記録の要約 (+ 読み込み済みファイルの要約)
//   profiler.save    {path}                                Live 記録を JSON へ保存
//   profiler.load    {path}                                記録ファイルを読み込む (Profiler ウィンドウの File 表示)
//   profiler.frame   {serial?, source?, depth?}            1 フレームの CPU/GPU/メモリ/スレッド別 Call Tree
//
// CPU の値は --perf-report と同じ式 (frame = update + drawTotal - framePacingWait) で計算する。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"

#include <algorithm>
#include <filesystem>

#include "Diagnostics/Profiler/EngineProfiler.h"

namespace automation {
namespace {

// ---- 共有定義 ----
// Call Tree は再帰的な $ref を使えないので、children の中身は object とだけ書く (各要素も同じ形)。
constexpr const char* kProfilerDefs = R"json({
	"profilerSeries": {
		"type": "object",
		"description": "Statistics over the recorded frames, in milliseconds.",
		"properties": {
			"avg": {"type": "number"}, "p50": {"type": "number"}, "p95": {"type": "number"},
			"max": {"type": "number"}, "samples": {"type": "integer", "minimum": 0}
		},
		"required": ["avg", "p50", "p95", "max", "samples"]
	},
	"profilerSummary": {
		"type": "object",
		"description": "Summary of a recording. cpu*Ms use the --perf-report formulas; gpuFrameMs counts only frames whose GPU timings resolved.",
		"properties": {
			"frames": {"type": "integer", "minimum": 0},
			"capacity": {"type": "integer", "minimum": 0},
			"firstSerial": {"type": "integer", "minimum": 0},
			"lastSerial": {"type": "integer", "minimum": 0},
			"cpuFrameMs": {"$ref": "#/$defs/profilerSeries"},
			"cpuUpdateMs": {"$ref": "#/$defs/profilerSeries"},
			"cpuRenderMs": {"$ref": "#/$defs/profilerSeries"},
			"cpuPresentMs": {"$ref": "#/$defs/profilerSeries"},
			"gpuFrameMs": {"$ref": "#/$defs/profilerSeries"}
		},
		"required": ["frames", "capacity", "firstSerial", "lastSerial", "cpuFrameMs", "cpuUpdateMs", "cpuRenderMs", "cpuPresentMs", "gpuFrameMs"]
	},
	"profilerCallTree": {
		"type": "object",
		"description": "Call tree node (same-named siblings merged). children have the same shape and are cut at params.depth.",
		"properties": {
			"name": {"type": "string"},
			"totalMs": {"type": "number"},
			"selfMs": {"type": "number"},
			"calls": {"type": "integer", "minimum": 0},
			"children": {"type": "array", "items": {"type": "object"}}
		},
		"required": ["name", "totalMs", "selfMs", "calls", "children"]
	},
	"profilerPath": {
		"type": "string", "minLength": 1,
		"description": "Absolute path of a profiler recording (.json, UTF-8)."
	}
})json";

const MethodSpec kProfilerMethods[] = {
	{ "profiler.start",
	  "Start recording frames into the profiler ring buffer (CPU markers per thread, GPU pass times, memory). "
	  "With frames, recording stops by itself after that many frames and, with path, saves the recording there.",
	  R"json({"properties": {
		"capacity": {"type": "integer", "minimum": 1, "description": "Ring buffer size in frames (oldest frames are dropped)."},
		"frames": {"type": "integer", "minimum": 1, "description": "Stop automatically after this many frames."},
		"path": {"$ref": "#/$defs/profilerPath", "description": "With frames: save the recording here when it stops."},
		"clear": {"type": "boolean", "default": true, "description": "Discard the frames recorded so far."}
	  }})json",
	  R"json({"type": "object", "properties": {
		"recording": {"type": "boolean"},
		"capacity": {"type": "integer", "minimum": 0},
		"autoStopAfter": {"type": "integer", "minimum": 0, "description": "Frames left before the automatic stop (0 = none)."}
	  }, "required": ["recording", "capacity", "autoStopAfter"]})json" },

	{ "profiler.stop",
	  "Stop recording (runs the pending automatic save, if any) and return the summary of the live recording.",
	  nullptr,
	  R"json({"$ref": "#/$defs/profilerSummary", "properties": {"recording": {"type": "boolean"}}, "required": ["recording"]})json" },

	{ "profiler.status",
	  "Summary of the live recording, whether it is recording, and the summary of the loaded recording file (if any).",
	  nullptr,
	  R"json({"$ref": "#/$defs/profilerSummary", "properties": {
		"recording": {"type": "boolean"},
		"autoStopAfter": {"type": "integer", "minimum": 0},
		"hasLoaded": {"type": "boolean"},
		"loaded": {"$ref": "#/$defs/profilerSummary", "description": "Present only when hasLoaded."}
	  }, "required": ["recording", "autoStopAfter", "hasLoaded"]})json" },

	{ "profiler.save",
	  "Save the live recording as JSON (format GameEngineProfilerRecording v1).",
	  R"json({"properties": {"path": {"$ref": "#/$defs/profilerPath"}}, "required": ["path"]})json",
	  R"json({"$ref": "#/$defs/profilerSummary", "properties": {"path": {"type": "string"}}, "required": ["path"]})json",
	  R"json([{"code": -32000, "when": "the file cannot be written"}])json" },

	{ "profiler.load",
	  "Load a recording file for inspection (profiler.frame with source \"file\", Profiler window File view). "
	  "The live recording is not touched.",
	  R"json({"properties": {"path": {"$ref": "#/$defs/profilerPath"}}, "required": ["path"]})json",
	  R"json({"$ref": "#/$defs/profilerSummary", "properties": {"path": {"type": "string"}}, "required": ["path"]})json",
	  R"json([{"code": -32000, "when": "the file cannot be read or is not a profiler recording"}])json" },

	{ "profiler.frame",
	  "One recorded frame: CPU breakdown (perf-report formulas), GPU pass times, memory by category, "
	  "and a call tree per thread plus a merged one.",
	  R"json({"properties": {
		"serial": {"type": "integer", "minimum": 0, "description": "Frame serial (profiler.status firstSerial..lastSerial). Omit for the newest frame."},
		"source": {"type": "string", "enum": ["live", "file"], "default": "live", "description": "The live recording or the one from profiler.load."},
		"depth": {"type": "integer", "minimum": 0, "default": 3, "description": "Call tree depth to return."}
	  }})json",
	  R"json({"type": "object", "properties": {
		"serial": {"type": "integer", "minimum": 0},
		"cpuMs": {"type": "object", "properties": {
			"frame": {"type": "number"}, "update": {"type": "number"}, "render": {"type": "number"},
			"present": {"type": "number"}, "framePacingWait": {"type": "number"}, "drawTotal": {"type": "number"}
		}, "required": ["frame", "update", "render", "present", "framePacingWait", "drawTotal"]},
		"gpu": {"type": "object", "properties": {
			"resolved": {"type": "boolean"},
			"frameMs": {"type": "number"},
			"arrival": {"type": "integer", "minimum": 0, "description": "Frame serial at which the GPU timings arrived."},
			"passes": {"type": "array", "items": {"type": "object", "properties": {
				"name": {"type": "string"}, "ms": {"type": "number"}
			}, "required": ["name", "ms"]}}
		}, "required": ["resolved", "frameMs", "arrival", "passes"]},
		"memory": {"type": "object", "properties": {
			"privateBytes": {"type": "integer", "minimum": 0},
			"workingSetBytes": {"type": "integer", "minimum": 0},
			"categories": {"type": "array", "items": {"type": "object", "properties": {
				"name": {"type": "string"}, "bytes": {"type": "integer", "minimum": 0}, "count": {"type": "integer", "minimum": 0}
			}, "required": ["name", "bytes", "count"]}}
		}, "required": ["privateBytes", "workingSetBytes", "categories"]},
		"threads": {"type": "array", "items": {"type": "object", "properties": {
			"id": {"type": "integer", "minimum": 0},
			"name": {"type": "string"},
			"events": {"type": "integer", "minimum": 0},
			"callTree": {"$ref": "#/$defs/profilerCallTree"}
		}, "required": ["id", "name", "events", "callTree"]}},
		"callTree": {"$ref": "#/$defs/profilerCallTree"}
	  }, "required": ["serial", "cpuMs", "gpu", "memory", "threads", "callTree"]})json",
	  R"json([{"code": -32000, "when": "source is \"file\" and nothing is loaded, the recording is empty, or the frame is not in it"}])json" },
};

std::string PathToUtf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::filesystem::path Utf8ToPath(const std::string& text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

Json SeriesToJson(const profiler::SeriesSummary& series){
	return Json{ { "avg", series.avg }, { "p50", series.p50 }, { "p95", series.p95 }, { "max", series.max }, { "samples", series.samples } };
}

Json RecordingStatus(const profiler::ProfilerRecording& recording){
	const profiler::RecordingSummary summary = profiler::SummarizeRecording(recording);
	return Json{
		{ "frames", recording.FrameCount() },
		{ "capacity", recording.Capacity() },
		{ "firstSerial", recording.Empty() ? 0 : recording.Frames().front().serial },
		{ "lastSerial", recording.Empty() ? 0 : recording.Frames().back().serial },
		{ "cpuFrameMs", SeriesToJson(summary.cpuFrame) },
		{ "cpuUpdateMs", SeriesToJson(summary.cpuUpdate) },
		{ "cpuRenderMs", SeriesToJson(summary.cpuRender) },
		{ "cpuPresentMs", SeriesToJson(summary.cpuPresent) },
		{ "gpuFrameMs", SeriesToJson(summary.gpuFrame) },
	};
}

Json CallTreeToJson(const profiler::ProfilerRecording& recording, const profiler::CallTreeNode& node, int depthLimit){
	Json children = Json::array();
	if(depthLimit > 0){
		for(const profiler::CallTreeNode& child : node.children) children.push_back(CallTreeToJson(recording, child, depthLimit - 1));
	}
	return Json{
		{ "name", node.name == profiler::kInvalidName ? std::string("(root)") : recording.Name(node.name) },
		{ "totalMs", node.totalMs }, { "selfMs", node.selfMs }, { "calls", node.calls }, { "children", std::move(children) },
	};
}

// params は Schema で型検証済み。絶対パスかどうかだけここで確認する。
std::optional<MethodResult> ReadAbsolutePath(const Json& params, std::filesystem::path& out){
	out = Utf8ToPath(params["path"].get<std::string>());
	if(!out.is_absolute()) return MethodResult::InvalidParams("params.path must be absolute");
	return std::nullopt;
}

MethodResult FrameDetail(profiler::FrameProfiler& engineProfiler, const Json& params){
	const bool file = params.value("source", std::string("live")) == "file";
	if(file && !engineProfiler.HasLoaded()) return MethodResult::AppError("no recording loaded (profiler.load)");
	const profiler::ProfilerRecording& recording = file ? engineProfiler.Loaded() : engineProfiler.Live();
	if(recording.Empty()) return MethodResult::AppError("the recording is empty");
	const std::uint64_t serial = params.contains("serial") ? params["serial"].get<std::uint64_t>() : recording.Frames().back().serial;
	const profiler::ProfilerFrame* frame = recording.FindFrame(serial);
	if(!frame) return MethodResult::AppError("frame " + std::to_string(serial) + " is not in the recording");
	const int depth = (std::max)(0, params.value("depth", 3));

	Json threads = Json::array();
	profiler::CallTreeBuilder all;
	for(const profiler::ProfilerThreadTrack& track : frame->threads){
		all.Add(track.events);
		threads.push_back(Json{ { "id", track.threadId }, { "name", track.name }, { "events", track.events.size() },
			{ "callTree", CallTreeToJson(recording, profiler::BuildCallTree(track.events), depth) } });
	}
	Json passes = Json::array();
	for(const profiler::ProfilerGpuPass& pass : frame->gpuPasses) passes.push_back(Json{ { "name", recording.Name(pass.name) }, { "ms", pass.ms } });
	Json memory = Json::array();
	if(const auto* categories = recording.LatestMemoryAtOrBefore(frame->serial)){
		for(const profiler::ProfilerMemoryCategory& category : *categories){
			memory.push_back(Json{ { "name", category.name }, { "bytes", category.bytes }, { "count", category.count } });
		}
	}
	return MethodResult::Ok(Json{
		{ "serial", frame->serial },
		{ "cpuMs", Json{ { "frame", frame->cpu.FrameMs() }, { "update", frame->cpu.updateMs }, { "render", frame->cpu.RenderMs() },
			{ "present", frame->cpu.presentMs }, { "framePacingWait", frame->cpu.framePacingWaitMs }, { "drawTotal", frame->cpu.drawTotalMs } } },
		{ "gpu", Json{ { "resolved", frame->gpuResolved }, { "frameMs", frame->gpuFrameMs }, { "arrival", frame->gpuArrivalSerial }, { "passes", std::move(passes) } } },
		{ "memory", Json{ { "privateBytes", frame->processPrivateBytes }, { "workingSetBytes", frame->processWorkingSetBytes }, { "categories", std::move(memory) } } },
		{ "threads", std::move(threads) },
		{ "callTree", CallTreeToJson(recording, all.Build(), depth) },
	});
}

std::optional<MethodResult> DispatchProfilerGroup(const AutomationContext&, const std::string& method, const Json& params){
	profiler::FrameProfiler& engineProfiler = profiler::EngineProfiler();

	if(method == "profiler.start"){
		if(params.contains("capacity")) engineProfiler.SetCapacity(params["capacity"].get<std::size_t>());
		const bool clear = params.value("clear", true);
		if(params.contains("frames")){
			std::filesystem::path savePath;
			if(params.contains("path")){
				if(std::optional<MethodResult> error = ReadAbsolutePath(params, savePath)) return std::move(*error);
			}
			engineProfiler.RecordFrames(params["frames"].get<std::uint64_t>(), savePath, clear);
		} else{
			engineProfiler.StartRecording(clear);
		}
		return MethodResult::Ok(Json{ { "recording", true }, { "capacity", engineProfiler.Capacity() },
			{ "autoStopAfter", engineProfiler.FramesUntilAutoStop() } });
	}
	if(method == "profiler.stop"){
		engineProfiler.StopRecording();
		Json status = RecordingStatus(engineProfiler.Live());
		status["recording"] = false;
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.status"){
		Json status = RecordingStatus(engineProfiler.Live());
		status["recording"] = engineProfiler.IsRecording();
		status["autoStopAfter"] = engineProfiler.FramesUntilAutoStop();
		status["hasLoaded"] = engineProfiler.HasLoaded();
		if(engineProfiler.HasLoaded()) status["loaded"] = RecordingStatus(engineProfiler.Loaded());
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.save" || method == "profiler.load"){
		const bool save = method == "profiler.save";
		std::filesystem::path path;
		if(std::optional<MethodResult> error = ReadAbsolutePath(params, path)) return std::move(*error);
		std::string message;
		if(save ? !engineProfiler.Save(path, &message) : !engineProfiler.Load(path, &message)){
			return MethodResult::AppError(std::string(save ? "save failed: " : "load failed: ") + message);
		}
		Json status = RecordingStatus(save ? engineProfiler.Live() : engineProfiler.Loaded());
		status["path"] = PathToUtf8(path);
		return MethodResult::Ok(std::move(status));
	}
	if(method == "profiler.frame") return FrameDetail(engineProfiler, params);
	return std::nullopt;
}

const MethodGroupRegistration kProfilerGroup({ "profiler", 50, kProfilerMethods, &DispatchProfilerGroup, kProfilerDefs });

} // namespace
} // namespace automation
