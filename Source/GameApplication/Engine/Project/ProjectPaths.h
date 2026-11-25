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

#include "ProjectManifest.h"

namespace project {

struct ProjectLaunchOptions {
	// 空なら従来互換モード。
	std::filesystem::path projectRoot;
	// 空なら実行ファイルの位置から推定する。
	std::filesystem::path engineRoot;
};

// コマンドライン (WinMainのlpCmdLine / argv) から `--project <path>` を取り出す。
ProjectLaunchOptions ParseLaunchOptions(std::wstring_view commandLine);
ProjectLaunchOptions ParseLaunchOptions(int argc, char** argv);

// 起動時に一度だけ呼ぶ。Project manifestを読み込み、失敗時はfalse。
bool Initialize(const ProjectLaunchOptions& options, std::string* error = nullptr);

const std::filesystem::path& EngineRoot();
const std::filesystem::path& ProjectRoot();
const ProjectManifest& ActiveManifest();
// Project modeでなければ空のmanifestを返す。
bool HasProject();

// "Asset/..." 形式の従来パスを Project Root 基準の絶対パスへ解決する。
std::filesystem::path ResolveProjectPath(std::string_view relativePath);
// Engine同梱資産 (Shader, Editor resource) を Engine Root 基準で解決する。
std::filesystem::path ResolveEnginePath(std::string_view relativePath);

// 変更をProject.geprojectへ書き戻す (Editor の Module Manager 用)。
ManifestResult SaveActiveManifest(const ProjectManifest& manifest);

} // namespace project
