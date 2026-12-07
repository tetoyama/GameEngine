// =======================================================================
//
// ProfilerWindow.h
//
// 統合 Profiler window (ISSUE-073)。Window > Profiler で開く。
//
//   - Record / Stop (Pause) / Clear、Ring Buffer の長さ (Frame 数)
//   - Frame Strip: 記録中の各 Frame の CPU / GPU 時間。Click で Frame を選ぶ (記録中は最新を追う)
//   - Timeline:  選んだ Frame の Thread ごとの階層 Marker (PROFILE_SCOPE / Scheduler Task / Script)
//   - Call Tree: 選んだ Frame (または全 Frame の平均) の total / self / calls
//   - GPU:       選んだ Frame の Pass 別 GPU 時間 (固定 Scope + Frame Graph Pass)
//   - Memory:    分類別 (Texture / Mesh / ECS / Script / その他 GPU) とプロセス全体
//   - Schedule:  既存の Scheduler Gantt (ScheduleProfilerView) をそのまま表示
//   - Save / Load: 記録を JSON へ保存し、読み込んだ記録を同じ画面で見る (Source: File)
//
// 記録本体は profiler::EngineProfiler() (Diagnostics/Profiler/EngineProfiler.h)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <string>

#include "Editor/InterFace/IEditorUI.h"
#include "Editor/UI/ScheduleProfilerView.h"

namespace profiler { class ProfilerRecording; struct ProfilerFrame; struct CallTreeNode; }

class ProfilerWindow final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override;
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

private:
	void DrawToolbar();
	void DrawSummary(const profiler::ProfilerRecording& recording, const profiler::ProfilerFrame* frame);
	void DrawFrameStrip(const profiler::ProfilerRecording& recording);
	void DrawTimeline(const profiler::ProfilerRecording& recording, const profiler::ProfilerFrame& frame);
	void DrawCallTree(const profiler::ProfilerRecording& recording, const profiler::ProfilerFrame& frame);
	void DrawCallTreeNode(const profiler::ProfilerRecording& recording, const profiler::CallTreeNode& node,
		double scale, double frameMs, int depth);
	void DrawGpu(const profiler::ProfilerRecording& recording, const profiler::ProfilerFrame& frame);
	void DrawMemory(const profiler::ProfilerRecording& recording, const profiler::ProfilerFrame& frame);
	void DrawSchedule();

	const profiler::ProfilerRecording& ActiveRecording() const;

	EditorService* m_editor = nullptr;

	bool m_showFile = false;           // false = Live, true = 読み込んだ File
	bool m_followLatest = true;        // 記録中は最新 Frame を選び続ける
	std::uint64_t m_selectedSerial = 0;
	int m_capacity = 600;
	char m_path[512] = "";

	float m_timelineZoom = 1.0f;
	int m_callTreeThread = -1;         // -1 = 全 Thread
	bool m_callTreeAllFrames = false;  // true = Buffer 内の全 Frame の平均

	std::string m_status;
	bool m_statusIsError = false;

	ScheduleProfilerViewState m_scheduleState;
};
