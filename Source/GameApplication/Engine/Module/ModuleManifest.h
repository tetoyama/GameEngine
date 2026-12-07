// =======================================================================
//
// ModuleManifest.h
//
// オプトイン Module の宣言ファイル `module.yaml` の読み込み (ISSUE-104)。
// 1 Module = 1 ディレクトリ:
//
//   <EngineRoot>/Modules/<dir>/module.yaml
//   <EngineRoot>/Modules/<dir>/<Library>            (Module 本体 DLL、任意)
//   <EngineRoot>/Modules/<dir>/<NativeLibraries...> (依存 DLL、任意)
//
//   FormatVersion: 1
//   Id: sample.hello                    # 安定ID。Project.geproject に保存される
//   DisplayName: Hello (sample module)
//   Version: 1.0.0
//   Category: Feature                   # Core は不可 (External は必須Moduleになれない)
//   Description: ...
//   EnabledByDefault: false             # オプトインなので既定 false
//   Dependencies: [engine.core.platform]
//   Capabilities: [sample]
//   Library: HelloModule.dll            # ModulePluginAPI.h の GameEngineModule_Startup を export
//   NativeLibraries: []                 # Library より先に Module ディレクトリから読む依存 DLL
//   ScriptTables:                       # スクリプトへ公開する Table (SceneContext::scriptModules)
//     - Id: sample.hello
//       Version: 1
//   Ship:                               # 配布物へ同梱できるか (Project 側で個別に外せる)
//     Player: true
//     Portable: false
//
// Windows / Engine Service 非依存 (yaml-cpp のみ)。Hub からも使える。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Module/EngineModule.h"

namespace module {

inline constexpr const char* kModuleManifestFileName = "module.yaml";
inline constexpr int kModuleManifestFormatVersion = 1;
// Engine Root 直下の External Module ディレクトリ。
inline constexpr const char* kModulesDirectoryName = "Modules";

// 英小文字・数字・'.'・'_'・'-' のみ、先頭は英小文字。
bool IsValidModuleId(std::string_view id);

// `directory` は module.yaml のあるディレクトリ (descriptor.directory に入る)。
std::optional<ModuleDescriptor> ParseModuleManifest(std::string_view text, const std::filesystem::path& directory,
	std::string* error = nullptr);
std::optional<ModuleDescriptor> LoadModuleManifest(const std::filesystem::path& manifestPath, std::string* error = nullptr);

struct ModuleManifestScan {
	std::vector<ModuleDescriptor> modules;
	std::vector<std::string> warnings;
};

// 各 root の直下のディレクトリにある module.yaml を読む (root 自体に module.yaml があればそれも)。
// 読めない manifest は warnings に入れて読み飛ばす。同じ Id は先に見つけた方を使う。
ModuleManifestScan ScanModuleManifests(const std::vector<std::filesystem::path>& roots);

} // namespace module
