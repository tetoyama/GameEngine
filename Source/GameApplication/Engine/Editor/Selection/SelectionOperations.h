// =======================================================================
//
// SelectionOperations.h
//
// 選択集合に対する編集操作 (ISSUE-055)。どれも 1 回の Undo で戻せる 1 つのコマンドにする。
// Hierarchy / Inspector / Editor View / 自動化 API が同じ関数を使う。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "Entity/Entity.h"

class EditorService;
struct SceneContext;

namespace SelectionOperations {

// 選択中の Entity (祖先が選択されているものは祖先ごと) を削除する。削除した数を返す。
std::size_t DeleteSelection(EditorService* editor);

// 選択中の Entity を複製し、複製を選択する。複製した数を返す。
std::size_t DuplicateSelection(EditorService* editor);

// 選択中の Entity を控える / 控えて削除する / 控えたものを context へ貼り付けて選択する。扱った数を返す。
std::size_t CopySelection(EditorService* editor);
std::size_t CutSelection(EditorService* editor);
std::size_t Paste(EditorService* editor, SceneContext* context);
bool CanPaste();

// 選択中の Entity を newParent の子にする (0 なら親を外す)。
// newParent 自身・その祖先にあたる Entity は対象外。変更した数を返す。
std::size_t ParentSelection(EditorService* editor, Entity newParent);

// 選択中の Entity に DisabledComponent / StaticEntityComponent などのタグを付け外しする。
// componentName は登録名。変更した数を返す。
std::size_t SetTagOnSelection(EditorService* editor, const std::string& componentName, bool shouldExist);

// ---- Component の控え ----
// 選択中の Entity 全部に効き、1 回の Undo で戻る。Prefab の結び付きと名前は対象外。

// entity の Component の値を控える。
bool CopyComponent(SceneContext* context, Entity entity, const std::string& componentName);
// 控えている Component の登録名 (無ければ空)。
std::string CopiedComponentName();
// 控えた値を入れる。その Component を持たない Entity には追加する。変えた数を返す。
std::size_t PasteComponent(EditorService* editor);
// 選択中の Entity の Component を、追加した直後の値に戻す。変えた数を返す。
std::size_t ResetComponent(EditorService* editor, const std::string& componentName);

// 祖先をたどって ancestor に当たるか (循環しても止まる)。
bool IsDescendantOf(SceneContext* context, Entity entity, Entity ancestor);

} // namespace SelectionOperations
