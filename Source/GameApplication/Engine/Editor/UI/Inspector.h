// =======================================================================
// 
// Inspector.h
// 
// =======================================================================
#pragma once

#include "GameApplication.h"

#include "Editor/editorService.h"
#include "Editor/InterFace/IEditorUI.h"

#include <unordered_set>
#include <string>
#include "Entity/Entity.h"

struct SceneContext;

// インスペクタ（コンポーネント編集）UI
class Inspector: public IEditorUI{

public:
	void Initialize(EditorService* editor) override{
		m_editor = editor;
	}
	void Finalize() override{}
	void Draw(const EditorDrawContext ctx) override;

private:
	// 複数選択時 (ISSUE-055、InspectorMulti.cpp)。共通コンポーネントの共通プロパティを一括編集する。
	void DrawComponentValueMenu(const std::string& componentName);
	void DrawMulti();
	void DrawMultiEntityStateToggles();
	void DrawMultiTransform();
	void DrawMultiComponent(const std::string& componentName);

	EditorService* m_editor = nullptr;
};
