// =======================================================================
//
// InspectorMulti.cpp
//
// Inspector の複数選択表示 (ISSUE-055)。
// 選択中の全 Entity に共通するコンポーネントだけを出し、プロパティをまとめて編集する。
// 値が Entity ごとに違う項目は「—」と表示する。編集は 1 回の Undo で戻る。
//
// =======================================================================
#include "Inspector.h"

#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <ImGui/imgui_internal.h>
#include <yaml-cpp/yaml.h>

#include "Editor/editorService.h"
#include "Editor/Selection/MultiEdit.h"
#include "Editor/Selection/SelectionOperations.h"
#include "Editor/UI/ModernImGui/ModernImGui.h"
#include "Editor/UI/ModernImGui/EditorIconWidgets.h"
#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/transformComponent.h"

namespace {

// 値が混在している項目の表示 (U+2014 EM DASH)。
constexpr const char* kMixedText = "\xE2\x80\x94";
constexpr float kLabelWidth = 104.0f;

void PropertyLabel(const char* label){
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(label);
	ImGui::SameLine(kLabelWidth);
	ImGui::SetNextItemWidth(-FLT_MIN);
}

// 0 = 全部 false, 1 = 全部 true, 2 = 混在。クリックされたら true を返す (新しい値は state != 1)。
bool MixedCheckbox(const char* id, int state){
	bool value = state == 1;
	ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, state == 2);
	const bool clicked = ImGui::Checkbox(id, &value);
	ImGui::PopItemFlag();
	return clicked;
}

// ドラッグ中の値は ImGuiID ごとに持ち、離したときに 1 回だけ確定する (Undo 1 回分)。
std::unordered_map<ImGuiID, double>& NumberBuffers(){
	static std::unordered_map<ImGuiID, double> buffers;
	return buffers;
}

bool MixedDragFloat(const char* id, float shown, bool mixed, float speed, float* committed){
	const ImGuiID itemID = ImGui::GetID(id);
	auto& buffers = NumberBuffers();
	const auto found = buffers.find(itemID);
	float value = found != buffers.end() ? static_cast<float>(found->second) : shown;
	const bool showMixed = mixed && found == buffers.end();
	ImGui::DragFloat(id, &value, speed, 0.0f, 0.0f, showMixed ? kMixedText : "%.3f");
	const bool active = ImGui::IsItemActive();
	bool commit = false;
	if(ImGui::IsItemDeactivatedAfterEdit()){
		*committed = value;
		commit = true;
	}
	if(active){
		buffers[itemID] = value;
	} else{
		buffers.erase(itemID);
	}
	return commit;
}

bool MixedDragInt(const char* id, int shown, bool mixed, int* committed){
	const ImGuiID itemID = ImGui::GetID(id);
	auto& buffers = NumberBuffers();
	const auto found = buffers.find(itemID);
	int value = found != buffers.end() ? static_cast<int>(found->second) : shown;
	const bool showMixed = mixed && found == buffers.end();
	ImGui::DragInt(id, &value, 0.2f, 0, 0, showMixed ? kMixedText : "%d");
	const bool active = ImGui::IsItemActive();
	bool commit = false;
	if(ImGui::IsItemDeactivatedAfterEdit()){
		*committed = value;
		commit = true;
	}
	if(active){
		buffers[itemID] = value;
	} else{
		buffers.erase(itemID);
	}
	return commit;
}

bool MixedInputText(const char* id, const std::string& shown, bool mixed, std::string* committed){
	static std::unordered_map<ImGuiID, std::array<char, 512>> buffers;
	const ImGuiID itemID = ImGui::GetID(id);
	auto found = buffers.find(itemID);
	if(found == buffers.end()){
		std::array<char, 512> initial{};
		if(!mixed){
			std::strncpy(initial.data(), shown.c_str(), initial.size() - 1);
		}
		found = buffers.emplace(itemID, initial).first;
	}
	const bool entered = ImGui::InputTextWithHint(
		id,
		mixed ? kMixedText : "",
		found->second.data(),
		found->second.size(),
		ImGuiInputTextFlags_EnterReturnsTrue
	);
	const bool active = ImGui::IsItemActive();
	bool commit = false;
	if(entered || ImGui::IsItemDeactivatedAfterEdit()){
		*committed = found->second.data();
		commit = true;
	}
	if(!active) buffers.erase(itemID);
	return commit;
}

