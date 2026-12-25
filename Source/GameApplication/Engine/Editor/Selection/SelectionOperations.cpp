// =======================================================================
//
// SelectionOperations.cpp
//
// =======================================================================
#include "SelectionOperations.h"

#include <memory>

#include "Editor/editorService.h"
#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Editor/Command/CompositeCommand.h"
#include "Editor/Command/ComponentCommand.h"
#include "Editor/Command/EntityCommand.h"
#include "Scene/Component/transformComponent.h"

namespace SelectionOperations {

namespace {

bool SceneUsable(SceneContext* context){
	return context && context->entity && context->component;
}

// 子コマンドのコールバックが集めた Entity を、合成コマンドの後で選択に反映する。
struct CollectedEntities {
	std::vector<Entity> entities;
};

} // namespace

bool IsDescendantOf(SceneContext* context, Entity entity, Entity ancestor){
	if(!SceneUsable(context) || !entity || !ancestor) return false;
	const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
	Entity parent = transform ? transform->parent : Entity();
	for(int depth = 0; parent && depth < 1024; ++depth){
		if(parent.GetIndex() == ancestor.GetIndex()) return true;
		const TransformComponent* parentTransform = context->component->GetComponent<TransformComponent>(parent);
		parent = parentTransform ? parentTransform->parent : Entity();
	}
	return false;
}

std::size_t DeleteSelection(EditorService* editor){
	if(!editor) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;

	const std::vector<Entity> targets = selection.TopLevelEntities();
	if(targets.empty()) return 0;

	auto restored = std::make_shared<CollectedEntities>();
	auto composite = std::make_unique<CompositeCommand>(
		targets.size() == 1 ? "エンティティを削除" : "エンティティを削除 (" + std::to_string(targets.size()) + ")"
	);
	// スナップショットは各コマンドの構築時に取る。対象は互いに祖先関係を持たないので、
	// 先に全部構築してから実行しても内容は変わらない。
	for(Entity entity : targets){
		composite->Add(std::make_unique<EntityDeleteCommand>(
			context,
			entity,
			nullptr,
			[restored](Entity restoredEntity, SceneContext*){
				restored->entities.push_back(restoredEntity);
			}
		));
	}
	composite->afterExecute = [&selection](){ selection.Prune(); };
	composite->afterUndo = [&selection, restored, context](){
		selection.SetMany(context, restored->entities, false);
		restored->entities.clear();
	};
	editor->commandManager.Execute(std::move(composite));
	return targets.size();
}

std::size_t DuplicateSelection(EditorService* editor){
	if(!editor) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;

	const std::vector<Entity> targets = selection.TopLevelEntities();
	if(targets.empty()) return 0;

	auto duplicated = std::make_shared<CollectedEntities>();
	auto composite = std::make_unique<CompositeCommand>(
		targets.size() == 1 ? "エンティティを複製" : "エンティティを複製 (" + std::to_string(targets.size()) + ")"
	);
	for(Entity entity : targets){
		composite->Add(std::make_unique<EntityDuplicateCommand>(
			context,
			entity,
			[duplicated](Entity created, SceneContext*){
				duplicated->entities.push_back(created);
			}
		));
	}
	composite->afterExecute = [&selection, duplicated, context](){
		selection.SetMany(context, duplicated->entities, false);
		duplicated->entities.clear();
	};
	composite->afterUndo = [&selection](){ selection.Prune(); };
	editor->commandManager.Execute(std::move(composite));
	return targets.size();
}

namespace {

// 控えた時点の内容。元の Entity を消しても、別の Scene を開いても残る。
struct Clipboard {
	SceneContext* source = nullptr;   // 同じ Scene かの比較だけに使う (参照しない)
	std::vector<std::vector<EntityCommandHelper::EntitySnapshot>> items;
};

Clipboard& GetClipboard(){
	static Clipboard clipboard;
	return clipboard;
}

} // namespace

bool CanPaste(){ return !GetClipboard().items.empty(); }

std::size_t CopySelection(EditorService* editor){
	if(!editor) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;

	Clipboard copied;
	copied.source = context;
	for(Entity entity : selection.TopLevelEntities()){
		EntityCommandHelper::SnapshotRecursive(entity, context, copied.items.emplace_back());
	}
	if(copied.items.empty()) return 0;
	GetClipboard() = std::move(copied);
	return GetClipboard().items.size();
}

std::size_t CutSelection(EditorService* editor){
	return CopySelection(editor) > 0 ? DeleteSelection(editor) : 0;
}

std::size_t Paste(EditorService* editor, SceneContext* context){
	const Clipboard& clipboard = GetClipboard();
	if(!editor || !SceneUsable(context) || clipboard.items.empty()) return 0;

	EditorSelection& selection = editor->selection;
	const std::size_t count = clipboard.items.size();
	auto pasted = std::make_shared<CollectedEntities>();
	auto composite = std::make_unique<CompositeCommand>(
		count == 1 ? "エンティティを貼り付け" : "エンティティを貼り付け (" + std::to_string(count) + ")"
	);
	for(const auto& item : clipboard.items){
		composite->Add(std::make_unique<EntityDuplicateCommand>(
			context,
			item,
			clipboard.source == context,
			[pasted](Entity created, SceneContext*){ pasted->entities.push_back(created); }
		));
	}
	composite->afterExecute = [&selection, pasted, context](){
		selection.SetMany(context, pasted->entities, false);
		pasted->entities.clear();
	};
	composite->afterUndo = [&selection](){ selection.Prune(); };
	editor->commandManager.Execute(std::move(composite));
	return count;
}

std::size_t ParentSelection(EditorService* editor, Entity newParent){
	if(!editor) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;
	if(newParent && !context->entity->IsAlive(newParent)) return 0;

	auto composite = std::make_unique<CompositeCommand>("親子関係を変更");
	for(Entity entity : selection.TopLevelEntities()){
		if(newParent){
			// 自分自身や自分の子孫の下には入れない (循環になる)。
			if(entity.GetIndex() == newParent.GetIndex()) continue;
			if(IsDescendantOf(context, newParent, entity)) continue;
		}
		const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
		if(!transform) continue;
		const Entity oldParent = transform->parent;
		if(oldParent.GetIndex() == newParent.GetIndex()) continue;
		composite->Add(std::make_unique<SetParentCommand>(context, entity, oldParent, newParent));
	}
	const std::size_t count = composite->Size();
	if(count == 0) return 0;
	editor->commandManager.Execute(std::move(composite));
	return count;
}

std::size_t SetTagOnSelection(EditorService* editor, const std::string& componentName, bool shouldExist){
	if(!editor) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;

	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	if(typeID == INVALID_COMPONENT_TYPE_ID) return 0;

	auto composite = std::make_unique<CompositeCommand>(
		(shouldExist ? "コンポーネントを追加: " : "コンポーネントを削除: ") + componentName
	);
	for(Entity entity : selection.Entities()){
		const ComponentView component = registry->GetComponentByID(entity, typeID);
		const bool exists = static_cast<bool>(component);
		if(exists == shouldExist) continue;
		if(shouldExist){
			composite->Add(std::make_unique<ComponentAddCommand>(
				context,
				entity,
				componentName,
				[registry, componentName](Entity target){
					registry->CreateFromYAML(componentName, target, YAML::Node());
				}
			));
		} else{
			composite->Add(std::make_unique<ComponentRemoveCommand>(context, entity, component));
		}
	}
	const std::size_t count = composite->Size();
	if(count == 0) return 0;
	editor->commandManager.Execute(std::move(composite));
	return count;
}

} // namespace SelectionOperations
