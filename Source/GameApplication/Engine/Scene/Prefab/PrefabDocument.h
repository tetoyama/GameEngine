// =======================================================================
//
// PrefabDocument.h
//
// ISSUE-056: Prefab の文書モデル (Override / Nesting / Variant)。
// YAML と std だけに依存する (Engine Service / OS / ComponentRegistry を知らない)。
// エディタ (PrefabSystem / Scene の保存・読込)、Portable / Web Player、スモークテストが同じコードを使う。
//
// ---- Prefab 文書 (*.prefab) ----
//   FormatVersion: 2
//   Entities:
//     - LocalID: 0                      # 文書内で安定な ID (保存し直しても変わらない)
//       Components: [...]
//     - LocalID: 3
//       PrefabParent: 0                 # 親の ID。入れ子 Prefab の中の Entity は "5/1" のようにパスで書く
//       PrefabInstance:                 # この Entry は別 Prefab のインスタンス (入れ子)
//         Source: Asset/Prefab/Wheel.prefab   # 保存時に {guid, path} になる (AssetReferences)
//         Modifications: [...]          # 下の「Override」
//   Variant は「ルート Entry が基底 Prefab のインスタンス」である Prefab 文書 (入れ子の特別な形)。
//
// ---- 展開 (Expand) 後の Entity ID ----
//   入れ子 Entry (LocalID 5) の中の Entity は "5/<中の ID>"。ただし中のルートは "5" そのもの。
//   Variant (ルート Entry 0 が基底のインスタンス) では基底のルートが "0"、基底の子 1 が "0/1"。
//
// ---- Scene の Prefab インスタンス (*.scene) ----
//   - Entity: 12
//     PrefabInstance:
//       Source: Asset/Prefab/Enemy.prefab   # GUID 参照で保存される
//       Parent: 0                           # Scene 内の親 (Entity 番号。0 = なし)
//       Modifications:      [{Target: "1", Component: TransformComponent, Property: Position, Value: ...}]
//       RemovedComponents:  [{Target: "1", Component: ColliderComponent}]
//       AddedComponents:    [{Target: "0", Data: {Component: LightComponent, ...}}]
//       RemovedEntities:    ["2"]
//   - Entity: 13
//     PrefabMember: {Instance: 12, Id: "1"}   # インスタンスの子。Entity 番号を保ち、Scene 内の参照を切らない
//   Target / Id は展開後の ID (ソース Prefab から見た ID)。
//
// ---- 実行時 (読込後) ----
//   読込時に FlattenSceneDocument で全 Component を持つ普通の Entity 列へ展開し、
//   ルートに PrefabComponent {FilePath}、子に PrefabLinkComponent {Id} を付ける。
//   Override は保存時 / Inspector 表示時に「ソースの展開結果」との差分 (Diff) として求める。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <yaml-cpp/yaml.h>

namespace prefab {

inline constexpr const char* kInstanceComponent = "PrefabComponent";     // インスタンスのルート (FilePath)
inline constexpr const char* kLinkComponent = "PrefabLinkComponent";     // インスタンスの子 (Id)
inline constexpr const char* kInstanceKey = "PrefabInstance";
inline constexpr const char* kMemberKey = "PrefabMember";

// Prefab 文書を読む関数 (GUID 参照はパスへ解決済みの文書を返す)。見つからなければ nullopt。
using DocumentLoader = std::function<std::optional<YAML::Node>(const std::string& path)>;

// 依存関係の比較用 (小文字、'/' 区切り、先頭の "./" を除く)。
std::string NormalizePath(std::string_view path);
// 入れ子 Entry の ID と中の ID を合成する (中のルートは Entry の ID そのもの)。
std::string JoinId(const std::string& entryId, const std::string& innerId, const std::string& innerRootId);
// YAML の値スカラー / GUID 参照 ({guid, path}) からパス文字列を取り出す。
std::string SourcePath(const YAML::Node& node);

// ---- Override ----------------------------------------------------------------

struct Modification {
	std::string target;      // 展開後の Entity ID
	std::string component;   // Component 型名
	std::string property;    // Component の encode 結果のトップレベルのキー
	YAML::Node value;
};

struct ComponentRef {
	std::string target;
	std::string component;
};

struct AddedComponent {
	std::string target;
	YAML::Node data;         // {Component: <型名>, ...} (encode 結果)
};

struct Overrides {
	std::vector<Modification> modifications;
	std::vector<ComponentRef> removedComponents;
	std::vector<AddedComponent> addedComponents;
	std::vector<std::string> removedEntities;

