// =======================================================================
//
// PrefabInspectorPanel.h
//
// ISSUE-056: Inspector の Prefab 表示。
//   - インスタンス (ルート / メンバー) の情報と Apply All / Revert All / Prefab を開く / Unpack
//   - Component ごとに Override されたプロパティを太字で並べ、プロパティ単位の Apply / Revert
//   - 削除された Component の一覧と Revert
//   - Prefab 編集モードのバナー (保存 / 閉じる)
//
// =======================================================================
#pragma once

#include <string>

#include "Entity/Entity.h"
#include "Scene/Prefab/PrefabDocument.h"

class EditorService;
struct SceneContext;

namespace PrefabInspectorPanel {

// 選択中の Entity の Prefab 状態 (数フレームごとに作り直す)。
struct EntityOverrides {
	bool active = false;          // インスタンスのルートかメンバー
	bool isRoot = false;
	bool added = false;           // インスタンスの中にあるがソースに無い (追加した) Entity
	SceneContext* context = nullptr;
	Entity root{};
	Entity entity{};
	std::string id;               // 展開後の ID
	std::string sourcePath;
	std::string error;            // ソースを読めないなど
	size_t totalCount = 0;        // インスタンス全体の Override 数
	prefab::Overrides overrides;  // この Entity の Override
};

// 選択中の Entity の状態を返す (キャッシュ付き)。
const EntityOverrides& Query(SceneContext* context, Entity entity);
// Apply / Revert / 編集など、状態が変わったときに呼ぶ。
void Invalidate();

// Prefab 編集モードのバナー。開いていなければ何も描かない。
void DrawStageBanner(EditorService* editor);
// エンティティヘッダーの下に描く (インスタンス情報と全体操作)。
void DrawInstanceSection(EditorService* editor, const EntityOverrides& state);
// componentName の Component に Override (値の変更 / 追加) があるか。
bool IsComponentOverridden(const EntityOverrides& state, const std::string& componentName);
// Component のセクションの先頭に描く (Override されたプロパティを太字で、Apply / Revert 付き)。
void DrawComponentOverrides(EditorService* editor, const EntityOverrides& state, const std::string& componentName);
// 削除された Component (ソースにはある) の一覧。
void DrawRemovedComponents(EditorService* editor, const EntityOverrides& state);

// 太字風の文字 (1px ずらして重ね描き)。
void BoldText(const char* text);

} // namespace PrefabInspectorPanel