bool ParseNumber(const std::string& text, double* value){
	if(text.empty()) return false;
	char* end = nullptr;
	const double parsed = std::strtod(text.c_str(), &end);
	if(!end || *end != '\0' || !std::isfinite(parsed)) return false;
	*value = parsed;
	return true;
}

bool LooksInteger(const std::string& text){
	return text.find_first_of(".eE") == std::string::npos;
}

std::string FormatFloat(double value){
	char buffer[64]{};
	std::snprintf(buffer, sizeof(buffer), "%.9g", value);
	return buffer;
}

// 葉 (スカラー) の Entity ごとの値。無い Entity があれば ok=false。
struct LeafValues {
	bool ok = true;
	std::vector<std::string> values;
};

LeafValues CollectLeaf(const std::vector<YAML::Node>& nodes){
	LeafValues leaf;
	for(const YAML::Node& node : nodes){
		if(!node.IsDefined() || !node.IsScalar()){
			leaf.ok = false;
			return leaf;
		}
		leaf.values.push_back(node.Scalar());
	}
	return leaf;
}

// 1 つの葉の行を描く。編集されたら MultiEdit で全 Entity に適用する。
void DrawScalarEditor(
	EditorService* editor,
	const std::string& componentName,
	const MultiEdit::YamlPath& path,
	const LeafValues& leaf,
	std::size_t activeIndex,
	const char* id
){
	const std::string& reference = leaf.values[activeIndex];
	bool allBool = true;
	bool allNumber = true;
	bool allInteger = true;
	bool mixed = false;
	std::vector<double> numbers;
	for(const std::string& value : leaf.values){
		if(value != "true" && value != "false") allBool = false;
		double number = 0.0;
		if(ParseNumber(value, &number)){
			numbers.push_back(number);
			if(!LooksInteger(value)) allInteger = false;
		} else{
			allNumber = false;
		}
		if(value != reference) mixed = true;
	}
	if(allNumber && !numbers.empty()){
		// 数値は文字列ではなく値で比べる ("1" と "1.0" を同じとみなす)。
		mixed = false;
		for(double number : numbers){
			if(number != numbers[activeIndex]) mixed = true;
		}
	}

	if(allBool){
		int state = 0;
		std::size_t trueCount = 0;
		for(const std::string& value : leaf.values) if(value == "true") ++trueCount;
		state = trueCount == 0 ? 0 : (trueCount == leaf.values.size() ? 1 : 2);
		if(MixedCheckbox(id, state)){
			MultiEdit::SetComponentValue(editor, componentName, path, state == 1 ? "false" : "true");
		}
		return;
	}

	if(allNumber && !numbers.empty()){
		if(allInteger){
			int committed = 0;
			if(MixedDragInt(id, static_cast<int>(numbers[activeIndex]), mixed, &committed)){
				MultiEdit::SetComponentValue(editor, componentName, path, std::to_string(committed));
			}
		} else{
			float committed = 0.0f;
			if(MixedDragFloat(id, static_cast<float>(numbers[activeIndex]), mixed, 0.01f, &committed)){
				MultiEdit::SetComponentValue(editor, componentName, path, FormatFloat(committed));
			}
		}
		return;
	}

	std::string committed;
	if(MixedInputText(id, reference, mixed, &committed)){
		MultiEdit::SetComponentValue(editor, componentName, path, committed);
	}
}

// Vector3 ({x,y,z}) や [a,b,c] のような小さい数値の組か。
bool IsSmallNumericGroup(const YAML::Node& node){
	if(!(node.IsMap() || node.IsSequence()) || node.size() == 0 || node.size() > 4) return false;
	for(auto iterator = node.begin(); iterator != node.end(); ++iterator){
		const YAML::Node value = node.IsMap() ? iterator->second : *iterator;
		double number = 0.0;
		if(!value.IsScalar() || !ParseNumber(value.Scalar(), &number)) return false;
	}
	return true;
}

void DrawYamlLevel(
	EditorService* editor,
	const std::string& componentName,
	const std::vector<YAML::Node>& nodes,
	std::size_t activeIndex,
	MultiEdit::YamlPath& path,
	int depth
);

