// =======================================================================
//
// InputActionsInspector.cpp
//
// =======================================================================
#include "InputActionsInspector.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <ImGui/imgui.h>

#include "Platform/InputSystem/InputSystem.h"
#include "Platform/InputSystem/InputActions.h"
#include "Platform/InputSystem/InputActionsYaml.h"

namespace InputActionsInspector {
namespace {

struct EditState {
	std::filesystem::path path;
	input::InputActionAsset asset;
	bool loaded = false;
	bool dirty = false;
	std::string status;
	std::string error;
};

EditState& State(){
	static EditState state;
	return state;
}

// std::string を ImGui の固定長 Buffer 経由で編集する。
bool EditText(const char* label, std::string& value, size_t capacity = 128){
	std::vector<char> buffer((std::max)(capacity, value.size() + 1), '\0');
	std::memcpy(buffer.data(), value.data(), value.size());
	if(ImGui::InputText(label, buffer.data(), buffer.size())){
		value = buffer.data();
		return true;
	}
	return false;
}

// Control Path を入力欄 + 候補 Combo で編集する。
bool EditPath(const char* label, std::string& path){
	bool changed = false;
	ImGui::PushID(label);
	const bool valid = path.empty() || input::IsValidControlPath(path);
	if(!valid) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
	changed |= EditText("##path", path);
	if(!valid) ImGui::PopStyleColor();
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-1.0f);
	if(ImGui::BeginCombo("##pick", label, ImGuiComboFlags_HeightLarge)){
		for(const std::string& known : input::KnownControlPaths()){
			if(ImGui::Selectable(known.c_str(), known == path)){
				path = known;
				changed = true;
			}
		}
		ImGui::EndCombo();
	}
	ImGui::PopID();
	return changed;
}

template<typename T>
bool RemoveButton(std::vector<T>& items, size_t index){
	if(ImGui::SmallButton("Remove")){
		items.erase(items.begin() + static_cast<std::ptrdiff_t>(index));
		return true;
	}
	return false;
}

void Load(EditState& state){
	state.asset = {};
	state.loaded = false;
	state.dirty = false;
	state.error.clear();
	state.status.clear();
	std::string error;
	if(input::LoadInputActionsFile(state.path, state.asset, &error)){
		state.loaded = true;
	} else{
		state.error = error.empty() ? "Failed to read the file." : error;
	}
}

void Apply(EditState& state, InputService* input){
	if(!input) return;
	input->Actions().AddAsset(state.asset, true);
	state.status = "Applied to the running InputActionSystem.";
}

bool Save(EditState& state){
	std::string error;
	if(!input::SaveInputActionsFile(state.path, state.asset, &error)){
		state.error = error.empty() ? "Failed to save the file." : error;
		return false;
	}
	state.dirty = false;
	state.error.clear();
	state.status = "Saved.";
	return true;
}

// Runtime 側の現在値と Rebind 操作 (part = kPathPart / kModifierPart / 0..)
void DrawRebindControls(InputService* input, const std::string& map, const std::string& action, int binding, int part){
	if(!input) return;
	input::InputActionSystem& actions = input->Actions();
	if(!actions.HasMap(map)) return;
	ImGui::PushID(part + 8);
	const std::string effective = actions.EffectivePath(map, action, binding, part);
	bool overridden = false;
	for(const input::BindingOverride& value : actions.BindingOverrides()){
		if(value.map == map && value.action == action && value.binding == binding && value.part == part){
			overridden = true;
			break;
		}
	}
	ImGui::SameLine();
	if(actions.IsRebinding()){
		if(ImGui::SmallButton("Cancel")) actions.CancelInteractiveRebind();
	} else if(ImGui::SmallButton("Rebind")){
		actions.StartInteractiveRebind(map, action, binding, part);
	}
	if(overridden){
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.35f, 1.0f), "user: %s", effective.c_str());
		ImGui::SameLine();
		if(ImGui::SmallButton("Reset")) actions.RemoveBindingOverride(map, action, binding, part);
	}
	ImGui::PopID();
}

