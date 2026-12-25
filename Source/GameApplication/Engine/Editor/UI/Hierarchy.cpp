// =======================================================================
// 
// Hierarchy.cpp
// 
// =======================================================================
#include "Hierarchy.h"
#include "Project/ProjectAssetPaths.h"

#include <ImGui/imgui_internal.h>

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

#include <commdlg.h>
#include <sceneManager.h>

#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ViewWindow.h"
#include "Editor/Selection/SelectionOperations.h"
#include <functional>
#include "Editor/UI/ModernImGui/ModernImGui.h"
#include "Editor/UI/ModernImGui/EditorIconWidgets.h"
#include "Editor/UI/ModernImGui/HierarchyDecoratorWidgets.h"
#include "Editor/Command/ComponentCommand.h"
#include "Editor/Command/EntityCommand.h"
#include "Editor/Command/PrefabCommand.h"
#include <scene.h>
#include <Component/transformComponent.h>
#include <Component/entityNameComponent.h>
#include <Component/PrefabComponent.h>
#include "Scene/Component/EntityStateComponents.h"
#include "Prefab/PrefabSystem.h"
#include "Editor/UI/PrefabInspectorPanel.h"
#include "Service/Config/configSystem.h"

namespace {

std::string ToLower(const std::string& source){
	std::string result = source;
	std::transform(
		result.begin(),
		result.end(),
		result.begin(),
		[](unsigned char value){
			return static_cast<char>(std::tolower(value));
		}
	);
	return result;
}

bool EntityMatchesSearch(
	Entity entity,
	SceneContext* context,
	const std::string& lowerSearch
){
	if(lowerSearch.empty()) return true;
	const auto* name =
		context->component->GetComponent<NameComponent>(entity);
	return ToLower(name ? name->name : "Entity").find(lowerSearch) !=
		std::string::npos;
}

using HierarchyChildMap = std::unordered_map<Entity, std::vector<Entity>>;

bool HasMatchingChild(
	Entity entity,
	SceneContext* context,
	const HierarchyChildMap& children,
	const std::string& lowerSearch
){
	const auto found = children.find(entity);
	if(found == children.end()) return false;

	for(Entity child : found->second){
		if(EntityMatchesSearch(child, context, lowerSearch) ||
		   HasMatchingChild(child, context, children, lowerSearch)){
			return true;
		}
	}
	return false;
}

void SetHierarchyEntityActive(
	EditorService* editor,
	SceneContext* context,
	Entity entity,
	bool active
){
	if(!editor || !context || !context->component || !context->entity ||
	   !context->entity->IsAlive(entity)){
		return;
	}

	ComponentRegistry* registry = context->component;
	const bool isDisabled =
		registry->HasComponent<DisabledComponent>(entity);
	if(active == !isDisabled) return;

	if(!active){
		auto command = std::make_unique<ComponentAddCommand>(
			context,
			entity,
			"DisabledComponent",
			[registry](Entity target){
				registry->AddComponent<DisabledComponent>(target);
			}
		);
		editor->commandManager.Execute(std::move(command));
		return;
	}

	const ComponentTypeID typeID =
		registry->GetComponentIDByName("DisabledComponent");
	if(typeID == INVALID_COMPONENT_TYPE_ID) return;

	const ComponentView component =
		registry->GetComponentByID(entity, typeID);
	if(!component) return;

	auto command = std::make_unique<ComponentRemoveCommand>(
		context,
		entity,
		component
	);
	editor->commandManager.Execute(std::move(command));
}

std::vector<MImGui::HierarchyAccessoryGlyph> BuildHierarchyGlyphs(
	EditorService* editor,
	ComponentRegistry* registry,
	Entity entity
){
	std::vector<MImGui::HierarchyAccessoryGlyph> glyphs;
	if(!editor || !registry) return glyphs;

	bool hasCollider = false;
	std::vector<std::string> otherComponents;
	const std::vector<ComponentView> components =
		registry->GetInspectorComponentViewsOfEntitySorted(entity);

	for(ComponentView component : components){
		const std::string componentName =
			registry->GetComponentName(component);
		if(componentName.empty() ||
		   componentName == "NameComponent" ||
		   componentName == "TransformComponent" ||
		   componentName == "PrefabComponent" ||
		   componentName == "DisabledComponent"){
			continue;
		}

		if(componentName == "ColliderComponent"){
			hasCollider = true;
			continue;
		}
		otherComponents.push_back(componentName);
	}

	if(hasCollider){
		glyphs.push_back({
			editor->icons.Get(EditorIcon::Collider),
			"ColliderComponent"
		});
	}

	if(!otherComponents.empty()){
		std::string tooltip = otherComponents.size() == 1
			? otherComponents.front()
			: std::to_string(otherComponents.size()) + " additional components";
		if(otherComponents.size() > 1){
			for(const std::string& componentName : otherComponents){
				tooltip += "\n";
				tooltip += componentName;
			}
		}
		glyphs.push_back({
			editor->icons.Get(EditorIcon::Component),
			std::move(tooltip)
		});
	}

	return glyphs;
}

} // namespace

