// =======================================================================
//
// AnimatorEditorPanel.cpp
//
// =======================================================================
// imnodes_internal.h (EditorCtx の退避 / 復元に使う) は imgui_internal.h を要求する。
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "AnimatorEditorPanel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Backends/ImGui/imnodes.h"
#include "Backends/ImGui/imnodes_internal.h"
#include "Editor/UI/ClipEditorPanel.h"
#include "Editor/editorService.h"
#include "Hierarchy.h"
#include "Project/ProjectAssetPaths.h"
#include "Registry/componentRegistry.h"
#include "Scene/Component/AnimatorComponent.h"
#include "Scene/scene.h"
#include "System/Animation/AnimatorControllerYaml.h"

namespace {

using namespace animator;

// UTF-8 文字列 → path (C++20 で非推奨の std::filesystem::u8path の代わり)。
std::filesystem::path Utf8Path(const std::string& s){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

constexpr int kAnyStateNode = 1000000;
constexpr int kAnyStateOutputPin = 2000001;

int StateNodeId(size_t state){ return static_cast<int>(state) + 1; }
int StateInputPin(size_t state){ return static_cast<int>(state) * 2 + 2; }
int StateOutputPin(size_t state){ return static_cast<int>(state) * 2 + 3; }
int TransitionLinkId(size_t transition){ return static_cast<int>(transition) + 1; }

struct EditorState {
	bool open = false;
	std::string path;
	char pathBuffer[512]{};
	ControllerAsset asset;
	bool loaded = false;
	bool dirty = false;
	int layer = 0;
	int selectedState = -1;
	int selectedTransition = -1;
	bool applyPositions = true;
	std::string status;
	std::string problems;
	ImNodesEditorContext* nodes = nullptr;
	SceneContext* liveContext = nullptr;
	Entity liveEntity{};
};

EditorState& Editor(){
	static EditorState state;
	return state;
}

void CopyText(char* buffer, size_t size, const std::string& text){
	if(size == 0) return;
	const size_t length = (std::min)(text.size(), size - 1);
	std::memcpy(buffer, text.data(), length);
	buffer[length] = '\0';
}

bool InputString(const char* label, std::string& value){
	char buffer[256];
	CopyText(buffer, sizeof(buffer), value);
	if(ImGui::InputText(label, buffer, sizeof(buffer))){
		value = buffer;
		return true;
	}
	return false;
}

std::string NormalizePath(const std::string& path){
	if(path.empty()) return {};
	std::error_code error;
	std::filesystem::path resolved = std::filesystem::weakly_canonical(Utf8Path(path), error);
	if(error) resolved = Utf8Path(path).lexically_normal();
	const std::u8string text = resolved.u8string();
	std::string result(text.begin(), text.end());
	std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c){
		return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
	});
	return result;
}

std::string ResolvedPath(const std::string& path){
	return path.empty() ? std::string{} : project::ResolveAssetPathWithFallback(path);
}

ControllerAsset MakeDefaultAsset(){
	ControllerAsset asset;
	asset.name = "New Animator";
	asset.parameters.push_back({"Speed", ParameterType::Float, 0.0f});
	Layer layer;
	State idle;
	idle.name = "Idle";
	idle.motion.clip = "Asset/Model/Characters/Motion/Idle.glb";
	layer.states.push_back(idle);
	layer.defaultState = "Idle";
	asset.layers.push_back(layer);
	return asset;
}

void LoadFrom(const std::string& path){
	EditorState& state = Editor();
	state.path = path;
	CopyText(state.pathBuffer, sizeof(state.pathBuffer), path);
	state.selectedState = -1;
	state.selectedTransition = -1;
	state.layer = 0;
	state.applyPositions = true;
	state.dirty = false;
	if(path.empty()){
		state.asset = MakeDefaultAsset();
		state.loaded = true;
		state.status = "New (unsaved)";
		return;
	}
	std::string error;
	ControllerAsset asset;
	if(LoadAnimatorFile(Utf8Path(ResolvedPath(path)), asset, &error)){
		state.asset = std::move(asset);
		state.loaded = true;
		state.status = "Loaded " + path;
	} else {
		state.asset = MakeDefaultAsset();
		state.loaded = true;
		state.status = "Load failed: " + error;
	}
	state.problems = ValidateAnimator(state.asset);
}

