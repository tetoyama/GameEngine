// =======================================================================
//
// MaterialGraphPanel.cpp
//
// =======================================================================
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "MaterialGraphPanel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Backends/ImGui/imnodes.h"
#include "Backends/ImGui/imnodes_internal.h"
#include "Backends/ImGuiFunc.h"
#include "Editor/editorService.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Resources/Data/textureData.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/MaterialGraph/MaterialGraphYaml.h"
#include "System/Render/MaterialGraph/MaterialGraphRuntime.h"

namespace {

using namespace matgraph;

constexpr float kFieldWidth = 92.0f;
constexpr int kPinsPerNode = 64;
constexpr int kOutputPins = 32;

int InputPin(int node, int input){ return node * kPinsPerNode + input + 1; }
int OutputPin(int node, int output){ return node * kPinsPerNode + kOutputPins + output + 1; }
struct PinPlace { int node; int index; bool output; };
PinPlace Place(int pin){
	const int index = (pin - 1) % kPinsPerNode;
	return {(pin - 1) / kPinsPerNode, index % kOutputPins, index >= kOutputPins};
}

struct PanelState {
	bool open = false;
	std::shared_ptr<MaterialGraphAsset> asset;
	Graph committed;                      // 履歴に入れた最後の状態
	std::uint64_t revision = 0;           // 自分が最後に見た asset の revision
	bool place = true;                    // ノードの位置を imnodes へ渡し直す
	bool focus = false;
	bool showSource = false;
	bool openAdd = false;
	ImVec2 addAt{};
	int wire = 0;                         // 空いた所で離した線の、元のピン
	char search[64]{};
	char saveAs[512]{};
	std::string status;
	ImNodesEditorContext* nodes = nullptr;
};
PanelState& Panel(){ static PanelState state; return state; }

ImU32 CategoryColor(const char* category){
	switch(category[0]){
	case 'V': return IM_COL32(150, 92, 40, 255);    // Value
	case 'I': return IM_COL32(52, 104, 92, 255);    // Input
	case 'T': return IM_COL32(118, 62, 128, 255);   // Texture
	case 'U': return IM_COL32(56, 84, 140, 255);    // UV
	case 'M': return IM_COL32(66, 72, 86, 255);     // Math
	case 'P': return IM_COL32(40, 112, 128, 255);   // Pattern
	case 'S': return IM_COL32(88, 104, 48, 255);    // Surface
	case 'O': return IM_COL32(48, 104, 168, 255);   // Output
	default: return category[1] == 'o' ? IM_COL32(140, 58, 74, 255) : IM_COL32(96, 60, 60, 255);   // Color / Custom
	}
}

// 線とピンの色。成分の数が見分けられるようにする。
ImU32 SizeColor(int size){
	switch(size){
	case 1: return IM_COL32(150, 214, 230, 255);
	case 2: return IM_COL32(150, 226, 130, 255);
	case 3: return IM_COL32(246, 206, 104, 255);
	case 4: return IM_COL32(236, 150, 222, 255);
	default: return IM_COL32(176, 180, 190, 255);
	}
}

int ResolvedSize(const Program* program, const Node& node, int size){
	if(size > 0) return size;
	if(!program) return 0;
	const auto found = program->sizes.find(node.id);
	return found == program->sizes.end() ? 1 : found->second;
}

bool Contains(const char* text, const char* wanted){
	const std::string_view value(text), key(wanted);
	return std::search(value.begin(), value.end(), key.begin(), key.end(), [](char a, char b){
		return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	}) != value.end();
}

bool TextField(const char* label, std::string& value, const char* hint = ""){
	char buffer[512]{};
	std::strncpy(buffer, value.c_str(), sizeof(buffer) - 1);
	if(!ImGui::InputTextWithHint(label, hint, buffer, sizeof(buffer))) return false;
	value = buffer;
	return true;
}

bool IsImageFile(const std::string& path){
	const std::size_t dot = path.find_last_of('.');
	if(dot == std::string::npos) return false;
	std::string extension = path.substr(dot);
	for(char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".bmp" || extension == ".dds";
}

void AcceptImage(std::string& image){
	if(!ImGui::BeginDragDropTarget()) return;
	if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
		const std::string path = payload->Data ? static_cast<const char*>(payload->Data) : "";
		if(IsImageFile(path)) image = path;
	}
	ImGui::EndDragDropTarget();
}

void ValueField(const Pin& pin, int size, std::array<float, 4>& value){
	ImGui::PushID(pin.name);
	ImGui::SetNextItemWidth(size <= 1 ? 58.0f : size == 2 ? 88.0f : 122.0f);
	if(pin.color){
		ImGui::ColorEdit3("##color", value.data(), ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float);
	}
	else{
		const float speed = (std::max)(0.002f, std::abs(value[0]) * 0.01f);
		ImGui::DragScalarN("##value", ImGuiDataType_Float, value.data(), (std::max)(size, 1), speed, nullptr, nullptr, "%.2f");
	}
	ImGui::PopID();
}

void DrawNode(Graph& graph, std::size_t index, const MaterialGraphAsset& asset){
	Node& node = graph.nodes[index];
	const NodeType& type = *node.type;
	const Program* program = asset.program.get();
	const bool used = !program || index >= program->used.size() || program->used[index] != 0;
	const bool broken = asset.errorNode == node.id && !asset.error.empty();
	const ImU32 color = broken ? IM_COL32(190, 40, 40, 255) : used ? CategoryColor(type.category) : IM_COL32(50, 52, 58, 255);
	for(const ImNodesCol which : {ImNodesCol_TitleBar, ImNodesCol_TitleBarHovered, ImNodesCol_TitleBarSelected}) ImNodes::PushColorStyle(which, color);
	ImGui::PushID(node.id);
	ImNodes::BeginNode(node.id);
	ImNodes::BeginNodeTitleBar();
	if(!node.name.empty()) ImGui::Text("%s  (%s)", node.name.c_str(), type.label);
	else ImGui::TextUnformatted(type.label);
	ImNodes::EndNodeTitleBar();

	if(type.modes){
		ImGui::SetNextItemWidth(kFieldWidth + 24.0f);
		ImGui::Combo("##mode", &node.mode, type.modes);
	}
	if(type.image){
		const std::shared_ptr<TextureData> texture = MaterialGraphRuntime::Instance().LoadImageFile(node.image);
		const ImVec2 size(96.0f, 96.0f);
		if(texture && texture->pTexture) ImGui::Image(reinterpret_cast<ImTextureID>(texture->pTexture.Get()), size);
		else ImGui::Button(node.image.empty() ? "drop a\npicture" : "missing", size);
		AcceptImage(node.image);
		if(!node.image.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", node.image.c_str());
	}

	const std::size_t rows = (std::max)(type.inputs.size(), type.outputs.size());
	float left = 0.0f;
	for(const Pin& pin : type.inputs) left = (std::max)(left, ImGui::CalcTextSize(pin.name).x);
	for(std::size_t slot = 0; slot < type.inputs.size(); ++slot){
		const Pin& pin = type.inputs[slot];
		if(node.inputs[slot].node >= 0 || pin.source) continue;
		const int size = ResolvedSize(program, node, pin.size);
		left = (std::max)(left, ImGui::CalcTextSize(pin.name).x + 6.0f + (pin.color ? 22.0f : size <= 1 ? 58.0f : size == 2 ? 88.0f : 122.0f));
	}
	for(std::size_t row = 0; row < rows; ++row){
		const float start = ImGui::GetCursorPosX();
		if(row < type.inputs.size()){
			const Pin& pin = type.inputs[row];
			const bool linked = node.inputs[row].node >= 0;
			ImNodes::PushColorStyle(ImNodesCol_Pin, SizeColor(ResolvedSize(program, node, pin.size)));
			ImNodes::BeginInputAttribute(InputPin(node.id, static_cast<int>(row)), linked ? ImNodesPinShape_CircleFilled : ImNodesPinShape_Circle);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(pin.name);
			if(!linked && !pin.source){
				ImGui::SameLine(0.0f, 6.0f);
				ValueField(pin, ResolvedSize(program, node, pin.size), node.values[row]);
			}
			ImNodes::EndInputAttribute();
			ImNodes::PopColorStyle();
		}
		if(row < type.outputs.size()){
			const Pin& pin = type.outputs[row];
			if(row < type.inputs.size()) ImGui::SameLine(0.0f, 0.0f);
			ImGui::SetCursorPosX(start + left + (type.inputs.empty() ? 40.0f : 14.0f));
			ImNodes::PushColorStyle(ImNodesCol_Pin, SizeColor(ResolvedSize(program, node, pin.size)));
			ImNodes::BeginOutputAttribute(OutputPin(node.id, static_cast<int>(row)));
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(pin.name);
			ImNodes::EndOutputAttribute();
			ImNodes::PopColorStyle();
		}
	}
	ImNodes::EndNode();
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && type.tip[0] && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) ImGui::SetTooltip("%s", type.tip);
	ImGui::PopID();
	for(int count = 0; count < 3; ++count) ImNodes::PopColorStyle();
}

// 追加したノードを、離した線のピンにつなぐ。
void ConnectWire(Graph& graph, int pin, const Node& added){
	if(pin == 0) return;
	const PinPlace place = Place(pin);
	if(place.output){
		if(!added.type->inputs.empty()) graph.Connect(place.node, place.index, added.id, 0);
	}
	else if(!added.type->outputs.empty()) graph.Connect(added.id, 0, place.node, place.index);
}

void DrawAddMenu(Graph& graph){
	PanelState& panel = Panel();
	if(panel.openAdd){
		panel.openAdd = false;
		panel.search[0] = '\0';
		ImGui::OpenPopup("AddMaterialNode");
	}
	if(!ImGui::BeginPopup("AddMaterialNode")) return;
	if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
	ImGui::SetNextItemWidth(220.0f);
	const bool enter = ImGui::InputTextWithHint("##search", "Search nodes", panel.search, sizeof(panel.search), ImGuiInputTextFlags_EnterReturnsTrue);
	const bool searching = panel.search[0] != '\0';
	const NodeType* chosen = nullptr;
	for(const char* category : types::kCategories){
		if(!searching && !ImGui::BeginMenu(category)) continue;
		for(const NodeType& type : types::kAll){
			if(std::strcmp(type.category, category) != 0) continue;
			if(searching && !Contains(type.label, panel.search) && !Contains(type.name, panel.search)) continue;
			if(ImGui::MenuItem(type.label) || (enter && searching && !chosen)) chosen = &type;
			if(type.tip[0] && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", type.tip);
		}
		if(!searching) ImGui::EndMenu();
	}
	if(chosen){
		const Node added = graph.Add(*chosen, panel.addAt.x, panel.addAt.y);
		ImNodes::SetNodeGridSpacePos(added.id, panel.addAt);
		ConnectWire(graph, panel.wire, added);
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void DuplicateSelection(Graph& graph){
	std::vector<int> chosen(static_cast<std::size_t>((std::max)(0, ImNodes::NumSelectedNodes())));
	if(chosen.empty()) return;
	ImNodes::GetSelectedNodes(chosen.data());
	std::map<int, int> copies;
	for(const int id : chosen){
		const Node* source = graph.Find(id);
		if(!source || id == 0) continue;
		Node copy = *source;
		copy.id = graph.NextId();
		copy.x += 32.0f;
		copy.y += 32.0f;
		copies[id] = copy.id;
		graph.nodes.push_back(std::move(copy));
	}
	ImNodes::ClearNodeSelection();
	for(const auto& [from, to] : copies){
		Node* copy = graph.Find(to);
		// 一緒に写した物同士の線は、写した方へつなぎ替える。
		for(Link& link : copy->inputs) if(const auto found = copies.find(link.node); found != copies.end()) link.node = found->second;
		ImNodes::SetNodeGridSpacePos(to, ImVec2(copy->x, copy->y));
	}
}

void DrawCanvas(Graph& graph, const MaterialGraphAsset& asset){
	PanelState& panel = Panel();
	ImNodesEditorContext* previous = GImNodes ? GImNodes->EditorCtx : nullptr;
	if(!panel.nodes) panel.nodes = ImNodes::EditorContextCreate();
	ImNodes::EditorContextSet(panel.nodes);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 canvas = ImGui::GetContentRegionAvail();
	if(panel.place){
		// 全体が見える位置へ寄せる。
		float x = 1.0e9f, y = 1.0e9f;
		for(const Node& node : graph.nodes){ x = (std::min)(x, node.x); y = (std::min)(y, node.y); }
		if(panel.focus) ImNodes::EditorContextResetPanning(ImVec2(24.0f - x, 24.0f - y));
		panel.focus = false;
	}
	ImNodes::BeginNodeEditor();
	for(std::size_t index = 0; index < graph.nodes.size(); ++index){
		if(panel.place) ImNodes::SetNodeGridSpacePos(graph.nodes[index].id, ImVec2(graph.nodes[index].x, graph.nodes[index].y));
		DrawNode(graph, index, asset);
	}
	for(const Node& node : graph.nodes){
		for(std::size_t slot = 0; slot < node.inputs.size(); ++slot){
			const Link& link = node.inputs[slot];
			const Node* source = link.node >= 0 ? graph.Find(link.node) : nullptr;
			if(!source) continue;
			ImNodes::PushColorStyle(ImNodesCol_Link, SizeColor(ResolvedSize(asset.program.get(), *source, source->type->outputs[link.output].size)));
			ImNodes::Link(InputPin(node.id, static_cast<int>(slot)), OutputPin(link.node, link.output), InputPin(node.id, static_cast<int>(slot)));
			ImNodes::PopColorStyle();
		}
	}
	if(canvas.x > 420.0f) ImNodes::MiniMap(0.16f, ImNodesMiniMapLocation_BottomRight);
	const bool hovered = ImNodes::IsEditorHovered();
	ImNodes::EndNodeEditor();
	panel.place = false;

	for(Node& node : graph.nodes){
		const ImVec2 at = ImNodes::GetNodeGridSpacePos(node.id);
		if(std::abs(at.x - node.x) >= 1.0f || std::abs(at.y - node.y) >= 1.0f){ node.x = at.x; node.y = at.y; }
	}

	int start = 0, end = 0;
	if(ImNodes::IsLinkCreated(&start, &end)){
		const PinPlace a = Place(start), b = Place(end);
		const PinPlace& from = a.output ? a : b;
		const PinPlace& to = a.output ? b : a;
		if(from.output && !to.output && !graph.Connect(from.node, from.index, to.node, to.index)) panel.status = "That link would go round in a circle";
	}
	const ImVec2 mouse = ImGui::GetMousePos();
	const ImVec2 panning = ImNodes::EditorContextGetPanning();
	const auto addHere = [&](int wire){
		panel.addAt = ImVec2(mouse.x - origin.x - panning.x, mouse.y - origin.y - panning.y);
		panel.wire = wire;
		panel.openAdd = true;
	};
	if(ImNodes::IsLinkDropped(&start, false)) addHere(start);
	int item = 0;
	if(hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImGui::GetMouseDragDelta(ImGuiMouseButton_Right).x == 0.0f) addHere(0);
	if(ImNodes::IsLinkHovered(&item) && ImGui::GetIO().KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
		const PinPlace place = Place(item);
		if(Node* node = graph.Find(place.node)) node->inputs[place.index] = {};
	}

	if(ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput){
		if(ImGui::IsKeyPressed(ImGuiKey_Delete)){
			std::vector<int> links(static_cast<std::size_t>((std::max)(0, ImNodes::NumSelectedLinks())));
			if(!links.empty()) ImNodes::GetSelectedLinks(links.data());
			for(const int link : links){
				const PinPlace place = Place(link);
				if(Node* node = graph.Find(place.node)) node->inputs[place.index] = {};
			}
			std::vector<int> nodes(static_cast<std::size_t>((std::max)(0, ImNodes::NumSelectedNodes())));
			if(!nodes.empty()) ImNodes::GetSelectedNodes(nodes.data());
			for(const int node : nodes) graph.Remove(node);
			ImNodes::ClearNodeSelection();
			ImNodes::ClearLinkSelection();
		}
		if(ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) DuplicateSelection(graph);
	}
	DrawAddMenu(graph);
	ImNodes::EditorContextSet(previous ? previous : panel.nodes);
}

void DrawSelected(Graph& graph){
	ImNodesEditorContext* previous = GImNodes ? GImNodes->EditorCtx : nullptr;
	PanelState& panel = Panel();
	if(!panel.nodes) return;
	ImNodes::EditorContextSet(panel.nodes);
	int id = -1;
	if(ImNodes::NumSelectedNodes() == 1) ImNodes::GetSelectedNodes(&id);
	ImNodes::EditorContextSet(previous ? previous : panel.nodes);
	Node* node = id >= 0 ? graph.Find(id) : nullptr;
	if(!node){
		ImGui::TextWrapped("Right-click the graph to add a node, or drop a wire on empty space.\nAlt-click a wire or press Delete to cut it. Ctrl+D copies.");
		return;
	}
	ImGui::SeparatorText(node->type->label);
	if(node->type->tip[0]) ImGui::TextWrapped("%s", node->type->tip);
	if(node->type->parameter){
		ImGui::SetNextItemWidth(-1.0f);
		TextField("##name", node->name, "Name (to change it per material)");
	}
	if(node->type->image){
		ImGui::SetNextItemWidth(-1.0f);
		TextField("##image", node->image, "Picture (drop from Assets)");
		AcceptImage(node->image);
	}
	if(node->type->text){
		char buffer[4096]{};
		std::strncpy(buffer, node->code.c_str(), sizeof(buffer) - 1);
		if(ImGui::InputTextMultiline("##code", buffer, sizeof(buffer), ImVec2(-1.0f, 180.0f), ImGuiInputTextFlags_AllowTabInput)) node->code = buffer;
		ImGui::TextDisabled("g.uv  g.worldPosition  g.worldNormal\ng.viewDirection  g.vertexColor  g.time");
	}
}

void DrawSide(Graph& graph, MaterialGraphAsset& asset){
	PanelState& panel = Panel();
	MaterialGraphRuntime& runtime = MaterialGraphRuntime::Instance();
	ImGui::TextWrapped("%s", asset.path.c_str());
	if(ImGui::Button(asset.editing ? "Save*" : "Save")) panel.status = runtime.Save(asset) ? "Saved" : "Save failed";
	ImGui::SameLine();
	if(ImGui::Button("Revert")) runtime.Reload(asset);
	ImGui::SameLine();
	ImGui::Checkbox("HLSL", &panel.showSource);
	if(!panel.status.empty()) ImGui::TextDisabled("%s", panel.status.c_str());
	if(!asset.error.empty()){
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", asset.error.c_str());
		ImGui::PopStyleColor();
	}
	if(asset.program){
		ImGui::TextDisabled("%d nodes, %d values, %d pictures", static_cast<int>(std::count(asset.program->used.begin(), asset.program->used.end(), char{1})),
			static_cast<int>(asset.program->values.size()), static_cast<int>(asset.program->images.size()));
	}
	ImGui::SeparatorText("Changeable per material");
	bool any = false;
	for(Node& node : graph.nodes){
		if(node.name.empty() || !node.type->parameter) continue;
		any = true;
		ImGui::PushID(node.id);
		if(node.type->image) ImGui::BulletText("%s (picture)", node.name.c_str());
		else{
			ValueField(node.type->inputs[0], node.type->inputs[0].size, node.values[0]);
			ImGui::SameLine();
			ImGui::TextUnformatted(node.name.c_str());
		}
		ImGui::PopID();
	}
	if(!any) ImGui::TextDisabled("Give a Value or Texture node a name");
	ImGui::Spacing();
	DrawSelected(graph);
}

void CommitEdits(const std::shared_ptr<MaterialGraphAsset>& asset){
	PanelState& panel = Panel();
	if(ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left) || panel.committed == asset->graph) return;
	if(CommandManager* commands = ImGui::GetCommandManager()){
		commands->Push(std::make_unique<PropertyChangeCommandWithSetter<Graph>>(
			[asset](const Graph& graph){
				MaterialGraphRuntime::Instance().Edit(*asset, graph);
				PanelState& state = Panel();
				if(state.asset == asset) state.committed = graph;
			}, panel.committed, asset->graph, "Edit Material Graph"));
	}
	panel.committed = asset->graph;
}

// MaterialComponent の Inspector に出す欄: グラフの選択と、名前の付いた値・画像をこの材質だけ変える。
void DrawMaterialSettings(MaterialGraphSettings& settings, SceneContext*){
	ImGui::PushID("MaterialGraphSettings");
	ImGui::SeparatorText("Material Graph");
	std::string path = settings.path;
	ImGui::SetNextItemWidth(-1.0f);
	TextField("##path", path, "None (drop a .matgraph from Assets)");
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
			const std::string dropped = payload->Data ? static_cast<const char*>(payload->Data) : "";
			if(MaterialGraphPanel::IsGraphFile(project::PathFromEngineString(dropped))) path = dropped;
		}
		ImGui::EndDragDropTarget();
	}
	if(path != settings.path) settings.SetPath(path);
	if(ImGui::Button("New")){
		if(const std::string made = MaterialGraphPanel::CreateFileIn("Asset"); !made.empty()){
			settings.SetPath(made);
			MaterialGraphPanel::Open(made);
		}
	}
	if(settings.Used()){
		ImGui::SameLine();
		if(ImGui::Button("Edit")) MaterialGraphPanel::Open(settings.path);
		ImGui::SameLine();
		if(ImGui::Button("Clear")) settings = {};
	}
	const std::shared_ptr<MaterialGraphAsset> asset = settings.Used() && MaterialGraphPanel::IsGraphFile(project::PathFromEngineString(settings.path)) ? MaterialGraphRuntime::Instance().Load(settings.path) : nullptr;
	if(!asset){
		ImGui::PopID();
		return;
	}
	if(!asset->error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", asset->error.c_str());
	for(const Node& node : asset->graph.nodes){
		if(node.name.empty() || !node.type->parameter) continue;
		ImGui::PushID(node.id);
		if(node.type->image){
			const auto own = settings.images.find(node.name);
			std::string image = own == settings.images.end() ? std::string{} : own->second;
			const std::string before = image;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
			TextField("##image", image, node.image.empty() ? "Picture" : node.image.c_str());
			AcceptImage(image);
			if(image.empty()) settings.images.erase(node.name);
			else if(image != before) settings.images[node.name] = image;
		}
		else{
			const auto own = settings.values.find(node.name);
			std::array<float, 4> value = own == settings.values.end() ? node.values[0] : own->second;
			const std::array<float, 4> before = value;
			ValueField(node.type->inputs[0], node.type->inputs[0].size, value);
			if(value != before) settings.values[node.name] = value;
			if(settings.values.contains(node.name)){
				ImGui::SameLine();
				if(ImGui::SmallButton("Reset")) settings.values.erase(node.name);
				ImGui::SetItemTooltip("Use the graph's own value again");
			}
		}
		ImGui::SameLine();
		ImGui::TextUnformatted(node.name.c_str());
		ImGui::PopID();
	}
	ImGui::PopID();
}

} // namespace

void MaterialGraphPanel::Initialize(EditorService* editor){
	m_editor = editor;
	MaterialComponentOperations::DrawGraphSettings = DrawMaterialSettings;
}

void MaterialGraphPanel::Finalize(){
	PanelState& panel = Panel();
	if(panel.nodes){
		if(GImNodes && GImNodes->EditorCtx == panel.nodes) GImNodes->EditorCtx = GImNodes->DefaultEditorCtx;
		ImNodes::EditorContextFree(panel.nodes);
		panel.nodes = nullptr;
	}
	panel.asset.reset();
}

void MaterialGraphPanel::Open(const std::string& path){
	PanelState& panel = Panel();
	panel.open = true;
	if(path.empty()) return;
	const auto asset = MaterialGraphRuntime::Instance().Load(path);
	if(asset == panel.asset) return;
	panel.asset = asset;
	panel.committed = asset->graph;
	panel.revision = asset->revision;
	panel.place = panel.focus = true;
	panel.status.clear();
}

void MaterialGraphPanel::Close(){ Panel().open = false; }
bool MaterialGraphPanel::IsOpen(){ return Panel().open; }

bool MaterialGraphPanel::IsGraphFile(const std::filesystem::path& path){
	std::string extension = path.extension().string();
	for(char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return extension == kExtension;
}

std::string MaterialGraphPanel::CreateFileIn(const std::filesystem::path& folder, const std::string& name){
	std::error_code error;
	std::filesystem::path file;
	for(int index = 0; index < 1000; ++index){
		file = folder / project::PathFromEngineString(name + (index == 0 ? "" : std::to_string(index)) + kExtension);
		if(!std::filesystem::exists(file, error)) break;
	}
	// 何もつながないと変化が見えないので、色と粗さだけつないだ形から始める。
	Graph graph = Graph::Default();
	Node& color = graph.Add(*FindType("Color"), 80.0f, 60.0f);
	color.name = "Tint";
	const int colorId = color.id;
	Node& rough = graph.Add(*FindType("Number"), 80.0f, 200.0f);
	rough.name = "Roughness";
	rough.values[0][0] = 0.5f;
	const int roughId = rough.id;
	graph.Connect(colorId, 0, 0, 0);
	graph.Connect(roughId, 0, 0, 3);
	std::string message;
	return matgraph::Save(file, graph, message) ? project::PathToUtf8(file) : std::string{};
}

void MaterialGraphPanel::Draw(const EditorDrawContext){
	PanelState& panel = Panel();
	if(!panel.open) return;
	ImGui::SetNextWindowSize(ImVec2(1120.0f, 640.0f), ImGuiCond_FirstUseEver);
	const std::string title = std::string("Material Graph") + (panel.asset && panel.asset->editing ? " *" : "") + "###MaterialGraph";
	if(!ImGui::Begin(title.c_str(), &panel.open)){
		ImGui::End();
		return;
	}
	if(!panel.asset){
		ImGui::TextWrapped("Click a .matgraph file in Assets, or press New on the Graph row of a MaterialComponent.");
		ImGui::End();
		return;
	}
	MaterialGraphAsset& asset = *panel.asset;
	if(asset.revision != panel.revision) panel.place = true;   // 元に戻した、ファイルが変わった
	Graph graph = asset.graph;
	const std::uint64_t taken = asset.revision;

	ImGui::BeginChild("MaterialGraphSide", ImVec2(270.0f, 0.0f), ImGuiChildFlags_Borders);
	DrawSide(graph, asset);
	ImGui::EndChild();
	ImGui::SameLine();
	if(panel.showSource){
		ImGui::BeginChild("MaterialGraphSource", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
		const std::string source = asset.program ? asset.program->code : asset.error;
		if(ImGui::SmallButton("Copy")) ImGui::SetClipboardText(source.c_str());
		ImGui::TextUnformatted(source.c_str(), source.c_str() + source.size());
		ImGui::EndChild();
	}
	else{
		ImGui::BeginChild("MaterialGraphCanvas", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
		DrawCanvas(graph, asset);
		ImGui::EndChild();
	}
	// Revert が同じ Frame で走った時は、手元の古い写しを書き戻さない。
	if(asset.revision == taken){
		MaterialGraphRuntime::Instance().Edit(asset, graph);
		panel.revision = asset.revision;
	}
	CommitEdits(panel.asset);
	ImGui::End();
}
