// =======================================================================
//
// ScriptParameterInspector.cpp
//
// =======================================================================
#include "ScriptParameterInspector.h"

#include "Backends/ImGui/imgui.h"
#include "Assets/AssetDatabase.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Component/entityNameComponent.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace script_inspector {
namespace {

constexpr int kMaxArrayElements = 4096;
constexpr size_t kMaxAssetCandidates = 500;

// DLL の返す ScriptParameterData は次の DLL 呼び出しで無効になるので、すぐ Engine 側へ写す。
struct ParamCopy {
	std::string name;
	ScriptParameterType type = ScriptParameterType::Integer;
	int32_t intValue = 0;
	float floatValue = 0.0f;
	bool boolValue = false;
	std::string text;
	float vector[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	uint32_t entity = 0;
	ScriptParameterType elementType = ScriptParameterType::Integer;
	uint32_t arrayCount = 0;
	uint32_t flags = 0;
	float rangeMin = 0.0f;
	float rangeMax = 0.0f;
	std::string tooltip;
	std::string header;
	std::string assetType;
	std::vector<std::string> enumNames;

	bool HasRange() const { return (flags & ScriptParameterFlag_HasRange) != 0 && rangeMax > rangeMin; }
};

ParamCopy Copy(const ScriptParameterData& data){
	ParamCopy copy;
	copy.name = data.name ? data.name : "";
	copy.type = data.type;
	copy.intValue = data.intValue;
	copy.floatValue = data.floatValue;
	copy.boolValue = data.boolValue != 0;
	if(data.stringValue) copy.text.assign(data.stringValue, data.stringSize);
	for(int index = 0; index < 4; ++index) copy.vector[index] = data.vectorValue[index];
	copy.entity = data.entityValue;
	copy.elementType = data.elementType;
	copy.arrayCount = data.arrayCount;
	copy.flags = data.flags;
	copy.rangeMin = data.rangeMin;
	copy.rangeMax = data.rangeMax;
	if(data.tooltip) copy.tooltip = data.tooltip;
	if(data.header) copy.header = data.header;
	if(data.assetType) copy.assetType = data.assetType;
	if(data.enumNames && data.enumNamesSize > 0){
		size_t start = 0;
		for(size_t index = 0; index < data.enumNamesSize; ++index){
			if(data.enumNames[index] != '\0') continue;
			copy.enumNames.emplace_back(data.enumNames + start, index - start);
			start = index + 1;
		}
	}
	return copy;
}

// copy の値を DLL へ渡す形にする (文字列は copy を指す)。
ScriptParameterData ToData(const ParamCopy& copy, ScriptParameterType type){
	ScriptParameterData data{};
	data.name = copy.name.c_str();
	data.type = type;
	data.intValue = copy.intValue;
	data.floatValue = copy.floatValue;
	data.boolValue = copy.boolValue ? 1 : 0;
	data.stringValue = copy.text.c_str();
	data.stringSize = copy.text.size();
	for(int index = 0; index < 4; ++index) data.vectorValue[index] = copy.vector[index];
	data.entityValue = copy.entity;
	return data;
}

void ItemTooltip(const std::string& text){
	if(!text.empty() && ImGui::IsItemHovered()){
		ImGui::SetTooltip("%s", text.c_str());
	}
}

std::string EntityLabel(SceneContext* context, uint32_t index){
	if(index == 0) return "None";
	Entity entity{};
	if(context && context->entity) entity = context->entity->Resolve(index);
	if(!entity) return "Missing (" + std::to_string(index) + ")";
	const NameComponent* name = context->component
		? context->component->GetComponent<NameComponent>(entity) : nullptr;
	const std::string label = name && !name->name.empty() ? name->name : std::string("Entity");
	return label + " (" + std::to_string(index) + ")";
}

bool DrawEntityPicker(const char* label, uint32_t& index, SceneContext* context){
	bool changed = false;
	const std::string preview = EntityLabel(context, index);
	if(ImGui::BeginCombo(label, preview.c_str(), ImGuiComboFlags_HeightLarge)){
		if(ImGui::Selectable("None", index == 0)){
			index = 0;
			changed = true;
		}
		if(context && context->entity){
			std::vector<uint32_t> indices;
			for(const Entity& entity : context->entity->GetAllAlive()) indices.push_back(entity.GetIndex());
			std::sort(indices.begin(), indices.end());
			for(uint32_t candidate : indices){
				ImGui::PushID(static_cast<int>(candidate));
				if(ImGui::Selectable(EntityLabel(context, candidate).c_str(), candidate == index)){
					index = candidate;
					changed = true;
				}
				ImGui::PopID();
			}
		}
		ImGui::EndCombo();
	}
	// Hierarchy から Entity を落とせる。
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG_DROP")){
			if(payload->DataSize == sizeof(Entity)){
				const Entity dropped = *static_cast<const Entity*>(payload->Data);
				if(dropped.GetIndex() != index){
					index = dropped.GetIndex();
					changed = true;
				}
			}
		}
		ImGui::EndDragDropTarget();
	}
	return changed;
}

