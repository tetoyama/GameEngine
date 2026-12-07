// =======================================================================
//
// ModuleRegistry.h
//
// Engine Module の登録・検証・順序解決。
//
// - 組み込みModuleは BuiltinModules.cpp の RegisterBuiltinModules() が登録する。
// - Resolve() は Project manifest から有効Module集合を決め、依存を検証し、
//   Service登録順 (トポロジカル順) を返す。
//     * manifestに無いid            → 警告 (無視)
//     * 有効Moduleの依存が無効      → 依存を自動で有効化 (警告)
//       ただし依存がmanifestで明示的に無効化され、依存元が既定値で有効なだけなら
//       依存元の方を無効化する (例: LLMを切ると AgentOS も切れる)
//     * 未登録idへの依存 / 循環      → エラー (起動中止)
// - 同順位のModuleは登録 (宣言) 順を保つので、従来の Service 登録順が維持される。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Module/EngineModule.h"

namespace project { struct ProjectManifest; }

namespace module {

// Module catalog / manifest に書き込む Engine のバージョン。
inline constexpr const char* kEngineVersion = "0.1.0";
inline constexpr int kCatalogFormatVersion = 1;

const char* ToString(ModuleCategory category);

// Resolve() の結果。
struct ModuleResolution {
	bool ok = false;
	// Service登録順 (有効Moduleのみ)。
	std::vector<std::string> order;
	std::vector<std::string> warnings;
	std::vector<std::string> errors;

	bool Contains(std::string_view id) const;
};

class ModuleRegistry {
public:
	ModuleRegistry() = default;
	ModuleRegistry(const ModuleRegistry&) = delete;
	ModuleRegistry& operator=(const ModuleRegistry&) = delete;

	// 組み込みModuleを登録済みのプロセス共有Registry。
	static ModuleRegistry& Builtin();

	// `orderAfter` は「両方有効なら後に登録する」弱い順序制約 (依存ではない)。
	// 例: Scene は Audio を必要としないが、Audio より後に終了させたい。
	bool Add(std::unique_ptr<IEngineModule> module, std::vector<std::string> orderAfter = {});

	const ModuleDescriptor* Find(std::string_view id) const;
	IEngineModule* FindModule(std::string_view id) const;
	// 宣言順。
	std::vector<const ModuleDescriptor*> Descriptors() const;

	// 登録済みModule間の依存循環を検出する。見つかれば "a -> b -> a" 形式。
	std::optional<std::string> FindCycle() const;

	// `hasProject == false` は従来互換モード (enabledByDefault の Module 全部)。
	// `launchDisabled` は起動オプション `--disable-module` の id 群。manifestより優先して無効化し、
	// 必須Moduleが含まれていればエラー (起動中止)、未登録idは警告。
	// `launchEnabled` は起動オプションで強制有効化する id 群 (例: `--automation-port` → engine.automation)。
	// launchDisabled の方が優先される。
	ModuleResolution Resolve(const project::ProjectManifest& manifest, bool hasProject,
		const std::vector<std::string>& launchDisabled = {},
		const std::vector<std::string>& launchEnabled = {}) const;

	// resolution.order の順に IEngineModule::RegisterServices を呼ぶ。
	bool RegisterServices(EngineContext& context, const ModuleResolution& resolution, std::string* error = nullptr) const;

	// Module catalog YAML (Docs/Design/Hub_Project_Module_Platform.md) を書き出す。
	bool WriteCatalog(const std::filesystem::path& outputPath, std::string* error = nullptr) const;

	// Registry 構築時 (External Module の走査など) の警告。Resolve() の warnings にも入る。
	void AddLoadWarning(std::string warning){ m_loadWarnings.push_back(std::move(warning)); }
	const std::vector<std::string>& LoadWarnings() const { return m_loadWarnings; }

private:
	struct Entry {
		std::unique_ptr<IEngineModule> module;
		std::vector<std::string> orderAfter;
	};
	const Entry* FindEntry(std::string_view id) const;
	std::vector<Entry> m_entries;
	std::vector<std::string> m_loadWarnings;
};

// BuiltinModules.cpp
void RegisterBuiltinModules(ModuleRegistry& registry);

// 配布物 (Player / Portable) へ同梱する Module ファイル (ISSUE-104)。
enum class DeployTarget { Player, Portable };
const char* ToString(DeployTarget target);

struct ModuleDeploymentFile {
	std::filesystem::path source;       // 絶対パス
	std::filesystem::path destination;  // 配布物のルートからの相対パス (例: Modules/sample.hello/HelloModule.dll)
};

struct ModuleDeploymentEntry {
	std::string id;
	bool included = false;
	// included == false の理由 (disabled / not shippable / excluded by project / file missing)。
	std::string reason;
	std::vector<ModuleDeploymentFile> files;
};

struct ModuleDeployment {
	DeployTarget target = DeployTarget::Player;
	std::vector<ModuleDeploymentEntry> modules;
	// 同梱対象なのにファイルが無いなど。1 つでもあれば配布物は不完全。
	std::vector<std::string> errors;
};

// resolution で有効な External Module のうち、descriptor の Ship とProject の ModuleReference::ship が
// 許すものの module.yaml / Library / NativeLibraries を集める。Builtin Module は Engine 本体に含まれるので対象外。
ModuleDeployment CollectModuleDeployment(const ModuleRegistry& registry, const ModuleResolution& resolution,
	const project::ProjectManifest& manifest, bool hasProject, DeployTarget target);
bool WriteModuleDeployment(const ModuleDeployment& deployment, const std::filesystem::path& outputPath, std::string* error = nullptr);

// 起動時 (EngineContextBuilder::Build) に使われた解決結果。Module Manager が表示に使う。
const ModuleResolution& BootResolution();
void SetBootResolution(ModuleResolution resolution);

// `--dump-module-catalog <path>` が指定されていれば catalog を書き出して終了コードを返す。
// 指定が無ければ std::nullopt (通常起動を続ける)。Window / Device は一切作らない。
std::optional<int> TryRunCatalogDump(std::wstring_view commandLine);
// プロセスのコマンドライン (GetCommandLineW) を使う版。
std::optional<int> TryRunCatalogDump();

} // namespace module
