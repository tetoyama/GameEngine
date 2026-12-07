// =======================================================================
//
// LaunchDiagnostics.h
//
// 自動検証用の起動オプション診断 (Tools/Verify/Invoke-EngineCheck.ps1 から使う)。
//
//   --capture-frame <n> --capture-path <file.png> [--capture-view final|editor|player]
//       n Frame目の描画結果をPNGへ書き出す。final = Present直前のSwapChain backbuffer、
//       editor / player = 各Viewの最終ターゲット (PostEffect後)。--hidden でも動作する。
//   --perf-report <file.json> [--perf-frames <n>] [--perf-warmup <n>]
//       warm-up後のn Frameについて、Pass別GPU時間 (avg/p95)、CPU時間、パイプライン統計、
//       ピークメモリ / VRAM を集計してJSONへ書き出す。起動の内訳 (StartupTimeline) も "startup" に入れる。
//   --startup-report <file.json>
//       起動の内訳 (Diagnostics/StartupTimeline.h) を最初の interactive Frame の直後に書き出す。
//
// Engine::Run から BeforePresent() を毎Frame1回呼ぶだけで、Renderer側には手を入れない。
// (Render系セッションが並行してRendererを編集するため、依存はこのファイルに閉じ込める)
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Graphics/GpuFrameTiming.h"

class GraphicsContext;
class SceneManager;
struct DrawTimingBreakdown;
namespace project { struct ProjectLaunchOptions; }

namespace diagnostics {

class LaunchDiagnostics {
public:
	explicit LaunchDiagnostics(const project::ProjectLaunchOptions& options);
	~LaunchDiagnostics();
	LaunchDiagnostics(const LaunchDiagnostics&) = delete;
	LaunchDiagnostics& operator=(const LaunchDiagnostics&) = delete;

	// 何も要求されていなければ BeforePresent は即座に戻る。
	bool Enabled() const noexcept;
	// 要求された診断がすべて書き出し済み (失敗も含む)。Engine はこれで早期終了してよい。
	bool Completed() const noexcept;
	// perf計測中 (warm-up含む) は hidden の60fps制限を外す。GPUクロックが待機で上下して計測がぶれるため。
	bool WantsUncappedFrames() const noexcept;

	// Present直前 (ImGui描画とGPU Timing EndFrameの後) に毎Frame呼ぶ。frameIndex は1始まり。
	void BeforePresent(
		std::uint64_t frameIndex,
		GraphicsContext& graphics,
		SceneManager* scenes,
		const std::vector<GpuFrameTimingResult>& resolvedGpuTimings,
		const DrawTimingBreakdown& previousFrameTiming);

	// 指定Viewの現在の出力をPNGへ書く (Automation の capture.view からも使う)。
	// view: "final" (SwapChain backbuffer) / "player" / "editor"。成功時 summary に寸法と形式。
	static bool CaptureView(GraphicsContext& graphics, SceneManager* scenes, const std::string& view,
		const std::filesystem::path& path, std::string* summary, std::string* error);

	// `--scene` の検証。ファイルが無ければ [diagnostics] に失敗を出して false (Engine は既定Sceneで続行)。
	static bool CheckStartScene(const std::string& scenePath);

	// 起動完了 (Scene 読み込み後の最初の Frame を Present した直後) に Engine が 1 回呼ぶ。
	// StartupTimeline は呼び出し側で Freeze 済み。--startup-report が無ければ何もしない。
	void OnStartupInteractive();

	// 終了時、計測途中でも集計済みFrameでレポートを書く (早期終了・タイムアウト対策)。
	void Finish(GraphicsContext* graphics);

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};

} // namespace diagnostics