// Live 対象: Hierarchy で選んだ Entity か Open で渡された Entity の AnimatorComponent が、同じ Asset を再生中なら。
AnimatorComponent* FindLiveAnimator(EditorService* editor){
	EditorState& state = Editor();
	const std::string ours = NormalizePath(ResolvedPath(state.path));
	if(ours.empty()) return nullptr;
	auto check = [&](SceneContext* context, Entity entity) -> AnimatorComponent* {
		if(!context || !context->component || !entity) return nullptr;
		AnimatorComponent* animator = context->component->GetComponent<AnimatorComponent>(entity);
		if(!animator || !animator->IsReady()) return nullptr;
		return NormalizePath(animator->GetResolvedControllerPath()) == ours ? animator : nullptr;
	};
	if(editor){
		if(AnimatorComponent* animator = check(editor->selection.Context(), editor->selection.Active())) return animator;
	}
	return nullptr;
}

// ---------------------------------------------------------------- left column

void DrawFileSection(){
	EditorState& state = Editor();
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputText("##AnimatorPath", state.pathBuffer, sizeof(state.pathBuffer));
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
			if(const char* dropped = static_cast<const char*>(payload->Data)) LoadFrom(dropped);
		}
		ImGui::EndDragDropTarget();
	}
	if(ImGui::Button("Load")) LoadFrom(state.pathBuffer);
	ImGui::SameLine();
	if(ImGui::Button(state.dirty ? "Save*" : "Save")){
		state.path = state.pathBuffer;
		std::string error;
		if(state.path.empty()){
			state.status = "Set a path (Asset/Animator/<Name>.animator) first";
		} else if(SaveAnimatorFile(Utf8Path(ResolvedPath(state.path)), state.asset, &error)){
			state.dirty = false;
			state.status = "Saved " + state.path;
		} else {
			state.status = "Save failed: " + error;
		}
		state.problems = ValidateAnimator(state.asset);
	}
	ImGui::SameLine();
	if(ImGui::Button("New")) LoadFrom("");
	if(!state.status.empty()) ImGui::TextWrapped("%s", state.status.c_str());
	if(!state.problems.empty()){
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
		ImGui::TextWrapped("%s", state.problems.c_str());
		ImGui::PopStyleColor();
	}
	ImGui::Separator();
	if(InputString("Name", state.asset.name)) state.dirty = true;
	if(ImGui::Checkbox("Apply Root Motion", &state.asset.applyRootMotion)) state.dirty = true;
	if(InputString("Root Bone", state.asset.rootMotionBone)) state.dirty = true;
}

void DrawParameters(AnimatorComponent* live){
	EditorState& state = Editor();
	if(!ImGui::CollapsingHeader("Parameters", ImGuiTreeNodeFlags_DefaultOpen)) return;
	static const char* types[] = {"Float", "Int", "Bool", "Trigger"};
	int remove = -1;
	for(size_t index = 0; index < state.asset.parameters.size(); ++index){
		Parameter& parameter = state.asset.parameters[index];
		ImGui::PushID(static_cast<int>(index));
		ImGui::SetNextItemWidth(90.0f);
		if(InputString("##name", parameter.name)) state.dirty = true;
		ImGui::SameLine();
		int type = static_cast<int>(parameter.type);
		ImGui::SetNextItemWidth(70.0f);
		if(ImGui::Combo("##type", &type, types, 4)){ parameter.type = static_cast<ParameterType>(type); state.dirty = true; }
		ImGui::SameLine();
		ImGui::SetNextItemWidth(60.0f);
		const bool hasLive = live && index < live->GetRuntime().ParameterValues().size() &&
			live->GetRuntime().Asset().parameters.size() == state.asset.parameters.size();
		if(hasLive){
			float value = live->GetRuntime().ParameterValues()[index];
			if(parameter.type == ParameterType::Trigger){
				if(ImGui::Button(value != 0.0f ? "set" : "fire")) live->GetRuntime().SetParameterValue(index, 1.0f);
			} else if(ImGui::DragFloat("##live", &value, parameter.type == ParameterType::Float ? 0.01f : 1.0f)){
				live->GetRuntime().SetParameterValue(index, value);
			}
		} else if(parameter.type != ParameterType::Trigger){
			if(ImGui::DragFloat("##default", &parameter.defaultValue, 0.01f)) state.dirty = true;
		}
		ImGui::SameLine();
		if(ImGui::SmallButton("x")) remove = static_cast<int>(index);
		ImGui::PopID();
	}
	if(remove >= 0){
		state.asset.parameters.erase(state.asset.parameters.begin() + remove);
		state.dirty = true;
	}
	if(ImGui::Button("+ Parameter")){
		state.asset.parameters.push_back({"Param" + std::to_string(state.asset.parameters.size()), ParameterType::Float, 0.0f});
		state.dirty = true;
	}
}

