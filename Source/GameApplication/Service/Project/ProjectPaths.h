// =======================================================================
//
// ProjectPaths.h
//
// Engine Root と Project Root を分離するためのパス解決契約。
//
//   Engine Root : GameEngine.exe と Engine同梱資産 (Shader, Editor Icon,
//                 Template Prefab など) を持つディレクトリ。
//   Project Root: Project.geproject と Project固有の Asset/ を持つディレクトリ。
//
// 起動直後に Initialize() を一度だけ呼ぶ。`--project` 未指定時は
// 従来互換として Engine Root == Project Root (= カレントディレクトリ) とする。
//
// 実装: ProjectPaths.cpp (project-paths 担当セッション)
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "ProjectManifest.h"

namespace project {

// メインウィンドウの起動表示モード。
//   Normal     : 従来通り (nCmdShowに従い前面表示)
//   Background : 表示するがアクティブ化せず最背面へ置く (--background)
//   Hidden     : ウィンドウを表示せず描画ループだけ回す (--hidden)
// Normal以外では前面化、終了確認ダイアログ、エラーダイアログ、
// ImGuiのマルチビューポート(別OSウィンドウ)を抑止する。
enum class WindowLaunchMode {
	Normal,
	Background,
	Hidden,
};

struct ProjectLaunchOptions {
	// 空なら従来互換モード。
	std::filesystem::path projectRoot;
	// 空なら実行ファイルの位置から推定する。
	std::filesystem::path engineRoot;

	WindowLaunchMode windowMode = WindowLaunchMode::Normal;
	// 0以外なら指定Frame数 / 秒数経過後に確認なしで正常終了する (--quit-after-frames / --quit-after-seconds)。
	// 自動検証やHub / MCP経由の起動確認用。
	unsigned long long quitAfterFrames = 0;
	double quitAfterSeconds = 0.0;
	// `--autosave-seconds N`: 保存していない編集の写しを取る間隔。負なら既定 (対話起動だけ 60 秒)、0 なら取らない。
	double autosaveSeconds = -1.0;
	// `--disable-module <id>` (複数可)。manifestの上から無効化する。必須Moduleを指定すると起動を中止する。
	// 自動検証でLLM / AgentOS / Audioなど重いModuleを外してメモリを抑える用途。
	std::vector<std::string> disabledModules;
	// `--module-path <dir>` (複数可, ISSUE-104): <EngineRoot>/Modules に加えて External Module を探すディレクトリ
	// (直下の */module.yaml、または <dir>/module.yaml)。解析時に絶対パスへ直す。開発中の Module や自動テスト用。
	std::vector<std::filesystem::path> modulePaths;
	// `--list-module-deployment <out.yaml> [--deploy-target player|portable]` (ISSUE-104):
	// 有効な External Module のうち配布物へ同梱するファイルの一覧を書き出して終了する (Window / Device を作らない)。
	std::filesystem::path moduleDeploymentPath;
	std::string deployTarget = "player";
	// `--export-game <dir>`: Project を配れるゲームのフォルダとして書き出して終了する (Export/GameExporter.h)。
	std::filesystem::path exportGamePath;
	std::string exportConfiguration; // `--export-configuration Release|Debug` (既定 Release)
	bool exportNoBuild = false;      // `--export-no-build`: ビルド済みのものを使う
	bool exportNoCheck = false;      // `--export-no-check`: 書き出したゲームを試しに起動しない

	// `--scene <path>`: 開始Sceneを上書きする (Project manifest / ApplicationConfig より優先)。
	std::string startScene;
	// `--play`: 開始Sceneを再生状態で始める (自動検証用)。非対話起動では 1 Frame = 固定 1 Step で進め、Frame番号で決定的にする。
	bool playOnStart = false;

	// `--game`: Editor を読み込まず、開始Sceneを全画面描画で最初から再生する (書き出したゲームと同じ動作)。
	// 実行ファイルの隣に GameData/Project.geproject があれば、引数なしでも --game --project GameData になる。
	bool gameMode = false;
	// `--user-data <dir>`: セーブ・設定・ログの保存先を変える (自動検証用)。
	std::filesystem::path userDataPath;
	// `--language <code>`: 表示言語 (設定より優先。保存しない)。
	std::string language;
	// `--host` / `--join <address>` (`--net-name <name>`): 始まったらマルチプレイの部屋を開く / 入る。
	// `--net-local`: この PC の中だけで話す (試験用。ファイアウォールの確認が出ない)。
	bool netHost = false, netLocal = false;
	std::string netJoin, netName;
	// `--net-lag <ミリ秒>`: 往復がこれだけ掛かる回線のまねをする (試験用。揺れと 2 % の抜けも付く。両方の側で指定する)。
	int netLag = 0;
	// 非対話起動でも、ウィンドウに届いたマウスで UI を操作する (--window-mouse。Tools/Verify/Test-GameInput.ps1 用)。
	bool windowMouse = false;

