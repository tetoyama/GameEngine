// =======================================================================
//
// CrashReporter.h
//
// ゲームモード (書き出したゲーム) 用のログファイルとクラッシュダンプ。
//   <UserData>/Logs/Player.log, Player-prev.log (前回)
//   <UserData>/Crashes/<日時>.dmp (新しい 5 件だけ残す)
// どこへも送信しない。プレイヤーが不具合報告に添付するためのファイル。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <memory>
#include <string>

class ILogSink;

namespace game {

// ログファイルを開いて Sink を返す (開けなければ nullptr)。
std::shared_ptr<ILogSink> OpenPlayerLog(const std::filesystem::path& logDirectory);

// 未処理例外・abort・std::terminate で minidump を書く。showDialog なら保存先を知らせる。
void InstallCrashReporter(const std::filesystem::path& crashDirectory, bool showDialog, const std::wstring& gameName);

} // namespace game