void DrawLayers(){
	EditorState& state = Editor();
	if(!ImGui::CollapsingHeader("Layers", ImGuiTreeNodeFlags_DefaultOpen)) return;
	if(state.asset.layers.empty()) state.asset.layers.push_back(Layer{});
	state.layer = std::clamp(state.layer, 0, static_cast<int>(state.asset.layers.size()) - 1);
	for(int index = 0; index < static_cast<int>(state.asset.layers.size()); ++index){
		if(ImGui::RadioButton((state.asset.layers[index].name + "##layer" + std::to_string(index)).c_str(), state.layer == index)){
			state.layer = index;
			state.selectedState = -1;
			state.selectedTransition = -1;
			state.applyPositions = true;
		}
	}
	if(ImGui::Button("+ Layer")){
		Layer layer;
		layer.name = "Layer " + std::to_string(state.asset.layers.size());
		state.asset.layers.push_back(layer);
		state.layer = static_cast<int>(state.asset.layers.size()) - 1;
		state.applyPositions = true;
		state.dirty = true;
	}
	if(state.asset.layers.size() > 1){
		ImGui::SameLine();
		if(ImGui::Button("- Layer")){
			state.asset.layers.erase(state.asset.layers.begin() + state.layer);
			state.layer = 0;
			state.selectedState = -1;
			state.selectedTransition = -1;
			state.applyPositions = true;
			state.dirty = true;
			return;
		}
	}
	Layer& layer = state.asset.layers[state.layer];
	if(InputString("Layer Name", layer.name)) state.dirty = true;
	if(state.layer > 0){
		if(ImGui::SliderFloat("Weight", &layer.weight, 0.0f, 1.0f)) state.dirty = true;
		int blending = static_cast<int>(layer.blending);
		static const char* modes[] = {"Override", "Additive"};
		if(ImGui::Combo("Blending", &blending, modes, 2)){ layer.blending = static_cast<LayerBlending>(blending); state.dirty = true; }
		std::string mask;
		for(size_t index = 0; index < layer.mask.size(); ++index) mask += (index ? ", " : "") + layer.mask[index];
		if(InputString("Mask", mask)){
			layer.mask.clear();
			size_t start = 0;
			while(start <= mask.size()){
				size_t end = mask.find(',', start);
				if(end == std::string::npos) end = mask.size();
				std::string bone = mask.substr(start, end - start);
				bone.erase(0, bone.find_first_not_of(' '));
				bone.erase(bone.find_last_not_of(' ') + 1);
				if(!bone.empty()) layer.mask.push_back(bone);
				start = end + 1;
			}
			state.dirty = true;
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bone names separated by commas; each bone includes its children. Empty = all bones.");
	} else {
		ImGui::TextDisabled("Base Layer: weight 1, Override, all bones");
	}
	if(ImGui::BeginCombo("Default State", layer.defaultState.empty() ? "(first)" : layer.defaultState.c_str())){
		for(const animator::State& candidate : layer.states){
			if(ImGui::Selectable(candidate.name.c_str(), candidate.name == layer.defaultState)){
				layer.defaultState = candidate.name;
				state.dirty = true;
			}
		}
		ImGui::EndCombo();
	}
}

// ---------------------------------------------------------------- right column

void DrawMotion(Motion& motion, bool& dirty){
	static const char* types[] = {"Clip", "Blend Tree 1D", "Blend Tree 2D Freeform Directional"};
	int type = static_cast<int>(motion.type);
	if(ImGui::Combo("Motion", &type, types, 3)){ motion.type = static_cast<MotionType>(type); dirty = true; }
	if(motion.type == MotionType::Clip){
		if(InputString("Clip", motion.clip)) dirty = true;
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
				if(const char* dropped = static_cast<const char*>(payload->Data)){ motion.clip = dropped; dirty = true; }
			}
			ImGui::EndDragDropTarget();
		}
		if(!motion.clip.empty() && ImGui::Button("Edit Motion")) ClipEditorPanel::Open(motion.clip);
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Open the motion in the Clip Editor. The original file is kept.");
		return;
	}
	const bool twoD = motion.type == MotionType::BlendTree2DFreeformDirectional;
	if(InputString(twoD ? "Parameter X" : "Parameter", motion.parameterX)) dirty = true;
	if(twoD && InputString("Parameter Y", motion.parameterY)) dirty = true;
	int remove = -1;
	for(size_t index = 0; index < motion.children.size(); ++index){
		BlendChild& child = motion.children[index];
		ImGui::PushID(static_cast<int>(index));
		ImGui::Separator();
		if(InputString("Child Clip", child.clip)) dirty = true;
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
				if(const char* dropped = static_cast<const char*>(payload->Data)){ child.clip = dropped; dirty = true; }
			}
			ImGui::EndDragDropTarget();
		}
		if(twoD){
			float position[2] = {child.positionX, child.positionY};
			if(ImGui::DragFloat2("Position", position, 0.01f)){ child.positionX = position[0]; child.positionY = position[1]; dirty = true; }
		} else if(ImGui::DragFloat("Threshold", &child.threshold, 0.01f)){
			dirty = true;
		}
		if(ImGui::DragFloat("Child Speed", &child.speed, 0.01f, 0.01f, 10.0f)) dirty = true;
		if(ImGui::SmallButton("Remove Child")) remove = static_cast<int>(index);
		ImGui::PopID();
	}
	if(remove >= 0){ motion.children.erase(motion.children.begin() + remove); dirty = true; }
	if(ImGui::Button("+ Child")){
		BlendChild child;
		child.threshold = motion.children.empty() ? 0.0f : motion.children.back().threshold + 1.0f;
		motion.children.push_back(child);
		dirty = true;
	}
}

