// =======================================================================
//
// ProjectOps.h
//
// Project の作成 / 起動 と Engine Root の推定。
//
// =======================================================================
#pragma once

#include "HubSettings.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace hub {

struct ModuleCatalog;

// exe から上位へ辿り、`Templates/` か `Asset/Shader/` を持つディレクトリを Engine Root とみなす。
// 見つからなければ exe のフォルダを返す。
// (配布形態では exe と同じフォルダ、開発時は <repo>/GameEngine/x64/<Config>/ から <repo> へ)
std::filesystem::path DetectEngineRoot(const std::filesystem::path& exePath);
std::filesystem::path EffectiveEngineRoot(const EngineInstall& engine);

// Hub exe の周辺から GameEngine.exe を探す (初回起動時の自動登録用)。
std::vector<std::filesystem::path> DetectEngineCandidates(const std::filesystem::path& hubExePath);

struct ProjectTemplate {
	std::string name;
	std::filesystem::path directory;
};

// `<EngineRoot>/Templates/*` の各フォルダ。
std::vector<ProjectTemplate> ListTemplates(const std::filesystem::path& engineRoot);

// 空文字なら有効。それ以外はエラーメッセージ。
std::string ValidateProjectName(const std::string& name);

struct CreateProjectRequest {
	std::string name;
	std::filesystem::path location;   // 親フォルダ。Project Root = location / name
	std::optional<std::filesystem::path> templateDirectory;
	std::string engineVersion;
	const ModuleCatalog* catalog = nullptr; // nullptr なら Modules は空 (Engine既定)
};

struct CreateProjectResult {
	bool ok = false;
	std::string error;
	std::filesystem::path root;
	std::vector<std::string> notes;
};

CreateProjectResult CreateProject(const CreateProjectRequest& request);

struct ProjectSummary {
	bool exists = false;   // フォルダと Project.geproject がある
	std::string name;
	std::string engineVersion;
	std::size_t moduleCount = 0;
	std::string error;
};

ProjectSummary LoadProjectSummary(const std::filesystem::path& root);

// `<engine exe> --project "<root>"` を Engine Root を作業ディレクトリにして起動する。
// background=true なら `--background` を付けて、フォーカスを奪わずに起動する。
bool LaunchEngine(const EngineInstall& engine, const std::filesystem::path& projectRoot, std::string* error = nullptr,
	bool background = false);

// Quick check: `<engine> --project <root> --hidden --quit-after-seconds <n>` を
// Global\GameEngineVerifyQueue の順番待ちをしてから1回だけ実行する。
struct QuickCheckResult {
	bool started = false;
	bool timedOut = false;       // runTimeout を超えて強制終了 (exitCode = 124)
	bool queueTimedOut = false;  // 順番待ちのタイムアウト (exitCode = 125)
	std::uint32_t exitCode = 0;
	double queueSeconds = 0.0;
	double runSeconds = 0.0;
	std::string error;

	bool Ok() const { return started && !timedOut && !queueTimedOut && exitCode == 0; }
};

// Queued 中に外部から Cancelled を書き込むと順番待ちを中断する (Hub終了時)。
enum class QuickCheckPhase { Queued, Running, Finished, Cancelled };

QuickCheckResult RunQuickCheck(const EngineInstall& engine, const std::filesystem::path& projectRoot,
	double quitAfterSeconds = 10.0, std::uint32_t runTimeoutMs = 180000, std::uint32_t queueTimeoutMs = 1800000,
	std::atomic<int>* phase = nullptr);

} // namespace hub