void Hierarchy::Draw(const EditorDrawContext ctx){
	(void)ctx;

	ImGuiWindowClass windowClass;
	windowClass.DockNodeFlagsOverrideSet =
		ImGuiDockNodeFlags_NoWindowMenuButton;
	ImGui::SetNextWindowClass(&windowClass);

	bool* showSceneHierarchy =
		&m_editor->GetUI<MenuBar>()->showSceneHierarchy;
	if(!showSceneHierarchy || !*showSceneHierarchy) return;

	if(!ImGui::Begin("Hierarchy", showSceneHierarchy, MImGui::StartupWindowFlags())){
		ImGui::End();
		return;
	}

	const MImGui::Theme& modernTheme = MImGui::GetTheme();

	// ISSUE-056: Prefab 編集モード中は上端に保存 / 閉じるのバナーを出す。
	PrefabInspectorPanel::DrawStageBanner(m_editor);

	// 名前変更中の Entity が選択から外れた (消えた・別の行を選んだ) ら名前変更をやめる。
	if(pendingRenameEntity != 0 && m_editor->selection.Active() != pendingRenameEntity){
		pendingRenameEntity = 0;
	}

	for(auto& scenePair : m_editor->sceneManager->GetActiveScenes()){
		SceneContext* context = scenePair.second->GetSceneContext();
		EntityRegistry* entityRegistry = context->entity;
		ComponentRegistry* componentRegistry = context->component;
		const auto entities = entityRegistry->GetAllAlive();

		ImGui::PushID(scenePair.first.c_str());
		ImGuiStorage* sceneStorage = ImGui::GetStateStorage();
		const ImGuiID sceneOpenID = ImGui::GetID("HierarchySceneOpenState");
		bool sceneOpen = sceneStorage->GetBool(sceneOpenID, true);

		const MImGui::HierarchySceneHeaderResult sceneHeader =
			MImGui::HierarchySceneHeader(
				"##SceneHeader",
				scenePair.second->SceneName.c_str(),
				m_editor->icons.Get(EditorIcon::Hierarchy),
				static_cast<int>(entities.size()),
				sceneOpen
			);
		sceneOpen = sceneHeader.open;
		sceneStorage->SetBool(sceneOpenID, sceneOpen);

		if(ImGui::BeginPopupContextItem("##SceneContext")){
			if(ImGui::MenuItem("Save scene as...")){
				const std::string oldSavePath = scenePair.second->ScenePath;
				scenePair.second->ScenePath.clear();
				// 取り消した時だけ元のファイルへ戻す。保存できたら、以後の保存先は新しいファイル。
				if(!scenePair.second->Save()) scenePair.second->ScenePath = oldSavePath;
			}
			if(ImGui::MenuItem("Delete Scene")){
				scenePair.second->isDestroy = true;
				m_editor->selection.OnSceneDestroyed(context);
			}
			ImGui::EndPopup();
		}

		// 消えた Entity は EditorSelection::Prune が毎 Frame 外す。
		std::function<void()> onPrefabUndone;

		if(ImGui::BeginDragDropTarget()){
			// Scene の見出しに Entity を落とすと親を外す (複数選択ならまとめて)。
			if(const ImGuiPayload* payload =
				ImGui::AcceptDragDropPayload("ENTITY_DRAG_DROP")){
				IM_ASSERT(payload->DataSize == sizeof(Entity));
				const Entity draggedEntity =
					*static_cast<const Entity*>(payload->Data);
				if(!m_editor->selection.Contains(context, draggedEntity)){
					m_editor->selection.Select(context, draggedEntity);
				}
				SelectionOperations::ParentSelection(m_editor, Entity());
			}
			if(const ImGuiPayload* payload =
				ImGui::AcceptDragDropPayload("ASSET_PATH")){
				if(payload->DataSize > 0 && context->prefab){
					std::string path(
						static_cast<const char*>(payload->Data),
						payload->DataSize - 1
					);
					if(std::filesystem::path(path).extension() == ".prefab"){
						auto command = std::make_unique<PrefabInstantiateCommand>(
							context,
							path,
							false,
							[this](EntityRef reference){
								if(reference){
									m_editor->selection.Select(reference.GetScene(), reference.GetEntityID());
								}
							},
							onPrefabUndone
						);
						m_editor->commandManager.Execute(std::move(command));
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		if(sceneOpen){
			ImGui::Dummy(ImVec2(0.0f, 4.0f));

			const float addWidth = 74.0f;
			if(MImGui::IconButton(
				"AddEntity",
				"Add",
				m_editor->icons.Get(EditorIcon::Add),
				ImVec2(addWidth, modernTheme.compactHeight),
				MImGui::ButtonKind::Secondary,
				14.0f
			)){
				ImGui::OpenPopup("##AddEntityPopup");
			}

			if(ImGui::BeginPopup("##AddEntityPopup")){
				if(ImGui::MenuItem("Empty")){
					auto command = std::make_unique<EntityCreateCommand>(
						context,
						0,
						[this](Entity entity, SceneContext* createdContext){
							m_editor->selection.Select(createdContext, entity);
						}
					);
					m_editor->commandManager.Execute(std::move(command));
				}

				if(ImGui::BeginMenu("Template")){
					ConfigService* config =
						m_editor->sceneManager->GetContext()->config;
					// Template PrefabはEngine同梱。Project側に同名Directoryがあればそれを優先する。
					const std::filesystem::path templateDirectory =
						project::ResolveAssetFsPath(config
							? config->appConfig.templateDir
							: APPCONFIG{}.templateDir);
					std::error_code error;
					if(std::filesystem::exists(templateDirectory, error) &&
					   !error){
						for(const auto& entry :
							std::filesystem::directory_iterator(
								templateDirectory,
								error
							)){
							if(error) break;
							if(entry.path().extension() != ".prefab") continue;

							const std::string stem = entry.path().stem().string();
							if(ImGui::MenuItem(stem.c_str()) && context->prefab){
								const std::string templatePath = entry.path().string();
								auto command =
									std::make_unique<PrefabInstantiateCommand>(
										context,
										templatePath,
										true,
										[this](EntityRef reference){
											if(reference){
												m_editor->selection.Select(reference.GetScene(), reference.GetEntityID());
											}
										},
										onPrefabUndone
									);
								m_editor->commandManager.Execute(std::move(command));
							}
						}
					} else{
						ImGui::TextDisabled("(no templates found)");
					}
					ImGui::EndMenu();
				}

				if(ImGui::MenuItem("Prefab") && context->prefab){
					OPENFILENAMEA openFile = {};
					char filename[MAX_PATH] = "";
					openFile.lStructSize = sizeof(openFile);
					openFile.lpstrFilter =
						"Prefab Files (*.prefab)\0*.prefab\0All Files (*.*)\0*.*\0";
					openFile.lpstrFile = filename;
					openFile.nMaxFile = MAX_PATH;
					openFile.lpstrInitialDir = "Asset\\Prefab";
					openFile.Flags =
						OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
					openFile.lpstrDefExt = "prefab";
					if(GetOpenFileNameA(&openFile)){
						const std::string prefabPath(filename);
						auto command = std::make_unique<PrefabInstantiateCommand>(
							context,
							prefabPath,
							false,
							[this](EntityRef reference){
								if(reference){
									m_editor->selection.Select(reference.GetScene(), reference.GetEntityID());
								}
							},
							onPrefabUndone
						);
						m_editor->commandManager.Execute(std::move(command));
					}
				}
				ImGui::EndPopup();
			}

			ImGui::SameLine();
			const float optionsWidth = 30.0f;
			const float remainingWidth = ImGui::GetContentRegionAvail().x;
			const bool showOptionsButton = remainingWidth >= 112.0f;
			const float searchWidth = showOptionsButton
				? (std::max)(
					64.0f,
					remainingWidth - optionsWidth -
						ImGui::GetStyle().ItemSpacing.x
				)
				: -1.0f;
			MImGui::SearchField(
				"##search",
				"Search objects...",
				searchBuffer,
				sizeof(searchBuffer),
				searchWidth
			);

			if(showOptionsButton){
				ImGui::SameLine();
				if(MImGui::Button(
					"...##HierarchyAppearance",
					ImVec2(optionsWidth, modernTheme.compactHeight),
					MImGui::ButtonKind::Ghost
				)){
					ImGui::OpenPopup("HierarchyAppearancePopup");
				}
				if(ImGui::IsItemHovered()){
					ImGui::SetTooltip("Hierarchy appearance");
				}
			}

			if(ImGui::BeginPopup("HierarchyAppearancePopup")){
				ImGui::TextUnformatted("Hierarchy Appearance");
				ImGui::TextDisabled("Visual aids can be toggled independently.");
				ImGui::Separator();
				MImGui::Toggle("Breadcrumbs", &m_showBreadcrumbs);
				MImGui::Toggle("Component Info", &m_showComponentGlyphs);
				MImGui::Toggle("Active State", &m_showActiveState);
				MImGui::Toggle("Alternating Rows", &m_alternateRows);
				ImGui::EndPopup();
			}

			ImGui::Dummy(ImVec2(0.0f, 5.0f));

			HierarchyChildMap children;
			std::vector<Entity> roots;
			children.reserve(entities.size());
			roots.reserve(entities.size());

			for(const Entity& entity : entities){
				if(!entityRegistry->IsAlive(entity)) continue;
				const auto* transform =
					componentRegistry->GetComponent<TransformComponent>(entity);
				if(transform && transform->parent != 0){
					children[transform->parent].push_back(entity);
				} else{
					roots.push_back(entity);
				}
			}

			const std::string lowerSearch = ToLower(searchBuffer);
			std::vector<Entity> visibleRoots;
			visibleRoots.reserve(roots.size());
			for(Entity entity : roots){
				const bool match =
					EntityMatchesSearch(entity, context, lowerSearch);
				const bool childMatch = !lowerSearch.empty() &&
					HasMatchingChild(entity, context, children, lowerSearch);
				if(match || childMatch) visibleRoots.push_back(entity);
			}

			// 展開済みの行だけを平坦な一覧にし、画面に見えている行だけを描く
			// (ISSUE-030)。開閉状態は従来と同じ ImGuiStorage の ID を使う。
			m_rows.clear();
			m_rows.reserve(roots.size());
			const std::vector<bool> noAncestorContinuations;
			for(std::size_t index = 0; index < visibleRoots.size(); ++index){
				CollectHierarchyRows(
					visibleRoots[index],
					context,
					children,
					lowerSearch,
					0,
					index + 1 == visibleRoots.size(),
					noAncestorContinuations
				);
			}

			int pinnedRow = -1;
			for(std::size_t index = 0; index < m_rows.size(); ++index){
				if(m_rows[index].entity == m_editor->selection.Active() &&
				   m_editor->selection.Context() == context){
					pinnedRow = static_cast<int>(index);
					break;
				}
			}

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(m_rows.size()));
			// 名前変更中の行は画面外でも入力欄を維持する。
			if(pinnedRow >= 0 && pendingRenameEntity != 0){
				clipper.IncludeItemByIndex(pinnedRow);
			}
			// 削除された行の子孫は従来どおりそのFrameでは描かない。
			int skipDeeperThan = -1;
			m_abortRows = false;
			while(clipper.Step()){
				for(int rowIndex = clipper.DisplayStart;
					rowIndex < clipper.DisplayEnd;
					++rowIndex){
					const HierarchyRow& row =
						m_rows[static_cast<std::size_t>(rowIndex)];
					if(m_abortRows){
						ImGui::Dummy(ImVec2(0.0f, modernTheme.compactHeight));
						continue;
					}
					if(skipDeeperThan >= 0){
						if(row.depth > skipDeeperThan){
							ImGui::Dummy(ImVec2(0.0f, modernTheme.compactHeight));
							continue;
						}
						skipDeeperThan = -1;
					}
					if(!DrawHierarchyRow(
						row,
						static_cast<std::size_t>(rowIndex),
						context,
						children
					)){
						skipDeeperThan = row.depth;
					}
				}
			}
			clipper.End();
		}

		ImGui::PopID();
		ImGui::Dummy(ImVec2(0.0f, 5.0f));
	}

	// 選択のショートカット (入力欄の編集中は効かない)。
	if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
	   !ImGui::IsAnyItemActive() && pendingRenameEntity == 0){
		HandleSelectionShortcuts(m_editor);
	}

	ImGui::End();
}

void Hierarchy::HandleSelectionShortcuts(EditorService* editor){
	if(!editor) return;
	const ImGuiIO& io = ImGui::GetIO();
	if(ImGui::IsKeyPressed(ImGuiKey_Delete, false)){
		SelectionOperations::DeleteSelection(editor);
	}
	if(io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)){
		SelectionOperations::DuplicateSelection(editor);
	}
	if(!io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_F, false)){
		if(ViewWindow* view = editor->GetUI<ViewWindow>()){
			view->FrameSelected();
		}
	}
}

