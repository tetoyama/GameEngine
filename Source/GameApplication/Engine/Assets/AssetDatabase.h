// =======================================================================
//
// AssetDatabase.h
//
// GUID ⇔ 論理パスの双方向表 (Unity の AssetDatabase に相当)。
//
//   - Root ごとに "<Root>/Asset" を走査し、資産の隣の `.meta` から GUID を読む。
//     `.meta` が無ければ論理パスから決定的に GUID を作り、`.meta` を書く (createMissingMeta)
//   - Root は優先順 (Project Root → Engine Root)。同じ論理パスは先の Root が勝つ (Engine 資産の上書き)
//   - 論理パスは Root からの相対で '/' 区切り ("Asset/Model/cube.obj")。検索は大文字小文字・'\\' を無視
//   - Move / Rename / Delete / Duplicate は資産と `.meta` を一緒に扱い、表を即時更新する。
//     Move の前に、その Root の旧形式 (パス参照) の Scene / Prefab を GUID 形式へ移行するので、
//     ディスク上の参照は移動後も保たれる。読み込み済みの (メモリ上の) 旧パスは
//     セッション中の別名として GUID を引けるので、保存すれば GUID 参照になる
//
// スレッド安全 (読み取りは共有ロック)。OS / Engine Service 非依存。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Assets/AssetMeta.h"
#include "Assets/AssetReferences.h"

namespace assets {

struct AssetRecord {
	AssetGuid guid;
	std::string path;   // 論理パス ("Asset/Model/cube.obj")
	size_t root = 0;    // AssetDatabase::Roots() の添字
	AssetMeta meta;
};

struct AssetRefreshReport {
	size_t assets = 0;
	size_t metasCreated = 0;
	size_t guidConflictsFixed = 0;
	size_t orphanMetas = 0;     // 資産の無い `.meta` (消さずに報告だけする)
	size_t shadowed = 0;        // 先の Root に同じ論理パスがあって隠れた資産
	std::vector<std::string> messages;
};

struct AssetSearchQuery {
	std::string text;        // ファイル名 / パスの部分一致 (大文字小文字無視)
	std::string importer;    // "Texture" など。空なら全種
	std::string folder;      // 論理パスの前方一致 ("Asset/Model")。空なら全体
};

class AssetDatabase {
public:
	struct Root {
		std::filesystem::path directory;
		bool writable = true;
		std::string label;
	};

	void AddRoot(std::filesystem::path directory, bool writable, std::string label);
	std::vector<Root> Roots() const;

	AssetRefreshReport Refresh(bool createMissingMeta);
	// ISSUE-096: Refresh を別スレッドで始める (起動時に Device 作成などと重ねる)。終わるまで
	// AddRoot / Roots 以外の公開関数は完了を待つので、呼び出し側から見た結果は Refresh と同じ。
	// onComplete は背景スレッドで呼ばれる。起動時に 1 回だけ使う (2 回目以降は前回の完了を待ってから始める)。
	void RefreshInBackground(bool createMissingMeta, std::function<void(const AssetRefreshReport&)> onComplete = {});
	// 背景の Refresh の完了を待って結果を返す。始めていなければ nullopt。
	std::optional<AssetRefreshReport> WaitBackgroundRefresh();

	std::optional<AssetRecord> FindByGuid(const AssetGuid& guid) const;
	// 論理パス / 絶対パス / '\\' 区切り / 大文字小文字違い / セッション中に移動した旧パス のどれでもよい。
	std::optional<AssetRecord> FindByPath(std::string_view path) const;
	std::optional<AssetGuid> GuidForPath(std::string_view path) const;
	std::optional<std::string> PathForGuid(const AssetGuid& guid) const;
	// Root 配下の絶対パスや "Asset\\..." を論理パスへ。Root の外なら nullopt。
	std::optional<std::string> ToLogicalPath(std::string_view anyPath) const;
	std::filesystem::path ToFileSystemPath(const AssetRecord& record) const;
	std::filesystem::path ToFileSystemPath(std::string_view logicalPath, size_t root) const;

	PathToGuid PathLookup() const { return [this](std::string_view path){ return GuidForPath(path); }; }
	GuidToPath GuidLookup() const { return [this](const AssetGuid& guid){ return PathForGuid(guid); }; }

	// ---- Editor 操作 (from / to は論理パスか Root 配下の絶対パス。ファイルでもフォルダでもよい) ----
	bool Move(std::string_view from, std::string_view to, std::string* error = nullptr);
	bool Rename(std::string_view path, std::string_view newName, std::string* error = nullptr);
	bool Delete(std::string_view path, std::string* error = nullptr);
	// 複製先の論理パス ("Asset/Model/cube 1.obj")。新しい GUID と元の Import 設定を持つ。
	std::optional<std::string> Duplicate(std::string_view path, std::string* error = nullptr);
	bool SaveImportSettings(const AssetGuid& guid, const ImportSettings& settings, std::string* error = nullptr);
	// Root (省略時は全 writable Root) の旧形式 Scene / Prefab を GUID 形式へ書き換える。書き換えたファイル数。
	size_t MigrateLegacyDocuments(std::optional<size_t> root = std::nullopt, std::vector<std::string>* changedFiles = nullptr);

	std::vector<AssetRecord> Search(const AssetSearchQuery& query) const;
	std::vector<AssetRecord> All() const;
	size_t Count() const;
	// Refresh / 編集のたびに増える (UI のキャッシュ無効化用)。
	uint64_t Revision() const;

private:
	AssetRefreshReport RefreshNow(bool createMissingMeta);
	void AwaitBackground() const;
	std::shared_lock<std::shared_mutex> ReadLock() const;
	std::unique_lock<std::shared_mutex> WriteLock() const;

	struct Located { size_t root; std::string logical; std::filesystem::path file; };
	std::optional<std::string> ToLogicalPathUnlocked(std::string_view anyPath) const;
	std::optional<Located> LocateUnlocked(std::string_view anyPath) const;
	AssetGuid UniqueGuidUnlocked(std::string_view logicalPath) const;
	void InsertUnlocked(AssetRecord record);
	void EraseUnlocked(const AssetGuid& guid);
	size_t MigrateLegacyDocumentsUnlocked(std::optional<size_t> root, std::vector<std::string>* changedFiles);

	mutable std::shared_mutex m_mutex;
	std::vector<Root> m_roots;
	std::unordered_map<AssetGuid, AssetRecord, AssetGuidHash> m_byGuid;
	std::unordered_map<std::string, AssetGuid> m_byPath;     // AssetLookupKey(論理パス) → GUID
	std::unordered_map<std::string, AssetGuid> m_aliases;    // 移動前の旧パス → GUID (セッション中のみ)
	uint64_t m_revision = 0;
	std::shared_future<AssetRefreshReport> m_background;
	std::atomic<bool> m_backgroundPending{ false };
};

// Engine 実行中の Database (AssetDatabaseService が登録する)。Loader など Service を持たないコード用。
AssetDatabase* ActiveAssetDatabase();
void SetActiveAssetDatabase(AssetDatabase* database);

// Active Database があれば Scene / Prefab 文書の参照を変換する (無ければ何もしない)。
// Encode は `FormatVersion` も書く。
ReferenceStats EncodeSceneDocument(YAML::Node& root);
ReferenceStats ResolveSceneDocument(YAML::Node& root);

} // namespace assets