	bool Empty() const {
		return modifications.empty() && removedComponents.empty() && addedComponents.empty() && removedEntities.empty();
	}
	size_t Count() const {
		return modifications.size() + removedComponents.size() + addedComponents.size() + removedEntities.size();
	}
	// target の Entity に関するものだけ。
	Overrides ForTarget(const std::string& target) const;
};

Overrides ReadOverrides(const YAML::Node& block);
// block (Map) の Modifications / RemovedComponents / AddedComponents / RemovedEntities を書き直す (空のキーは消す)。
void WriteOverrides(const Overrides& overrides, YAML::Node& block);

// 差分で比較しないプロパティ (TransformComponent の Parent: 階層は Prefab 側が決める)。
bool IsIgnoredProperty(std::string_view component, std::string_view property);
// 値の比較。数値は相対誤差 1e-5 まで同じとみなす ("1" と "1.0"、float 往復の誤差)。
bool ValuesEqual(const YAML::Node& a, const YAML::Node& b);

// ---- 展開 ------------------------------------------------------------------

struct ExpandedEntity {
	std::string id;
	std::string parent;                 // 空 = 展開結果のルート
	std::vector<YAML::Node> components; // {Component: <型名>, ...}。PrefabComponent / PrefabLinkComponent は含まない
	YAML::Node* FindComponent(std::string_view name);
	const YAML::Node* FindComponent(std::string_view name) const;
};

struct Expanded {
	std::vector<ExpandedEntity> entities;   // 親が子より先
	std::string rootId;
	std::vector<std::string> dependencies;  // 入れ子 / 基底の Prefab (NormalizePath 済み、推移的、重複なし)
	std::vector<std::string> warnings;

	ExpandedEntity* Find(std::string_view id);
	const ExpandedEntity* Find(std::string_view id) const;
	bool DependsOn(std::string_view normalizedPath) const;
};

// Prefab 文書を展開する。selfPath は循環検出用 (無くてもよい)。
std::optional<Expanded> ExpandDocument(const YAML::Node& document, const DocumentLoader& loader,
	std::string* error = nullptr, const std::string& selfPath = {});
std::optional<Expanded> ExpandPrefab(const std::string& path, const DocumentLoader& loader, std::string* error = nullptr);

// Override を展開結果へ適用する。適用できた数 (対象が見つからないものは warnings へ)。
size_t ApplyOverrides(Expanded& expanded, const Overrides& overrides, std::vector<std::string>* warnings = nullptr);

// baseline (ソースの展開結果) と current (インスタンスの今の状態) の差分。
// current にしか無い Entity (インスタンスへ追加した Entity) は対象外 (Scene 側で普通の Entity として保存する)。
Overrides Diff(const Expanded& baseline, const Expanded& current);

// ---- ソース Prefab への Apply ------------------------------------------------

struct ApplyResult {
	size_t applied = 0;
	size_t skipped = 0;
	std::vector<std::string> warnings;
};

// インスタンスの Override (ID はこの文書の展開後 ID) を Prefab 文書へ書き込む。
// 文書の普通の Entry は Component を直接書き換え、入れ子 / Variant の Entry はその Entry の Override に足す。
ApplyResult ApplyOverridesToDocument(YAML::Node& document, const Overrides& overrides, const DocumentLoader& loader);

// 文書の入れ子 Entry の Source (循環チェック用)。
std::vector<std::string> DirectSources(const YAML::Node& document);

// ---- Scene 文書 ----------------------------------------------------------------

struct FlattenStats {
	size_t instances = 0;          // 展開したインスタンス数
	size_t entities = 0;           // 生成した Entity 数
	size_t unresolved = 0;         // Source が読めなかったインスタンス数 (プレースホルダーにして Override を保つ)
	size_t droppedMembers = 0;     // ソースから消えた子の PrefabMember 数
	std::vector<std::string> warnings;
};

bool HasPrefabInstances(const YAML::Node& sceneRoot);
// PrefabInstance / PrefabMember の Entry を、全 Component を持つ普通の Entity Entry に置き換える。
// Entity 番号はインスタンス・子とも保存時のまま (子が増えた分は未使用の番号を振る)。
FlattenStats FlattenSceneDocument(YAML::Node& sceneRoot, const DocumentLoader& loader);

// ISSUE-056 以前の Scene (インスタンスを全 Component で保存し、ルートに PrefabComponent だけを持つ) の
// 子 Entity をソースの展開結果と (名前・順序で) 対応付け、PrefabLinkComponent を足す。足した数。
size_t RelinkLegacyInstances(YAML::Node& sceneRoot, const DocumentLoader& loader);

} // namespace prefab
