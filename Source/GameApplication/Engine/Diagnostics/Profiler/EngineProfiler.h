// =======================================================================
//
// EngineProfiler.h
//
// Engine 全体で1つの FrameProfiler と、Engine 固有の接続部分 (ISSUE-073)。
//
//   EngineProfiler()            Editor の Profiler window / Automation (profiler.*) / Engine::Run が共有する
//   ToProfilerCpuTiming()       TimeService の DrawTimingBreakdown → perf report と同じ定義の CPU 内訳
//   InstallEngineMemorySampler  Texture / Mesh / ECS Component / Script / その他 GPU / プロセス全体のメモリ
//   InstallScriptProfilerAPI    SceneContext::scriptProfiler (Script DLL → Engine の Marker)
//   LaunchProfileRecorder       `--profile-record` (perf report の窓に合わせた記録と保存)
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>

#include "Diagnostics/Profiler/FrameProfiler.h"

class GraphicsContext;
class ResourceService;
class SceneManager;
struct SceneContext;
struct DrawTimingBreakdown;
namespace project { struct ProjectLaunchOptions; }

namespace profiler {

FrameProfiler& EngineProfiler();

ProfilerCpuTiming ToProfilerCpuTiming(const DrawTimingBreakdown& timing);

// 引数はどれも nullptr 可 (取れない分類は出さない)。Engine::Run の開始時に1回呼ぶ。
void InstallEngineMemorySampler(GraphicsContext* graphics, ResourceService* resources, SceneManager* scenes);

void InstallScriptProfilerAPI(SceneContext* context);

// `--profile-record` の実行。Engine::Run が毎 Frame 先頭で OnFrameStart(frameIndex) を呼ぶ。
class LaunchProfileRecorder {
public:
	explicit LaunchProfileRecorder(const project::ProjectLaunchOptions& options);

	bool Enabled() const noexcept { return m_enabled; }
	// 記録開始〜保存まで終わったか (要求が無ければ true)。
	bool Completed() const noexcept { return !m_enabled || m_done; }

	void OnFrameStart(std::uint64_t frameIndex);
	// Engine 終了時。記録途中なら止めて保存する。
	void Finish();

private:
	bool m_enabled = false;
	bool m_started = false;
	bool m_done = false;
	std::filesystem::path m_path;
	std::uint64_t m_startFrame = 1;
	std::uint64_t m_frames = 300;
};

} // namespace profiler
