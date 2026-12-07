// =======================================================================
//
// ModuleCatalog.h
//
// Engineが `GameEngine.exe --dump-module-catalog <out.yaml>` で書き出す
// Module一覧の読み込みと、Engineごとのキャッシュ。
// 書式は Docs/Design/Hub_Project_Module_Platform.md を参照。
//
// HubはEngineのModuleをリンクしないので、ModuleDescriptorではなく
// 独自の CatalogModule (文字列カテゴリ) で保持する。
//
// =======================================================================
#pragma once

#include "HubSettings.h"

#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace project { struct ProjectManifest; }

namespace hub {

struct CatalogModule {
	std::string id;
	std::string displayName;
	std::string version;
	std::string category = "Feature"; // Core | Feature | Editor | Game (その他もそのまま表示)
	std::string description;
	bool required = false;
	bool enabledByDefault = true;
	std::vector<std::string> dependencies;
	std::vector<std::string> capabilities;

	// ---- オプトインModule (ISSUE-104)。古い catalog には無いので既定値は Builtin 相当 ----
	bool external = false;           // Source: External (<EngineRoot>/Modules/<dir>/module.yaml)
	std::string directory;           // External のディレクトリ (UTF-8)
	std::string library;             // Module DLL
	std::vector<std::string> nativeLibraries;
	std::vector<std::string> scriptTables;  // "id@version"
	bool shipInPlayer = true;
	bool shipInPortable = true;
};

struct ModuleCatalog {
	int formatVersion = 1;
	std::string engineVersion;
	std::vector<CatalogModule> modules;
	// 重複ID・未知の依存・循環などの警告。
	std::vector<std::string> warnings;

	const CatalogModule* Find(const std::string& id) const;
};

std::optional<ModuleCatalog> ParseCatalogFile(const std::filesystem::path& file, std::string* error = nullptr);
std::optional<ModuleCatalog> ParseCatalogText(const std::string& text, std::string* error = nullptr);

// ---------------------------------------------------------------- module state

// manifestに記載が無ければ enabledByDefault、Requiredなら常にtrue。
bool IsModuleEnabled(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id);

// `id` を有効化するために必要な (未有効の) 依存Moduleを推移的に集める。`id` 自身は含まない。
std::vector<std::string> CollectMissingDependencies(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id);

// `id` を無効化すると壊れる、現在有効なModule (推移的) を集める。
std::vector<std::string> CollectEnabledDependents(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id);

struct ModuleChange {
	bool ok = false;
	std::string error;
	// 実際に状態を変えたModule (要求したModule含む)。
	std::vector<std::string> changed;
};

// 依存も含めて有効化する。
ModuleChange EnableModule(const ModuleCatalog& catalog, project::ProjectManifest& manifest, const std::string& id);
// `id` と、それに依存する有効Moduleをまとめて無効化する。Requiredが巻き込まれる場合は失敗。
ModuleChange DisableModuleAndDependents(const ModuleCatalog& catalog, project::ProjectManifest& manifest, const std::string& id);

// 新規Project用: 全Moduleの既定状態をmanifestへ明示的に書き込む。
void ApplyDefaultModules(const ModuleCatalog& catalog, project::ProjectManifest& manifest);

// ---------------------------------------------------------------- cache

enum class CatalogState {
	NotLoaded,
	Loading,
	Ready,
	Unavailable,
};

struct CatalogEntry {
	CatalogState state = CatalogState::NotLoaded;
	ModuleCatalog catalog;
	// Unavailable時の理由、Ready時の取得元説明。
	std::string message;
};

// Engineを実行して catalog を書き出させる (ブロッキング)。成功時は cacheFile へ保存する。
CatalogEntry DumpCatalogFromEngine(const EngineInstall& engine, const std::filesystem::path& cacheFile, std::uint32_t timeoutMs);

class CatalogCache {
public:
	explicit CatalogCache(std::filesystem::path cacheDirectory);
	~CatalogCache();

	// 未取得なら、ディスクキャッシュ → Engine実行 (非同期) の順で取得を開始する。
	const CatalogEntry& Request(const EngineInstall& engine);
	// 取得結果を取り込む。毎フレーム呼ぶ。
	void Poll();
	// ディスクキャッシュを捨てて Engine から再取得する。
	void Refresh(const EngineInstall& engine);
	// 手書き / 他所で生成した catalog を、このEngineの catalog として採用する。
	bool ImportFromFile(const EngineInstall& engine, const std::filesystem::path& file, std::string* error = nullptr);
	// 終了待ちしたい場合 (self-test) 用。
	const CatalogEntry& RequestBlocking(const EngineInstall& engine);

	std::filesystem::path CacheFileFor(const EngineInstall& engine) const;

	std::uint32_t timeoutMs = 20000;

private:
	struct Slot {
		CatalogEntry entry;
		std::future<CatalogEntry> pending;
	};
	Slot& SlotFor(const EngineInstall& engine);
	void Start(Slot& slot, const EngineInstall& engine, bool allowDiskCache);

	std::filesystem::path cacheDirectory_;
	std::map<std::wstring, Slot> slots_;
};

} // namespace hub
