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
#include "Editor/Command/ComponentYamlChangeCommand.h"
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

namespace {

struct ComponentClipboard {
	std::string name;
	YAML::Node values;
};

ComponentClipboard& GetComponentClipboard(){
	static ComponentClipboard clipboard;
	return clipboard;
}

bool IsCopyable(const std::string& componentName){
	return !componentName.empty() && componentName != "NameComponent" && componentName != "PrefabComponent";
}

YAML::Node EncodeValues(ComponentRegistry* registry, ComponentView component, const std::string& name){
	YAML::Node node = YAML::Clone(registry->EncodeComponent(component));
	if(!node.IsMap()) node = YAML::Node(YAML::NodeType::Map);
	// 親は値ではなく Scene の構造。番号だけで世代を持たないので、貼り付けると壊れる。
	if(name == "TransformComponent") node.remove("Parent");
	return node;
}

// before の Component を values と同じ内容にする値。空の時に書き出さない欄 (モデルや画像のパスなど) も消えるように、無い欄は空で埋める。
YAML::Node FilledValues(const YAML::Node& before, const YAML::Node& values){
	YAML::Node after = YAML::Clone(values);
	for(const auto& entry : before){
		const std::string key = entry.first.as<std::string>();
		if(values[key]) continue;
		if(entry.second.IsMap()) after[key] = YAML::Node(YAML::NodeType::Map);
		else if(entry.second.IsSequence()) after[key] = YAML::Node(YAML::NodeType::Sequence);
		else after[key] = "";
	}
	return after;
}

} // namespace

bool CopyComponent(SceneContext* context, Entity entity, const std::string& componentName){
	if(!SceneUsable(context) || !IsCopyable(componentName)) return false;
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	const ComponentView component = typeID == INVALID_COMPONENT_TYPE_ID ? ComponentView{} : registry->GetComponentByID(entity, typeID);
	if(!component) return false;
	GetComponentClipboard().name = componentName;
	GetComponentClipboard().values.reset(EncodeValues(registry, component, componentName));
	return true;
}

std::string CopiedComponentName(){ return GetComponentClipboard().name; }

std::size_t PasteComponent(EditorService* editor){
	const std::string name = CopiedComponentName();
	if(!editor || name.empty()) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(name);
	if(typeID == INVALID_COMPONENT_TYPE_ID) return 0;

	auto composite = std::make_unique<CompositeCommand>("コンポーネントを貼り付け: " + name);
	for(Entity entity : selection.Entities()){
		const YAML::Node values = YAML::Clone(GetComponentClipboard().values);
		if(const ComponentView component = registry->GetComponentByID(entity, typeID)){
			const YAML::Node before = EncodeValues(registry, component, name);
			composite->Add(std::make_unique<ComponentYamlChangeCommand>(context, entity, typeID, before, FilledValues(before, values)));
		} else{
			composite->Add(std::make_unique<ComponentAddCommand>(context, entity, name,
				[registry, name, values](Entity target){ registry->CreateFromYAML(name, target, values); }));
		}
	}
	const std::size_t count = composite->Size();
	if(count > 0) editor->commandManager.Execute(std::move(composite));
	return count;
}

std::size_t ResetComponent(EditorService* editor, const std::string& componentName){
	if(!editor || !IsCopyable(componentName)) return 0;
	EditorSelection& selection = editor->selection;
	selection.Prune();
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return 0;
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	if(typeID == INVALID_COMPONENT_TYPE_ID) return 0;

	// 既定の値は型ごとの表に無いので、追加した直後の物を一度作って読む。
	const Entity sample = context->entity->Create();
	const ComponentView created = registry->CreateFromYAML(componentName, sample, YAML::Node(YAML::NodeType::Map));
	const YAML::Node defaults = created ? EncodeValues(registry, created, componentName) : YAML::Node();
	registry->OnEntityDestroyed(sample);
	context->entity->Destroy(sample);
	if(!created) return 0;

	auto composite = std::make_unique<CompositeCommand>("コンポーネントを初期値に戻す: " + componentName);
	for(Entity entity : selection.Entities()){
		const ComponentView component = registry->GetComponentByID(entity, typeID);
		if(!component) continue;
		const YAML::Node before = EncodeValues(registry, component, componentName);
		composite->Add(std::make_unique<ComponentYamlChangeCommand>(context, entity, typeID, before, FilledValues(before, defaults)));
	}
	const std::size_t count = composite->Size();
	if(count > 0) editor->commandManager.Execute(std::move(composite));
	return count;
}

} // namespace SelectionOperations
