// =======================================================================
//
// PrefabSystem.h
//
// ISSUE-056: Prefab の保存・インスタンス化・Override (Apply / Revert)・入れ子・Variant・Prefab 編集モード。
// 文書の形式と展開・差分の規則は PrefabDocument.h (Engine 非依存) にある。ここは Entity / Component との橋渡し。
//
//   インスタンス: ルートに PrefabComponent {FilePath}、子に PrefabLinkComponent {Id}。全 Component を持つ普通の Entity。
//   Override   : ソースの展開結果 (GetExpanded) とインスタンスの今の状態 (CaptureInstance) の差分。
//   保存       : Scene::Save がインスタンスを PrefabInstance (Source + Override) / PrefabMember として書く。
//   読込       : Scene::LoadSceneFromYAML が FlattenSceneDocument で普通の Entity 列へ展開してから読む。
//   ソース変更 : 書き込み前に全インスタンスの Override を求め、書き込み後に新しいソース + Override へ同期する。
//
// =======================================================================
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Reference/EntityRef.h"
#include "PrefabDocument.h"

struct SceneContext;
struct PrefabData;

// プレファブの保存・インスタンス化を担うシステム
// ロードは ResourceService を経由するため、同じファイルへの複数回のロードはキャッシュから返される
class PrefabSystem {
public:
	// ---- ソース (Prefab 資産) ------------------------------------------------

	// ResourceService (無ければファイル) から GUID 解決済みの Prefab 文書を読む Loader。
	static prefab::DocumentLoader Loader(SceneContext* context);
	// 自分だけの Cache を持つ Loader。YAML::Node は Thread をまたいで共有できないので、裏で読む時はこちらを使う。
	static prefab::DocumentLoader PrivateLoader();
	// 入れ子 / Variant を展開したソース (キャッシュ付き。Prefab を書き込むと全部捨てる)。
	static std::shared_ptr<const prefab::Expanded> GetExpanded(SceneContext* context, const std::string& path, std::string* error = nullptr);
	static void InvalidateCache();
	// AssetDatabase の論理パス ("Asset/Prefab/A.prefab")。Database に無ければ '/' 区切りにしただけのパス。
	static std::string CanonicalPath(const std::string& path);

	// ---- インスタンス --------------------------------------------------------

	// エンティティ（およびその Transform 階層配下の全子孫）を Prefab として保存し、その階層を新しい Prefab のインスタンスにする。
	// 階層の中のインスタンスは入れ子 Prefab として保存する。ルートがインスタンスなら Variant になる。
	// @return 成功した場合は true
	bool SavePrefab(EntityRef ref, const std::string& filePath, std::string* error = nullptr);

	// リソースシステム経由でプレファブを展開してエンティティ階層をインスタンス化する
	// @return 生成されたルートエンティティへの EntityRef（失敗時は無効な EntityRef）
	EntityRef InstantiatePrefab(SceneContext* context, const std::string& filePath);

	// 既にロード済みの PrefabData からエンティティ階層をインスタンス化する
	EntityRef Instantiate(SceneContext* context, const std::shared_ptr<PrefabData>& data);

	// 展開済みの Prefab をインスタンス化する (ルートに PrefabComponent、子に PrefabLinkComponent)。
	static Entity InstantiateExpanded(SceneContext* context, const prefab::Expanded& expanded, const std::string& sourcePath);

	// e が属するインスタンスのルート (e 自身がルートなら e)。どのインスタンスにも属さなければ 0。
	static Entity FindInstanceRoot(SceneContext* context, Entity e);
	// e がインスタンス root のメンバー (子) か。
	static bool IsMemberOf(SceneContext* context, Entity root, Entity e);
	// インスタンスの中での e の ID (ルートなら展開結果のルート ID)。
	static std::string InstanceId(SceneContext* context, Entity root, Entity e, const prefab::Expanded& baseline);
	// インスタンスの今の状態 (ID はソースの展開後 ID)。
	static prefab::Expanded CaptureInstance(SceneContext* context, Entity root, const prefab::Expanded& baseline);
	// インスタンスの Override。ソースが読めなければ nullopt。
	static std::optional<prefab::Overrides> ComputeOverrides(SceneContext* context, Entity root, std::string* error = nullptr);
	// 1 Entity の Component を YAML ({Component: 名前, ...}) で。PrefabComponent / PrefabLinkComponent は除く。
	static std::vector<YAML::Node> EncodeEntity(SceneContext* context, Entity e);