void Hierarchy::HandleRowClick(SceneContext* context, Entity entity){
	EditorSelection& selection = m_editor->selection;
	const ImGuiIO& io = ImGui::GetIO();

	if(io.KeyShift && m_rangeAnchor && selection.Context() == context){
		// Shift: アンカーからこの行までの可視行をまとめて選ぶ (Ctrl も押していれば追加)。
		int anchorIndex = -1;
		int clickedIndex = -1;
		for(std::size_t index = 0; index < m_rows.size(); ++index){
			if(m_rows[index].entity == m_rangeAnchor) anchorIndex = static_cast<int>(index);
			if(m_rows[index].entity == entity) clickedIndex = static_cast<int>(index);
		}
		if(anchorIndex >= 0 && clickedIndex >= 0){
			const int first = (std::min)(anchorIndex, clickedIndex);
			const int last = (std::max)(anchorIndex, clickedIndex);
			std::vector<Entity> range;
			range.reserve(static_cast<std::size_t>(last - first + 1));
			for(int index = first; index <= last; ++index){
				range.push_back(m_rows[static_cast<std::size_t>(index)].entity);
			}
			selection.SetMany(context, range, io.KeyCtrl, entity);
			return;
		}
	}

	if(io.KeyCtrl){
		selection.Toggle(context, entity);
	} else{
		selection.Select(context, entity);
	}
	m_rangeAnchor = entity;
}