void DrawStateInspector(Layer& layer, animator::State& selected, bool& dirty){
	ImGui::Text("State");
	std::string name = selected.name;
	if(InputString("Name", name) && !name.empty() && FindStateIndex(layer, name) < 0){
		for(Transition& transition : layer.transitions){
			if(transition.from == selected.name) transition.from = name;
			if(transition.to == selected.name) transition.to = name;
		}
		if(layer.defaultState == selected.name) layer.defaultState = name;
		selected.name = name;
		dirty = true;
	}
	DrawMotion(selected.motion, dirty);
	ImGui::Separator();
	if(ImGui::DragFloat("Speed", &selected.speed, 0.01f, 0.0f, 10.0f)) dirty = true;
	if(InputString("Speed Parameter", selected.speedParameter)) dirty = true;
	if(InputString("Time Parameter", selected.timeParameter)) dirty = true;
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Float parameter used as the playback position (0-1) instead of time");
	if(ImGui::Checkbox("Loop", &selected.loop)) dirty = true;
	ImGui::Separator();
	ImGui::Text("Events (normalized time)");
	int remove = -1;
	for(size_t index = 0; index < selected.events.size(); ++index){
		Event& event = selected.events[index];
		ImGui::PushID(static_cast<int>(index));
		ImGui::SetNextItemWidth(100.0f);
		if(InputString("##event", event.name)) dirty = true;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(70.0f);
		if(ImGui::SliderFloat("##time", &event.time, 0.0f, 1.0f)) dirty = true;
		ImGui::SameLine();
		if(ImGui::SmallButton("x")) remove = static_cast<int>(index);
		ImGui::SetNextItemWidth(70.0f);
		if(ImGui::DragFloat("Float", &event.floatValue, 0.01f)) dirty = true;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(60.0f);
		if(ImGui::DragInt("Int", &event.intValue)) dirty = true;
		if(InputString("String", event.stringValue)) dirty = true;
		ImGui::PopID();
	}
	if(remove >= 0){ selected.events.erase(selected.events.begin() + remove); dirty = true; }
	if(ImGui::Button("+ Event")){ selected.events.push_back({"Event", 0.5f}); dirty = true; }
}

