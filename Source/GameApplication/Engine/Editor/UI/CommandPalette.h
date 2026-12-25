// =======================================================================
//
// CommandPalette.h
//
// Ctrl+P で開く検索。名前の一部を打って、Scene や資産を開く・Entity を選ぶ・メニューの操作をする・
// 選択中の Entity に Component を足す。先頭の 1 文字で種類を絞れる:  > 操作  @ Entity  + Component  / 資産
//
// Scene や資産を「開く」動作もここにまとめ、Assets Browser と共有する。
//
// =======================================================================
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "Editor/InterFace/IEditorUI.h"

class CommandPalette final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

	void Open(const std::string& text = {});

	// 種類に合った開き方をする (Scene / Prefab / Animator / 材質グラフ / 入力設定)。開き方の無い物は false。path は UTF-8。
	bool OpenAsset(const std::string& path);
	// 今の Scene を閉じて開く。保存していない変更があれば先に尋ねる。
	void OpenScene(const std::string& path);

	// 打った文字にどれだけ合うか。合わなければ -1。大文字小文字は区別しない。
	static int Match(const std::string& text, const std::string& query);

private:
	enum class Kind { Command, Entity, Component, Asset };
	struct Item {
		Kind kind = Kind::Command;
		std::string label;
		std::string detail;
		std::function<void()> run;
	};
	void Collect();
	void Filter();
	void DrawUnsavedDialog();
	void LoadPendingScene();

	EditorService* m_editor = nullptr;
	bool m_openRequested = false;
	bool m_focus = false;
	char m_text[256] = "";
	std::vector<Item> m_items;
	std::vector<const Item*> m_shown;
	int m_selected = 0;
	bool m_scroll = false;

	std::string m_sceneToAsk;
	std::string m_sceneToLoad;
};