	struct SyncStats {
		size_t created = 0;
		size_t destroyed = 0;
		size_t changed = 0;
	};
	// インスタンスを target (ソースの展開結果 + Override) と同じ状態にする。Entity は作り直さず値だけを直す。
	static SyncStats SyncInstance(SceneContext* context, Entity root, const prefab::Expanded& target);

	// Override をソース Prefab へ書き込み、全 Scene のインスタンスへ伝搬する (Undo 不可)。
	static bool ApplyOverrides(SceneContext* context, Entity root, const prefab::Overrides& overrides, std::string* error = nullptr);
	// インスタンスの全 Override (追加した子 Entity を含む) をソースへ。
	static bool ApplyAll(SceneContext* context, Entity root, std::string* error = nullptr);
	// インスタンスをソースと同じ状態に戻す (追加した子 Entity は残す)。
	static bool RevertAll(SceneContext* context, Entity root, std::string* error = nullptr);
	// 指定した Override だけをソースの値へ戻す (プロパティ単位の Revert)。
	static bool RevertOverrides(SceneContext* context, Entity root, const prefab::Overrides& toRevert, std::string* error = nullptr);
	// インスタンスを普通の Entity 階層にする (PrefabComponent / PrefabLinkComponent を外す)。
	static void Unpack(SceneContext* context, Entity root);

	// ソース Prefab (path) を書き換え、依存するインスタンス (入れ子 / Variant 経由も) を全 Scene で更新する。
	// write は保存先へ書き込む関数。失敗時は何も更新しない。
	static bool ModifySource(SceneContext* context, const std::string& path, const std::function<bool(std::string* error)>& write,
		std::string* error = nullptr);
	// beforeSync: 書き込み後・インスタンスの同期前に呼ぶ (保存した階層を新しいソースのメンバーにする等)。
	static bool ModifySourceWithHook(SceneContext* context, const std::string& path, const std::function<bool(std::string* error)>& write,
		const std::function<void()>& beforeSync, std::string* error = nullptr);

	// basePath の Variant (ルートが basePath のインスタンスで Override なし) を variantPath に作る。
	static bool CreateVariant(SceneContext* context, const std::string& basePath, const std::string& variantPath, std::string* error = nullptr);

	// ---- Prefab 編集モード ---------------------------------------------------

	// Prefab 文書をそのまま (入れ子は入れ子のインスタンスとして) Scene に開く。ルートの Entity。
	static Entity OpenForEditing(SceneContext* context, const std::string& path, std::string* error = nullptr);
	// 編集モードの Scene の内容を Prefab へ保存し、依存するインスタンスへ伝搬する。
	static bool SaveEditing(SceneContext* context, Entity root, const std::string& path, std::string* error = nullptr);
};

// Scene::Save 用 (ISSUE-056)。インスタンスのルートは PrefabInstance (Source + Override)、子は PrefabMember の Entry として書く。
// 普通の Entity には false を返す (呼び出し側が全 Component を書く。PrefabLinkComponent は書かない)。
class PrefabSceneWriter {
public:
	explicit PrefabSceneWriter(SceneContext* context);
	~PrefabSceneWriter();
	PrefabSceneWriter(const PrefabSceneWriter&) = delete;
	PrefabSceneWriter& operator=(const PrefabSceneWriter&) = delete;

	bool Write(Entity e, YAML::Node& entityNode);

private:
	struct Impl;
	std::unique_ptr<Impl> m;
};
