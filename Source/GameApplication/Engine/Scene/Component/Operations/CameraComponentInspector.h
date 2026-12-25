// =======================================================================
//
// CameraComponentInspector.h
//
// CameraComponent定義後にincludeする実装ヘッダー。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "buildSetting.h"
#include "Backends/ImGui/Imnodes.h"
#include "Backends/ImGuiFunc.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Resources/Data/textureData.h"
#include "Resources/resourceService.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/scene.h"

namespace CameraComponentInspector {

inline constexpr float PostEffectNodeValueWidth = 84.0f;
inline constexpr float PostEffectNodePreviewWidth = 150.0f;
inline constexpr float PostEffectNodeOutputColumnX = 128.0f;
inline constexpr float PostEffectEditorZoomMin = 0.35f;
inline constexpr float PostEffectEditorZoomMax = 2.0f;
inline constexpr float PostEffectEditorZoomEpsilon = 0.0001f;

inline float ResolveEditorZoom(CameraComponent& camera){
	camera.postEffectEditorZoom = std::clamp(
		camera.postEffectEditorZoom,
		PostEffectEditorZoomMin,
		PostEffectEditorZoomMax
	);
	return camera.postEffectEditorZoom;
}

inline bool IsZoomRelayoutRequired(const CameraComponent& camera){
	return std::abs(
		camera.postEffectEditorZoom -
		camera.lastAppliedPostEffectEditorZoom
	) > PostEffectEditorZoomEpsilon;
}

inline void MarkZoomLayoutApplied(CameraComponent& camera){
	camera.lastAppliedPostEffectEditorZoom = camera.postEffectEditorZoom;
}

inline float Zoomed(CameraComponent& camera, float value){
	return value * ResolveEditorZoom(camera);
}

inline ImVec2 ToZoomedEditorPos(CameraComponent& camera, const Vector2& position){
	const float zoom = ResolveEditorZoom(camera);
	return ImVec2(position.x * zoom, position.y * zoom);
}

inline Vector2 FromZoomedEditorPos(CameraComponent& camera, const ImVec2& position){
	const float zoom = ResolveEditorZoom(camera);
	const float safeZoom = (std::max)(zoom, 0.0001f);
	return Vector2(position.x / safeZoom, position.y / safeZoom);
}

inline void DrawCameraParameters(CameraComponent& camera){
	ImGui::Text("NearClip");
	ImGui::SameLine(100.0f);
	ImGui::UndoDragFloat(
		"##NearClip",
		&camera.NearClip,
		0.01f,
		0.01f,
		camera.FarClip - 0.01f
	);

	ImGui::Text("FarClip");
	ImGui::SameLine(100.0f);
	ImGui::UndoDragFloat(
		"##FarClip",
		&camera.FarClip,
		0.01f,
		camera.NearClip + 0.01f,
		4096.0f
	);

	camera.NearClip = (std::max)(camera.NearClip, 0.01f);
	camera.FarClip = (std::max)(camera.FarClip, camera.NearClip + 0.01f);

	ImGui::Text("FOV");
	ImGui::SameLine(100.0f);
	ImGui::UndoDragFloat("##FOV", &camera.FOV, 0.01f, 0.01f);
	camera.FOV = (std::max)(camera.FOV, 0.01f);

	ImGui::UndoCheckbox("Orthographic (2D)", &camera.Orthographic);
	if(camera.Orthographic){
		ImGui::Text("Half Height");
		ImGui::SameLine(100.0f);
		ImGui::UndoDragFloat("##OrthographicSize", &camera.OrthographicSize, 0.05f, 0.01f, 1000.0f);
		camera.OrthographicSize = (std::max)(camera.OrthographicSize, 0.01f);
	}

	ImGui::Text("isLock");
	ImGui::SameLine(100.0f);
	if(ImGui::Button(camera.isLock ? "On" : "Off")){
		camera.isLock = !camera.isLock;
	}

	if(camera.isLock){
		ImGui::Text("Target Position");
		ImGui::SameLine(100.0f);
		ImGui::UndoDragFloat3("##Target", &camera.Target.x, 0.01f);
	}
}

// ---- 元に戻す ----
// ノードは配列に並ぶので、1 つの値の場所を覚える方式だと増減の後に壊れる。グラフ全体を 1 件として記録する。
struct GraphState {
	std::vector<CameraPostEffect> effects;
	std::vector<CameraPostEffectLink> links;
	Vector2 inputPosition;
	Vector2 outputPosition;
	int nextLinkId = 1;
	int nextPinId = 1;
};

struct EditSession {
	const void* camera = nullptr;
	Entity entity{};
	GraphState committed;
	bool window = false;             // 別ウィンドウで開いている
	bool source = false;        // 作った Shader を見る窓
	bool fullSource = false;
	Vector2 addPosition{0.0f, 0.0f};
	int menuNode = -1000;
	int menuLink = -1;
	char search[64]{};
};
inline EditSession& Session(){ static EditSession session; return session; }

// ComponentRegistry はこのヘッダーの時点では宣言だけなので、使う時に解決する。
template<class Registry>
CameraComponent* FindCamera(Registry* components, const Entity& entity){
	return components ? components->template GetComponent<CameraComponent>(entity) : nullptr;
}

template<class Registry>
Entity EntityOf(Registry* components, const CameraComponent* camera){
	if(components){
		for(const Entity entity : components->template FindEntitiesWithComponent<CameraComponent>()){
			if(components->template GetComponent<CameraComponent>(entity) == camera) return entity;
		}
	}
	return {};
}

inline GraphState Capture(const CameraComponent& camera){
	return {camera.postEffects, camera.postEffectLinks, camera.screenInputNode.nodePos, camera.screenOutputNode.nodePos,
		camera.nextLinkId, camera.nextPinId};
}

inline bool Near(const Vector2& a, const Vector2& b){ return std::abs(a.x - b.x) < 1.0f && std::abs(a.y - b.y) < 1.0f; }

inline bool Same(const GraphState& a, const GraphState& b){
	if(a.effects.size() != b.effects.size() || a.links.size() != b.links.size() ||
		!Near(a.inputPosition, b.inputPosition) || !Near(a.outputPosition, b.outputPosition)) return false;
	for(std::size_t index = 0; index < a.effects.size(); ++index){
		const CameraPostEffect& x = a.effects[index];
		const CameraPostEffect& y = b.effects[index];
		if(x.kind != y.kind || x.enabled != y.enabled || x.values != y.values || x.name != y.name || x.imagePath != y.imagePath || x.variables != y.variables ||
			x.ps != y.ps || x.vs != y.vs || std::memcmp(&x.Param, &y.Param, sizeof(x.Param)) != 0 ||
			x.resolutionScale != y.resolutionScale || x.mipLevels != y.mipLevels || !Near(x.nodePos, y.nodePos)) return false;
	}
	for(std::size_t index = 0; index < a.links.size(); ++index){
		if(a.links[index].startAttr != b.links[index].startAttr || a.links[index].endAttr != b.links[index].endAttr) return false;
	}
	return true;
}

inline void Restore(CameraComponent& camera, const GraphState& state){
	camera.postEffects = state.effects;
	for(CameraPostEffect& effect : camera.postEffects) effect.srv.Reset();
	camera.postEffectLinks = state.links;
	camera.screenInputNode.nodePos = state.inputPosition;
	camera.screenOutputNode.nodePos = state.outputPosition;
	camera.nextLinkId = (std::max)(camera.nextLinkId, state.nextLinkId);
	camera.nextPinId = (std::max)(camera.nextPinId, state.nextPinId);
	camera.lastAppliedPostEffectEditorZoom = -1.0f;
	camera.InvalidatePostEffectGraphCache();
}

inline void CommitEdits(CameraComponent& camera, SceneContext* context){
	EditSession& session = Session();
	if(ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
	GraphState current = Capture(camera);
	if(Same(session.committed, current)) return;
	if(CommandManager* commands = ImGui::GetCommandManager(); commands && context && context->component){
		const Entity entity = session.entity;
		commands->Push(std::make_unique<PropertyChangeCommandWithSetter<GraphState>>(
			[context, entity](const GraphState& state){
				CameraComponent* target = FindCamera(context->component, entity);
				if(!target) return;
				Restore(*target, state);
				if(Session().camera == target) Session().committed = state;
			}, session.committed, current, "Edit Post-Process Graph"));
	}
	session.committed = std::move(current);
}

// ---- ノード ----
inline constexpr int NodeIdBase = 2;
inline constexpr ImU32 CategoryColor(const char* category){
	switch(category[0] == 'S' ? category[1] : category[0]){
	case 'o': return IM_COL32(52, 104, 92, 255);    // Source
	case 'C': return IM_COL32(120, 82, 42, 255);    // Color / Combine
	case 'L': return IM_COL32(58, 84, 138, 255);    // Lens
	case 'B': return IM_COL32(88, 70, 134, 255);    // Blur
	case 't': return IM_COL32(128, 62, 88, 255);    // Stylize
	default: return IM_COL32(72, 76, 86, 255);      // Shader
	}
}

struct NodeColors {
	explicit NodeColors(ImU32 color){
		ImNodes::PushColorStyle(ImNodesCol_TitleBar, color);
		ImNodes::PushColorStyle(ImNodesCol_TitleBarHovered, color);
		ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, color);
	}
	~NodeColors(){ for(int index = 0; index < 3; ++index) ImNodes::PopColorStyle(); }
};

inline void PlaceNode(CameraComponent& camera, int nodeId, const Vector2& position, bool apply){
	if(apply) ImNodes::SetNodeEditorSpacePos(nodeId, ToZoomedEditorPos(camera, position));
}

inline void DrawEndNode(CameraComponent& camera, CameraPostEffect& node, int nodeId, int pin, const char* title, const char* label, bool output, bool relayout){
	PlaceNode(camera, nodeId, node.nodePos, relayout || !node.initialized);
	{
		const NodeColors colors(IM_COL32(48, 104, 168, 255));
		ImNodes::BeginNode(nodeId);
		ImNodes::BeginNodeTitleBar();
		ImGui::TextUnformatted(title);
		ImNodes::EndNodeTitleBar();
		if(output) ImNodes::BeginOutputAttribute(pin); else ImNodes::BeginInputAttribute(pin);
		ImGui::TextUnformatted(label);
		if(output) ImNodes::EndOutputAttribute(); else ImNodes::EndInputAttribute();
		ImNodes::EndNode();
	}
	node.initialized = true;
	node.nodePos = FromZoomedEditorPos(camera, ImNodes::GetNodeEditorSpacePos(nodeId));
}

inline ResourceService* Resources(SceneContext* context){
	return context && context->manager ? context->manager->resource : nullptr;
}

template<class Accept>
void PathField(const char* label, const std::string& current, const char* extensions, Accept&& accept){
	char buffer[512]{};
	std::strncpy(buffer, current.c_str(), sizeof(buffer) - 1);
	if(ImGui::InputText(label, buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) accept(std::string(buffer));
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
			const std::string path(payload->Data ? static_cast<const char*>(payload->Data) : "");
			const std::size_t dot = path.find_last_of('.');
			if(dot != std::string::npos && std::string(extensions).find(path.substr(dot)) != std::string::npos) accept(path);
		}
		ImGui::EndDragDropTarget();
	}
}

