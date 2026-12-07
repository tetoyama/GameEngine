// =======================================================================
//
// StartupTimeline.h
//
// 起動時間の計測 (ISSUE-095)。時刻はすべて「プロセス生成時刻からの ms」。
// Windows は GetProcessTimes の生成時刻を 0 にするので、DLL ロードや静的初期化 (main より前) も含む。
// それ以外の環境 (Web など) は最初にこのファイルの関数が呼ばれた時刻を 0 にする。
//
//   Scope      入れ子にできる区間 ("module.engine.graphics", "init.imgui" など)。
//   Mark       一度きりの到達点 ("main", "engineInitialized", "firstFrame", "interactive")。
//   SetValue / AddValue
//              Cold / Warm の判断材料 (Shader の再コンパイル数、Asset DB の .meta 生成数、Resource の読み込み数と時間)。
//
// "interactive" (Scene 読み込み完了後に最初の Frame を Present した時点) で Freeze() され、以後の記録は無視される。
// Hot reload や後からの Scene 切り替えで起動の内訳が汚れないようにするため。
// 記録は数十件なので常時有効 (計測しない起動でも mutex 1 回と vector への追加だけ)。
//
// 出力: perf report (--perf-report) の "startup" セクション、--startup-report <json>、
// Freeze 時の 1 行サマリ (SummaryLine)。集計は Tools/Verify/Measure-Startup.ps1。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace diagnostics::startup {

// プロセス生成時刻からの経過 ms。
double NowMs();

// 区間を記録する。入れ子の深さはスレッドごとに数える (JSON の "depth")。
class Scope {
public:
	explicit Scope(std::string_view name);
	~Scope();
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

private:
	int m_index = -1; // Freeze 後や記録不可なら -1
};

// 到達点。同じ名前は最初の 1 回だけ残す。
void Mark(std::string_view name);
// 計測済みの区間を後から足す (startMs / endMs は NowMs() の値)。
void Record(std::string_view name, double startMs, double endMs, int depth = 0);
// 値 (Cold / Warm 判定用のカウンタなど)。
void SetValue(std::string_view key, double value);
void AddValue(std::string_view key, double value);
// 文字列の補足情報 (シーン名など)。
void SetNote(std::string_view key, std::string_view value);

// Resource 読み込み 1 回分 ("resource.<Type>.loads" / ".ms" に加算)。typeName は typeid(T).name() でよい。
void RecordResourceLoad(const char* typeName, double milliseconds);

// 以後の記録を止める。2 回目以降は何もしない。
void Freeze();
bool Frozen();
// 到達点の時刻。未到達なら負値。
double MilestoneMs(std::string_view name);

// "startup" オブジェクトの JSON (indent は 2 段目以降の字下げ)。
std::string ToJson(int indent = 2);
// 1 行サマリ: "startup: interactive 2345 ms (pre-main 120, modules 300, ...) top: init.imgui 400, ..."
std::string SummaryLine();
// {"formatVersion": 1, "startup": {...}} を書く。成功時 true。
bool WriteReport(const std::filesystem::path& path, std::string* error = nullptr);

} // namespace diagnostics::startup
