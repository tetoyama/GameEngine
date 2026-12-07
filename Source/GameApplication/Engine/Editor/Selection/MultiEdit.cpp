// =======================================================================
//
// MultiEdit.cpp
//
// =======================================================================
#include "MultiEdit.h"

#include <algorithm>
#include <memory>
#include <unordered_map>

#include "Editor/editorService.h"
#include "Editor/Command/CompositeCommand.h"
#include "Editor/Command/ComponentYamlChangeCommand.h"
#include "Editor/Command/TransformChangeCommand.h"
#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/transformComponent.h"

namespace MultiEdit {

namespace {

bool SelectionUsable(EditorService* editor){
	if(!editor) return false;
	editor->selection.Prune();
	SceneContext* context = editor->selection.Context();
	return context && context->entity && context->component && !editor->selection.Empty();
}

float ToRadians(float degrees){ return DirectX::XMConvertToRadians(degrees); }

} // namespace

std::size_t SetTransformField(EditorService* editor, TransformField field, int axis, float value){
	if(!SelectionUsable(editor) || axis < -1 || axis > 2) return 0;
	SceneContext* context = editor->selection.Context();
	ComponentRegistry* registry = context->component;

	auto composite = std::make_unique<CompositeCommand>("トランスフォームを変更");
	for(Entity entity : editor->selection.Entities()){
		TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) continue;

		const Vector3 oldPosition = transform->position;
		const DirectX::XMFLOAT4 oldRotation = transform->GetRotation();
		const Vector3 oldScale = transform->scale;

		Vector3 newPosition = oldPosition;
		DirectX::XMFLOAT4 newRotation = oldRotation;
		Vector3 newScale = oldScale;

		auto setAxis = [axis](Vector3& target, float axisValue){
			if(axis < 0 || axis == 0) target.x = axisValue;
			if(axis < 0 || axis == 1) target.y = axisValue;
			if(axis < 0 || axis == 2) target.z = axisValue;
		};

		switch(field){
		case TransformField::Position:
			setAxis(newPosition, value);
			break;
		case TransformField::Scale:
			setAxis(newScale, value);
			break;
		case TransformField::RotationEuler: {
			Vector3 euler = transform->GetRotationEuler();
			setAxis(euler, ToRadians(value));
			TransformComponent scratch;
			scratch.SetRotationEuler(euler);
			newRotation = scratch.GetRotation();
			break;
		}
		}

		const bool samePosition = newPosition.x == oldPosition.x && newPosition.y == oldPosition.y && newPosition.z == oldPosition.z;
		const bool sameScale = newScale.x == oldScale.x && newScale.y == oldScale.y && newScale.z == oldScale.z;
		const bool sameRotation = newRotation.x == oldRotation.x && newRotation.y == oldRotation.y &&
			newRotation.z == oldRotation.z && newRotation.w == oldRotation.w;
		if(samePosition && sameScale && sameRotation) continue;

		composite->Add(std::make_unique<TransformChangeCommand>(
			context, entity,
			oldPosition, oldRotation, oldScale,
			newPosition, newRotation, newScale
		));
	}
	const std::size_t count = composite->Size();
	if(count == 0) return 0;
	editor->commandManager.Execute(std::move(composite));
	return count;
}

std::string PathToString(const YamlPath& path){
	std::string text;
	for(const PathElement& element : path){
		if(element.index >= 0){
			text += "[" + std::to_string(element.index) + "]";
		} else{
			if(!text.empty()) text += ".";
			text += element.key;
		}
	}
	return text;
}

YAML::Node Navigate(const YAML::Node& root, const YamlPath& path){
	if(!root.IsDefined()) return YAML::Node();
	// clone 上でたどる (存在しないキーを引いても元の Node は変わらない)。
	YAML::Node cursor;
	cursor.reset(YAML::Clone(root));
	for(const PathElement& element : path){
		YAML::Node next;
		if(element.index >= 0){
			if(!cursor.IsSequence() || static_cast<std::size_t>(element.index) >= cursor.size()) return YAML::Node();
			next.reset(cursor[static_cast<std::size_t>(element.index)]);
		} else{
			if(!cursor.IsMap()) return YAML::Node();
			next.reset(cursor[element.key]);
			if(!next.IsDefined()) return YAML::Node();
		}
		cursor.reset(next);
	}
	return cursor;
}