inline const postnode::ShaderPreset* PresetOf(const CameraPostEffect& effect){
	if(!effect.ps) return nullptr;
	const std::string& path = effect.ps->FilePath;
	for(const postnode::ShaderPreset& preset : postnode::kPresets){
		const std::string file = std::string(preset.file) + ".cso";
		if(path.size() >= file.size() && path.compare(path.size() - file.size(), file.size(), file) == 0) return &preset;
	}
	return nullptr;
}

// cbuffer (b10) の変数を、型と名前に合った欄で出す。
inline void DrawShaderVariables(CameraPostEffect& effect, const PixelShaderInterface& shader){
	for(const PixelShaderInterface::Variable& variable : shader.variables){
		std::vector<float> value = variable.value;
		if(const auto found = effect.variables.find(variable.name); found != effect.variables.end()){
			std::copy_n(found->second.begin(), (std::min)(found->second.size(), value.size()), value.begin());
		}
		const char* name = variable.name.c_str();
		bool changed = false;
		if(variable.type == PixelShaderInterface::Type::Bool && variable.components == 1){
			bool on = value[0] != 0.0f;
			changed = ImGui::Checkbox(name, &on);
			value[0] = on ? 1.0f : 0.0f;
		}
		else if(variable.type == PixelShaderInterface::Type::Float && variable.components >= 3 && variable.name.ends_with("Color")){
			constexpr ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
			changed = variable.components == 3 ? ImGui::ColorEdit3(name, value.data(), flags) : ImGui::ColorEdit4(name, value.data(), flags);
		}
		else if(variable.type == PixelShaderInterface::Type::Float){
			const float speed = (std::max)(0.001f, std::abs(value[0]) * 0.01f);
			changed = ImGui::DragScalarN(name, ImGuiDataType_Float, value.data(), variable.components, speed, nullptr, nullptr, "%.3f");
		}
		else{
			int integers[4]{};
			for(int index = 0; index < variable.components; ++index) integers[index] = static_cast<int>(value[index]);
			const int low = variable.type == PixelShaderInterface::Type::Int ? INT_MIN / 2 : 0;
			const int high = variable.type == PixelShaderInterface::Type::Bool ? 1 : INT_MAX / 2;
			changed = ImGui::DragScalarN(name, ImGuiDataType_S32, integers, variable.components, 0.1f, &low, &high);
			for(int index = 0; index < variable.components; ++index) value[index] = static_cast<float>(integers[index]);
		}
		if(!changed) continue;
		if(value == variable.value) effect.variables.erase(variable.name);
		else effect.variables[variable.name] = value;
	}
	if(shader.tooLarge) ImGui::TextDisabled("Some variables do not fit (1 KB)");
}