void DrawYamlEntry(
	EditorService* editor,
	const std::string& componentName,
	const std::string& label,
	const std::vector<YAML::Node>& children,
	std::size_t activeIndex,
	MultiEdit::YamlPath& path,
	int depth
){
	const YAML::Node& reference = children[activeIndex];
	for(const YAML::Node& child : children){
		if(!child.IsDefined() || child.Type() != reference.Type()){
			PropertyLabel(label.c_str());
			ImGui::TextDisabled("%s (differs in structure)", kMixedText);
			return;
		}
	}

	ImGui::PushID(label.c_str());
	if(reference.IsScalar()){
		const LeafValues leaf = CollectLeaf(children);
		PropertyLabel(label.c_str());
		if(leaf.ok){
			DrawScalarEditor(editor, componentName, path, leaf, activeIndex, "##value");
		} else{
			ImGui::TextDisabled("%s", kMixedText);
		}
	} else if(IsSmallNumericGroup(reference)){
		bool sameShape = true;
		for(const YAML::Node& child : children){
			if(!IsSmallNumericGroup(child) || child.size() != reference.size()) sameShape = false;
		}
		PropertyLabel(label.c_str());
		if(!sameShape){
			ImGui::TextDisabled("%s", kMixedText);
		} else{
			const int count = static_cast<int>(reference.size());
			ImGui::PushMultiItemsWidths(count, ImGui::CalcItemWidth());
			int element = 0;
			for(auto iterator = reference.begin(); iterator != reference.end(); ++iterator, ++element){
				MultiEdit::PathElement pathElement;
				std::vector<YAML::Node> leafNodes;
				if(reference.IsMap()){
					pathElement.key = iterator->first.as<std::string>();
					for(const YAML::Node& child : children) leafNodes.push_back(child[pathElement.key]);
				} else{
					pathElement.index = element;
					for(const YAML::Node& child : children) leafNodes.push_back(child[static_cast<std::size_t>(element)]);
				}
				path.push_back(pathElement);
				const LeafValues leaf = CollectLeaf(leafNodes);
				ImGui::PushID(element);
				if(leaf.ok){
					DrawScalarEditor(editor, componentName, path, leaf, activeIndex, "##axis");
				} else{
					ImGui::TextDisabled("%s", kMixedText);
				}
				ImGui::PopID();
				path.pop_back();
				ImGui::PopItemWidth();
				if(element + 1 < count) ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
			}
		}
	} else if(reference.IsMap()){
		if(ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)){
			DrawYamlLevel(editor, componentName, children, activeIndex, path, depth + 1);
			ImGui::TreePop();
		}
	} else if(reference.IsSequence()){
		bool sameSize = true;
		for(const YAML::Node& child : children) if(child.size() != reference.size()) sameSize = false;
		if(!sameSize){
			PropertyLabel(label.c_str());
			ImGui::TextDisabled("%s (list sizes differ)", kMixedText);
		} else if(ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth, "%s (%zu)", label.c_str(), reference.size())){
			for(std::size_t index = 0; index < reference.size(); ++index){
				std::vector<YAML::Node> items;
				for(const YAML::Node& child : children) items.push_back(child[index]);
				MultiEdit::PathElement pathElement;
				pathElement.index = static_cast<int>(index);
				path.push_back(pathElement);
				DrawYamlEntry(editor, componentName, "[" + std::to_string(index) + "]", items, activeIndex, path, depth + 1);
				path.pop_back();
			}
			ImGui::TreePop();
		}
	} else{
		PropertyLabel(label.c_str());
		ImGui::TextDisabled("(empty)");
	}
	ImGui::PopID();
}

void DrawYamlLevel(
	EditorService* editor,
	const std::string& componentName,
	const std::vector<YAML::Node>& nodes,
	std::size_t activeIndex,
	MultiEdit::YamlPath& path,
	int depth
){
	if(depth > 8) return;
	const YAML::Node& reference = nodes[activeIndex];
	if(!reference.IsMap()){
		ImGui::TextDisabled("(no editable properties)");
		return;
	}
	for(auto iterator = reference.begin(); iterator != reference.end(); ++iterator){
		const std::string key = iterator->first.as<std::string>();
		std::vector<YAML::Node> children;
		children.reserve(nodes.size());
		for(const YAML::Node& node : nodes){
			children.push_back(node.IsMap() ? node[key] : YAML::Node());
		}
		MultiEdit::PathElement pathElement;
		pathElement.key = key;
		path.push_back(pathElement);
		DrawYamlEntry(editor, componentName, key, children, activeIndex, path, depth);
		path.pop_back();
	}
}

} // namespace

