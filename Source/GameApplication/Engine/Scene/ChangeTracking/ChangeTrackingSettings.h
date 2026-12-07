// =======================================================================
//
// ChangeTrackingSettings.h
//
// ISSUE-052: Transform変更検知と描画パケット・Boundsの差分更新の動作モード。
//
//   --render-change-tracking on      差分更新 (既定)
//   --render-change-tracking off     毎Frame全件を作り直す (ISSUE-052以前と同じ処理)。
//                                    差分更新の取りこぼしを疑うときの安全側Fallback
//   --render-change-tracking verify  差分更新を使い、同じFrameで全件版も作って比較する。
//                                    不一致は perf counter "render.changeTracking.mismatches"
//                                    と stderr の "[change-tracking] mismatch" 行に出る
//
// Editorの RenderSystem 設定画面からも切り替えられる (SetMode)。
//
// =======================================================================
#pragma once

#include <cstdint>

namespace ChangeTracking {

enum class Mode : std::uint8_t {
	Incremental = 0,
	FullRebuild,
	Verify
};

// 初回呼び出し時に起動引数を読む。以後はSetModeの値。
Mode GetMode() noexcept;
void SetMode(Mode mode) noexcept;
const char* ModeName(Mode mode) noexcept;

// 差分更新を使うか (Incremental / Verify)。
inline bool Enabled() noexcept {
	return GetMode() != Mode::FullRebuild;
}

inline bool VerifyEnabled() noexcept {
	return GetMode() == Mode::Verify;
}

// Verifyで見つかった不一致を数え、最初の数件だけstderrへ出す。
void ReportMismatch(const char* where, const char* detail) noexcept;
std::uint64_t MismatchCount() noexcept;

} // namespace ChangeTracking