	// 自動検証用の診断 (Engine/Diagnostics/LaunchDiagnostics.h)。
	// `--capture-frame <n> --capture-path <png> [--capture-view final|editor|player]`
	unsigned long long captureFrame = 0;
	std::filesystem::path capturePath;
	std::string captureView;
	// `--perf-report <json> [--perf-frames <n>] [--perf-warmup <n>]`
	std::filesystem::path perfReportPath;
	unsigned long long perfFrames = 300;
	unsigned long long perfWarmupFrames = 120;
	// `--startup-report <json>`: 起動の内訳 (Engine/Diagnostics/StartupTimeline.h) を書き、
	// 最初の interactive Frame (Scene 読み込み完了後に Present した Frame) の直後に終了する。
	std::filesystem::path startupReportPath;
	// `--imgui-ini <path>`: 非対話起動で読み込む固定レイアウト (読み込みのみ、保存しない)。
	// 非対話起動では Asset/imgui.ini を読みも書きもしないので、未指定なら ImGui の既定レイアウトになる。
	std::filesystem::path imguiIniPath;

	// Schema系 (Engine/Scene/Schema/SchemaLaunchTools.h、ISSUE-100)。どちらかがあれば非表示で起動し、処理後に終了する。
	// `--export-schema <dir>`: Component / System の JSON Schema と Markdown リファレンスを書き出す。
	std::filesystem::path schemaExportDirectory;
	// `--validate-scene <file|dir>` (複数可) `[--validate-output <file.json>]`: Scene / Prefab YAML を検査する。
	std::vector<std::filesystem::path> validateScenePaths;
	std::filesystem::path validateOutputPath;
	// `--profile-record <file.json> [--profile-frames <n>] [--profile-start <n>]` (ISSUE-073):
	// Profiler の記録を n Frame 取って保存する。--perf-report と併用すると perf 窓に合わせて記録する
	// (開始は perf 窓の 8 Frame 前、長さは perf 窓 + 8)。Tools/Verify/Compare-ProfilerRecording.ps1 で突き合わせる。
	std::filesystem::path profileRecordPath;
	unsigned long long profileFrames = 0;      // 0 = perf 窓に合わせる (perf 無しなら 300)
	unsigned long long profileStartFrame = 0;  // 0 = 自動
};

// コマンドライン (WinMainのlpCmdLine / argv) から `--project <path>` を取り出す。
ProjectLaunchOptions ParseLaunchOptions(std::wstring_view commandLine);
ProjectLaunchOptions ParseLaunchOptions(int argc, char** argv);

// 起動時に一度だけ呼ぶ。Project manifestを読み込み、失敗時はfalse。
bool Initialize(const ProjectLaunchOptions& options, std::string* error = nullptr);

const std::filesystem::path& EngineRoot();
// Initialize() 後は EngineRoot()。前 (--dump-module-catalog など) は --engine-root か、
// カレントディレクトリ / 実行ファイルの位置から推定した Engine Root。
std::filesystem::path EngineRootForModules();
const std::filesystem::path& ProjectRoot();
const ProjectManifest& ActiveManifest();
// Project modeでなければ空のmanifestを返す。
bool HasProject();

// "Asset/..." 形式の従来パスを Project Root 基準の絶対パスへ解決する。
std::filesystem::path ResolveProjectPath(std::string_view relativePath);
// Engine同梱資産 (Shader, Editor resource) を Engine Root 基準で解決する。
std::filesystem::path ResolveEnginePath(std::string_view relativePath);

// 起動オプション。Initialize()前に呼ばれた場合はプロセスのコマンドラインを解析した値を返す。
const ProjectLaunchOptions& LaunchOptions();
// 人が操作する通常起動か。falseならモーダルダイアログや前面化を行ってはならない。
bool IsInteractiveLaunch();

// プレイヤーごとのデータ (セーブ / 設定 / 操作の割り当て / ログ) の既定の場所。
// %APPDATA%/<Game.Company か GameEngine>/<Project 名>。取得できなければ空。
std::filesystem::path DefaultUserDataDirectory();

// 変更をProject.geprojectへ書き戻す (Editor の Module Manager 用)。
ManifestResult SaveActiveManifest(const ProjectManifest& manifest);

} // namespace project