namespace {

// clone の path の葉を scalarValue に置き換える。path が無ければ false。
bool WriteLeaf(YAML::Node& clone, const YamlPath& path, const std::string& scalarValue){
	if(path.empty()) return false;
	YAML::Node cursor;
	cursor.reset(clone);
	for(std::size_t index = 0; index + 1 < path.size(); ++index){
		const PathElement& element = path[index];
		YAML::Node next;
		if(element.index >= 0){
			if(!cursor.IsSequence() || static_cast<std::size_t>(element.index) >= cursor.size()) return false;
			next.reset(cursor[static_cast<std::size_t>(element.index)]);
		} else{
			if(!cursor.IsMap() || !cursor[element.key].IsDefined()) return false;
			next.reset(cursor[element.key]);
		}
		cursor.reset(next);
	}
	const PathElement& leaf = path.back();
	if(leaf.index >= 0){
		if(!cursor.IsSequence() || static_cast<std::size_t>(leaf.index) >= cursor.size()) return false;
		if(!cursor[static_cast<std::size_t>(leaf.index)].IsScalar()) return false;
		cursor[static_cast<std::size_t>(leaf.index)] = scalarValue;
	} else{
		if(!cursor.IsMap() || !cursor[leaf.key].IsDefined() || !cursor[leaf.key].IsScalar()) return false;
		cursor[leaf.key] = scalarValue;
	}
	return true;
}

} // namespace

std::size_t SetComponentValue(
	EditorService* editor,
	const std::string& componentName,
	const YamlPath& path,
	const std::string& scalarValue
){
	if(!SelectionUsable(editor) || path.empty()) return 0;
	SceneContext* context = editor->selection.Context();
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	if(typeID == INVALID_COMPONENT_TYPE_ID) return 0;

	auto composite = std::make_unique<CompositeCommand>("プロパティを変更: " + componentName + "." + PathToString(path));
	for(Entity entity : editor->selection.Entities()){
		const ComponentView component = registry->GetComponentByID(entity, typeID);
		if(!component) continue;
		const YAML::Node before = registry->EncodeComponent(component);
		if(!before || !before.IsDefined()) continue;
		YAML::Node after = YAML::Clone(before);
		if(!WriteLeaf(after, path, scalarValue)) continue;
		composite->Add(std::make_unique<ComponentYamlChangeCommand>(
			context, entity, typeID, YAML::Clone(before), after
		));
	}
	const std::size_t count = composite->Size();
	if(count == 0) return 0;
	editor->commandManager.Execute(std::move(composite));
	return count;
}

std::vector<std::string> CommonComponentNames(EditorService* editor){
	std::vector<std::string> names;
	if(!SelectionUsable(editor)) return names;
	SceneContext* context = editor->selection.Context();
	ComponentRegistry* registry = context->component;

	const std::vector<Entity>& entities = editor->selection.Entities();
	std::unordered_map<ComponentTypeID, std::size_t> counts;
	for(Entity entity : entities){
		for(ComponentView component : registry->GetInspectorComponentViewsOfEntitySorted(entity)){
			++counts[component.typeID];
		}
	}
	// 並び順は Active Entity の Inspector 表示順に合わせる。
	const Entity active = editor->selection.Active();
	for(ComponentView component : registry->GetInspectorComponentViewsOfEntitySorted(active)){
		const auto found = counts.find(component.typeID);
		if(found == counts.end() || found->second != entities.size()) continue;
		const std::string name = registry->GetComponentName(component);
		if(!name.empty()) names.push_back(name);
	}
	return names;
}

std::vector<std::string> ReadComponentValues(
	EditorService* editor,
	const std::string& componentName,
	const YamlPath& path
){
	std::vector<std::string> values;
	if(!SelectionUsable(editor)) return values;
	ComponentRegistry* registry = editor->selection.Context()->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	for(Entity entity : editor->selection.Entities()){
		std::string value;
		if(typeID != INVALID_COMPONENT_TYPE_ID){
			const ComponentView component = registry->GetComponentByID(entity, typeID);
			if(component){
				const YAML::Node leaf = Navigate(registry->EncodeComponent(component), path);
				if(leaf.IsDefined() && leaf.IsScalar()) value = leaf.Scalar();
			}
		}
		values.push_back(std::move(value));
	}
	return values;
}

} // namespace MultiEdit