void DrawTransitionInspector(const ControllerAsset& asset, Transition& transition, bool& dirty){
	ImGui::Text("Transition  %s -> %s", transition.from.empty() ? "AnyState" : transition.from.c_str(), transition.to.c_str());
	if(ImGui::Checkbox("Has Exit Time", &transition.hasExitTime)) dirty = true;
	if(transition.hasExitTime && ImGui::DragFloat("Exit Time", &transition.exitTime, 0.01f, 0.0f, 10.0f)) dirty = true;
	if(ImGui::DragFloat("Duration (s)", &transition.duration, 0.01f, 0.0f, 5.0f)) dirty = true;
	if(ImGui::SliderFloat("Offset", &transition.offset, 0.0f, 1.0f)) dirty = true;
	static const char* sources[] = {"None", "Source", "Destination", "Source Then Destination", "Destination Then Source"};
	int interruption = static_cast<int>(transition.interruption);
	if(ImGui::Combo("Interruption", &interruption, sources, 5)){
		transition.interruption = static_cast<InterruptionSource>(interruption);
		dirty = true;
	}
	if(transition.from.empty() && ImGui::Checkbox("Can Transition To Self", &transition.canTransitionToSelf)) dirty = true;
	ImGui::Separator();
	ImGui::Text("Conditions (all must hold)");
	static const char* modes[] = {"If", "IfNot", "Greater", "Less", "Equals", "NotEqual"};
	int remove = -1;
	for(size_t index = 0; index < transition.conditions.size(); ++index){
		Condition& condition = transition.conditions[index];
		ImGui::PushID(static_cast<int>(index));
		ImGui::SetNextItemWidth(100.0f);
		if(ImGui::BeginCombo("##parameter", condition.parameter.c_str())){
			for(const Parameter& parameter : asset.parameters){
				if(ImGui::Selectable(parameter.name.c_str(), parameter.name == condition.parameter)){
					condition.parameter = parameter.name;
					dirty = true;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		int mode = static_cast<int>(condition.mode);
		ImGui::SetNextItemWidth(80.0f);
		if(ImGui::Combo("##mode", &mode, modes, 6)){ condition.mode = static_cast<ConditionMode>(mode); dirty = true; }
		if(condition.mode != ConditionMode::If && condition.mode != ConditionMode::IfNot){
			ImGui::SameLine();
			ImGui::SetNextItemWidth(60.0f);
			if(ImGui::DragFloat("##threshold", &condition.threshold, 0.01f)) dirty = true;
		}
		ImGui::SameLine();
		if(ImGui::SmallButton("x")) remove = static_cast<int>(index);
		ImGui::PopID();
	}
	if(remove >= 0){ transition.conditions.erase(transition.conditions.begin() + remove); dirty = true; }
	if(ImGui::Button("+ Condition")){
		Condition condition;
		if(!asset.parameters.empty()) condition.parameter = asset.parameters.front().name;
		transition.conditions.push_back(condition);
		dirty = true;
	}
}

// ---------------------------------------------------------------- graph

void DrawGraph(AnimatorComponent* live){
	EditorState& state = Editor();
	Layer& layer = state.asset.layers[state.layer];
	const bool hasLive = live && state.layer < live->GetRuntime().LayerCount();
	const int liveState = hasLive ? live->GetRuntime().CurrentStateIndex(state.layer) : -1;
	const int liveTransition = hasLive ? live->GetRuntime().ActiveTransitionIndex(state.layer) : -1;
	const std::string liveSource = hasLive ? std::string(live->GetRuntime().TransitionSourceName(state.layer)) : std::string();

	ImNodesEditorContext* previous = GImNodes ? GImNodes->EditorCtx : nullptr;
	if(!state.nodes) state.nodes = ImNodes::EditorContextCreate();
	ImNodes::EditorContextSet(state.nodes);
	const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
	ImNodes::BeginNodeEditor();

	// Any State
	if(state.applyPositions) ImNodes::SetNodeGridSpacePos(kAnyStateNode, ImVec2(layer.anyStateNodeX, layer.anyStateNodeY));
	ImNodes::PushColorStyle(ImNodesCol_TitleBar, IM_COL32(60, 90, 140, 255));
	ImNodes::BeginNode(kAnyStateNode);
	ImNodes::BeginNodeTitleBar();
	ImGui::TextUnformatted("Any State");
	ImNodes::EndNodeTitleBar();
	ImNodes::BeginOutputAttribute(kAnyStateOutputPin);
	ImGui::TextUnformatted("out");
	ImNodes::EndOutputAttribute();
	ImNodes::EndNode();
	ImNodes::PopColorStyle();

	for(size_t index = 0; index < layer.states.size(); ++index){
		const animator::State& node = layer.states[index];
		const int id = StateNodeId(index);
		if(state.applyPositions) ImNodes::SetNodeGridSpacePos(id, ImVec2(node.nodeX, node.nodeY));
		const bool isLive = static_cast<int>(index) == liveState;
		const bool isSource = hasLive && !liveSource.empty() && node.name == liveSource;
		const bool isDefault = node.name == (layer.defaultState.empty() && !layer.states.empty() ? layer.states[0].name : layer.defaultState);
		const ImU32 title = isLive ? IM_COL32(40, 150, 70, 255) : isSource ? IM_COL32(150, 120, 40, 255)
			: isDefault ? IM_COL32(170, 90, 30, 255) : IM_COL32(70, 70, 80, 255);
		ImNodes::PushColorStyle(ImNodesCol_TitleBar, title);
		ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, title);
		ImNodes::BeginNode(id);
		ImNodes::BeginNodeTitleBar();
		ImGui::Text("%s%s", node.name.c_str(), isDefault ? "  (default)" : "");
		ImNodes::EndNodeTitleBar();
		ImNodes::BeginInputAttribute(StateInputPin(index));
		ImGui::TextUnformatted(node.motion.type == MotionType::Clip ? "clip" :
			node.motion.type == MotionType::BlendTree1D ? "blend 1D" : "blend 2D");
		ImNodes::EndInputAttribute();
		ImGui::SameLine();
		ImNodes::BeginOutputAttribute(StateOutputPin(index));
		ImGui::TextUnformatted("out");
		ImNodes::EndOutputAttribute();
		if(isLive){
			const float normalized = live->GetRuntime().CurrentNormalizedTime(state.layer);
			const float fraction = node.loop ? normalized - static_cast<float>(static_cast<int>(normalized)) : (std::min)(normalized, 1.0f);
			ImGui::ProgressBar(fraction, ImVec2(120.0f, 0.0f));
		}
		ImNodes::EndNode();
		ImNodes::PopColorStyle();
		ImNodes::PopColorStyle();
	}

	for(size_t index = 0; index < layer.transitions.size(); ++index){
		const Transition& transition = layer.transitions[index];
		const int to = FindStateIndex(layer, transition.to);
		const int from = transition.from.empty() ? -1 : FindStateIndex(layer, transition.from);
		if(to < 0 || (!transition.from.empty() && from < 0)) continue;
		const bool active = static_cast<int>(index) == liveTransition;
		if(active){
			ImNodes::PushColorStyle(ImNodesCol_Link, IM_COL32(80, 220, 110, 255));
			ImNodes::PushStyleVar(ImNodesStyleVar_LinkThickness, 5.0f);
		}
		ImNodes::Link(TransitionLinkId(index), from < 0 ? kAnyStateOutputPin : StateOutputPin(from), StateInputPin(to));
		if(active){
			ImNodes::PopStyleVar();
			ImNodes::PopColorStyle();
		}
	}
	ImNodes::MiniMap(0.15f, ImNodesMiniMapLocation_BottomRight);
	ImNodes::EndNodeEditor();
	state.applyPositions = false;

	// 位置の書き戻し
	for(size_t index = 0; index < layer.states.size(); ++index){
		const ImVec2 position = ImNodes::GetNodeGridSpacePos(StateNodeId(index));
		if(position.x != layer.states[index].nodeX || position.y != layer.states[index].nodeY){
			layer.states[index].nodeX = position.x;
			layer.states[index].nodeY = position.y;
			state.dirty = true;
		}
	}
	const ImVec2 any = ImNodes::GetNodeGridSpacePos(kAnyStateNode);
	if(any.x != layer.anyStateNodeX || any.y != layer.anyStateNodeY){
		layer.anyStateNodeX = any.x;
		layer.anyStateNodeY = any.y;
		state.dirty = true;
	}

	// 新しい Transition
	int startPin = 0;
	int endPin = 0;
	if(ImNodes::IsLinkCreated(&startPin, &endPin)){
		auto stateOfPin = [&](int pin, bool output) -> int {
			for(size_t index = 0; index < layer.states.size(); ++index){
				if((output ? StateOutputPin(index) : StateInputPin(index)) == pin) return static_cast<int>(index);
			}
			return -1;
		};
		const int to = stateOfPin(endPin, false) >= 0 ? stateOfPin(endPin, false) : stateOfPin(startPin, false);
		const int outputPin = stateOfPin(endPin, false) >= 0 ? startPin : endPin;
		const int from = outputPin == kAnyStateOutputPin ? -1 : stateOfPin(outputPin, true);
		if(to >= 0 && (from >= 0 || outputPin == kAnyStateOutputPin)){
			Transition transition;
			transition.from = from < 0 ? std::string() : layer.states[from].name;
			transition.to = layer.states[to].name;
			transition.hasExitTime = true;
			transition.exitTime = 1.0f;
			layer.transitions.push_back(transition);
			state.selectedTransition = static_cast<int>(layer.transitions.size()) - 1;
			state.selectedState = -1;
			state.dirty = true;
		}
	}

	// 選択
	if(ImNodes::NumSelectedNodes() == 1){
		int node = 0;
		ImNodes::GetSelectedNodes(&node);
		if(node != kAnyStateNode && node - 1 < static_cast<int>(layer.states.size())){
			state.selectedState = node - 1;
			state.selectedTransition = -1;
		}
	} else if(ImNodes::NumSelectedLinks() == 1){
		int link = 0;
		ImNodes::GetSelectedLinks(&link);
		if(link - 1 < static_cast<int>(layer.transitions.size())){
			state.selectedTransition = link - 1;
			state.selectedState = -1;
		}
	}

	// 削除 (Delete キー)
	if(ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Delete) &&
		!ImGui::IsAnyItemActive()){
		std::vector<int> links(static_cast<size_t>((std::max)(0, ImNodes::NumSelectedLinks())));
		if(!links.empty()) ImNodes::GetSelectedLinks(links.data());
		std::vector<int> nodes(static_cast<size_t>((std::max)(0, ImNodes::NumSelectedNodes())));
		if(!nodes.empty()) ImNodes::GetSelectedNodes(nodes.data());
		std::sort(links.rbegin(), links.rend());
		for(int link : links){
			if(link >= 1 && link - 1 < static_cast<int>(layer.transitions.size())) layer.transitions.erase(layer.transitions.begin() + (link - 1));
		}
		std::sort(nodes.rbegin(), nodes.rend());
		for(int node : nodes){
			if(node == kAnyStateNode || node < 1 || node - 1 >= static_cast<int>(layer.states.size())) continue;
			const std::string removed = layer.states[node - 1].name;
			layer.transitions.erase(std::remove_if(layer.transitions.begin(), layer.transitions.end(),
				[&](const Transition& transition){ return transition.from == removed || transition.to == removed; }),
				layer.transitions.end());
			if(layer.defaultState == removed) layer.defaultState.clear();
			layer.states.erase(layer.states.begin() + (node - 1));
		}
		if(!links.empty() || !nodes.empty()){
			ImNodes::ClearNodeSelection();
			ImNodes::ClearLinkSelection();
			state.selectedState = -1;
			state.selectedTransition = -1;
			state.applyPositions = true;
			state.dirty = true;
		}
	}

	// 右クリック: State 追加
	if(ImNodes::IsEditorHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
		ImGui::OpenPopup("AnimatorAddState");
	}
	if(ImGui::BeginPopup("AnimatorAddState")){
		const ImVec2 mouse = ImGui::GetMousePosOnOpeningCurrentPopup();
		auto add = [&](MotionType type){
			animator::State node;
			int suffix = static_cast<int>(layer.states.size());
			do { node.name = "State " + std::to_string(suffix++); } while(FindStateIndex(layer, node.name) >= 0);
			node.motion.type = type;
			const ImVec2 panning = ImNodes::EditorContextGetPanning();
			node.nodeX = mouse.x - canvasOrigin.x - panning.x;
			node.nodeY = mouse.y - canvasOrigin.y - panning.y;
			layer.states.push_back(node);
			if(layer.states.size() == 1) layer.defaultState = node.name;
			state.selectedState = static_cast<int>(layer.states.size()) - 1;
			state.selectedTransition = -1;
			state.applyPositions = true;
			state.dirty = true;
		};
		if(ImGui::MenuItem("Add State (Clip)")) add(MotionType::Clip);
		if(ImGui::MenuItem("Add State (Blend Tree 1D)")) add(MotionType::BlendTree1D);
		if(ImGui::MenuItem("Add State (Blend Tree 2D Freeform Directional)")) add(MotionType::BlendTree2DFreeformDirectional);
		ImGui::EndPopup();
	}

	ImNodes::EditorContextSet(previous ? previous : state.nodes);
}

} // namespace