bool DrawBinding(input::InputAction& action, size_t index, const std::string& mapName, InputService* input){
	bool changed = false;
	input::InputBinding& binding = action.bindings[index];
	const int bindingIndex = static_cast<int>(index);
	ImGui::PushID(static_cast<int>(index));
	ImGui::Separator();
	ImGui::Text("Binding %d", bindingIndex);
	ImGui::SameLine();
	if(RemoveButton(action.bindings, index)){
		ImGui::PopID();
		return true;
	}

	int composite = static_cast<int>(binding.composite);
	const char* compositeNames[] = { "Path", "1DAxis", "2DVector" };
	ImGui::SetNextItemWidth(140.0f);
	if(ImGui::Combo("Kind", &composite, compositeNames, 3)){
		binding.composite = static_cast<input::CompositeType>(composite);
		changed = true;
	}

	if(binding.composite == input::CompositeType::None){
		changed |= EditPath("Path", binding.path);
		DrawRebindControls(input, mapName, action.name, bindingIndex, input::kPathPart);
	} else{
		const int partCount = input::CompositePartCount(binding.composite);
		for(int part = 0; part < partCount; ++part){
			std::vector<std::string>& paths = binding.parts[static_cast<size_t>(part)];
			if(paths.empty()) paths.emplace_back();
			ImGui::PushID(part);
			ImGui::TextUnformatted(input::CompositePartName(binding.composite, part));
			DrawRebindControls(input, mapName, action.name, bindingIndex, part);
			for(size_t i = 0; i < paths.size(); ++i){
				ImGui::PushID(static_cast<int>(i));
				changed |= EditPath(i == 0 ? "Path" : "Or", paths[i]);
				if(paths.size() > 1){
					ImGui::SameLine();
					if(RemoveButton(paths, i)){
						changed = true;
						ImGui::PopID();
						break;
					}
				}
				ImGui::PopID();
			}
			if(ImGui::SmallButton("+ Or path")){
				paths.emplace_back();
				changed = true;
			}
			ImGui::PopID();
		}
		if(binding.composite == input::CompositeType::Vector2D){
			changed |= ImGui::Checkbox("Normalize", &binding.normalize);
		}
	}

	ImGui::TextUnformatted("Modifier");
	DrawRebindControls(input, mapName, action.name, bindingIndex, input::kModifierPart);
	changed |= EditPath("Modifier", binding.modifier);
	ImGui::SetNextItemWidth(120.0f);
	changed |= ImGui::DragFloat("Scale", &binding.scale, 0.01f, -10.0f, 10.0f, "%.2f");
	changed |= ImGui::Checkbox("Own deadzone", &binding.hasDeadzone);
	if(binding.hasDeadzone){
		float deadzone[2] = { binding.deadzoneMin, binding.deadzoneMax };
		ImGui::SetNextItemWidth(200.0f);
		if(ImGui::DragFloat2("Deadzone##binding", deadzone, 0.005f, 0.0f, 1.0f, "%.3f")){
			binding.deadzoneMin = deadzone[0];
			binding.deadzoneMax = (std::max)(deadzone[0], deadzone[1]);
			changed = true;
		}
	}
	ImGui::PopID();
	return changed;
}

bool DrawAction(input::InputActionMap& map, size_t index, InputService* input){
	bool changed = false;
	input::InputAction& action = map.actions[index];
	ImGui::PushID(static_cast<int>(index));
	const std::string header = action.name + "  (" + input::ActionTypeName(action.type) + ")###action";
	const bool open = ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
	if(input && input->Actions().HasMap(map.name)){
		const std::string fullName = map.name + "/" + action.name;
		const input::ActionState state = input->Actions().State(fullName);
		ImGui::SameLine();
		if(action.type == input::ActionType::Vector2){
			ImGui::TextDisabled("(%.2f, %.2f)%s", state.value.x, state.value.y, state.held ? " held" : "");
		} else{
			ImGui::TextDisabled("%.2f%s", state.value.x, state.held ? " held" : "");
		}
	}
	if(!open){
		ImGui::PopID();
		return false;
	}
	changed |= EditText("Name", action.name, 64);
	int type = static_cast<int>(action.type);
	const char* typeNames[] = { "Button", "Value", "Vector2" };
	ImGui::SetNextItemWidth(140.0f);
	if(ImGui::Combo("Type", &type, typeNames, 3)){
		action.type = static_cast<input::ActionType>(type);
		changed = true;
	}
	if(action.type == input::ActionType::Button){
		ImGui::SetNextItemWidth(140.0f);
		changed |= ImGui::SliderFloat("Press point", &action.pressPoint, 0.05f, 1.0f, "%.2f");
	}
	float deadzone[2] = { action.deadzoneMin, action.deadzoneMax };
	ImGui::SetNextItemWidth(200.0f);
	if(ImGui::DragFloat2("Deadzone", deadzone, 0.005f, 0.0f, 1.0f, "%.3f")){
		action.deadzoneMin = deadzone[0];
		action.deadzoneMax = (std::max)(deadzone[0], deadzone[1]);
		changed = true;
	}
	for(size_t i = 0; i < action.bindings.size(); ++i){
		if(DrawBinding(action, i, map.name, input)){
			changed = true;
			if(i >= action.bindings.size()) break;
		}
	}
	if(ImGui::SmallButton("+ Binding")){
		input::InputBinding binding;
		if(action.type == input::ActionType::Vector2) binding.composite = input::CompositeType::Vector2D;
		action.bindings.push_back(binding);
		changed = true;
	}
	ImGui::SameLine();
	if(ImGui::SmallButton("Remove action")){
		map.actions.erase(map.actions.begin() + static_cast<std::ptrdiff_t>(index));
		ImGui::TreePop();
		ImGui::PopID();
		return true;
	}
	ImGui::TreePop();
	ImGui::PopID();
	return changed;
}

