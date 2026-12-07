// =======================================================================
//
// CompositeCommand.h
//
// 複数のコマンドを 1 回の Undo / Redo で戻せる 1 つのコマンドにまとめる (ISSUE-055)。
// Execute は登録順、Undo は逆順に呼ぶ。
//
// =======================================================================
#pragma once

#include "ICommand.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class CompositeCommand : public ICommand {
public:
	explicit CompositeCommand(std::string description)
		: m_description(std::move(description)) {}

	void Add(std::unique_ptr<ICommand> command){
		if(command) m_commands.push_back(std::move(command));
	}

	bool Empty() const { return m_commands.empty(); }
	std::size_t Size() const { return m_commands.size(); }

	// 子コマンドの後に呼ぶ (選択の付け直しなど)。
	std::function<void()> afterExecute;
	std::function<void()> afterUndo;

	void Execute() override {
		for(auto& command : m_commands) command->Execute();
		if(afterExecute) afterExecute();
	}

	void Undo() override {
		for(auto iterator = m_commands.rbegin(); iterator != m_commands.rend(); ++iterator){
			(*iterator)->Undo();
		}
		if(afterUndo) afterUndo();
	}

	std::string GetDescription() const override { return m_description; }

	bool ClearsUndoHistory() const override {
		for(const auto& command : m_commands) if(command->ClearsUndoHistory()) return true;
		return false;
	}

	bool ClearsRedoOnUndo() const override {
		for(const auto& command : m_commands) if(command->ClearsRedoOnUndo()) return true;
		return false;
	}

private:
	std::string m_description;
	std::vector<std::unique_ptr<ICommand>> m_commands;
};
