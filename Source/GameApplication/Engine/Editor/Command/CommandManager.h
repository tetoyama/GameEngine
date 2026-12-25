// =======================================================================
// 
// CommandManager.h
// 
// =======================================================================
#pragma once

#include "ICommand.h"
#include <stack>
#include <cstdint>
#include <memory>

class CommandManager {
public:
	CommandManager() = default;
	~CommandManager() = default;

	// コマンドを実行してアンドゥスタックに積む
	void Execute(std::unique_ptr<ICommand> cmd);

	// アンドゥ（1ステップ元に戻す）
	void Undo();

	// リドゥ（1ステップやり直す）
	void Redo();

	// スタックをクリアする（シーン切り替え時など）
	void Clear();

	// コマンドをスタックに積むだけ（Execute は呼ばない）
	// 既に外部で実行済みの操作（ImGuizmo など）に使う
	void Push(std::unique_ptr<ICommand> cmd);

	// 編集のたびに進む番号と、最後に保存した時の番号。Clear では変わらない (再生の開始でも呼ばれるため)。
	uint64_t Revision() const { return m_revision; }
	bool HasUnsavedChanges() const { return m_revision != m_savedRevision; }
	void MarkEdited(){ ++m_revision; }
	void MarkSaved(){ m_savedRevision = m_revision; }

	// 今の操作が、履歴に残さない一時的な値 (タイムラインの下見) だけを変えたものなら true を返す関数。
	inline static bool (*IsTemporaryEdit)() = nullptr;
	// 一時的な値を元へ戻す関数。Undo と Redo は、必ず本来の値に対して行う。
	inline static void (*EndTemporary)() = nullptr;

	bool CanUndo() const { return !m_undoStack.empty(); } // Undo 可能な履歴があるか
	bool CanRedo() const { return !m_redoStack.empty(); } // Redo 可能な履歴があるか

	// スタック先頭コマンドの操作名を返す（UI ヒント用）
	std::string PeekUndoDescription() const {
		return m_undoStack.empty() ? "" : m_undoStack.top()->GetDescription();
	}
	std::string PeekRedoDescription() const {
		return m_redoStack.empty() ? "" : m_redoStack.top()->GetDescription();
	}

private:
	void _ClearRedoStack() {
		while (!m_redoStack.empty()) m_redoStack.pop();
	}

	std::stack<std::unique_ptr<ICommand>> m_undoStack;
	std::stack<std::unique_ptr<ICommand>> m_redoStack;
	uint64_t m_revision = 1, m_savedRevision = 1;
};