bool DrawMap(input::InputActionAsset& asset, size_t index, InputService* input){
	bool changed = false;
	input::InputActionMap& map = asset.maps[index];
	ImGui::PushID(static_cast<int>(index));
	const std::string header = "Map: " + map.name + "###map";
	const bool open = ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
	if(!open){
		ImGui::PopID();
		return false;
	}
	ImGui::Indent();
	changed |= EditText("Map name", map.name, 64);
	changed |= ImGui::Checkbox("Enabled at start", &map.enabledByDefault);
	if(input && input->Actions().HasMap(map.name)){
		bool enabled = input->Actions().IsMapEnabled(map.name);
		ImGui::SameLine();
		if(ImGui::Checkbox("Enabled now", &enabled)) input->Actions().EnableMap(map.name, enabled);
	}
	for(size_t i = 0; i < map.actions.size(); ++i){
		if(DrawAction(map, i, input)){
			changed = true;
			if(i >= map.actions.size()) break;
		}
	}
	if(ImGui::SmallButton("+ Action")){
		input::InputAction action;
		action.name = "Action" + std::to_string(map.actions.size());
		map.actions.push_back(action);
		changed = true;
	}
	ImGui::SameLine();
	if(ImGui::SmallButton("Remove map")){
		asset.maps.erase(asset.maps.begin() + static_cast<std::ptrdiff_t>(index));
		ImGui::Unindent();
		ImGui::PopID();
		return true;
	}
	ImGui::Unindent();
	ImGui::PopID();
	return changed;
}

} // namespace

bool IsInputActionsFile(const std::filesystem::path& path){
	std::string ext = path.extension().string();
	std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
	return ext == ".inputactions";
}

void Inspect(const std::filesystem::path& path){
	EditState& state = State();
	if(path.empty()){
		state = {};
		return;
	}
	if(state.path == path && state.loaded) return;
	state.path = path;
	Load(state);
}

bool HasInspectedAsset(){
	return !State().path.empty();
}

void ClearInspectedAsset(){
	State() = {};
}

void Draw(InputService* input){
	EditState& state = State();
	if(state.path.empty()) return;

	ImGui::TextUnformatted(state.path.filename().string().c_str());
	ImGui::TextDisabled("Input Actions asset%s", state.dirty ? "  (modified)" : "");
	if(ImGui::Button("Save")) Save(state);
	ImGui::SameLine();
	if(ImGui::Button("Reload")) Load(state);
	if(input){
		ImGui::SameLine();
		if(ImGui::Button("Apply to runtime")) Apply(state, input);
	}
	ImGui::SameLine();
	if(ImGui::Button("Close")){
		ClearInspectedAsset();
		return;
	}
	if(!state.error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "%s", state.error.c_str());
	if(!state.status.empty()) ImGui::TextDisabled("%s", state.status.c_str());
	if(!state.loaded) return;

	if(input){
		input::InputActionSystem& actions = input->Actions();
		if(actions.IsRebinding()){
			ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.35f, 1.0f), "Press a key / button / stick for the binding (Esc cancels)...");
		}
		ImGui::TextDisabled("User bindings: %zu override(s)", actions.BindingOverrides().size());
		if(!input->UserBindingsPath().empty()){
			ImGui::SameLine();
			ImGui::TextDisabled("%s", input->UserBindingsPath().string().c_str());
		}
		if(!actions.BindingOverrides().empty()){
			if(ImGui::SmallButton("Reset all user bindings")) actions.ClearBindingOverrides();
		}
	}
	ImGui::Separator();

	bool changed = EditText("Asset name", state.asset.name, 64);
	for(size_t i = 0; i < state.asset.maps.size(); ++i){
		if(DrawMap(state.asset, i, input)){
			changed = true;
			if(i >= state.asset.maps.size()) break;
		}
	}
	if(ImGui::Button("+ Map")){
		input::InputActionMap map;
		map.name = "Map" + std::to_string(state.asset.maps.size());
		state.asset.maps.push_back(map);
		changed = true;
	}
	if(changed){
		state.dirty = true;
		state.status.clear();
	}
}

} // namespace InputActionsInspector