inline void DrawShaderFields(CameraPostEffect& effect, SceneContext* context){
	const postnode::ShaderPreset* preset = PresetOf(effect);
	if(preset){
		for(int index = 0; index < 4; ++index){
			if(preset->names[index]) ImGui::DragFloat(preset->names[index], &effect.Param.x + index, 0.01f);
		}
	}
	else{
		if(!effect.ps || !effect.ps->m_Interface || effect.ps->m_Interface->usesParameter) ImGui::DragFloat4("Param", &effect.Param.x, 0.01f);
		PathField("PS", effect.ps ? effect.ps->FilePath : std::string{}, ".cso", [&](const std::string& path){
			if(ResourceService* resources = Resources(context); resources && !path.empty()) effect.ps = resources->Load<PixelShaderData>(path);
		});
	}
	if(effect.ps && effect.ps->m_Interface) DrawShaderVariables(effect, *effect.ps->m_Interface);
	ImGui::DragFloat("Resolution", &effect.resolutionScale, 0.01f, 0.1f, 1.0f, "%.2f");
}

inline void DrawValues(CameraPostEffect& effect, SceneContext* context){
	const PostNodeType& type = PostNodeInfo(effect.kind);
	for(const PostParam& param : type.params){
		float* value = &effect.values[param.slot];
		switch(param.type){
		case PostParamType::Color:
			ImGui::ColorEdit3(param.key, value, param.high > 1.0f ? ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs : ImGuiColorEditFlags_NoInputs);
			break;
		case PostParamType::Choice: {
			int choice = static_cast<int>(*value);
			if(ImGui::Combo(param.key, &choice, param.choices)) *value = static_cast<float>(choice);
			break;
		}
		case PostParamType::Toggle: {
			bool on = *value > 0.5f;
			if(ImGui::Checkbox(param.key, &on)) *value = on ? 1.0f : 0.0f;
			break;
		}
		default: {
			const float speed = (std::max)(0.001f, (std::min)(param.high - param.low, 100.0f) / 400.0f);
			ImGui::DragFloat(param.key, value, speed, param.low, param.high, param.high - param.low < 0.5f ? "%.4f" : "%.2f", ImGuiSliderFlags_AlwaysClamp);
			break;
		}
		}
		if(param.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", param.tip);
	}
	if(type.image){
		PathField("Image", effect.imagePath, ".png.jpg.jpeg.tga.bmp.dds", [&](const std::string& path){
			effect.imagePath = path;
			effect.image.reset();
			if(ResourceService* resources = Resources(context); resources && !path.empty()) effect.image = resources->Load<TextureData>(path);
		});
	}
}

inline void DrawEffectNode(CameraComponent& camera, SceneContext* context, int index, bool relayout){
	CameraPostEffect& effect = camera.postEffects[index];
	const PostNodeType& type = PostNodeInfo(effect.kind);
	const int nodeId = index + NodeIdBase;
	PlaceNode(camera, nodeId, effect.nodePos, relayout || !effect.initialized);
	effect.initialized = true;

	const NodeColors colors(effect.enabled ? CategoryColor(type.category) : IM_COL32(52, 54, 60, 255));
	ImGui::PushID(nodeId);
	ImNodes::BeginNode(nodeId);
	ImNodes::BeginNodeTitleBar();
	ImGui::Checkbox("##Enabled", &effect.enabled);
	ImGui::SameLine();
	const postnode::ShaderPreset* preset = effect.kind == PostNodeKind::Shader ? PresetOf(effect) : nullptr;
	ImGui::TextUnformatted(effect.kind != PostNodeKind::Shader ? type.label : preset ? preset->label : effect.name.c_str());
	ImNodes::EndNodeTitleBar();

	ImGui::PushItemWidth(Zoomed(camera, PostEffectNodeValueWidth));
	if(effect.kind == PostNodeKind::Shader) DrawShaderFields(effect, context);
	else DrawValues(effect, context);
	ImGui::PopItemWidth();

	if(effect.srv){
		const float previewWidth = Zoomed(camera, PostEffectNodePreviewWidth);
		ImGui::Image(reinterpret_cast<ImTextureID>(effect.srv.Get()), ImVec2(previewWidth, previewWidth / 16.0f * 9.0f));
	}
	else if(!effect.enabled) ImGui::TextDisabled("Off");
	else if(camera.postEffectNodesInUse && !effect.inUse){
		const bool connected = std::any_of(camera.postEffectLinks.begin(), camera.postEffectLinks.end(), [index](const CameraPostEffectLink& link){ return link.startNode == index; });
		ImGui::TextDisabled(connected ? "Skipped: no effect" : "Not connected");
	}

	// Custom Shader の入力は Shader の宣言から決まる。使わなくなった入力は、線が残っている間だけ見せる。
	CameraPostEffectNodes::MatchShaderInputs(camera, index);
	const PixelShaderInterface* shader = effect.kind == PostNodeKind::Shader && effect.ps ? effect.ps->m_Interface.get() : nullptr;
	std::vector<int> inputs;
	for(int slot = 0; slot < static_cast<int>(effect.inputPins.size()); ++slot){
		if(slot == 0 || !shader || shader->FindTexture(slot) || CameraPostEffectNodes::InputLink(camera, effect.inputPins[slot])) inputs.push_back(slot);
	}
	const std::size_t outputs = (std::max)(type.outputs.size(), std::size_t{1});
	for(std::size_t row = 0; row < (std::max)(inputs.size(), outputs); ++row){
		if(row < inputs.size()){
			const int slot = inputs[row];
			ImNodes::BeginInputAttribute(effect.inputPins[slot]);
			if(slot < static_cast<int>(type.inputs.size()) && effect.kind != PostNodeKind::Shader) ImGui::TextUnformatted(type.inputs[slot]);
			else{
				const PixelShaderInterface::Texture* texture = shader ? shader->FindTexture(slot) : nullptr;
				ImGui::Text("t%d %s", slot, texture ? texture->name.c_str() : shader ? "(unused)" : "");
			}
			ImNodes::EndInputAttribute();
			if(row < outputs) ImGui::SameLine(Zoomed(camera, PostEffectNodeOutputColumnX));
		}
		if(row < outputs){
			ImNodes::BeginOutputAttribute(row == 0 ? effect.outputPin : effect.moreOutputPins[row - 1]);
			ImGui::TextUnformatted(row < type.outputs.size() ? type.outputs[row] : "Out");
			ImNodes::EndOutputAttribute();
		}
	}
	ImNodes::EndNode();
	ImGui::PopID();
	effect.nodePos = FromZoomedEditorPos(camera, ImNodes::GetNodeEditorSpacePos(nodeId));
}

inline void DeleteEffectNode(CameraComponent& camera, int effectIndex){
	if(effectIndex < 0 || effectIndex >= static_cast<int>(camera.postEffects.size())) return;
	// 抜いた所は前後をつなぎ直し、絵が消えないようにする。
	const CameraPostEffectLink* incoming = camera.postEffects[effectIndex].inputPins.empty() ? nullptr
		: CameraPostEffectNodes::InputLink(camera, camera.postEffects[effectIndex].inputPins.front());
	const bool bridge = incoming != nullptr;
	const int before = incoming ? incoming->startNode : 0;
	const int beforePin = incoming ? incoming->startAttr : 0;
	for(CameraPostEffectLink& link : camera.postEffectLinks){
		if(bridge && link.startNode == effectIndex && link.endNode != effectIndex){
			link.startNode = before;
			link.startAttr = beforePin;
		}
	}
	std::erase_if(camera.postEffectLinks, [effectIndex](const CameraPostEffectLink& link){
		return link.startNode == effectIndex || link.endNode == effectIndex;
	});
	camera.postEffects.erase(camera.postEffects.begin() + effectIndex);
	for(CameraPostEffectLink& link : camera.postEffectLinks){
		if(link.startNode > effectIndex) --link.startNode;
		if(link.endNode > effectIndex) --link.endNode;
	}
	// ノードの番号が詰まるので、位置を置き直す。
	camera.lastAppliedPostEffectEditorZoom = -1.0f;
	camera.InvalidatePostEffectGraphCache();
}

inline void AcceptNewLink(CameraComponent& camera){
	int start = 0;
	int end = 0;
	if(!ImNodes::IsLinkCreated(&start, &end)) return;
	int from = start == camera.screenInputNode.outputPin ? CameraPostEffectNodes::kInputNode : -1000;
	int to = -1000;
	int slot = 0;
	int output = 0;
	if(!camera.screenOutputNode.inputPins.empty() && end == camera.screenOutputNode.inputPins.front()) to = CameraPostEffectNodes::kOutputNode;
	for(int index = 0; index < static_cast<int>(camera.postEffects.size()); ++index){
		const CameraPostEffect& effect = camera.postEffects[index];
		if(effect.outputPin == start) from = index;
		if(const auto more = std::find(effect.moreOutputPins.begin(), effect.moreOutputPins.end(), start); more != effect.moreOutputPins.end()){
			from = index;
			output = static_cast<int>(more - effect.moreOutputPins.begin()) + 1;
		}
		const auto pin = std::find(effect.inputPins.begin(), effect.inputPins.end(), end);
		if(pin != effect.inputPins.end()){
			to = index;
			slot = static_cast<int>(pin - effect.inputPins.begin());
		}
	}
	if(from != -1000 && to != -1000) CameraPostEffectNodes::Connect(camera, from, to, slot, output);
}

inline int AddShaderNode(CameraComponent& camera, SceneContext* context, const postnode::ShaderPreset* preset, const Vector2& position){
	const int index = CameraPostEffectNodes::AddNode(camera, PostNodeKind::Shader, position);
	CameraPostEffect& effect = camera.postEffects[index];
	if(ResourceService* resources = Resources(context)){
		effect.vs = resources->Load<VertexShaderData>(DEFAULT_WINDOW_POSTEFFECT_VS_PATH);
		effect.ps = resources->Load<PixelShaderData>(preset ? "Asset\\Shader\\" + std::string(preset->file) + ".cso" : std::string(DEFAULT_WINDOW_POSTEFFECT_PS_PATH));
	}
	if(preset){
		effect.name = preset->label;
		effect.Param = {preset->param[0], preset->param[1], preset->param[2], preset->param[3]};
		effect.resolutionScale = preset->scale;
		while(static_cast<int>(effect.inputPins.size()) < preset->inputs) effect.inputPins.push_back(camera.nextPinId++);
	}
	CameraPostEffectNodes::MatchShaderInputs(camera, index);
	if(preset && preset->gbuffer[0] >= 0){
		int buffers = -1;
		for(int other = 0; other < static_cast<int>(camera.postEffects.size()); ++other) if(camera.postEffects[other].kind == PostNodeKind::GBuffer) buffers = other;
		if(buffers < 0) buffers = CameraPostEffectNodes::AddNode(camera, PostNodeKind::GBuffer, position);
		if(buffers > index) camera.postEffects[index].nodePos.x += 210.0f;
		for(int slot = 0; slot < static_cast<int>(preset->gbuffer.size()); ++slot){
			if(preset->gbuffer[slot] >= 0) CameraPostEffectNodes::Connect(camera, buffers, index, slot + 1, preset->gbuffer[slot]);
		}
	}
	return index;
}

inline bool Matches(const char* text, const char* search){
	const std::string wanted(search);
	if(wanted.empty()) return true;
	const std::string label(text);
	return std::search(label.begin(), label.end(), wanted.begin(), wanted.end(), [](char a, char b){
		return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	}) != label.end();
}

inline void DrawAddMenu(CameraComponent& camera, SceneContext* context){
	EditSession& session = Session();
	if(!ImGui::BeginPopup("AddPostNode")) return;
	if(ImGui::IsWindowAppearing()){
		session.search[0] = '\0';
		ImGui::SetKeyboardFocusHere();
	}
	ImGui::SetNextItemWidth(220.0f);
	ImGui::InputTextWithHint("##Search", "Search nodes", session.search, sizeof(session.search));
	const bool searching = session.search[0] != '\0';

	const auto entry = [&](const char* label, const char* tip){
		if(!Matches(label, session.search)) return false;
		const bool chosen = ImGui::MenuItem(label);
		if(tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
		return chosen;
	};
	static constexpr const char* kCategories[] = {"Source", "Color", "Lens", "Blur", "Stylize", "Combine", "Shader"};
	for(const char* category : kCategories){
		if(!searching && !ImGui::BeginMenu(category)) continue;
		for(const PostNodeType& type : postnode::kTypes){
			if(std::strcmp(type.category, category) != 0 || !entry(type.label, type.tip)) continue;
			if(type.kind == PostNodeKind::Shader) AddShaderNode(camera, context, nullptr, session.addPosition);
			else CameraPostEffectNodes::AddNode(camera, type.kind, session.addPosition);
			ImGui::CloseCurrentPopup();
		}
		if(std::strcmp(category, "Shader") == 0){
			for(const postnode::ShaderPreset& preset : postnode::kPresets){
				if(!entry(preset.label, nullptr)) continue;
				AddShaderNode(camera, context, &preset, session.addPosition);
				ImGui::CloseCurrentPopup();
			}
		}
		if(!searching) ImGui::EndMenu();
	}
	ImGui::EndPopup();
}

inline void DrawContextMenus(CameraComponent& camera, bool canvasHovered, int hoveredNode, int hoveredLink){
	EditSession& session = Session();
	if(canvasHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)){
		if(hoveredNode >= NodeIdBase){
			session.menuNode = hoveredNode - NodeIdBase;
			ImGui::OpenPopup("PostNodeMenu");
		}
		else if(hoveredLink >= 0){
			session.menuLink = hoveredLink;
			ImGui::OpenPopup("PostLinkMenu");
		}
		else if(hoveredNode == -1000) ImGui::OpenPopup("AddPostNode");
	}
	if(ImGui::BeginPopup("PostNodeMenu")){
		const bool valid = session.menuNode >= 0 && session.menuNode < static_cast<int>(camera.postEffects.size());
		if(ImGui::MenuItem("Duplicate", nullptr, false, valid)){
			CameraPostEffect copy = camera.postEffects[session.menuNode];
			copy.initialized = false;
			copy.srv.Reset();
			copy.nodePos = Vector2(copy.nodePos.x + 40.0f, copy.nodePos.y + 40.0f);
			for(int& pin : copy.inputPins) pin = camera.nextPinId++;
			copy.outputPin = camera.nextPinId++;
			for(int& pin : copy.moreOutputPins) pin = camera.nextPinId++;
			camera.postEffects.push_back(std::move(copy));
			camera.InvalidatePostEffectGraphCache();
		}
		if(ImGui::MenuItem("Reset Values", nullptr, false, valid && !PostNodeInfo(camera.postEffects[session.menuNode].kind).params.empty())){
			camera.postEffects[session.menuNode].values = DefaultPostNodeValues(camera.postEffects[session.menuNode].kind);
		}
		if(ImGui::MenuItem("Delete", "Del", false, valid)) DeleteEffectNode(camera, session.menuNode);
		ImGui::EndPopup();
	}
	if(ImGui::BeginPopup("PostLinkMenu")){
		if(ImGui::MenuItem("Disconnect")){
			std::erase_if(camera.postEffectLinks, [&](const CameraPostEffectLink& link){ return link.id == session.menuLink; });
			camera.InvalidatePostEffectGraphCache();
		}
		ImGui::EndPopup();
	}
}

inline void DeleteSelection(CameraComponent& camera){
	std::vector<int> links(static_cast<std::size_t>(ImNodes::NumSelectedLinks()));
	if(!links.empty()) ImNodes::GetSelectedLinks(links.data());
	std::vector<int> nodes(static_cast<std::size_t>(ImNodes::NumSelectedNodes()));
	if(!nodes.empty()) ImNodes::GetSelectedNodes(nodes.data());
	std::erase_if(camera.postEffectLinks, [&](const CameraPostEffectLink& link){
		return std::find(links.begin(), links.end(), link.id) != links.end();
	});
	std::sort(nodes.rbegin(), nodes.rend());
	for(const int node : nodes) if(node >= NodeIdBase) DeleteEffectNode(camera, node - NodeIdBase);
	ImNodes::ClearNodeSelection();
	ImNodes::ClearLinkSelection();
	camera.InvalidatePostEffectGraphCache();
}

// グラフから作った HLSL。既定では、ノードを並べた main だけを見せる。
inline void DrawSourceWindow(CameraComponent& camera){
	EditSession& session = Session();
	if(!session.source) return;
	ImGui::SetNextWindowSize(ImVec2(760.0f, 480.0f), ImGuiCond_FirstUseEver);
	if(ImGui::Begin("Post-Process Shader###PostGraphSource", &session.source)){
		if(ImGui::Button("Refresh")) camera.postEffectSourceRequest = true;
		ImGui::SameLine();
		if(ImGui::Button("Copy")) ImGui::SetClipboardText(camera.postEffectSource.c_str());
		ImGui::SameLine();
		ImGui::Checkbox("Include Node Functions", &session.fullSource);
		std::string text;
		if(session.fullSource) text = camera.postEffectSource;
		else for(std::size_t at = 0; (at = camera.postEffectSource.find("float4 main(PS_IN In) : SV_Target\n", at)) != std::string::npos;){
			const std::size_t end = camera.postEffectSource.find("\n}\n", at);
			if(end == std::string::npos) break;
			text += camera.postEffectSource.substr(at, end + 3 - at) + "\n";
			at = end;
		}
		if(text.empty()) text = "Nothing is merged in this graph.";
		ImGui::InputTextMultiline("##Source", text.data(), text.size() + 1, ImGui::GetContentRegionAvail(), ImGuiInputTextFlags_ReadOnly);
	}
	ImGui::End();
}

inline void DrawCanvas(CameraComponent& camera, SceneContext* context, const ImVec2& size){
	EditSession& session = Session();
	if(ImGui::Button("+ Add Node")){
		// 見えている範囲の左下 (既定の並びの下の空き) に置き、続けて足した物は少しずつずらす。
		const ImVec2 panning = ImNodes::EditorContextGetPanning();
		const float shift = static_cast<float>(camera.postEffects.size() % 5) * 28.0f;
		session.addPosition = FromZoomedEditorPos(camera, ImVec2(40.0f + shift - panning.x, 300.0f + shift - panning.y));
		ImGui::OpenPopup("AddPostNode");
	}
	ImGui::SameLine();
	if(ImGui::Button(session.window ? "Dock Here" : "Open in Window")){
		session.window = !session.window;
		camera.lastAppliedPostEffectEditorZoom = -1.0f;
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(110.0f);
	ImGui::SliderFloat("##PostEffectCanvasZoom", &camera.postEffectEditorZoom, PostEffectEditorZoomMin, PostEffectEditorZoomMax, "Zoom %.2f");
	if(ImGui::IsItemClicked(ImGuiMouseButton_Right)) camera.postEffectEditorZoom = 1.0f;
	if(camera.postEffectNodesInUse){
		static constexpr const char* kStates[] = {"optimized shader ready", "building optimized shader...", "optimized shader failed, see Console", "one node at a time"};
		ImGui::TextDisabled("%d nodes, %d draw pass%s, %s", static_cast<int>(camera.postEffects.size()), camera.postEffectPassCount, camera.postEffectPassCount == 1 ? "" : "es", kStates[static_cast<int>(camera.postEffectShaderState)]);
		ImGui::Checkbox("Draw Separately", &camera.postEffectSeparate);
		if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Debug: draw one node at a time instead of merging them.\nThe picture should look the same. Not saved.");
		ImGui::SameLine();
		if(ImGui::SmallButton("View Shader")){
			camera.postEffectSourceRequest = true;
			session.source = true;
		}
	}
	DrawSourceWindow(camera);

	DrawAddMenu(camera, context);

	const float zoom = ResolveEditorZoom(camera);
	const bool relayout = IsZoomRelayoutRequired(camera);
	ImGui::BeginChild("NodeEditorRegion", size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
	ImGui::SetWindowFontScale(zoom);
	ImNodes::PushStyleVar(ImNodesStyleVar_NodePadding, ImVec2(6.0f * zoom, 5.0f * zoom));
	ImNodes::PushStyleVar(ImNodesStyleVar_PinCircleRadius, 4.0f * zoom);
	ImNodes::PushStyleVar(ImNodesStyleVar_PinHoverRadius, 10.0f * zoom);
	ImNodes::PushStyleVar(ImNodesStyleVar_LinkThickness, 2.0f * zoom);
	ImNodes::PushStyleVar(ImNodesStyleVar_GridSpacing, 24.0f * zoom);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * zoom, 2.0f * zoom));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f * zoom, 3.0f * zoom));
	ImNodes::BeginNodeEditor();

	DrawEndNode(camera, camera.screenInputNode, CameraPostEffectNodes::kInputNode, CameraPostEffectNodes::OutputPin(camera, CameraPostEffectNodes::kInputNode),
		"Scene Color", "Color", true, relayout);
	DrawEndNode(camera, camera.screenOutputNode, CameraPostEffectNodes::kOutputNode, CameraPostEffectNodes::InputPin(camera, CameraPostEffectNodes::kOutputNode, 0),
		"Screen", "Color", false, relayout);
	for(int index = 0; index < static_cast<int>(camera.postEffects.size()); ++index) DrawEffectNode(camera, context, index, relayout);
	for(const CameraPostEffectLink& link : camera.postEffectLinks) ImNodes::Link(link.id, link.startAttr, link.endAttr);
	MarkZoomLayoutApplied(camera);
	const bool canvasHovered = ImNodes::IsEditorHovered();
	const ImVec2 mouse = ImGui::GetMousePos();
	const ImVec2 origin = ImGui::GetWindowPos();
	ImNodes::MiniMap(0.15f, ImNodesMiniMapLocation_BottomRight);
	ImNodes::EndNodeEditor();
	ImGui::PopStyleVar(2);
	ImNodes::PopStyleVar(5);

	int hoveredNode = -1000;
	int hoveredLink = -1;
	if(!ImNodes::IsNodeHovered(&hoveredNode)) hoveredNode = -1000;
	if(!ImNodes::IsLinkHovered(&hoveredLink)) hoveredLink = -1;
	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
	ImGui::SetWindowFontScale(1.0f);
	ImGui::EndChild();

	if(canvasHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)){
		const ImVec2 panning = ImNodes::EditorContextGetPanning();
		session.addPosition = FromZoomedEditorPos(camera, ImVec2(mouse.x - origin.x - panning.x, mouse.y - origin.y - panning.y));
	}
	DrawContextMenus(camera, canvasHovered, hoveredNode, hoveredLink);
	AcceptNewLink(camera);
	if(focused && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) DeleteSelection(camera);
}