std::uint32_t Hierarchy::HierarchyOpenStateID(
	SceneContext* context,
	Entity entity
) const {
	// PushID(context) / PushID(entity) / GetID("HierarchyOpenState") と同じ値を
	// IDスタックを触らずに求める（全行で呼ぶため）。
	const ImGuiWindow* window = ImGui::GetCurrentWindowRead();
	const ImGuiID seed = window->IDStack.back();
	const void* contextPtr = context;
	const ImGuiID contextID = ImHashData(&contextPtr, sizeof(void*), seed);
	const void* entityPtr = (void*)(intptr_t)entity;
	const ImGuiID entityID = ImHashData(&entityPtr, sizeof(void*), contextID);
	return ImHashStr("HierarchyOpenState", 0, entityID);
}

void Hierarchy::CollectHierarchyRows(
	Entity entity,
	SceneContext* context,
	const ChildMap& children,
	const std::string& lowerSearch,
	int depth,
	bool isLastChild,
	const std::vector<bool>& ancestorContinuations
){
	const auto childIterator = children.find(entity);
	const bool hasChildren =
		childIterator != children.end() && !childIterator->second.empty();

	ImGuiStorage* storage = ImGui::GetStateStorage();
	bool opened = storage->GetBool(HierarchyOpenStateID(context, entity), true);
	if(!lowerSearch.empty() &&
	   HasMatchingChild(entity, context, children, lowerSearch)){
		opened = true;
	}

	HierarchyRow row;
	row.entity = entity;
	row.depth = depth;
	row.isLastChild = isLastChild;
	row.hasChildren = hasChildren;
	row.opened = opened;
	row.ancestorContinuations = ancestorContinuations;
	m_rows.push_back(std::move(row));

	if(!opened || !hasChildren) return;

	std::vector<Entity> visibleChildren;
	visibleChildren.reserve(childIterator->second.size());
	for(Entity child : childIterator->second){
		const bool match =
			EntityMatchesSearch(child, context, lowerSearch);
		const bool childMatch = !lowerSearch.empty() &&
			HasMatchingChild(child, context, children, lowerSearch);
		if(match || childMatch) visibleChildren.push_back(child);
	}

	std::vector<bool> childContinuations = ancestorContinuations;
	if(depth > 0){
		childContinuations.push_back(!isLastChild);
	}

	for(std::size_t index = 0; index < visibleChildren.size(); ++index){
		CollectHierarchyRows(
			visibleChildren[index],
			context,
			children,
			lowerSearch,
			depth + 1,
			index + 1 == visibleChildren.size(),
			childContinuations
		);
	}
}

