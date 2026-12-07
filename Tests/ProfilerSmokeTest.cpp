// Profiler smoke test (ISSUE-073): hierarchical markers across threads, the frame ring buffer,
// late GPU result attachment, call tree (total / self / calls, sibling merge, orphan events),
// the perf-report compatible CPU definitions and summaries, JSON save / load round trip, and
// auto-stop + auto-save of FrameProfiler::RecordFrames.
// Header only: no engine, no D3D11.
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test ProfilerSmokeTest

#include "Diagnostics/Profiler/FrameProfiler.h"
#include "Diagnostics/Profiler/ProfilerMarkers.h"
#include "Diagnostics/Profiler/ProfilerRecording.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace profiler;

namespace {

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

bool Near(double a, double b, double epsilon = 1e-9){
	const bool near = std::fabs(a - b) <= epsilon;
	if(!near) std::fprintf(stderr, "  %.9f != %.9f\n", a, b);
	return near;
}

const CallTreeNode* FindChild(const CallTreeNode& node, const ProfilerRecording& recording, const std::string& name){
	for(const CallTreeNode& child : node.children){
		if(recording.Name(child.name) == name) return &child;
	}
	return nullptr;
}

void SpinFor(std::chrono::microseconds duration){
	const auto end = std::chrono::steady_clock::now() + duration;
	while(std::chrono::steady_clock::now() < end){}
}

// ------------------------------------------------------------------ markers

void TestMarkersOffByDefault(){
	MarkerCollector& collector = MarkerCollector::Instance();
	collector.SetCapturing(false);
	collector.DiscardPending();
	{
		PROFILE_SCOPE("NotRecorded");
		PROFILE_SCOPE_DYNAMIC(std::string("AlsoNotRecorded"));
	}
	CHECK(collector.Drain().empty());
}

void TestMarkerNestingAndThreads(){
	MarkerCollector& collector = MarkerCollector::Instance();
	collector.DiscardPending();
	collector.SetCapturing(true);
	SetCurrentThreadName("Main");
	{
		PROFILE_SCOPE("Outer");
		{
			PROFILE_SCOPE("Inner");
			SpinFor(std::chrono::microseconds(200));
		}
		{
			const std::string dynamic = "Dyn" + std::to_string(7);
			PROFILE_SCOPE_DYNAMIC(dynamic);
		}
	}
	std::thread worker([]{
		SetCurrentThreadName("Worker 0");
		PROFILE_SCOPE("WorkerJob");
	});
	worker.join();
	collector.SetCapturing(false);

	std::vector<RawThreadEvents> threads = collector.Drain();
	CHECK(threads.size() == 2);
	const RawThreadEvents* main = nullptr;
	const RawThreadEvents* other = nullptr;
	for(const RawThreadEvents& thread : threads){
		if(thread.name == "Main") main = &thread;
		if(thread.name == "Worker 0") other = &thread;
	}
	CHECK(main && other);
	CHECK(main->events.size() == 3);
	// 完了順: Inner, Dyn7, Outer。
	CHECK(std::string(main->events[0].name) == "Inner" && main->events[0].depth == 1);
	CHECK(std::string(main->events[1].name) == "Dyn7" && main->events[1].depth == 1);
	CHECK(std::string(main->events[2].name) == "Outer" && main->events[2].depth == 0);
	CHECK(main->events[2].beginNs <= main->events[0].beginNs);
	CHECK(main->events[2].endNs >= main->events[1].endNs);
	CHECK(other->events.size() == 1 && other->events[0].depth == 0);
	// Intern は同じ文字列に同じポインタを返す。
	CHECK(collector.Intern("Dyn7") == main->events[1].name);
	CHECK(collector.Drain().empty());
}

// ------------------------------------------------------------------ call tree

ProfilerEvent Event(ProfilerRecording& recording, const char* name, std::uint32_t depth, double start, double end){
	return ProfilerEvent{ recording.InternName(name), depth, start, end };
}

void TestCallTree(){
	ProfilerRecording recording;
	// Frame: Update(0-10){ Physics(1-4), Scripts(4-9){ Player(5-6), Enemy(6-8) } }, Render(10-15){ Physics(11-12) }
	// Scripts は2回呼ばれる (4-9 と 9-9.5) → 同じ Node にまとまる。
	std::vector<ProfilerEvent> events = {
		Event(recording, "Physics", 1, 1.0, 4.0),
		Event(recording, "Player", 2, 5.0, 6.0),
		Event(recording, "Enemy", 2, 6.0, 8.0),
		Event(recording, "Scripts", 1, 4.0, 9.0),
		Event(recording, "Scripts", 1, 9.0, 9.5),
		Event(recording, "Update", 0, 0.0, 10.0),
		Event(recording, "Physics", 1, 11.0, 12.0),
		Event(recording, "Render", 0, 10.0, 15.0),
	};
	const CallTreeNode root = BuildCallTree(events);
	CHECK(Near(root.totalMs, 15.0));
	CHECK(root.children.size() == 2);
	// 重い順。
	CHECK(recording.Name(root.children[0].name) == "Update");
	CHECK(recording.Name(root.children[1].name) == "Render");

	const CallTreeNode* update = FindChild(root, recording, "Update");
	CHECK(update && update->calls == 1);
	CHECK(Near(update->totalMs, 10.0));
	CHECK(Near(update->selfMs, 10.0 - 3.0 - 5.5));
	const CallTreeNode* scripts = FindChild(*update, recording, "Scripts");
	CHECK(scripts && scripts->calls == 2);
	CHECK(Near(scripts->totalMs, 5.5));
	CHECK(Near(scripts->selfMs, 5.5 - 3.0));
	CHECK(FindChild(*scripts, recording, "Player") && FindChild(*scripts, recording, "Enemy"));
	const CallTreeNode* render = FindChild(root, recording, "Render");
	CHECK(render && Near(render->selfMs, 4.0));
	// Render の下の Physics は Update の下の Physics とは別 Node。
	const CallTreeNode* renderPhysics = FindChild(*render, recording, "Physics");
	CHECK(renderPhysics && Near(renderPhysics->totalMs, 1.0));

	// Flat 集計: Physics は2か所の合計。
	std::map<std::uint32_t, FlatProfileEntry> flat;
	FlattenCallTree(root, flat);
	CHECK(Near(flat[recording.InternName("Physics")].totalMs, 4.0));
	CHECK(flat[recording.InternName("Physics")].calls == 2);

	// 複数 Frame を合算すると total / calls が倍になる。
	CallTreeBuilder builder;
	builder.Add(events);
	builder.Add(events);
	const CallTreeNode twice = builder.Build();
	CHECK(Near(twice.totalMs, 30.0));
	CHECK(twice.calls == 2);
	const CallTreeNode* update2 = FindChild(twice, recording, "Update");
	CHECK(update2 && update2->calls == 2 && Near(update2->totalMs, 20.0));

	// 親が記録されていない子 (記録開始前に開いた Scope の中身) は root 直下へ付ける。
	std::vector<ProfilerEvent> orphan = { Event(recording, "Late", 3, 1.0, 2.0), Event(recording, "Top", 0, 3.0, 4.0) };
	const CallTreeNode orphanTree = BuildCallTree(orphan);
	CHECK(orphanTree.children.size() == 2);
	CHECK(FindChild(orphanTree, recording, "Late") && FindChild(orphanTree, recording, "Top"));

	// 同じ深さでも時間的に親の外にある Event は親の子にしない。
	std::vector<ProfilerEvent> disjoint = {
		Event(recording, "A", 0, 0.0, 1.0),
		Event(recording, "Child", 1, 2.0, 3.0),   // A の終了後 → root 直下
	};
	const CallTreeNode disjointTree = BuildCallTree(disjoint);
	CHECK(disjointTree.children.size() == 2);
}

// ------------------------------------------------------------------ ring buffer + gpu

ProfilerCpuTiming MakeCpu(double base){
	ProfilerCpuTiming cpu;
	cpu.updateMs = base;
	cpu.framePacingWaitMs = 0.5;
	cpu.frameSetupMs = 0.25;
	cpu.imguiBeginMs = 0.125;
	cpu.renderScheduleMs = base * 2.0;
	cpu.debugDrawMs = 0.0625;
	cpu.editorUIBuildMs = 1.0;
	cpu.imguiRenderMs = 0.5;
	cpu.presentMs = 0.75;
	cpu.drawTotalMs = 0.5 + 0.25 + 0.125 + base * 2.0 + 0.0625 + 1.0 + 0.5 + 0.75 + 0.03125;
	return cpu;
}

GpuFrameTimingResult MakeGpu(std::uint64_t serial, double ms){
	GpuFrameTimingResult result;
	result.frameSerial = serial;
	result.status = GpuFrameTimingStatus::Resolved;
	result.seconds = ms / 1000.0;
	result.passSeconds[static_cast<std::size_t>(GpuPassTimingScope::PlayerGBuffer)] = ms * 0.25 / 1000.0;
	result.resolvedPassMask = GpuPassTimingBit(GpuPassTimingScope::PlayerGBuffer);
	result.namedPasses.push_back({ "Player/Lighting", ms * 0.5 / 1000.0, true });
	result.namedPasses.push_back({ "Player/Invalid", 1.0, false });
	return result;
}

void TestPerfReportDefinitions(){
	const ProfilerCpuTiming cpu = MakeCpu(2.0);
	// LaunchDiagnostics: cpuFrameMs = (update + total - framePacingWait)
	CHECK(Near(cpu.FrameMs(), 2.0 + cpu.drawTotalMs - 0.5));
	// render = frameSetup + imguiBegin + renderSchedule + debugDraw + editorUIBuild + imguiRender
	CHECK(Near(cpu.RenderMs(), 0.25 + 0.125 + 4.0 + 0.0625 + 1.0 + 0.5));

	// Percentile は perf report と同じ (ceil(p*n)-1)。
	const SeriesSummary summary = Summarize({ 5.0, 1.0, 4.0, 2.0, 3.0 });
	CHECK(summary.samples == 5 && Near(summary.avg, 3.0) && Near(summary.max, 5.0));
	CHECK(Near(summary.p50, 3.0) && Near(summary.p95, 5.0));
}

void TestFrameProfilerRing(){
	FrameProfiler profiler;
	profiler.SetCapacity(4);
	int memoryCalls = 0;
	int categoryCalls = 0;
	profiler.SetMemorySampler([&](ProfilerMemorySample& sample, bool categories){
		++memoryCalls;
		sample.processPrivateBytes = 1000;
		sample.processWorkingSetBytes = 2000;
		if(categories){
			++categoryCalls;
			sample.categories.push_back({ "Textures", 4096, 3 });
		}
	}, 3);

	// 記録していない時は何も残らない。
	profiler.BeginFrame(1);
	profiler.EndFrame(MakeCpu(1.0));
	CHECK(profiler.Live().Empty());
	CHECK(memoryCalls == 0);

	profiler.StartRecording();
	CHECK(MarkerCollector::Instance().IsCapturing());
	for(std::uint64_t serial = 10; serial < 16; ++serial){
		profiler.BeginFrame(serial);
		{
			PROFILE_SCOPE("Frame");
			PROFILE_SCOPE("Update");
		}
		// 2 Frame 遅れて GPU 結果が届く。
		if(serial >= 12) profiler.SubmitGpuResults({ MakeGpu(serial - 2, 4.0 + static_cast<double>(serial)) }, serial);
		profiler.EndFrame(MakeCpu(static_cast<double>(serial)));
	}
	const ProfilerRecording& live = profiler.Live();
	// 容量 4 → serial 12..15 だけ残る。
	CHECK(live.FrameCount() == 4);
	CHECK(live.TotalPushed() == 6);
	CHECK(live.Frames().front().serial == 12 && live.Frames().back().serial == 15);
	CHECK(live.FindFrame(11) == nullptr);
	const ProfilerFrame* frame12 = live.FindFrame(12);
	CHECK(frame12);
	// serial 12 の GPU は serial 14 で届いた。
	CHECK(frame12->gpuResolved && Near(frame12->gpuFrameMs, 18.0) && frame12->gpuArrivalSerial == 14);
	CHECK(frame12->gpuPasses.size() == 2);   // 固定 Scope 1つ + 有効な Named Pass 1つ
	CHECK(live.Name(frame12->gpuPasses[0].name) == "Player GBuffer");
	CHECK(Near(frame12->gpuPasses[0].ms, 4.5));
	CHECK(live.Name(frame12->gpuPasses[1].name) == "Player/Lighting");
	CHECK(!live.FindFrame(14)->gpuResolved);   // まだ届いていない
	// Thread / Marker。
	CHECK(frame12->threads.size() == 1);
	CHECK(frame12->threads[0].events.size() == 2);
	CHECK(live.Name(frame12->threads[0].events[0].name) == "Frame");   // 開始時刻順に並べ直されている
	CHECK(frame12->threads[0].events[1].depth == 1);
	CHECK(frame12->threads[0].events[0].startMs >= 0.0);
	// メモリ: プロセス全体は毎 Frame、分類別は 3 Frame ごと (最初の Frame を含む)。
	CHECK(memoryCalls == 6);
	CHECK(categoryCalls == 2);
	CHECK(frame12->processPrivateBytes == 1000);
	const auto* memory = live.LatestMemoryAtOrBefore(15);
	CHECK(memory && memory->size() == 1 && (*memory)[0].name == "Textures");

	// Pause: 止めた後の Frame は記録しないが、遅れて届く GPU 結果は記録済み Frame に入る。
	profiler.StopRecording();
	CHECK(!MarkerCollector::Instance().IsCapturing());
	profiler.BeginFrame(16);
	profiler.SubmitGpuResults({ MakeGpu(14, 9.0) }, 16);
	profiler.EndFrame(MakeCpu(16.0));
	CHECK(live.FrameCount() == 4 && live.Frames().back().serial == 15);
	CHECK(live.FindFrame(14)->gpuResolved && Near(live.FindFrame(14)->gpuFrameMs, 9.0));

	// Summary: serial 13..15 の CPU と arrival 14..16 の GPU。
	const RecordingSummary summary = SummarizeRecording(live, 13, 15, 14, 16);
	CHECK(summary.cpuFrame.samples == 3 && summary.firstSerial == 13 && summary.lastSerial == 15);
	CHECK(Near(summary.cpuUpdate.avg, 14.0));
	CHECK(Near(summary.cpuFrame.avg, (MakeCpu(13).FrameMs() + MakeCpu(14).FrameMs() + MakeCpu(15).FrameMs()) / 3.0));
	CHECK(summary.gpuFrame.samples == 3);   // 12 (arrival 14), 13 (15), 14 (16)
	CHECK(Near(summary.gpuFrame.avg, (18.0 + 19.0 + 9.0) / 3.0));

	// 容量を縮めると古い方から捨てる。
	profiler.SetCapacity(2);
	CHECK(live.FrameCount() == 2 && live.Frames().front().serial == 14);
}

// ------------------------------------------------------------------ save / load

void TestSaveLoadRoundTrip(){
	FrameProfiler profiler;
	profiler.SetCapacity(16);
	profiler.SetMemorySampler([](ProfilerMemorySample& sample, bool categories){
		sample.processPrivateBytes = 123456789ull;
		sample.processWorkingSetBytes = 987654321ull;
		if(categories) sample.categories = { { "Textures", 1ull << 33, 12 }, { "Meshes", 777, 2 } };
	}, 1);
	profiler.StartRecording();
	for(std::uint64_t serial = 100; serial < 105; ++serial){
		profiler.BeginFrame(serial);
		{
			PROFILE_SCOPE("Frame");
			{ PROFILE_SCOPE_DYNAMIC(std::string("Task \"quoted\" \xE6\x97\xA5\xE6\x9C\xAC")); }
		}
		std::thread([]{ SetCurrentThreadName("Job Worker 1"); PROFILE_SCOPE("Job"); }).join();
		profiler.SubmitGpuResults({ MakeGpu(serial, 1.0 / 3.0 + static_cast<double>(serial)) }, serial);
		profiler.EndFrame(MakeCpu(1.0 / 7.0 + static_cast<double>(serial)));
	}
	profiler.StopRecording();

	const std::string text = SaveRecordingJsonString(profiler.Live());
	ProfilerRecording loaded;
	std::string error;
	CHECK(LoadRecordingJsonString(text, loaded, &error));
	const ProfilerRecording& original = profiler.Live();
	CHECK(loaded.FrameCount() == original.FrameCount());
	CHECK(loaded.Capacity() == original.Capacity());
	for(std::size_t i = 0; i < original.FrameCount(); ++i){
		const ProfilerFrame& a = original.Frames()[i];
		const ProfilerFrame& b = loaded.Frames()[i];
		CHECK(a.serial == b.serial);
		// double は完全に一致する (最短往復表現)。
		CHECK(a.cpu.FrameMs() == b.cpu.FrameMs());
		CHECK(a.cpu.updateMs == b.cpu.updateMs && a.cpu.drawTotalMs == b.cpu.drawTotalMs);
		CHECK(a.startMs == b.startMs && a.wallMs == b.wallMs);
		CHECK(a.gpuResolved == b.gpuResolved && a.gpuFrameMs == b.gpuFrameMs && a.gpuArrivalSerial == b.gpuArrivalSerial);
		CHECK(a.gpuPasses.size() == b.gpuPasses.size());
		for(std::size_t p = 0; p < a.gpuPasses.size(); ++p){
			CHECK(original.Name(a.gpuPasses[p].name) == loaded.Name(b.gpuPasses[p].name));
			CHECK(a.gpuPasses[p].ms == b.gpuPasses[p].ms);
		}
		CHECK(a.processPrivateBytes == b.processPrivateBytes && a.processWorkingSetBytes == b.processWorkingSetBytes);
		CHECK(a.memory.size() == b.memory.size());
		for(std::size_t m = 0; m < a.memory.size(); ++m){
			CHECK(a.memory[m].name == b.memory[m].name && a.memory[m].bytes == b.memory[m].bytes && a.memory[m].count == b.memory[m].count);
		}
		CHECK(a.threads.size() == b.threads.size() && a.threads.size() == 2);
		for(std::size_t t = 0; t < a.threads.size(); ++t){
			CHECK(a.threads[t].name == b.threads[t].name && a.threads[t].threadId == b.threads[t].threadId);
			CHECK(a.threads[t].events.size() == b.threads[t].events.size());
			for(std::size_t e = 0; e < a.threads[t].events.size(); ++e){
				const ProfilerEvent& x = a.threads[t].events[e];
				const ProfilerEvent& y = b.threads[t].events[e];
				CHECK(original.Name(x.name) == loaded.Name(y.name));
				CHECK(x.depth == y.depth && x.startMs == y.startMs && x.endMs == y.endMs);
			}
		}
	}
	// 集計も一致する。
	const RecordingSummary s1 = SummarizeRecording(original);
	const RecordingSummary s2 = SummarizeRecording(loaded);
	CHECK(s1.cpuFrame.avg == s2.cpuFrame.avg && s1.gpuFrame.avg == s2.gpuFrame.avg && s1.cpuFrame.p95 == s2.cpuFrame.p95);
	// 読み戻した記録から作る Call Tree も同じ。
	const CallTreeNode treeA = BuildCallTree(original.Frames()[0].threads[0].events);
	const CallTreeNode treeB = BuildCallTree(loaded.Frames()[0].threads[0].events);
	CHECK(treeA.children.size() == 1 && treeB.children.size() == 1);
	CHECK(loaded.Name(treeB.children[0].name) == "Frame");
	CHECK(treeA.children[0].totalMs == treeB.children[0].totalMs);
	CHECK(treeB.children[0].children.size() == 1);
	CHECK(loaded.Name(treeB.children[0].children[0].name) == "Task \"quoted\" \xE6\x97\xA5\xE6\x9C\xAC");

	// File 経由 + FrameProfiler::Load。
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "GameEngineProfilerSmokeTest.json";
	CHECK(profiler.Save(path, &error));
	CHECK(profiler.Load(path, &error));
	CHECK(profiler.HasLoaded() && profiler.Loaded().FrameCount() == original.FrameCount());
	std::filesystem::remove(path);

	// 壊れた入力。
	ProfilerRecording bad;
	CHECK(!LoadRecordingJsonString("{not json", bad, &error));
	CHECK(!LoadRecordingJsonString("{\"format\":\"Other\",\"version\":1}", bad, &error));
	CHECK(!LoadRecordingJsonString("{\"format\":\"GameEngineProfilerRecording\",\"version\":99,\"names\":[],\"frames\":[]}", bad, &error));
	CHECK(!LoadRecordingJsonString(
		"{\"format\":\"GameEngineProfilerRecording\",\"version\":1,\"names\":[],\"frames\":["
		"{\"serial\":5,\"cpu\":{}},{\"serial\":5,\"cpu\":{}}]}", bad, &error));
	CHECK(LoadRecordingJsonString(
		"{\"format\":\"GameEngineProfilerRecording\",\"version\":1,\"names\":[],\"frames\":["
		"{\"serial\":5,\"cpu\":{\"update\":1.5}}]}", bad, &error));
	CHECK(bad.FrameCount() == 1 && Near(bad.Frames()[0].cpu.updateMs, 1.5));
}

void TestRecordFramesAutoStop(){
	FrameProfiler profiler;
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "GameEngineProfilerSmokeAuto.json";
	std::filesystem::remove(path);
	bool saved = false;
	profiler.SetAutoSaveCallback([&](const std::filesystem::path& savedPath, bool ok, const std::string&){
		saved = ok && savedPath == path;
	});
	profiler.RecordFrames(3, path);
	for(std::uint64_t serial = 1; serial <= 5; ++serial){
		profiler.BeginFrame(serial);
		profiler.EndFrame(MakeCpu(1.0));
	}
	CHECK(!profiler.IsRecording());
	CHECK(profiler.Live().FrameCount() == 3);
	CHECK(profiler.Live().Frames().back().serial == 3);
	CHECK(saved && profiler.LastAutoSaveOk());
	ProfilerRecording loaded;
	std::string error;
	CHECK(LoadRecordingFile(path, loaded, &error));
	CHECK(loaded.FrameCount() == 3);
	std::filesystem::remove(path);

	// Pause → 再開 (clear = false) は続きに追記する。
	profiler.StartRecording(false);
	profiler.BeginFrame(6);
	profiler.EndFrame(MakeCpu(1.0));
	profiler.StopRecording();
	CHECK(profiler.Live().FrameCount() == 4 && profiler.Live().Frames().back().serial == 6);
}

} // namespace

int main(){
	TestMarkersOffByDefault();
	TestMarkerNestingAndThreads();
	TestCallTree();
	TestPerfReportDefinitions();
	TestFrameProfilerRing();
	TestSaveLoadRoundTrip();
	TestRecordFramesAutoStop();
	std::printf("ProfilerSmokeTest: all checks passed\n");
	return 0;
}
