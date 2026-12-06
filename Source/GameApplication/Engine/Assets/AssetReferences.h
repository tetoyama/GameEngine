// =======================================================================
//
// AssetReferences.h
//
// Scene / Prefab 文書 (ルートに `Entities` を持つ YAML) の資産参照を
// パス文字列 ⇔ GUID 参照へ変換する。Component の型は知らなくてよい:
//
//   保存 (Encode) : 値のスカラーのうち AssetDatabase が知っている資産パスを
//                   `{guid: <32hex>, path: <そのパス>}` に置き換える
//   読込 (Resolve): `{guid, path}` を「今そのGUIDがあるパス」の文字列へ戻す。
//                   GUID が分からなければ path (保存時のパス) を使う
//
// Component の encode / decode はパス文字列のまま動くので、
// GUID 化はファイル境界 (Scene::Save / LoadSceneFromYAML / Prefab) だけで済む。
//
// OS / Engine Service 非依存。
//
// =======================================================================
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Assets/AssetMeta.h"

namespace YAML { class Node; }

namespace assets {

class AssetFileSystem;

using GuidToPath = std::function<std::optional<std::string>(const AssetGuid&)>;
using PathToGuid = std::function<std::optional<AssetGuid>(std::string_view path)>;

struct ReferenceStats {
	size_t converted = 0;   // Encode / Migrate でパス → GUID にした数
	size_t resolved = 0;    // Resolve で GUID から今のパスを引けた数
	size_t moved = 0;       // そのうち保存時のパスと今のパスが違った数 (移動・リネーム後)
	size_t unresolved = 0;  // GUID が見つからず保存時のパスで代用した数
	size_t skipped = 0;     // Migrate で書き換え位置を特定できなかった数
	std::vector<std::string> unresolvedGuids;
};

// `{guid: ..., path: ...}` か。
bool IsAssetReference(const YAML::Node& node);
std::optional<AssetGuid> ReferenceGuid(const YAML::Node& node);
std::string ReferencePathHint(const YAML::Node& node);
YAML::Node MakeAssetReference(const AssetGuid& guid, std::string_view pathHint);

// ルートに `Entities` Sequence を持つか (Scene / Prefab / Temp Scene)。
bool IsSceneDocument(const YAML::Node& root);
// ルートの `FormatVersion` (無ければ 1 = 旧形式)。
int SceneDocumentVersion(const YAML::Node& root);

// `Entities` 以下の値スカラーを GUID 参照へ。キー・`Component` 名は対象外。
ReferenceStats EncodeAssetReferences(YAML::Node entities, const PathToGuid& lookup);
// node 以下の GUID 参照をパス文字列へ (node は Scene 全体でも Entities だけでもよい)。
ReferenceStats ResolveAssetReferences(YAML::Node node, const GuidToPath& lookup);

// Scene / Prefab のテキストを GUID 形式へ移行する。書式・並び・コメント・数値表記を保ち、
// 参照のスカラーだけを `{guid: ..., path: ...}` に差し替え、先頭に `FormatVersion: 2` を置く。
// Scene 文書でなければ nullopt。変更が無くても (参照ゼロでも) 移行後のテキストを返す。
std::optional<std::string> MigrateSceneText(std::string_view text, const PathToGuid& lookup,
	ReferenceStats* stats = nullptr, std::string* error = nullptr);

// Portable / Web Player 用の GUID → パス表。Mount された Source の `.meta` から作る
// (.gepak には Packer が資産と一緒に `.meta` を入れる)。先に Mount された Source が優先。
class AssetGuidIndex {
public:
	void Add(const AssetGuid& guid, std::string path);
	size_t BuildFrom(const AssetFileSystem& files);
	std::optional<std::string> Find(const AssetGuid& guid) const;
	size_t Size() const { return m_paths.size(); }
	GuidToPath Resolver() const { return [this](const AssetGuid& guid){ return Find(guid); }; }
private:
	std::unordered_map<AssetGuid, std::string, AssetGuidHash> m_paths;
};

} // namespace assets