bool DrawAssetPicker(const char* label, std::string& path, const std::string& importer){
	bool changed = false;
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	const bool missing = database && !path.empty() && !database->FindByPath(path);
	std::string preview = path.empty() ? std::string("None") : path;
	if(missing) preview += " (missing)";

	if(ImGui::BeginCombo(label, preview.c_str(), ImGuiComboFlags_HeightLarge)){
		static char filter[128] = {};
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##AssetFilter", importer.empty() ? "Search assets" : ("Search " + importer).c_str(),
			filter, sizeof(filter));
		if(ImGui::Selectable("None", path.empty())){
			path.clear();
			changed = true;
		}
		if(database){
			assets::AssetSearchQuery query;
			query.text = filter;
			query.importer = importer;
			const std::vector<assets::AssetRecord> records = database->Search(query);
			size_t shown = 0;
			for(const assets::AssetRecord& record : records){
				if(++shown > kMaxAssetCandidates){
					ImGui::TextDisabled("... %zu more (narrow the search)", records.size() - kMaxAssetCandidates);
					break;
				}
				if(ImGui::Selectable(record.path.c_str(), record.path == path)){
					path = record.path;
					changed = true;
				}
				if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nGUID %s", record.path.c_str(), record.guid.ToString().c_str());
			}
		} else {
			ImGui::TextDisabled("AssetDatabase is not available.");
		}
		ImGui::EndCombo();
	}
	// Assets Browser から資産を落とせる (ペイロードはファイルシステムのパス)。
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
			if(payload->DataSize > 1 && database){
				const std::string dropped(static_cast<const char*>(payload->Data), payload->DataSize - 1);
				if(const std::optional<std::string> logical = database->ToLogicalPath(dropped)){
					if(importer.empty() || assets::ImporterForPath(*logical) == importer){
						if(*logical != path){
							path = *logical;
							changed = true;
						}
					}
				}
			}
		}
		ImGui::EndDragDropTarget();
	}
	return changed;
}