void Inspector::DrawMulti(){
	EditorSelection& selection = m_editor->selection;
	SceneContext* context = selection.Context();
	ComponentRegistry* registry = context->component;
	const MImGui::Theme& modernTheme = MImGui::GetTheme();

	const NameComponent* activeName = registry->GetComponent<NameComponent>(selection.Active());
	ImGui::PushID("MultiEntityHeader");
	ImGui::AlignTextToFramePadding();
	ImGui::Text("%zu objects selected", selection.Count());
	ImGui::SameLine();
	const float actionWidth = 30.0f;
	ImGui::SetCursorPosX((std::max)(
		ImGui::GetCursorPosX(),
		ImGui::GetWindowContentRegionMax().x - actionWidth
	));
	if(MImGui::Button("...##MultiActions", ImVec2(actionWidth, modernTheme.compactHeight), MImGui::ButtonKind::Ghost)){
		ImGui::OpenPopup("MultiActionsPopup");
	}
	bool deleteSelection = false;
	if(ImGui::BeginPopup("MultiActionsPopup")){
		if(ImGui::MenuItem("Duplicate Selection", "Ctrl+D")){
			SelectionOperations::DuplicateSelection(m_editor);
		}
		if(ImGui::MenuItem("Unparent Selection")){
			SelectionOperations::ParentSelection(m_editor, Entity());
		}
		ImGui::Separator();
		ImGui::PushStyleColor(ImGuiCol_Text, modernTheme.dangerHover);
		deleteSelection = ImGui::MenuItem("Delete Selection", "Delete");
		ImGui::PopStyleColor();
		ImGui::EndPopup();
	}
	ImGui::TextDisabled("Active: %s", activeName ? activeName->name.c_str() : "Entity");
	ImGui::PopID();

	if(deleteSelection){
		SelectionOperations::DeleteSelection(m_editor);
		return;
	}

	ImGui::Dummy(ImVec2(0.0f, 6.0f));
	DrawMultiEntityStateToggles();
	ImGui::Dummy(ImVec2(0.0f, 6.0f));

	ImGui::BeginChild("MultiComponents", ImVec2(0.0f, 0.0f), false, 0);
	ImGuiStorage* sectionStorage = ImGui::GetStateStorage();
	const std::vector<std::string> common = MultiEdit::CommonComponentNames(m_editor);
	for(const std::string& componentName : common){
		ImGui::PushID(componentName.c_str());
		const ImGuiID openStateID = ImGui::GetID("MultiSectionOpenState");
		bool open = sectionStorage->GetBool(openStateID, true);
		MImGui::IconSectionHeader(
			"ComponentHeader",
			componentName.c_str(),
			m_editor->icons.GetForComponent(componentName),
			&open,
			(std::max)(80.0f, ImGui::GetContentRegionAvail().x - 32.0f - ImGui::GetStyle().ItemSpacing.x)
		);
		sectionStorage->SetBool(openStateID, open);
		ImGui::SameLine();
		if(MImGui::Button("...##ComponentActions", ImVec2(32.0f, modernTheme.compactHeight), MImGui::ButtonKind::Ghost)) ImGui::OpenPopup("ComponentActionsPopup");
		if(ImGui::BeginPopup("ComponentActionsPopup")){
			ImGui::TextDisabled("%s", componentName.c_str());
			ImGui::Separator();
			DrawComponentValueMenu(componentName);
			ImGui::EndPopup();
		}
		if(open){
			ImGui::Indent(8.0f);
			ImGui::Dummy(ImVec2(0.0f, 4.0f));
			if(componentName == "TransformComponent"){
				DrawMultiTransform();
			} else{
				DrawMultiComponent(componentName);
			}
			ImGui::Unindent(8.0f);
		}
		ImGui::Dummy(ImVec2(0.0f, 8.0f));
		ImGui::PopID();
	}
	ImGui::TextDisabled("Only components shared by every selected object are shown.");
	if(const std::string copied = SelectionOperations::CopiedComponentName(); !copied.empty()){
		if(MImGui::Button(("Paste " + copied).c_str(), ImVec2(ImGui::GetContentRegionAvail().x, modernTheme.controlHeight))) SelectionOperations::PasteComponent(m_editor);
	}
	ImGui::EndChild();
}

