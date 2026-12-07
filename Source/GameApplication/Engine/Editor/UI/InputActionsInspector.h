// =======================================================================
//
// InputActionsInspector.h
//
// =======================================================================
#pragma once

#include <filesystem>

class InputService;

// Assets Browser で選んだ .inputactions を Inspector で編集する (Map / Action / Binding の追加・削除、
// 値の変更、保存、実行中の InputActionSystem への反映、User Rebind の確認と取り消し)。
namespace InputActionsInspector {

bool IsInputActionsFile(const std::filesystem::path& path);

// path を編集対象にする (空 path で解除)。Hierarchy の Entity 選択より後に描かれる。
void Inspect(const std::filesystem::path& path);
bool HasInspectedAsset();
void ClearInspectedAsset();

// Inspector Window の中に描く。input は nullptr でもよい (Runtime 関係の UI を省く)。
void Draw(InputService* input);

} // namespace InputActionsInspector