inline void Inspect(CameraComponent& camera, SceneContext* context){
	CameraPostEffectNodes::EnsureInitialized(camera);
	camera.context = context;
	EditSession& session = Session();
	if(session.camera != &camera){
		// ノードエディタの内部状態は 1 つなので、カメラを選び直したら置き直す。
		session.camera = &camera;
		session.entity = context ? EntityOf(context->component, &camera) : Entity{};
		session.committed = Capture(camera);
		camera.lastAppliedPostEffectEditorZoom = -1.0f;
		ImNodes::ClearNodeSelection();
		ImNodes::ClearLinkSelection();
	}
	camera.postEffectPreviewRequest = 3;

	ImGui::PushID(&camera);
	DrawCameraParameters(camera);
	CameraLookOperations::Inspect(camera.look);

	ImGui::SeparatorText("Post-Process Graph");
	if(session.window){
		bool open = true;
		ImGui::SetNextWindowSize(ImVec2(1100.0f, 620.0f), ImGuiCond_FirstUseEver);
		if(ImGui::Begin("Post-Process Graph", &open)) DrawCanvas(camera, context, ImVec2(0.0f, 0.0f));
		ImGui::End();
		if(!open){
			session.window = false;
			camera.lastAppliedPostEffectEditorZoom = -1.0f;
		}
		ImGui::TextDisabled("Shown in its own window.");
	}
	else DrawCanvas(camera, context, ImVec2(0.0f, 440.0f));

	CommitEdits(camera, context);
	ImGui::PopID();
}

} // namespace CameraComponentInspector

inline void CameraComponent::inspector(SceneContext* context){
	CameraComponentInspector::Inspect(*this, context);
}