void AnimatorEditorPanel::Initialize(EditorService* editor){
	m_editor = editor;
}

void AnimatorEditorPanel::Finalize(){
	EditorState& state = Editor();
	if(state.nodes){
		if(GImNodes && GImNodes->EditorCtx == state.nodes) GImNodes->EditorCtx = GImNodes->DefaultEditorCtx;
		ImNodes::EditorContextFree(state.nodes);
		state.nodes = nullptr;
	}
}

void AnimatorEditorPanel::Open(const std::string& path, SceneContext* context, Entity entity){
	EditorState& state = Editor();
	state.open = true;
	state.liveContext = context;
	state.liveEntity = entity;
	if(!path.empty() || !state.loaded) LoadFrom(path);
}

void AnimatorEditorPanel::Close(){ Editor().open = false; }
bool AnimatorEditorPanel::IsOpen(){ return Editor().open; }

bool AnimatorEditorPanel::IsAnimatorFile(const std::filesystem::path& path){
	std::string extension = path.extension().string();
	std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
	return extension == kAnimatorExtension;
}

void AnimatorEditorPanel::Draw(const EditorDrawContext){
	EditorState& state = Editor();
	if(!state.open) return;
	if(!state.loaded) LoadFrom(state.path);
	ImGui::SetNextWindowSize(ImVec2(1100.0f, 620.0f), ImGuiCond_FirstUseEver);
	const std::string title = std::string("Animator") + (state.dirty ? " *" : "") + "###AnimatorEditor";
	if(!ImGui::Begin(title.c_str(), &state.open)){
		ImGui::End();
		return;
	}
	if(state.asset.layers.empty()) state.asset.layers.push_back(Layer{});
	state.layer = std::clamp(state.layer, 0, static_cast<int>(state.asset.layers.size()) - 1);

	AnimatorComponent* live = FindLiveAnimator(m_editor);
	if(live && live->GetRuntime().Asset().parameters.size() != state.asset.parameters.size()) live = nullptr;

	ImGui::BeginChild("AnimatorLeft", ImVec2(280.0f, 0.0f), true);
	DrawFileSection();
	DrawParameters(live);
	DrawLayers();
	ImGui::EndChild();
	ImGui::SameLine();

	const float rightWidth = 320.0f;
	ImGui::BeginChild("AnimatorGraph", ImVec2(ImGui::GetContentRegionAvail().x - rightWidth - 8.0f, 0.0f), true);
	if(live){
		const int layer = state.layer;
		if(live->GetRuntime().IsInTransition(layer)){
			ImGui::Text("Live: %s -> %s  %.0f%%", std::string(live->GetRuntime().TransitionSourceName(layer)).c_str(),
				std::string(live->GetRuntime().CurrentStateName(layer)).c_str(), live->GetRuntime().TransitionProgress(layer) * 100.0f);
		} else {
			ImGui::Text("Live: %s  t=%.2f", std::string(live->GetRuntime().CurrentStateName(layer)).c_str(),
				live->GetRuntime().CurrentNormalizedTime(layer));
		}
	} else {
		ImGui::TextDisabled("Select an entity playing this animator in Play mode to see its live state.");
	}
	DrawGraph(live);
	ImGui::EndChild();
	ImGui::SameLine();

	ImGui::BeginChild("AnimatorRight", ImVec2(0.0f, 0.0f), true);
	Layer& layer = state.asset.layers[state.layer];
	bool dirty = false;
	if(state.selectedState >= 0 && state.selectedState < static_cast<int>(layer.states.size())){
		DrawStateInspector(layer, layer.states[state.selectedState], dirty);
	} else if(state.selectedTransition >= 0 && state.selectedTransition < static_cast<int>(layer.transitions.size())){
		DrawTransitionInspector(state.asset, layer.transitions[state.selectedTransition], dirty);
	} else {
		ImGui::TextWrapped("Select a state or a transition.\nRight-click the graph to add a state; drag from 'out' to a state to add a transition; Delete removes the selection.");
	}
	if(dirty){
		state.dirty = true;
		state.problems = ValidateAnimator(state.asset);
	}
	ImGui::Separator();
	if(live && ImGui::Button("Apply to playing animator")){
		// 保存済みの Asset を読み直させる (保存していない変更は反映しない)。
		live->RequestReload();
	}
	ImGui::EndChild();
	ImGui::End();
}