// 1 つの値 (配列の要素も) を描く。type は描く値の型。
bool DrawValue(const char* label, ScriptParameterType type, ParamCopy& value, SceneContext* context){
	switch(type){
	case ScriptParameterType::Integer: {
		int temporary = value.intValue;
		const bool changed = value.HasRange()
			? ImGui::SliderInt(label, &temporary, static_cast<int>(value.rangeMin), static_cast<int>(value.rangeMax))
			: ImGui::InputInt(label, &temporary);
		if(changed) value.intValue = temporary;
		return changed;
	}
	case ScriptParameterType::Float:
		return value.HasRange()
			? ImGui::SliderFloat(label, &value.floatValue, value.rangeMin, value.rangeMax)
			: ImGui::InputFloat(label, &value.floatValue);
	case ScriptParameterType::Boolean:
		return ImGui::Checkbox(label, &value.boolValue);
	case ScriptParameterType::String: {
		char buffer[512] = {};
		const size_t size = (std::min)(value.text.size(), sizeof(buffer) - 1);
		std::memcpy(buffer, value.text.data(), size);
		if(!ImGui::InputText(label, buffer, sizeof(buffer))) return false;
		value.text = buffer;
		return true;
	}
	case ScriptParameterType::Vector2:
	case ScriptParameterType::Vector3:
	case ScriptParameterType::Vector4: {
		const int components = type == ScriptParameterType::Vector2 ? 2 : type == ScriptParameterType::Vector3 ? 3 : 4;
		const bool range = value.HasRange();
		return ImGui::DragScalarN(label, ImGuiDataType_Float, value.vector, components, 0.05f,
			range ? &value.rangeMin : nullptr, range ? &value.rangeMax : nullptr, "%.3f");
	}
	case ScriptParameterType::Color:
		return ImGui::ColorEdit4(label, value.vector);
	case ScriptParameterType::Enum: {
		if(value.enumNames.empty()) return ImGui::InputInt(label, &value.intValue);
		const int count = static_cast<int>(value.enumNames.size());
		const char* preview = value.intValue >= 0 && value.intValue < count
			? value.enumNames[static_cast<size_t>(value.intValue)].c_str() : "?";
		bool changed = false;
		if(ImGui::BeginCombo(label, preview)){
			for(int index = 0; index < count; ++index){
				if(ImGui::Selectable(value.enumNames[static_cast<size_t>(index)].c_str(), index == value.intValue)){
					value.intValue = index;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}
	case ScriptParameterType::Entity:
		return DrawEntityPicker(label, value.entity, context);
	case ScriptParameterType::Asset:
		return DrawAssetPicker(label, value.text, value.assetType);
	default:
		ImGui::TextDisabled("%s: unsupported type", label);
		return false;
	}
}

bool ReadParameter(IScriptComponent* script, const ScriptModuleAPI& api, size_t index, ParamCopy& out){
	ScriptParameterData data{};
	if(!api.getParameterEx(script, index, &data, sizeof(data)) || !data.name) return false;
	out = Copy(data);
	return true;
}

bool ReadElement(IScriptComponent* script, const ScriptModuleAPI& api, size_t index, size_t element, ParamCopy& out){
	ScriptParameterData data{};
	if(!api.getArrayElement(script, index, element, &data, sizeof(data))) return false;
	out = Copy(data);
	return true;
}

bool WriteElement(IScriptComponent* script, const ScriptModuleAPI& api, const std::string& name,
	int32_t element, const ParamCopy& value, ScriptParameterType type){
	const ScriptParameterData data = ToData(value, type);
	return api.setParameterValue(script, name.c_str(), element, &data, sizeof(data));
}

// 配列の要素 element を消す (後ろを詰めて 1 つ縮める)。
void RemoveElement(IScriptComponent* script, const ScriptModuleAPI& api, size_t index,
	const ParamCopy& array, size_t element){
	for(size_t next = element + 1; next < array.arrayCount; ++next){
		ParamCopy moved;
		if(!ReadElement(script, api, index, next, moved)) return;
		WriteElement(script, api, array.name, static_cast<int32_t>(next - 1), moved, array.elementType);
	}
	api.resizeArrayParameter(script, array.name.c_str(), array.arrayCount - 1);
}

void DrawArray(IScriptComponent* script, const ScriptModuleAPI& api, size_t index, const ParamCopy& array,
	SceneContext* context){
	const bool open = ImGui::TreeNodeEx(array.name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth,
		"%s (%u)", array.name.c_str(), array.arrayCount);
	ItemTooltip(array.tooltip);
	if(!open) return;

	int size = static_cast<int>(array.arrayCount);
	if(ImGui::InputInt("Size", &size)){
		size = (std::clamp)(size, 0, kMaxArrayElements);
		api.resizeArrayParameter(script, array.name.c_str(), static_cast<size_t>(size));
	} else {
		int removeAt = -1;
		for(uint32_t element = 0; element < array.arrayCount; ++element){
			ParamCopy value;
			if(!ReadElement(script, api, index, element, value)) continue;
			ImGui::PushID(static_cast<int>(element));
			char label[32];
			std::snprintf(label, sizeof(label), "[%u]", element);
			if(DrawValue(label, array.elementType, value, context)){
				WriteElement(script, api, array.name, static_cast<int32_t>(element), value, array.elementType);
			}
			ImGui::SameLine();
			if(ImGui::SmallButton("-")) removeAt = static_cast<int>(element);
			ImGui::PopID();
		}
		if(removeAt >= 0){
			RemoveElement(script, api, index, array, static_cast<size_t>(removeAt));
		} else if(ImGui::SmallButton("+ Add") && array.arrayCount < static_cast<uint32_t>(kMaxArrayElements)){
			api.resizeArrayParameter(script, array.name.c_str(), array.arrayCount + 1);
		}
	}
	ImGui::TreePop();
}

// 1 つのフィールド (配列を含む) を描く。HideInInspector は描かない。
void DrawParameter(IScriptComponent* script, const ScriptModuleAPI& api, size_t index, SceneContext* context){
	ParamCopy parameter;
	if(!ReadParameter(script, api, index, parameter)) return;
	if(parameter.flags & ScriptParameterFlag_HideInInspector) return;

	if(!parameter.header.empty()) ImGui::SeparatorText(parameter.header.c_str());

	ImGui::PushID(parameter.name.c_str());
	if(parameter.type == ScriptParameterType::Array){
		DrawArray(script, api, index, parameter, context);
	} else {
		if(DrawValue(parameter.name.c_str(), parameter.type, parameter, context)){
			WriteElement(script, api, parameter.name, -1, parameter, parameter.type);
		}
		ItemTooltip(parameter.tooltip);
	}
	ImGui::PopID();
}

void DrawExtended(IScriptComponent* script, const ScriptModuleAPI& api, SceneContext* context){
	const size_t count = api.getParameterCount(script);
	for(size_t index = 0; index < count; ++index){
		DrawParameter(script, api, index, context);
	}
}

// 旧 Script.dll (int / float / bool / string だけ)。
void DrawLegacy(IScriptComponent* script, const ScriptModuleAPI& api){
	const size_t parameterCount = api.getParameterCount(script);
	for(size_t index = 0; index < parameterCount; ++index){
		ScriptParameterData parameter{};
		if(!api.getParameter(script, index, &parameter) || !parameter.name){
			continue;
		}

		// DLL所有ポインタは保持せず、このAPI呼び出し直後にEngine側へコピーする。
		const std::string parameterName(parameter.name);

		switch(parameter.type){
		case ScriptParameterType::Integer: {
			int temporary = parameter.intValue;
			if(ImGui::InputInt(parameterName.c_str(), &temporary) && api.setIntegerParameter){
				api.setIntegerParameter(script, parameterName.c_str(), static_cast<int32_t>(temporary));
			}
			break;
		}
		case ScriptParameterType::Float: {
			float temporary = parameter.floatValue;
			if(ImGui::InputFloat(parameterName.c_str(), &temporary) && api.setFloatParameter){
				api.setFloatParameter(script, parameterName.c_str(), temporary);
			}
			break;
		}
		case ScriptParameterType::Boolean: {
			bool temporary = parameter.boolValue != 0;
			if(ImGui::Checkbox(parameterName.c_str(), &temporary) && api.setBooleanParameter){
				api.setBooleanParameter(script, parameterName.c_str(), temporary ? 1 : 0);
			}
			break;
		}
		case ScriptParameterType::String: {
			char buffer[512] = {};
			if(parameter.stringValue){
				const size_t copySize = (std::min)(parameter.stringSize, sizeof(buffer) - 1);
				std::memcpy(buffer, parameter.stringValue, copySize);
				buffer[copySize] = '\0';
			}
			if(ImGui::InputText(parameterName.c_str(), buffer, sizeof(buffer)) && api.setStringParameter){
				api.setStringParameter(script, parameterName.c_str(), buffer, std::strlen(buffer));
			}
			break;
		}
		default:
			break;
		}
	}
}

void DrawDefault(IScriptComponent* script, const ScriptModuleAPI& api, SceneContext* context){
	if(!script || !api.getParameterCount) return;
	if(api.HasExtendedParameters()){
		DrawExtended(script, api, context);
	} else if(api.getParameter){
		DrawLegacy(script, api);
	}
}

// ---- ScriptEditorGUIAPI の ImGui 実装 ----

GuiOwner* OwnerOf(void* owner){ return static_cast<GuiOwner*>(owner); }

void GuiText(void*, const char* text){ ImGui::TextUnformatted(text ? text : ""); }
void GuiTextDisabled(void*, const char* text){ ImGui::TextDisabled("%s", text ? text : ""); }
void GuiSeparator(void*, const char* label){
	if(label && label[0]) ImGui::SeparatorText(label);
	else ImGui::Separator();
}
void GuiSameLine(void*){ ImGui::SameLine(); }
uint8_t GuiButton(void*, const char* label){ return ImGui::Button(label ? label : "##Button") ? 1 : 0; }
uint8_t GuiCheckbox(void*, const char* label, uint8_t* value){
	if(!value) return 0;
	bool flag = *value != 0;
	if(!ImGui::Checkbox(label ? label : "##Checkbox", &flag)) return 0;
	*value = flag ? 1 : 0;
	return 1;
}
uint8_t GuiDragFloat(void*, const char* label, float* value, int32_t components, float speed, float min, float max){
	if(!value || components < 1 || components > 4) return 0;
	const bool range = max > min;
	return ImGui::DragScalarN(label ? label : "##Float", ImGuiDataType_Float, value, components, speed,
		range ? &min : nullptr, range ? &max : nullptr, "%.3f") ? 1 : 0;
}
uint8_t GuiDragInt(void*, const char* label, int32_t* value, float speed, int32_t min, int32_t max){
	if(!value) return 0;
	const bool range = max > min;
	return ImGui::DragScalar(label ? label : "##Int", ImGuiDataType_S32, value, speed,
		range ? &min : nullptr, range ? &max : nullptr) ? 1 : 0;
}
uint8_t GuiColorEdit(void*, const char* label, float* rgba){
	return rgba && ImGui::ColorEdit4(label ? label : "##Color", rgba) ? 1 : 0;
}
uint8_t GuiInputText(void*, const char* label, char* buffer, size_t bufferSize){
	if(!buffer || bufferSize == 0) return 0;
	buffer[bufferSize - 1] = '\0';
	return ImGui::InputText(label ? label : "##Text", buffer, bufferSize) ? 1 : 0;
}
uint8_t GuiTreeNode(void*, const char* label){ return ImGui::TreeNode(label ? label : "##Tree") ? 1 : 0; }
void GuiTreePop(void*){ ImGui::TreePop(); }
void GuiDrawDefaultInspector(void* owner){
	GuiOwner* gui = OwnerOf(owner);
	if(gui && gui->script && gui->api) DrawDefault(gui->script, *gui->api, gui->context);
}
uint8_t GuiDrawField(void* owner, const char* name){
	GuiOwner* gui = OwnerOf(owner);
	if(!gui || !gui->script || !gui->api || !name || !gui->api->HasExtendedParameters()) return 0;
	const size_t count = gui->api->getParameterCount(gui->script);
	for(size_t index = 0; index < count; ++index){
		ScriptParameterData data{};
		if(!gui->api->getParameterEx(gui->script, index, &data, sizeof(data)) || !data.name) continue;
		if(std::strcmp(data.name, name) != 0) continue;
		DrawParameter(gui->script, *gui->api, index, gui->context);
		return 1;
	}
	return 0;
}
void GuiLog(void* owner, const char* text){
	if(!text) return;
	GuiOwner* gui = OwnerOf(owner);
	SceneContext* context = gui ? gui->context : nullptr;
	if(context && context->manager && context->manager->debug){
		context->manager->debug->LOG_INFO(text);
	} else {
		OutputDebugStringA((std::string("Script: ") + text + "\n").c_str());
	}
}
void GuiTooltip(void*, const char* text){
	if(text && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

} // namespace

void DrawScript(IScriptComponent* script, const ScriptModuleAPI& api, SceneContext* context){
	if(!script) return;
	if(!api.getParameterCount || (!api.getParameter && !api.HasExtendedParameters())){
		ImGui::TextDisabled("Script parameter bridge is unavailable.");
		return;
	}

	ImGui::PushID(script);
	bool drawn = false;
	if(api.drawInspector){
		GuiOwner owner{ script, &api, context };
		const ScriptEditorGUIAPI gui = MakeGUIAPI(&owner);
		drawn = api.drawInspector(script, &gui) != 0;
	}
	if(!drawn) DrawDefault(script, api, context);
	ImGui::PopID();
}

ScriptEditorGUIAPI MakeGUIAPI(GuiOwner* owner){
	ScriptEditorGUIAPI api;
	api.owner = owner;
	api.text = &GuiText;
	api.textDisabled = &GuiTextDisabled;
	api.separator = &GuiSeparator;
	api.sameLine = &GuiSameLine;
	api.button = &GuiButton;
	api.checkbox = &GuiCheckbox;
	api.dragFloat = &GuiDragFloat;
	api.dragInt = &GuiDragInt;
	api.colorEdit = &GuiColorEdit;
	api.inputText = &GuiInputText;
	api.treeNode = &GuiTreeNode;
	api.treePop = &GuiTreePop;
	api.drawDefaultInspector = &GuiDrawDefaultInspector;
	api.drawField = &GuiDrawField;
	api.log = &GuiLog;
	api.tooltip = &GuiTooltip;
	return api;
}

} // namespace script_inspector
