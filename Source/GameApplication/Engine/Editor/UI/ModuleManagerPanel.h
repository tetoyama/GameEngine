// =======================================================================
//
// ModuleManagerPanel.h
//
// Projectで有効にする Engine Module を編集する Editor Panel。
// 変更は Project.geproject へ保存され、次回起動時に反映される。
// Projectを開いていない (従来互換モード) 場合は読み取り専用。
//
// =======================================================================
#pragma once

#include <string>

#include "Editor/InterFace/IEditorUI.h"
#include "Project/ProjectManifest.h"

class ModuleManagerPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override;
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

private:
	void Revert();
	void SetEnabledWithDependencies(const std::string& id, bool enabled);

	EditorService* m_editor = nullptr;
	project::ProjectManifest m_pending;
	bool m_dirty = false;
	std::string m_status;
	bool m_statusIsError = false;
};
