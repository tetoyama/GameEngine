// =======================================================================
// 
// Hierarchy.h
// 
// =======================================================================
#pragma once

#include "GameApplication.h"

#include "Editor/editorService.h"
#include "Editor/InterFace/IEditorUI.h"
#include "Registry/componentRegistry.h"
#include "Registry/entityRegistry.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include "Entity/Entity.h"

struct SceneContext;

// ヒエラルキー（シーン階層）表示UI
class Hierarchy: public IEditorUI{

public:
	void Initialize(EditorService* editor) override{
		m_editor = editor;
	}
	void Finalize() override{}
	void Draw(const EditorDrawContext ctx) override;

	// 選択は EditorService::selection が持つ (ISSUE-055)。
	// Delete / Ctrl+D / F。Hierarchy と Editor View がフォーカス中に呼ぶ。
	static void HandleSelectionShortcuts(EditorService* editor);

private:
	// クリック: 単一選択、Ctrl: 追加・解除、Shift: アンカーからの範囲選択。
	void HandleRowClick(SceneContext* context, Entity entity);

	using ChildMap = std::unordered_map<Entity, std::vector<Entity>>;
	struct HierarchyRow {
		Entity entity = 0;
		int depth = 0;
		bool isLastChild = false;
		bool hasChildren = false;
		bool opened = false;
		std::vector<bool> ancestorContinuations;
	};

	std::uint32_t HierarchyOpenStateID(SceneContext* context, Entity entity) const;
	void CollectHierarchyRows(
		Entity entity,
		SceneContext* context,
		const ChildMap& children,
		const std::string& lowerSearch,
		int depth,
		bool isLastChild,
		const std::vector<bool>& ancestorContinuations
	);
	// false: 行のEntityが削除された（子孫行はこのFrameでは描かない）。
	bool DrawHierarchyRow(
		const HierarchyRow& row,
		std::size_t rowIndex,
		SceneContext* context,
		const ChildMap& children
	);

	std::vector<HierarchyRow> m_rows;
	EditorService* m_editor = nullptr;

	Entity pendingRenameEntity = 0;
	// Shift 範囲選択の起点 (最後に普通にクリックした行)。
	Entity m_rangeAnchor{};
	// 削除で他の行の Entity が消えたFrameは、残りの行を描かない。
	bool m_abortRows = false;

	char searchBuffer[256] = "";
	char renameBuffer[256] = "";

	bool m_showBreadcrumbs = true;
	bool m_showComponentGlyphs = true;
	bool m_showActiveState = true;
	bool m_alternateRows = true;
};