void Inspector::DrawMultiEntityStateToggles(){
	EditorSelection& selection = m_editor->selection;
	ComponentRegistry* registry = selection.Context()->component;

	struct Tag {
		const char* label;
		const char* componentName;
		bool inverted; // Enable / Visible は「タグが無い」ことが true
	};
	static const Tag tags[] = {
		{ "Enable", "DisabledComponent", true },
		{ "Static", "StaticEntityComponent", false },
		{ "Culling", "CullingComponent", false },
		{ "Visible", "HiddenComponent", true },
	};

	ImGui::PushID("MultiEntityState");
	if(ImGui::BeginTable("MultiEntityStateGrid", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_NoSavedSettings)){
		for(const Tag& tag : tags){
			ImGui::TableNextColumn();
			const ComponentTypeID typeID = registry->GetComponentIDByName(tag.componentName);
			if(typeID == INVALID_COMPONENT_TYPE_ID){
				ImGui::TextDisabled("%s", tag.label);
				continue;
			}
			std::size_t trueCount = 0;
			for(Entity entity : selection.Entities()){
				const bool hasTag = static_cast<bool>(registry->GetComponentByID(entity, typeID));
				if(hasTag != tag.inverted) ++trueCount;
			}
			const int state = trueCount == 0 ? 0 : (trueCount == selection.Count() ? 1 : 2);
			if(MixedCheckbox(tag.label, state)){
				const bool newValue = state != 1;
				SelectionOperations::SetTagOnSelection(m_editor, tag.componentName, newValue != tag.inverted);
			}
		}
		ImGui::EndTable();
	}
	ImGui::PopID();
}

void Inspector::DrawMultiTransform(){
	EditorSelection& selection = m_editor->selection;
	ComponentRegistry* registry = selection.Context()->component;

	std::vector<TransformComponent*> transforms;
	std::size_t activeIndex = 0;
	for(Entity entity : selection.Entities()){
		TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) continue;
		if(entity == selection.Active()) activeIndex = transforms.size();
		transforms.push_back(transform);
	}
	if(transforms.empty()) return;

	struct Row {
		const char* label;
		MultiEdit::TransformField field;
		float speed;
	};
	static const Row rows[] = {
		{ "Position", MultiEdit::TransformField::Position, 0.01f },
		{ "Rotation", MultiEdit::TransformField::RotationEuler, 0.1f },
		{ "Scale", MultiEdit::TransformField::Scale, 0.01f },
	};

	ImGui::PushID("MultiTransform");
	for(const Row& row : rows){
		std::vector<Vector3> values;
		values.reserve(transforms.size());
		for(TransformComponent* transform : transforms){
			switch(row.field){
			case MultiEdit::TransformField::Position: values.push_back(transform->position); break;
			case MultiEdit::TransformField::Scale: values.push_back(transform->scale); break;
			case MultiEdit::TransformField::RotationEuler: {
				const Vector3 radians = transform->GetRotationEuler();
				values.push_back(Vector3(
					DirectX::XMConvertToDegrees(radians.x),
					DirectX::XMConvertToDegrees(radians.y),
					DirectX::XMConvertToDegrees(radians.z)
				));
				break;
			}
			}
		}

		ImGui::PushID(row.label);
		PropertyLabel(row.label);
		ImGui::PushMultiItemsWidths(3, ImGui::CalcItemWidth());
		static const char* const axisIDs[] = { "##X", "##Y", "##Z" };
		for(int axis = 0; axis < 3; ++axis){
			auto component = [axis](const Vector3& value){
				return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
			};
			const float shown = component(values[activeIndex]);
			bool mixed = false;
			for(const Vector3& value : values){
				if(std::fabs(component(value) - shown) > 1.0e-4f) mixed = true;
			}
			float committed = 0.0f;
			if(MixedDragFloat(axisIDs[axis], shown, mixed, row.speed, &committed)){
				MultiEdit::SetTransformField(m_editor, row.field, axis, committed);
			}
			ImGui::PopItemWidth();
			if(axis < 2) ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
		}
		ImGui::PopID();
	}
	ImGui::PopID();
}

void Inspector::DrawMultiComponent(const std::string& componentName){
	EditorSelection& selection = m_editor->selection;
	ComponentRegistry* registry = selection.Context()->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(componentName);
	if(typeID == INVALID_COMPONENT_TYPE_ID) return;

	std::vector<YAML::Node> encoded;
	std::size_t activeIndex = 0;
	for(Entity entity : selection.Entities()){
		const ComponentView component = registry->GetComponentByID(entity, typeID);
		if(!component) return;
		if(entity == selection.Active()) activeIndex = encoded.size();
		encoded.push_back(registry->EncodeComponent(component));
	}
	if(encoded.empty()) return;

	MultiEdit::YamlPath path;
	DrawYamlLevel(m_editor, componentName, encoded, activeIndex, path, 0);
}