bool Hierarchy::DrawHierarchyRow(
	const HierarchyRow& hierarchyRow,
	std::size_t rowIndex,
	SceneContext* context,
	const ChildMap& children
){
	(void)children;
	const Entity entity = hierarchyRow.entity;
	const int depth = hierarchyRow.depth;
	const bool isLastChild = hierarchyRow.isLastChild;
	const bool hasChildren = hierarchyRow.hasChildren;
	const std::vector<bool>& ancestorContinuations =
		hierarchyRow.ancestorContinuations;

	ComponentRegistry* registry = context->component;
	auto* name = registry->GetComponent<NameComponent>(entity);
	const std::string displayName = name ? name->name : "Entity";
	EditorSelection& selection = m_editor->selection;
	const bool selected = selection.Contains(context, entity);
	const bool inRenameMode = pendingRenameEntity != 0 &&
		pendingRenameEntity == entity && selection.Active() == entity && selected;
	// ISSUE-056: インスタンスのルートだけでなくメンバー (子) も Prefab の色で表示する。
	const Entity prefabRoot = PrefabSystem::FindInstanceRoot(context, entity);
	const bool isPrefab =
		registry->GetComponent<PrefabComponent>(entity) != nullptr ||
		(prefabRoot && registry->HasComponent<PrefabLinkComponent>(entity));
	const bool active =
		!registry->HasComponent<DisabledComponent>(entity);

	ImGui::PushID(context);
	ImGui::PushID((void*)(intptr_t)entity);

	ImGuiStorage* storage = ImGui::GetStateStorage();
	const ImGuiID openStateID = ImGui::GetID("HierarchyOpenState");
	bool opened = hierarchyRow.opened;

	const std::vector<MImGui::HierarchyAccessoryGlyph> glyphs =
		m_showComponentGlyphs
			? BuildHierarchyGlyphs(m_editor, registry, entity)
			: std::vector<MImGui::HierarchyAccessoryGlyph>{};
	const bool alternate = m_alternateRows &&
		((rowIndex & 1u) != 0u);

	const MImGui::DecoratedHierarchyRowResult row =
		MImGui::DecoratedHierarchyRow(
			"##EntityRow",
			inRenameMode ? "" : displayName.c_str(),
			selected,
			hasChildren,
			opened,
			active,
			m_showActiveState,
			isPrefab,
			depth,
			isLastChild,
			ancestorContinuations,
			glyphs,
			m_showBreadcrumbs,
			alternate
		);
	opened = row.open;
	storage->SetBool(openStateID, opened);

	const ImVec2 rowMin = ImGui::GetItemRectMin();
	const ImVec2 rowMax = ImGui::GetItemRectMax();
	const ImVec2 cursorAfterRow = ImGui::GetCursorPos();
	const bool rowHovered =
		ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);

	if(row.activeToggled){
		SetHierarchyEntityActive(m_editor, context, entity, !active);
	}
	if(row.activated){
		HandleRowClick(context, entity);
	}
	// 右クリックした行が選択外なら、その行だけを選択してからメニューを出す。
	if(!row.accessoryHovered && ImGui::IsItemClicked(ImGuiMouseButton_Right) &&
	   !selection.Contains(context, entity)){
		selection.Select(context, entity);
		m_rangeAnchor = entity;
	}

	if(!row.accessoryHovered && ImGui::BeginDragDropSource()){
		ImGui::SetDragDropPayload(
			"ENTITY_DRAG_DROP",
			&entity,
			sizeof(Entity)
		);
		if(selection.Contains(context, entity) && selection.IsMulti()){
			ImGui::Text("Move %zu objects", selection.Count());
		} else{
			ImGui::Text("Move %s", displayName.c_str());
		}
		ImGui::EndDragDropSource();
	}
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload =
			ImGui::AcceptDragDropPayload("ENTITY_DRAG_DROP")){
			IM_ASSERT(payload->DataSize == sizeof(Entity));
			const Entity draggedEntity =
				*static_cast<const Entity*>(payload->Data);
			if(selection.Contains(context, draggedEntity) && selection.IsMulti()){
				// 複数選択をまとめて子にする (1 回の Undo で戻る)。
				SelectionOperations::ParentSelection(m_editor, entity);
			} else if(draggedEntity != entity &&
				!SelectionOperations::IsDescendantOf(context, entity, draggedEntity)){
				auto* draggedTransform =
					registry->GetComponent<TransformComponent>(draggedEntity);
				const Entity oldParent = draggedTransform
					? draggedTransform->parent
					: Entity(0, 0);
				auto command = std::make_unique<SetParentCommand>(
					context,
					draggedEntity,
					oldParent,
					entity
				);
				m_editor->commandManager.Execute(std::move(command));
			}
		}
		ImGui::EndDragDropTarget();
	}

	if(ImGui::BeginPopupContextItem("##NodeContext")){
		if(ImGui::MenuItem("名前変更")){
			pendingRenameEntity = entity;
			m_editor->selection.Select(context, entity);
			if(name){
				std::strncpy(renameBuffer, name->name.c_str(), sizeof(renameBuffer));
				renameBuffer[sizeof(renameBuffer) - 1] = '\0';
			}
		}

		if(ImGui::BeginMenu("作成")){
			if(ImGui::MenuItem("EmptyParent")){
				auto command = std::make_unique<EmptyParentCommand>(
					context,
					entity,
					[this, context](Entity createdEntity, SceneContext*){
						m_editor->selection.Select(context, createdEntity);
					},
					nullptr
				);
				m_editor->commandManager.Execute(std::move(command));
			}
			if(ImGui::MenuItem("EmptyChild")){
				auto command = std::make_unique<EntityCreateCommand>(
					context,
					entity,
					[this, context](Entity createdEntity, SceneContext*){
						m_editor->selection.Select(context, createdEntity);
					}
				);
				m_editor->commandManager.Execute(std::move(command));
			}
			ImGui::EndMenu();
		}

		if(ImGui::MenuItem(selection.IsMulti() ? "選択を複製" : "複製", "Ctrl+D")){
			SelectionOperations::DuplicateSelection(m_editor);
		}
		if(selection.IsMulti() && ImGui::MenuItem("選択の親を外す")){
			SelectionOperations::ParentSelection(m_editor, Entity());
		}

		if(ImGui::BeginMenu("Prefab")){
			const bool savesVariant = registry->GetComponent<PrefabComponent>(entity) != nullptr;
			if(ImGui::MenuItem(savesVariant ? "Prefab Variant として保存" : "Prefabとして保存") && context->prefab){
				auto* nameComponent =
					registry->GetComponent<NameComponent>(entity);
				const std::string defaultName =
					((nameComponent && !nameComponent->name.empty())
						? nameComponent->name
						: "Entity") + (savesVariant ? " Variant.prefab" : ".prefab");
				char saveFile[MAX_PATH] = {};
				std::strncpy(saveFile, defaultName.c_str(), MAX_PATH - 1);

				OPENFILENAMEA saveDialog = {};
				saveDialog.lStructSize = sizeof(saveDialog);
				saveDialog.lpstrFilter =
					"Prefab Files (*.prefab)\0*.prefab\0All Files (*.*)\0*.*\0";
				saveDialog.lpstrFile = saveFile;
				saveDialog.nMaxFile = MAX_PATH;
				saveDialog.Flags =
					OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
				saveDialog.lpstrDefExt = "prefab";
				if(GetSaveFileNameA(&saveDialog)){
					const std::string directory =
						std::filesystem::path(saveFile).parent_path().string();
					if(!directory.empty()){
						std::filesystem::create_directories(directory);
					}
					std::string error;
					if(!context->prefab->SavePrefab(
						EntityRef(entity, context),
						std::string(saveFile),
						&error
					) && m_editor->debugLogSystem){
						m_editor->debugLogSystem->LOG_ERROR(("Prefab の保存に失敗しました: " + error).c_str());
					}
					PrefabInspectorPanel::Invalidate();
				}
			}

			// ISSUE-056: インスタンス (ルートでもメンバーでも) への操作。
			const PrefabComponent* prefabComponent =
				prefabRoot ? registry->GetComponent<PrefabComponent>(prefabRoot) : nullptr;
			const bool hasPrefabSource =
				prefabComponent && !prefabComponent->filePath.empty();
			ImGui::Separator();
			if(ImGui::MenuItem("Prefab を開く", nullptr, false, hasPrefabSource)){
				m_editor->sceneManager->RequestOpenPrefabStage(prefabComponent->filePath);
			}
			if(ImGui::MenuItem("Apply All (Prefab へ反映)", nullptr, false, hasPrefabSource)){
				std::string error;
				if(!PrefabSystem::ApplyAll(context, prefabRoot, &error) && m_editor->debugLogSystem){
					m_editor->debugLogSystem->LOG_ERROR(("Apply All に失敗しました: " + error).c_str());
				}
				PrefabInspectorPanel::Invalidate();
			}
			if(ImGui::MenuItem("Revert All (Prefab に戻す)", nullptr, false, hasPrefabSource)){
				std::string error;
				if(!PrefabSystem::RevertAll(context, prefabRoot, &error) && m_editor->debugLogSystem){
					m_editor->debugLogSystem->LOG_ERROR(("Revert All に失敗しました: " + error).c_str());
				}
				PrefabInspectorPanel::Invalidate();
			}
			if(ImGui::MenuItem("Unpack", nullptr, false, prefabComponent != nullptr)){
				PrefabSystem::Unpack(context, prefabRoot);
				PrefabInspectorPanel::Invalidate();
			}
			if(prefabRoot && prefabRoot != entity && ImGui::MenuItem("インスタンスのルートを選択")){
				selection.Select(context, prefabRoot);
			}
			ImGui::EndMenu();
		}

		if(ImGui::MenuItem(selection.IsMulti() ? "選択を削除" : "削除", "Delete")){
			SelectionOperations::DeleteSelection(m_editor);
			// 他の行の Entity も消えたかもしれないので、このFrameの残りの行は描かない。
			m_abortRows = true;

			ImGui::EndPopup();
			ImGui::PopID();
			ImGui::PopID();
			return false;
		}
		ImGui::EndPopup();
	}

	if(rowHovered && !inRenameMode && !row.accessoryHovered){
		ImGui::BeginTooltip();
		ImGui::TextUnformatted(displayName.c_str());
		ImGui::TextDisabled("Entity ID: %u", entity.GetIndex());
		if(isPrefab){
			if(const auto* prefab =
				registry->GetComponent<PrefabComponent>(prefabRoot)){
				if(!prefab->filePath.empty()){
					ImGui::TextDisabled("%s", prefab->filePath.c_str());
				}
			}
		}
		ImGui::EndTooltip();
	}

	if(inRenameMode){
		const float inputWidth = (std::max)(
			48.0f,
			row.textMaxX - row.textMinX
		);
		ImGui::SetCursorScreenPos(ImVec2(row.textMinX, rowMin.y + 1.0f));
		ImGui::SetNextItemWidth(inputWidth);
		if(!ImGui::IsAnyItemActive()){
			ImGui::SetKeyboardFocusHere();
		}

		if(ImGui::InputText(
			"##Rename",
			renameBuffer,
			sizeof(renameBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue
		)){
			if(name){
				const std::string oldName = name->name;
				auto command = std::make_unique<RenameCommand>(
					context,
					entity,
					oldName,
					renameBuffer
				);
				m_editor->commandManager.Execute(std::move(command));
			}
			pendingRenameEntity = 0;
		}
		ImGui::SetCursorPos(cursorAfterRow);
	}

	ImGui::PopID();
	ImGui::PopID();
	return true;
}
