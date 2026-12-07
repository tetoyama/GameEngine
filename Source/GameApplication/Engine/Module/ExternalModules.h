// =======================================================================
//
// ExternalModules.h
//
// オプトイン External Module (module.yaml + Module DLL) の登録と遅延ロード (ISSUE-104)。
// Windows Editor / Player (GameEngine.exe) 専用。Portable Player はまだ External Module を読まない。
//
//   - RegisterExternalModules: 起動時に module.yaml を走査して ModuleRegistry へ登録する。
//     DLL はここでは読まない。依存が解決できない / 循環する Module は警告を出して登録しない
//     (無効な External Module の不備で Engine の起動を止めない)。
//   - 有効な Module の RegisterServices で NativeLibraries → Library の順に Module ディレクトリから読み込み、
//     GameEngineModule_Startup を呼ぶ (ModulePluginAPI.h)。無効な Module の DLL は一切読まない。
//   - LoadModuleNativeLibraries は Builtin Module からも使える (/DELAYLOAD した依存 DLL を
//     Service 生成前に Module ディレクトリから明示的に読み、見つからなければ起動エラーにする)。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "Module/EngineModule.h"

namespace module {

class ModuleRegistry;

// <EngineRoot>/Modules と `--module-path` の各ディレクトリ。
std::vector<std::filesystem::path> ExternalModuleRoots();

void RegisterExternalModules(ModuleRegistry& registry, const std::vector<std::filesystem::path>& roots);

// descriptor.nativeLibraries を descriptor.directory (空なら Engine Root) から読み込む。
// 読んだ HMODULE は handles に追加する (FreeLibrary は呼び出し側)。
bool LoadModuleNativeLibraries(const ModuleDescriptor& descriptor, std::vector<void*>& handles, std::string* error);

// `--list-module-deployment <out.yaml> [--deploy-target player|portable]` が指定されていれば、
// project::Initialize 後の manifest で同梱ファイル一覧を書き出して終了コードを返す (0 = 成功、
// 3 = 同梱対象のファイルが欠けている)。指定が無ければ std::nullopt。Window / Device は作らない。
std::optional<int> TryRunModuleDeploymentList();

} // namespace module
