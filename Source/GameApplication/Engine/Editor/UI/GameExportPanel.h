// =======================================================================
//
// GameExportPanel.h
//
// File > Export Game... : 書き出すゲームの情報 (Project.geproject の Game 欄と開始Scene) の編集と、
// 配れるフォルダの書き出し (Export/GameExporter.h)。書き出しは裏で走るので、編集を続けられる。
//
// =======================================================================
#pragma once

#include <memory>
#include <string>

#include "Editor/InterFace/IEditorUI.h"
#include "Service/Project/ProjectManifest.h"

namespace jobs { struct Job; }

class GameExportPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

	static void Open() { s_open = true; }

private:
	void Load();
	bool Save();

	inline static bool s_open = false;
	EditorService* m_editor = nullptr;
	bool m_loaded = false;
	project::ProjectManifest m_manifest;
	std::string m_output;
	bool m_check = true;
	std::string m_message;
	std::shared_ptr<jobs::Job> m_job;
};
