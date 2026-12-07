// =======================================================================
//
// ScriptEditorPanel.h
//
// Script からの Editor 拡張 (ISSUE-069) を Editor に出す。
//
//   - Main Menu の "Scripts": Script.dll が SCRIPT_MENU_ITEM で登録した項目 ('/' で入れ子) と、
//     "Windows" (SCRIPT_EDITOR_WINDOW で登録したウィンドウの開閉)、Script DLL の再読み込み
//   - 開いている Script ウィンドウを毎フレーム描く
//
// 項目は毎フレーム Script.dll に問い合わせるので、ホットリロード後もそのまま反映される。
// ウィンドウの開閉はタイトルで覚えるので、リロードしても開いたまま。
//
// =======================================================================
#pragma once

#include "Editor/InterFace/IEditorUI.h"

class EditorService;
class ScriptSystem;
struct SceneContext;

class ScriptEditorPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

	// MenuBar が Main Menu の中で呼ぶ。
	static void DrawMenu(EditorService* editor);

private:
	EditorService* m_editor = nullptr;
};
