// =======================================================================
//
// VoxelStructurePanel.cpp
//
// =======================================================================
#include "VoxelStructurePanel.h"
#include "MenuBar.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>

#include <yaml-cpp/yaml.h>

#include "Backends/ImGui/imgui_internal.h"
#include "Backends/ImGui/imgui_stdlib.h"
#include "Editor/Command/ICommand.h"
#include "Editor/editorService.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Render/Features/Voxel/VoxelRenderer.h"
#include "Scene/System/Voxel/VoxelBodies.h"
#include "Scene/System/Voxel/VoxelPlans.h"
#include "Scene/System/Voxel/voxelSystem.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Voxel/VoxelEdit.h"

namespace {

const ImVec4 kErrorColor(1.0f, 0.45f, 0.4f, 1.0f), kOkColor(0.5f, 0.9f, 0.5f, 1.0f), kWarningColor(1.0f, 0.75f, 0.3f, 1.0f);
constexpr ImU32 kBoxColor = IM_COL32(255, 200, 60, 255), kGhostColor = IM_COL32(110, 220, 255, 255);
constexpr const char* kSections[] = {"structures", "trees", "plants", "decorations"};
constexpr const char* kForms[] = {"full", "slab", "top_slab", "stairs_east", "stairs_north", "stairs_west", "stairs_south",
	"top_stairs_east", "top_stairs_north", "top_stairs_west", "top_stairs_south", "log_x", "log_z", "bark_x", "bark_y", "bark_z"};
constexpr int kNormals[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

void Tip(const char* text){ if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text); }

ImU32 Shade(const std::array<float, 3>& color, float light, float alpha = 1.0f){
	const auto channel = [&](float value){ return static_cast<int>(std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / 2.2f) * light * 255.0f); };
	return IM_COL32((std::min)(channel(color[0]), 255), (std::min)(channel(color[1]), 255), (std::min)(channel(color[2]), 255), static_cast<int>(alpha * 255.0f));
}

// Ctrl + Z で、世界への変更を 1 つ戻す。世界の側の履歴 (VoxelPlans) と、いつも同じ順に積まれる。
class VoxelEditCommand final : public ICommand {
public:
	VoxelEditCommand(std::function<VoxelPlans*()> plans, std::string what) : m_plans(std::move(plans)), m_what(std::move(what)) {}
	void Execute() override { if(VoxelPlans* plans = m_plans()) plans->Redo(); }
	void Undo() override { if(VoxelPlans* plans = m_plans()) plans->Undo(); }
	std::string GetDescription() const override { return "Voxel: " + m_what; }
private:
	std::function<VoxelPlans*()> m_plans;
	std::string m_what;
};

std::filesystem::path StatePath(){ return project::HasProject() ? project::ProjectRoot() / "Library" / "VoxelStructures.yaml" : std::filesystem::path{}; }
std::filesystem::path FileOf(const std::string& name){ return VoxelPlans::Folder() / (name + ".yaml"); }

} // namespace

VoxelWorldInstance* VoxelStructurePanel::World(SceneContext** scene) const {
	SystemRegistry* systems = m_editor && m_editor->sceneManager ? m_editor->sceneManager->GetSystemRegistry() : nullptr;
	VoxelSystem* voxels = systems ? systems->GetSystem<VoxelSystem>() : nullptr;
	if(!voxels) return nullptr;
	for(const auto& [name, active] : m_editor->sceneManager->GetActiveScenes()){
		SceneContext* context = active ? active->GetSceneContext() : nullptr;
		if(VoxelWorldInstance* world = voxels->Find(context)){
			if(scene) *scene = context;
			return world;
		}
	}
	return nullptr;
}

// ---------------------------------------------------------------- 窓の様子を覚える

void VoxelStructurePanel::LoadState(){
	m_loaded = true;
	const std::filesystem::path path = StatePath();
	std::ifstream file(path, std::ios::binary);
	if(path.empty() || !file) return;
	try{
		const YAML::Node node = YAML::Load(file);
		if(node["Open"].as<bool>(false)) s_open = true;
		if(const YAML::Node box = node["Box"]; box && box.size() == 6){
			for(std::size_t k = 0; k < 3; ++k){ m_a[k] = box[k].as<int>(); m_b[k] = box[k + 3].as<int>(); }
			m_hasBox = true;
		}
		m_original = node["Structure"].as<std::string>(std::string{});
		m_tool = static_cast<Tool>(std::clamp(node["Tool"].as<int>(0), 0, 6));
	}
	catch(const YAML::Exception&){}      // 壊れていたら、初めの様子から
}

void VoxelStructurePanel::SaveState() const {
	const std::filesystem::path path = StatePath();
	if(path.empty() || !m_loaded || !project::IsInteractiveLaunch()) return;
	std::error_code error;
	std::filesystem::create_directories(path.parent_path(), error);
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	file << "Open: " << (s_open ? "true" : "false") << "\nTool: " << static_cast<int>(m_tool) << "\n";
	if(m_hasBox) file << "Box: [" << m_a[0] << ", " << m_a[1] << ", " << m_a[2] << ", " << m_b[0] << ", " << m_b[1] << ", " << m_b[2] << "]\n";
	if(!m_original.empty()) file << "Structure: " << m_original << "\n";
}

void VoxelStructurePanel::Finalize(){ SaveState(); }

// ---------------------------------------------------------------- 直している構造物

void VoxelStructurePanel::Select(const voxel::Pattern& pattern){
	m_pattern = pattern;
	m_original = pattern.name;
	m_history.clear();
	m_dirty = false;
	m_facesOld = true;
	m_layer = std::clamp(pattern.sink, 0, pattern.height - 1);
	m_zoom = 1.0f;
}

void VoxelStructurePanel::Remember(){
	m_history.push_back(m_pattern);
	if(m_history.size() > 64) m_history.erase(m_history.begin());
	m_dirty = m_facesOld = true;
}

void VoxelStructurePanel::Resize(int width, int height, int depth){
	width = std::clamp(width, 1, voxel::kPatternWide);
	depth = std::clamp(depth, 1, voxel::kPatternWide);
	height = std::clamp(height, 1, voxel::kPatternTall);
	Remember();
	std::vector<voxel::Cell> cells(static_cast<std::size_t>(width) * height * depth, voxel::Cell{voxel::kKeep});
	for(int y = 0; y < (std::min)(height, m_pattern.height); ++y) for(int z = 0; z < (std::min)(depth, m_pattern.depth); ++z) for(int x = 0; x < (std::min)(width, m_pattern.width); ++x)
		cells[static_cast<std::size_t>((y * depth + z) * width + x)] = m_pattern.At(x, y, z);
	m_pattern.cells = std::move(cells);
	m_pattern.width = width; m_pattern.height = height; m_pattern.depth = depth;
	m_layer = (std::min)(m_layer, height - 1);
}

// 見える面を集める。形は、丸ごと・スラブ・階段 (まっすぐ) の箱で表す。
std::vector<VoxelStructurePanel::Face> VoxelStructurePanel::Faces(const voxel::Rules& rules, const voxel::Pattern& pattern){
	std::vector<Face> faces;
	struct Box { std::array<float, 3> low, high; };
	const auto solid = [&](int x, int y, int z){
		if(x < 0 || y < 0 || z < 0 || x >= pattern.width || y >= pattern.height || z >= pattern.depth) return false;
		const voxel::Cell cell = pattern.At(x, y, z);
		return cell.block != voxel::kKeep && rules.Opaque(cell);
	};
	for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
		const voxel::Cell cell = pattern.At(x, y, z);
		if(cell.block == voxel::kKeep || cell.block == voxel::kAir) continue;
		const voxel::Block& block = rules.Of(cell.block);
		std::array<Box, 2> boxes{{{{0, 0, 0}, {1, 1, 1}}, {}}};
		std::size_t count = 1;
		const voxel::State form = voxel::FormOf(cell.state);
		if(block.shape == voxel::BlockShape::Cross) boxes[0] = {{0.3f, 0, 0.3f}, {0.7f, 0.8f, 0.7f}};
		else if(block.shape == voxel::BlockShape::Liquid) boxes[0].high[1] = 0.88f;
		else if(block.Opaque() && form == voxel::kSlab) boxes[0].high[1] = 0.5f;
		else if(block.Opaque() && form == voxel::kTopSlab) boxes[0].low[1] = 0.5f;
		else if(block.Opaque() && voxel::IsStairs(cell.state)){
			const voxel::Stairs stairs = voxel::StairsOf(cell.state);
			(stairs.top ? boxes[0].low : boxes[0].high)[1] = 0.5f;
			boxes[1] = {{0, 0, 0}, {1, 1, 1}};
			(stairs.top ? boxes[1].high : boxes[1].low)[1] = 0.5f;
			const auto& step = voxel::kFacingStep[static_cast<std::size_t>(stairs.facing)];
			const std::size_t axis = step[0] ? 0 : 2;
			(step[0] + step[1] > 0 ? boxes[1].low : boxes[1].high)[axis] = 0.5f;
			count = 2;
		}
		const float alpha = block.shape == voxel::BlockShape::Liquid && block.light <= 0.0f ? 0.6f : 1.0f;
		for(std::size_t n = 0; n < count; ++n) for(int side = 0; side < 6; ++side){
			const int axis = side / 2;
			const bool up = side % 2 == 0;
			const float edge = (up ? boxes[n].high : boxes[n].low)[static_cast<std::size_t>(axis)];
			// 隣の丸ごとのブロックに接している面は見えない。
			if(edge == (up ? 1.0f : 0.0f) && solid(x + kNormals[side][0], y + kNormals[side][1], z + kNormals[side][2])) continue;
			Face face;
			face.normal = side;
			const float light = block.light > 0.0f ? 1.25f : side == 2 ? 1.0f : side == 3 ? 0.45f : axis == 0 ? 0.78f : 0.62f;
			face.color = Shade(block.mapColor, light, alpha);
			const std::size_t u = static_cast<std::size_t>((axis + 1) % 3), v = static_cast<std::size_t>((axis + 2) % 3);
			for(std::size_t corner = 0; corner < 4; ++corner){
				std::array<float, 3> point{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
				point[static_cast<std::size_t>(axis)] += edge;
				point[u] += (corner == 1 || corner == 2 ? boxes[n].high : boxes[n].low)[u];
				point[v] += (corner >= 2 ? boxes[n].high : boxes[n].low)[v];
				face.corners[corner] = point;
			}
			faces.push_back(face);
		}
	}
	return faces;
}

// ---------------------------------------------------------------- 窓

void VoxelStructurePanel::Draw(const EditorDrawContext){
	if(!m_loaded) LoadState();
	if(!s_open || !m_editor->GetUI<MenuBar>()->IsVisible()) return;      // F3 で、ほかの窓と一緒に隠れる
	ImGui::SetNextWindowSize(ImVec2(860.0f, 720.0f), ImGuiCond_FirstUseEver);
	if(!ImGui::Begin("Voxel Structures", &s_open)){
		ImGui::End();
		return;
	}
	SceneContext* scene = nullptr;
	VoxelWorldInstance* world = World(&scene);
	if(!world || !world->plans){
		ImGui::TextWrapped("VoxelWorldComponent のある Scene を開くと使えます (テンプレート「Voxel World」など)。");
		ImGui::End();
		return;
	}
	const voxel::Rules& rules = world->streamer->GetWorld().GetRules();
	if(m_pattern.cells.empty() && !m_original.empty()){
		if(const voxel::Pattern* pattern = world->plans->Find(m_original)) Select(*pattern);
		else m_original.clear();
	}

	if(m_palette.items.empty()){
		const auto add = [&](const char* name){ if(const voxel::BlockId id = rules.Find(name)) m_palette.items.push_back({id, 1.0f}); };
		add("brick");
		if(m_palette.items.empty()) m_palette.items.push_back({rules.stone, 1.0f});
	}
	for(voxel::Palette::Item& item : m_palette.items) if(item.cell.block >= rules.blocks.size()) item.cell = rules.stone;

	DrawTools(*world, scene);
	if(!m_message.empty()){
		ImGui::PushTextWrapPos();
		ImGui::TextColored(m_error ? kErrorColor : kOkColor, "%s", m_message.c_str());
		ImGui::PopTextWrapPos();
	}
	if(ImGui::BeginTabBar("##Tabs")){
		if(ImGui::BeginTabItem("Edit World")){
			if(ImGui::BeginChild("##World")){
				DrawToolOptions(rules);
				if(ImGui::CollapsingHeader("Blocks", ImGuiTreeNodeFlags_DefaultOpen)) DrawPalette(rules);
				if(ImGui::CollapsingHeader("Mask")) DrawMask(rules);
				if(ImGui::CollapsingHeader("Symmetry")) DrawSymmetry();
				if(ImGui::CollapsingHeader("Selection", ImGuiTreeNodeFlags_DefaultOpen)) DrawBoxTools(*world);
				if(ImGui::CollapsingHeader("History")){
					const std::vector<VoxelPlans::Step> steps = world->plans->History();
					if(steps.empty()) ImGui::TextDisabled("まだ何も変えていません。");
					for(std::size_t n = steps.size(); n-- > 0;) ImGui::Text("%s  (%d)", steps[n].what.c_str(), steps[n].count);
				}
			}
			ImGui::EndChild();
			ImGui::EndTabItem();
		}
		if(ImGui::BeginTabItem("Structures")){
			if(ImGui::BeginChild("##List", ImVec2(190.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) DrawList(*world);
			ImGui::EndChild();
			ImGui::SameLine();
			if(ImGui::BeginChild("##Work")){
				if(ImGui::CollapsingHeader("From the world", ImGuiTreeNodeFlags_DefaultOpen)) DrawCapture(*world);
				if(m_pattern.cells.empty()) ImGui::TextWrapped("左の一覧から選ぶか、Editor View で箱を選んで Capture as new を押してください。");
				else{
					ImGui::SeparatorText((m_pattern.name + (m_dirty ? " *" : "")).c_str());
					const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f, tall = std::clamp(half, 180.0f, 340.0f);
					DrawPreview(rules, ImVec2(half, tall));
					ImGui::SameLine();
					DrawLayer(rules, ImVec2(half, tall));
					DrawSettings(*world);
					DrawSave(*world, scene);        // 世界を作り直すことがあるので、最後
				}
			}
			ImGui::EndChild();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	ImGui::End();
}

void VoxelStructurePanel::DrawList(VoxelWorldInstance& world){
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::Combo("##Section", &m_section, kSections, IM_ARRAYSIZE(kSections));
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::InputTextWithHint("##Find", "Search", &m_find);
	const voxel::Pattern* chosen = nullptr;
	for(const voxel::Pattern* pattern : world.plans->All()){
		if(pattern->section != kSections[m_section] || pattern->name.find(m_find) == std::string::npos) continue;
		if(ImGui::Selectable(pattern->name.c_str(), pattern->name == m_original)) chosen = pattern;
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%d x %d x %d", pattern->category.c_str(), pattern->width, pattern->height, pattern->depth);
	}
	if(!chosen || (chosen->name == m_original && !m_pattern.cells.empty())) return;
	if(m_dirty){ Say("保存していない変更があります。Save するか Revert してから選んでください。", true); return; }
	Select(*chosen);
	Say("");
}

void VoxelStructurePanel::DrawTools(VoxelWorldInstance& world, SceneContext* scene){
	const std::pair<const char*, const char*> tools[] = {
		{"Off", "ふつうの Editor View"},
		{"Select", "角から角へドラッグして箱を作る。面の丸をドラッグすると伸び縮みする。\nShift + クリック: その所まで広げる / Ctrl + クリック: ねらった建物の全体を囲む"},
		{"Place", "クリックした面に、Blocks のブロックを置く"},
		{"Remove", "クリックしたブロックを消す"},
		{"Brush", "ドラッグして、まとめて盛る・塗る・消す・地面をならす。[ と ] で大きさを変える"},
		{"Extrude", "ねらった面を、つながっている分だけまとめて押し出す。Shift + クリックで引っ込める"},
		{"Stamp", "写した物か、選んだ構造物を置く。, と . で向きを変える"}};
	for(int n = 0; n < IM_ARRAYSIZE(tools); ++n){
		if(n){ ImGui::SameLine(); if(ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(tools[n].first).x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) ImGui::NewLine(); }
		if(ImGui::RadioButton(tools[n].first, static_cast<int>(m_tool) == n)) m_tool = static_cast<Tool>(n);
		Tip(tools[n].second);
	}

	const bool playing = m_editor->sceneManager->State != SceneManagerState::Stopped;
	if(playing) ImGui::TextColored(kWarningColor, "遊んでいる間に変えた所は、止めると元に戻ります。");
	else if(world.plans->Revision() != world.savedRevision){
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextColored(kWarningColor, "変えた所はまだ保存していません。Scene を保存すると (Ctrl + S) 一緒に書きます。");
		ImGui::PopTextWrapPos();
		if(ImGui::SmallButton("Save scene")) for(const auto& [name, active] : m_editor->sceneManager->GetActiveScenes()) if(active && active->GetSceneContext() == scene){ active->Save(); break; }
	}
	else if(!world.edits.empty()) ImGui::TextDisabled("%s", world.edits.c_str());
}

void VoxelStructurePanel::DrawToolOptions(const voxel::Rules&){
	ImGui::PushItemWidth(220.0f);
	if(m_tool == Tool::Brush){
		int action = static_cast<int>(m_paint.action), shape = static_cast<int>(m_paint.shape);
		if(ImGui::Combo("Action", &action, voxel::kBrushActions.data(), static_cast<int>(voxel::kBrushActions.size()))) m_paint.action = static_cast<voxel::Brush::Action>(action);
		Tip("Add: 空いた所に盛る / Paint: 固い所を塗り替える / Erase: 消す / Round off: 角とへこみを丸める\nRaise, Lower: 地面を上げ下げ / Smooth: なだらかに / Flatten: 押した所の高さにそろえる / Roughen: でこぼこにする");
		if(ImGui::Combo("Shape", &shape, voxel::kBrushShapes.data(), static_cast<int>(voxel::kBrushShapes.size()))) m_paint.shape = static_cast<voxel::Brush::Shape>(shape);
		ImGui::SliderInt("Radius", &m_paint.radius, 0, 24);
		m_paint.radius = std::clamp(m_paint.radius, 0, 32);
		if(m_paint.shape == voxel::Brush::Shape::Cylinder && !m_paint.Land()){ ImGui::SliderInt("Height", &m_paint.height, 1, 32); m_paint.height = std::clamp(m_paint.height, 1, 64); }
		if(m_paint.Land()){
			if(m_paint.action == voxel::Brush::Action::Raise || m_paint.action == voxel::Brush::Action::Lower) ImGui::SliderFloat("Speed", &m_raiseSpeed, 1.0f, 20.0f, "%.0f m/s");
			else ImGui::SliderFloat("Strength", &m_paint.strength, 0.1f, 4.0f, "%.1f");
			ImGui::Checkbox("Half steps", &m_paint.halves);
			Tip("高さを、スラブで半分ずつにもする");
		}
	}
	else if(m_tool == Tool::Extrude){
		ImGui::SliderInt("Distance", &m_extrude, 1, 32);
		m_extrude = std::clamp(m_extrude, 1, 128);
		if(ImGui::Checkbox("Same block only", &m_extrudeSame)) m_face.clear();
		ImGui::SameLine();
		ImGui::TextDisabled("%d blocks", static_cast<int>(m_face.size()));
	}
	else if(m_tool == Tool::Stamp){
		int source = m_stampCopy ? 0 : 1;
		if(ImGui::Combo("Source", &source, "Copied blocks\0Structure\0")) m_stampCopy = source == 0;
		if(StampShape().cells.empty()) ImGui::TextDisabled(m_stampCopy ? "Selection の Copy で写してください。" : "Structures で選んでください。");
		else ImGui::TextDisabled("%s  %d x %d x %d", m_stampCopy ? "copy" : m_pattern.name.c_str(), StampShape().width, StampShape().height, StampShape().depth);
		if(ImGui::Button("Turn")) m_turn = (m_turn + 1) & 3;
		if(m_stampCopy && !m_copy.cells.empty()) for(int axis = 0; axis < 3; ++axis){
			ImGui::SameLine();
			constexpr const char* kFlips[] = {"Flip X", "Flip Y", "Flip Z"};
			if(ImGui::Button(kFlips[axis])){ m_copy = voxel::FlipPattern(m_copy, axis); m_copyFaces.clear(); }
		}
		ImGui::Checkbox("Paste air", &m_paste.air);
		Tip("中の空いた所も写す。外すと、もとの地形が残る");
		ImGui::SameLine();
		ImGui::Checkbox("Keep existing", &m_paste.keep);
		Tip("もとからある固いブロックは残す");
	}
	ImGui::PopItemWidth();
}

void VoxelStructurePanel::DrawPalette(const voxel::Rules& rules){
	int removed = -1;
	const bool many = m_palette.items.size() > 1;
	for(std::size_t n = 0; n < m_palette.items.size(); ++n){
		voxel::Palette::Item& item = m_palette.items[n];
		ImGui::PushID(static_cast<int>(n));
		ImGui::SetNextItemWidth(180.0f);
		if(BlockCombo("##Block", rules, item.cell.block, true)){
			if(item.cell.block == voxel::kKeep) item.cell.block = voxel::kAir;
			item.cell.state = voxel::kFull;
		}
		ImGui::SameLine();
		FormCombo(rules, item.cell, 130.0f);
		if(many){
			if(m_palette.mix != voxel::Palette::Mix::Height){
				ImGui::SameLine();
				ImGui::SetNextItemWidth(90.0f);
				ImGui::DragFloat("##Weight", &item.weight, 0.02f, 0.0f, 100.0f, "x %.2f");
				Tip("混ざる割合");
			}
			ImGui::SameLine();
			if(ImGui::SmallButton("x")) removed = static_cast<int>(n);
		}
		ImGui::PopID();
	}
	if(removed >= 0) m_palette.items.erase(m_palette.items.begin() + removed);
	if(m_palette.items.size() < 16 && ImGui::Button("Add block")) m_palette.items.push_back(m_palette.items.back());
	ImGui::SameLine();
	ImGui::TextDisabled("Alt + click: pick from the world");
	if(!many) return;
	int mix = static_cast<int>(m_palette.mix);
	ImGui::SetNextItemWidth(180.0f);
	if(ImGui::Combo("Mix", &mix, "Each block\0Patches\0By height\0")) m_palette.mix = static_cast<voxel::Palette::Mix>(mix);
	Tip("Each block: 1 つずつばらばらに / Patches: まだらに / By height: 上から順に、下から上へ移り変わる");
	if(m_palette.mix == voxel::Palette::Mix::Patches){ ImGui::SetNextItemWidth(180.0f); ImGui::SliderFloat("Patch size", &m_palette.patch, 2.0f, 40.0f, "%.0f m"); }
	if(m_palette.mix == voxel::Palette::Mix::Height){
		ImGui::SetNextItemWidth(180.0f);
		ImGui::DragIntRange2("Heights", &m_palette.low, &m_palette.high, 0.2f);
		ImGui::SameLine();
		ImGui::BeginDisabled(!m_hasBox);
		if(ImGui::SmallButton("Selection##Heights")){ m_palette.low = (std::min)(m_a[1], m_b[1]); m_palette.high = (std::max)(m_a[1], m_b[1]); }
		ImGui::EndDisabled();
	}
}

void VoxelStructurePanel::DrawMask(const voxel::Rules& rules){
	ImGui::Checkbox("Use mask", &m_useMask);
	Tip("Brush、Extrude、Fill、Replace で変えてよい所を限る");
	ImGui::BeginDisabled(!m_useMask);
	int removed = -1;
	for(std::size_t n = 0; n < m_mask.blocks.size(); ++n){
		ImGui::PushID(static_cast<int>(n));
		ImGui::SetNextItemWidth(180.0f);
		BlockCombo("##Mask", rules, m_mask.blocks[n], true);
		ImGui::SameLine();
		if(ImGui::SmallButton("x")) removed = static_cast<int>(n);
		ImGui::PopID();
	}
	if(removed >= 0) m_mask.blocks.erase(m_mask.blocks.begin() + removed);
	if(ImGui::Button("Only this block")) m_mask.blocks.push_back(rules.stone);
	ImGui::SameLine();
	ImGui::Checkbox("Except these", &m_mask.except);
	ImGui::Checkbox("Surface only", &m_mask.surface);
	Tip("空気や水に触れているマスだけ");
	ImGui::SameLine();
	ImGui::Checkbox("Inside the selection", &m_insideOnly);
	int from = static_cast<int>(m_mask.from);
	ImGui::SetNextItemWidth(180.0f);
	if(ImGui::Combo("Made by", &from, "Anything\0Placed blocks\0Natural land\0")) m_mask.from = static_cast<voxel::Mask::From>(from);
	ImGui::Checkbox("Heights##Limit", &m_heightLimit);
	if(m_heightLimit){
		if(m_mask.low == INT_MIN){ m_mask.low = m_hasBox ? (std::min)(m_a[1], m_b[1]) : 0; m_mask.high = m_mask.low + 32; }
		ImGui::SameLine();
		ImGui::SetNextItemWidth(180.0f);
		ImGui::DragIntRange2("##Range", &m_mask.low, &m_mask.high, 0.2f);
	}
	ImGui::EndDisabled();
}

voxel::Mask VoxelStructurePanel::ActiveMask() const {
	if(!m_useMask) return {};
	voxel::Mask mask = m_mask;
	std::erase(mask.blocks, voxel::kKeep);
	if(m_insideOnly && m_hasBox) mask.inside = voxel::Box::Of(m_a, m_b);
	if(!m_heightLimit){ mask.low = INT_MIN; mask.high = INT_MAX; }
	return mask;
}

void VoxelStructurePanel::DrawSymmetry(){
	int kind = static_cast<int>(m_symmetry.kind);
	ImGui::SetNextItemWidth(180.0f);
	if(ImGui::Combo("Mirror", &kind, "None\0East - west\0North - south\0Both\0Four turns\0")) m_symmetry.kind = static_cast<voxel::Symmetry::Kind>(kind);
	if(m_symmetry.kind == voxel::Symmetry::Kind::None) return;
	float centre[2] = {static_cast<float>(m_symmetry.x2) * 0.5f, static_cast<float>(m_symmetry.z2) * 0.5f};
	ImGui::SetNextItemWidth(180.0f);
	if(ImGui::DragFloat2("Axis x, z", centre, 0.1f, 0.0f, 0.0f, "%.1f")){ m_symmetry.x2 = static_cast<int>(std::lround(centre[0] * 2.0f)); m_symmetry.z2 = static_cast<int>(std::lround(centre[1] * 2.0f)); }
	Tip(".0 はマスの真ん中、.5 はマスの境目");
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_hasBox);
	if(ImGui::SmallButton("Middle of the selection")){ m_symmetry.x2 = m_a[0] + m_b[0]; m_symmetry.z2 = m_a[2] + m_b[2]; }
	ImGui::EndDisabled();
	if(m_symmetry.kind == voxel::Symmetry::Kind::Turn && (m_symmetry.x2 + m_symmetry.z2) % 2) ImGui::TextColored(kWarningColor, "4 つに回すには、x と z を両方とも .0 か、両方とも .5 にしてください。");
}

void VoxelStructurePanel::DrawBox(){
	if(!m_hasBox){ ImGui::TextDisabled("Select を選び、Editor View でドラッグしてください。"); return; }
	Place low, size;
	for(std::size_t k = 0; k < 3; ++k){ low[k] = (std::min)(m_a[k], m_b[k]); size[k] = std::abs(m_a[k] - m_b[k]) + 1; }
	bool changed = ImGui::DragInt3("Corner", low.data(), 0.1f);
	changed |= ImGui::DragInt3("Size##Box", size.data(), 0.1f, 1, 128);
	if(changed) for(std::size_t k = 0; k < 3; ++k){ m_a[k] = low[k]; m_b[k] = low[k] + std::clamp(size[k], 1, 256) - 1; }
}

void VoxelStructurePanel::DrawBoxTools(VoxelWorldInstance& world){
	DrawBox();
	const voxel::Rules& rules = world.streamer->GetWorld().GetRules();
	const auto read = [&](int x, int y, int z){ return world.streamer->GetCell(x, y, z); };
	const auto natural = [&](int x, int y, int z){ return world.streamer->GetWorld().Natural(x, y, z); };
	const voxel::Box box = voxel::Box::Of(m_a, m_b);
	const bool large = m_hasBox && box.Count() > voxel::kEditLimit;
	if(large) ImGui::TextColored(kWarningColor, "箱が大きすぎます (一度に変えられるのは %d マスまで)。", static_cast<int>(voxel::kEditLimit));
	const auto say = [&](int count){ Say(count ? std::to_string(count) + " blocks changed" : "変わる所がありません。", !count); };
	ImGui::BeginDisabled(!m_hasBox || large);
	const auto fill = [&](const char* name, voxel::FillKind kind, const char* tip){
		if(ImGui::Button(name)) say(Change(world, voxel::FillBox(rules, box, kind, m_palette, ActiveMask(), read, natural), name));
		Tip(tip);
		ImGui::SameLine();
	};
	fill("Fill", voxel::FillKind::Solid, "箱を Blocks で埋める");
	fill("Walls", voxel::FillKind::Walls, "横の 4 面だけを作る");
	fill("Shell", voxel::FillKind::Shell, "6 面だけを作る");
	if(ImGui::Button("Replace")) say(Change(world, voxel::ReplaceBox(rules, box, m_palette, ActiveMask(), read, natural), "Replace"));
	Tip("中にあるブロックだけを Blocks に替える。スラブや階段の形は残る。どれを替えるかは Mask で決める");
	ImGui::SameLine();
	if(ImGui::Button("Clear")) say(Change(world, voxel::FillBox(rules, box, voxel::FillKind::Clear, m_palette, ActiveMask(), read, natural), "Clear"));
	Tip("箱の中を空にする");

	const auto copy = [&]{
		voxel::Captured made = world.plans->Capture(m_a, m_b, {.air = voxel::CaptureOptions::Air::All, .placedOnly = false, .sink = 0});
		if(!made){ Say(made.error, true); return false; }
		m_copy = std::move(made.pattern);
		m_copyFaces.clear();
		m_stampCopy = true;
		m_tool = Tool::Stamp;
		m_turn = 0;
		return true;
	};
	if(ImGui::Button("Copy") && copy()) Say("写しました。Editor View でクリックすると置けます。");
	ImGui::SameLine();
	if(ImGui::Button("Cut") && copy()) say(Change(world, voxel::FillBox(rules, box, voxel::FillKind::Clear, m_palette, {}, read, natural), "Cut"));

	ImGui::SetNextItemWidth(180.0f);
	ImGui::DragInt3("Step", m_step.data(), 0.1f, -256, 256);
	Tip("ずらす向きと長さ (x, y, z)");
	for(int side = 0; side < 6; ++side){
		constexpr const char* kSides[] = {"+x", "-x", "+y", "-y", "+z", "-z"};
		if(side) ImGui::SameLine();
		if(ImGui::SmallButton(kSides[side])){ m_step = {}; m_step[static_cast<std::size_t>(side / 2)] = box.Size(static_cast<std::size_t>(side / 2)) * (side % 2 ? -1 : 1); }
		Tip("箱 1 つ分");
	}
	ImGui::SetNextItemWidth(150.0f);
	ImGui::InputInt("Copies", &m_stackCount);
	m_stackCount = std::clamp(m_stackCount, 1, 64);
	ImGui::SameLine();
	const bool tooMany = box.Count() * m_stackCount > voxel::kEditLimit;
	ImGui::BeginDisabled(m_step == Place{} || tooMany);
	if(ImGui::Button("Stack")) say(Change(world, voxel::StackBox(rules, box, m_step, m_stackCount, false, m_paste, read, natural), "Stack"));
	Tip("箱の中身を、Step ずつずらして並べる");
	ImGui::SameLine();
	if(ImGui::Button("Move")){
		const int count = Change(world, voxel::StackBox(rules, box, m_step, 1, true, m_paste, read, natural), "Move");
		if(count) for(std::size_t k = 0; k < 3; ++k){ m_a[k] += m_step[k]; m_b[k] += m_step[k]; }
		say(count);
	}
	Tip("箱の中身を、Step だけ動かす");
	ImGui::EndDisabled();
	ImGui::EndDisabled();
}

int VoxelStructurePanel::Change(VoxelWorldInstance& world, std::vector<voxel::CellEdit> edits, const std::string& what, bool join){
	if(edits.empty()) return 0;
	const int count = world.plans->Apply(voxel::Mirror(world.streamer->GetWorld().GetRules(), std::move(edits), m_symmetry), what, join);
	if(count && !join) m_editor->commandManager.Push(std::make_unique<VoxelEditCommand>([this]() -> VoxelPlans* { VoxelWorldInstance* now = World(); return now ? now->plans.get() : nullptr; }, what));
	return count;
}

void VoxelStructurePanel::DrawCapture(VoxelWorldInstance& world){
	DrawBox();
	ImGui::Checkbox("Placed blocks only", &m_options.placedOnly);
	Tip("人が置いた物だけを拾う。外すと、もとの地形や木も入る");
	ImGui::SameLine();
	int air = static_cast<int>(m_options.air);
	ImGui::SetNextItemWidth(170.0f);
	if(ImGui::Combo("Air", &air, "Leave terrain\0Carve rooms\0Carve whole box\0")) m_options.air = static_cast<voxel::CaptureOptions::Air>(air);
	Tip("空いた所の扱い。Carve rooms は、上下を囲まれた所と、地面より下に掘った所だけを空気にする");
	ImGui::Checkbox("Find the ground", &m_autoSink);
	Tip("箱の縁にある地面の高さから、埋める段数 (Sink) を決める");
	if(!m_autoSink){
		ImGui::SameLine();
		ImGui::SetNextItemWidth(90.0f);
		ImGui::InputInt("Sink##Capture", &m_sink);
	}
	const auto take = [&](bool replace){
		m_options.sink = m_autoSink ? std::nullopt : std::optional(m_sink);
		voxel::Captured made = world.plans->Capture(m_a, m_b, m_options);
		if(!made){ Say(made.error, true); return; }
		if(replace){
			// 形だけを入れ替え、名前と決まりは残す。
			Remember();
			m_pattern.cells = std::move(made.pattern.cells);
			m_pattern.width = made.pattern.width; m_pattern.height = made.pattern.height; m_pattern.depth = made.pattern.depth;
			m_pattern.sink = made.pattern.sink;
			m_layer = std::clamp(m_layer, 0, m_pattern.height - 1);
		}
		else{
			made.pattern.name = world.plans->FreeName("build");
			made.pattern.section = "structures";
			made.pattern.ground.fit = voxel::Ground::Fit::Blend;
			Select(made.pattern);
			m_original.clear();
			m_section = 0;
			m_dirty = true;
		}
		Say(std::to_string(made.blocks) + " blocks, " + std::to_string(made.kinds) + " kinds, sink " + std::to_string(m_pattern.sink));
	};
	ImGui::BeginDisabled(!m_hasBox || (m_dirty && !m_pattern.cells.empty()));
	if(ImGui::Button("Capture as new")) take(false);
	ImGui::EndDisabled();
	Tip(m_dirty ? "先に、今の構造物を Save か Revert してください" : "箱の中を、新しい構造物にする");
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_hasBox || m_pattern.cells.empty());
	if(ImGui::Button("Replace shape")) take(true);
	ImGui::EndDisabled();
	Tip("今の構造物の形だけを、箱の中の物に替える。名前や出る場所は残る");
}

bool VoxelStructurePanel::BlockCombo(const char* label, const voxel::Rules& rules, voxel::BlockId& block, bool special, bool cubesOnly){
	bool changed = false;
	const std::string name = block == voxel::kKeep ? "(leave)" : block == voxel::kAir ? (special ? "(air)" : "(land)") : rules.Of(block).name;
	if(!ImGui::BeginCombo(label, name.c_str(), ImGuiComboFlags_HeightLarge)) return false;
	if(ImGui::IsWindowAppearing()){ m_findBlock.clear(); ImGui::SetKeyboardFocusHere(); }
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::InputTextWithHint("##FindBlock", "Search", &m_findBlock);
	const auto item = [&](voxel::BlockId id, const char* text){
		ImGui::PushID(id);
		if(id != voxel::kKeep && id != voxel::kAir){
			ImGui::ColorButton("##Color", ImGui::ColorConvertU32ToFloat4(Shade(rules.Of(id).mapColor, 1.0f)), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight()));
			ImGui::SameLine();
		}
		if(ImGui::Selectable(text, id == block)){ block = id; changed = true; }
		ImGui::PopID();
	};
	if(m_findBlock.empty()){
		if(special) item(voxel::kKeep, "(leave)");
		item(voxel::kAir, special ? "(air)" : "(land)");
	}
	for(std::size_t id = 1; id < rules.blocks.size(); ++id) if(rules.blocks[id].name.find(m_findBlock) != std::string::npos && (!cubesOnly || rules.blocks[id].Opaque())) item(static_cast<voxel::BlockId>(id), rules.blocks[id].name.c_str());
	ImGui::EndCombo();
	return changed;
}

void VoxelStructurePanel::FormCombo(const voxel::Rules& rules, voxel::Cell& cell, float width){
	const bool cube = cell.block != voxel::kKeep && rules.Of(cell.block).Opaque(), trunk = cube && rules.Of(cell.block).trunk;
	if(!cube || (voxel::IsLog(cell.state) && !trunk)) cell.state = voxel::kFull;
	const std::string form = voxel::FormName(cell.state);
	ImGui::BeginDisabled(!cube);
	ImGui::SetNextItemWidth(width);
	if(ImGui::BeginCombo("##Form", form.c_str())){
		for(const char* name : kForms){
			const voxel::State state = voxel::FormByName(name).value_or(voxel::kFull);
			if(voxel::IsLog(state) && !trunk) continue;
			if(ImGui::Selectable(name, form == name)) cell.state = state;
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();
}

// 回せる立体の見本。奥の面から順に塗る。
void VoxelStructurePanel::DrawPreview(const voxel::Rules& rules, const ImVec2& size){
	if(m_facesOld){ m_faces = Faces(rules, m_pattern); m_facesOld = false; }
	const ImVec2 at = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton("##Preview", size);
	const ImGuiIO& io = ImGui::GetIO();
	if(ImGui::IsItemActive()){ m_yaw += io.MouseDelta.x * 0.01f; m_pitch = std::clamp(m_pitch + io.MouseDelta.y * 0.01f, -1.5f, 1.5f); }
	if(ImGui::IsItemHovered()){
		ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
		if(io.MouseWheel != 0.0f) m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.3f, 12.0f);
	}
	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), IM_COL32(34, 40, 50, 255), 4.0f);
	draw->PushClipRect(at, ImVec2(at.x + size.x, at.y + size.y), true);
	const float w = static_cast<float>(m_pattern.width), h = static_cast<float>(m_pattern.height), d = static_cast<float>(m_pattern.depth);
	const float scale = 0.9f * (std::min)(size.x, size.y) / std::sqrt(w * w + h * h + d * d) * m_zoom;
	const float cy = std::cos(m_yaw), sy = std::sin(m_yaw), cp = std::cos(m_pitch), sp = std::sin(m_pitch);
	// 構造物の座標 → 画面の x, y と奥行き (大きいほど手前)。
	const auto turn = [&](float x, float y, float z){
		const float rx = x * cy - z * sy, rz = x * sy + z * cy;
		return std::array<float, 3>{rx, y * cp - rz * sp, -(y * sp + rz * cp)};
	};
	const auto project = [&](const std::array<float, 3>& p){
		const std::array<float, 3> r = turn(p[0] - w * 0.5f, p[1] - h * 0.5f, p[2] - d * 0.5f);
		return ImVec2(at.x + size.x * 0.5f + r[0] * scale, at.y + size.y * 0.5f - r[1] * scale);
	};
	const auto toward = [&](int side){ return -(static_cast<float>(kNormals[side][1]) * -sp + (static_cast<float>(kNormals[side][0]) * sy + static_cast<float>(kNormals[side][2]) * cy) * cp); };
	std::vector<std::pair<float, const Face*>> order;
	for(const Face& face : m_faces){
		if(toward(face.normal) <= 0.0f) continue;
		float x = 0, y = 0, z = 0;
		for(const auto& corner : face.corners){ x += corner[0]; y += corner[1]; z += corner[2]; }
		x /= 4; y /= 4; z /= 4;
		order.push_back({-(y * -sp + (x * sy + z * cy) * cp), &face});
	}
	std::sort(order.begin(), order.end(), [](const auto& a, const auto& b){ return a.first < b.first; });
	const ImDrawListFlags flags = draw->Flags;
	draw->Flags &= ~ImDrawListFlags_AntiAliasedFill;      // つなぎ目を出さない
	// 地面の高さ。
	const float ground = static_cast<float>(m_pattern.sink);
	const std::array<std::array<float, 3>, 4> floor{{{-1, ground, -1}, {w + 1, ground, -1}, {w + 1, ground, d + 1}, {-1, ground, d + 1}}};
	const auto plane = [&]{ draw->AddQuadFilled(project(floor[0]), project(floor[1]), project(floor[2]), project(floor[3]), IM_COL32(110, 170, 90, 60)); };
	for(const auto& [depth, face] : order) draw->AddQuadFilled(project(face->corners[0]), project(face->corners[1]), project(face->corners[2]), project(face->corners[3]), face->color);
	draw->Flags = flags;
	plane();
	const std::array<std::array<float, 3>, 4> ring{{{0, static_cast<float>(m_layer), 0}, {w, static_cast<float>(m_layer), 0}, {w, static_cast<float>(m_layer), d}, {0, static_cast<float>(m_layer), d}}};
	for(std::size_t n = 0; n < 4; ++n) draw->AddLine(project(ring[n]), project(ring[(n + 1) % 4]), kBoxColor, 1.5f);
	char text[64];
	std::snprintf(text, sizeof(text), "%d x %d x %d", m_pattern.width, m_pattern.height, m_pattern.depth);
	draw->AddText(ImVec2(at.x + 8, at.y + 6), IM_COL32(220, 225, 235, 255), text);
	draw->PopClipRect();
}

// 1 段の升目。左で塗り、右でブロックを拾う。
void VoxelStructurePanel::DrawLayer(const voxel::Rules& rules, const ImVec2& size){
	ImGui::BeginGroup();
	const float row = ImGui::GetFrameHeightWithSpacing();
	ImGui::SetNextItemWidth(size.x * 0.55f);
	ImGui::SliderInt("Layer", &m_layer, 0, m_pattern.height - 1);
	Tip("下から数えた段");
	ImGui::SameLine();
	ImGui::BeginDisabled(m_history.empty());
	if(ImGui::Button("Undo##Shape")){ m_pattern = std::move(m_history.back()); m_history.pop_back(); m_layer = (std::min)(m_layer, m_pattern.height - 1); m_facesOld = m_dirty = true; }
	ImGui::EndDisabled();
	Tip("構造物への変更を、1 つ戻す");
	ImGui::SetNextItemWidth(size.x * 0.48f);
	BlockCombo("##Brush", rules, m_brush.block, true);
	Tip("塗るブロック。(leave) は何もしない所、(air) は掘る所");
	ImGui::SameLine();
	FormCombo(rules, m_brush, -FLT_MIN);

	const float space = size.y - row * 2.0f;
	const float cell = std::floor(std::clamp((std::min)(size.x / static_cast<float>(m_pattern.width), space / static_cast<float>(m_pattern.depth)), 4.0f, 26.0f));
	const ImVec2 at = ImGui::GetCursorScreenPos(), extent(cell * static_cast<float>(m_pattern.width), cell * static_cast<float>(m_pattern.depth));
	ImGui::InvisibleButton("##Grid", extent, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(at, ImVec2(at.x + extent.x, at.y + extent.y), IM_COL32(34, 40, 50, 255));
	// 画面の上を北 (+z) にする。
	for(int z = 0; z < m_pattern.depth; ++z) for(int x = 0; x < m_pattern.width; ++x){
		const ImVec2 low(at.x + cell * static_cast<float>(x), at.y + cell * static_cast<float>(m_pattern.depth - 1 - z)), high(low.x + cell - 1, low.y + cell - 1);
		const voxel::Cell here = m_pattern.At(x, m_layer, z);
		if(here.block == voxel::kKeep || here.block == voxel::kAir){
			// 1 つ下の段を薄く見せる。
			if(const voxel::Cell under = m_layer > 0 ? m_pattern.At(x, m_layer - 1, z) : voxel::Cell{voxel::kKeep}; under.block != voxel::kKeep && under.block != voxel::kAir) draw->AddRectFilled(low, high, Shade(rules.Of(under.block).mapColor, 0.8f, 0.25f));
			if(here.block == voxel::kAir) draw->AddRect(low, high, IM_COL32(120, 190, 255, 130));
			continue;
		}
		const std::array<float, 3>& color = rules.Of(here.block).mapColor;
		draw->AddRectFilled(low, high, Shade(color, here.Partial() ? 0.6f : 1.0f));
		if(voxel::IsStairs(here.state)){                    // 高い側を明るく
			const auto& step = voxel::kFacingStep[static_cast<std::size_t>(voxel::StairsOf(here.state).facing)];
			ImVec2 a = low, b = high;
			const ImVec2 middle((low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f);
			if(step[0] > 0) a.x = middle.x; else if(step[0] < 0) b.x = middle.x; else if(step[1] > 0) b.y = middle.y; else a.y = middle.y;
			draw->AddRectFilled(a, b, Shade(color, 1.0f));
		}
	}
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const int x = static_cast<int>(std::floor((mouse.x - at.x) / cell)), z = m_pattern.depth - 1 - static_cast<int>(std::floor((mouse.y - at.y) / cell));
	const bool inside = x >= 0 && z >= 0 && x < m_pattern.width && z < m_pattern.depth;
	if(ImGui::IsItemHovered() && inside){
		const voxel::Cell here = m_pattern.At(x, m_layer, z);
		ImGui::SetTooltip("%d, %d, %d  %s %s", x, m_layer, z, here.block == voxel::kKeep ? "(leave)" : rules.Of(here.block).name.c_str(), here.block != voxel::kKeep && here.Partial() ? voxel::FormName(here.state).c_str() : "");
		if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) m_brush = here;
	}
	if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_painting = false;
	if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left) && inside && !m_pattern.At(x, m_layer, z).Same(m_brush)){
		if(!std::exchange(m_painting, true)) Remember();
		m_pattern.cells[static_cast<std::size_t>((m_layer * m_pattern.depth + z) * m_pattern.width + x)] = m_brush;
		m_facesOld = true;
	}
	ImGui::EndGroup();
}

void VoxelStructurePanel::DrawSettings(VoxelWorldInstance& world){
	const voxel::Rules& rules = world.streamer->GetWorld().GetRules();
	voxel::Pattern& p = m_pattern;
	ImGui::PushItemWidth(220.0f);
	m_dirty |= ImGui::InputText("Name", &p.name);
	Tip("a-z, 0-9, _ だけ。ファイルの名前にもなる");
	m_dirty |= ImGui::InputText("Category", &p.category);
	int size[3] = {p.width, p.height, p.depth};
	ImGui::InputInt3("Size", size);
	if(ImGui::IsItemDeactivatedAfterEdit()) Resize(size[0], size[1], size[2]);
	Tip("端を足すか、切り落とす。幅 (東西)、高さ、奥行き (南北)");
	m_dirty |= ImGui::SliderInt("Sink", &p.sink, 0, (std::max)(p.height - 1, 1));
	Tip("地面に埋める段数。見本の緑の面が地面");
	m_dirty |= ImGui::Checkbox("Turn at random", &p.rotation);
	if(p.section == "structures" && ImGui::TreeNodeEx("Ground", ImGuiTreeNodeFlags_DefaultOpen)){
		voxel::Ground& g = p.ground;
		int fit = static_cast<int>(g.fit);
		if(ImGui::Combo("Fit", &fit, voxel::kFitNames.data(), static_cast<int>(voxel::kFitNames.size()))){ g.fit = static_cast<voxel::Ground::Fit>(fit); m_dirty = true; }
		Tip("none: そのまま / cut: 高い所を削る / raise: 低い所を盛る / blend: 平らにして周りへつなぐ / follow: 列ごとに地面へ合わせる / stilts: 脚を伸ばす");
		if(g.fit != voxel::Ground::Fit::None){
			m_dirty |= ImGui::SliderInt("Margin", &g.margin, 0, 8);
			m_dirty |= ImGui::SliderInt("Blend width", &g.blend, -1, 24, g.blend < 0 ? "auto" : "%d");
			m_dirty |= ImGui::SliderInt("Max difference", &g.maxDifference, 0, 32);
			Tip("敷地の高低差がこれを超える所には出ない");
			m_dirty |= BlockCombo("Footing", rules, g.footing, false, true);
			Tip("台座のブロック。(land) はその土地の地面のまま");
			if(g.footing) m_dirty |= ImGui::SliderInt("Footing depth", &g.footingDepth, 0, 32);
		}
		ImGui::TreePop();
	}
	if(p.section == "structures" && ImGui::TreeNodeEx("Where it appears", ImGuiTreeNodeFlags_DefaultOpen)){ DrawSpawn(rules); ImGui::TreePop(); }
	if(p.section != "structures") ImGui::TextDisabled("出る場所は Biomes.yaml に書きます。");
	ImGui::PopItemWidth();
}

void VoxelStructurePanel::DrawSpawn(const voxel::Rules& rules){
	// Biomes.yaml の側から呼ばれている所。
	std::string used;
	if(const auto id = rules.patternIds.find(m_original); id != rules.patternIds.end()){
		const auto& own = rules.patterns[static_cast<std::size_t>(id->second)].spawn;
		for(const voxel::Biome& biome : rules.biomes){
			const bool named = std::any_of(own.begin(), own.end(), [&](const voxel::Spawn& spawn){ return std::find(spawn.biomes.begin(), spawn.biomes.end(), biome.name) != spawn.biomes.end() || (spawn.biomes.empty() && biome.water == voxel::Biome::Water::No); });
			if(!named && std::any_of(biome.structures.begin(), biome.structures.end(), [&](const voxel::Placement& placement){ return placement.pattern == id->second; })) used += (used.empty() ? "" : ", ") + biome.name;
		}
	}
	if(!used.empty()) ImGui::TextWrapped("Biomes.yaml: %s", used.c_str());
	int removed = -1;
	for(std::size_t n = 0; n < m_pattern.spawn.size(); ++n){
		voxel::Spawn& spawn = m_pattern.spawn[n];
		ImGui::PushID(static_cast<int>(n));
		std::string names;
		for(const std::string& name : spawn.biomes) names += (names.empty() ? "" : ", ") + name;
		if(ImGui::BeginCombo("Biomes", names.empty() ? "(all land)" : names.c_str(), ImGuiComboFlags_HeightLarge)){
			for(const voxel::Biome& biome : rules.biomes){
				bool on = std::find(spawn.biomes.begin(), spawn.biomes.end(), biome.name) != spawn.biomes.end();
				if(!ImGui::Checkbox(biome.name.c_str(), &on)) continue;
				if(on) spawn.biomes.push_back(biome.name); else std::erase(spawn.biomes, biome.name);
				m_dirty = true;
			}
			ImGui::EndCombo();
		}
		constexpr const char* kWays[] = {"grid", "scatter", "random_cluster"};
		int way = 0;
		for(int k = 0; k < 3; ++k) if(spawn.algorithm == kWays[k]) way = k;
		if(ImGui::Combo("Pattern", &way, kWays, 3)){ spawn.algorithm = kWays[way]; spawn.params.values.clear(); m_dirty = true; }
		Tip("grid: 升目ごとに 1 つ (離れて出る) / scatter: 16 m 四方ごとの数 / random_cluster: 群れ");
		const auto number = [&](const char* label, const char* key, float fallback, float low, float high, const char* format){
			float value = spawn.params.Number(key, fallback);
			if(ImGui::SliderFloat(label, &value, low, high, format)){ spawn.params.values[key] = voxel::detail::Plain(value); m_dirty = true; }
		};
		if(way == 0){ number("Spacing (m)", "spacing", 160, 16, 2000, "%.0f"); number("Chance", "chance", 1, 0, 1, "%.2f"); }
		else if(way == 1) number("Count", "count", 0.05f, 0, 4, "%.2f");
		else{ number("Count", "count", 6, 1, 64, "%.0f"); number("Radius (m)", "radius", 16, 1, 96, "%.0f"); number("Chance", "chance", 0.02f, 0, 1, "%.3f"); }
		if(ImGui::SmallButton("Remove")) removed = static_cast<int>(n);
		ImGui::Separator();
		ImGui::PopID();
	}
	if(removed >= 0){ m_pattern.spawn.erase(m_pattern.spawn.begin() + removed); m_dirty = true; }
	if(ImGui::Button("Add place")){ m_pattern.spawn.push_back({{"plains"}, "grid", {{{"spacing", "400"}, {"chance", "0.6"}}}}); if(rules.biomes.empty()) m_pattern.spawn.back().biomes.clear(); m_dirty = true; }
	Tip("足さなければ、世界には自然に出ない (手で置くだけ)");
}

void VoxelStructurePanel::DrawSave(VoxelWorldInstance& world, SceneContext* scene){
	ImGui::Separator();
	VoxelSystem* system = m_editor->sceneManager->GetSystemRegistry()->GetSystem<VoxelSystem>();
	const bool named = voxel::IsStructureName(m_pattern.name), replaces = named && m_pattern.name != m_original && world.plans->Find(m_pattern.name);
	if(!named) ImGui::TextColored(kErrorColor, "名前は a-z, 0-9, _ だけで付けてください。");
	if(replaces) ImGui::TextColored(kWarningColor, "同じ名前の構造物があります。Save すると置き換わります。");
	const std::string shown = project::PathToUtf8(FileOf(named ? m_pattern.name : "name"));
	bool reload = false;
	std::string done;
	ImGui::BeginDisabled(!named || (!m_dirty && !m_original.empty()));
	if(ImGui::Button("Save")){
		std::string error;
		if(world.plans->Keep(m_pattern, error)){
			m_original = m_pattern.name;
			m_dirty = false;
			done = "Saved " + shown;
			Say(done);
			reload = m_reload;
		}
		else Say(error, true);
	}
	ImGui::EndDisabled();
	Tip(shown.c_str());
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_dirty);
	if(ImGui::Button("Revert")){
		const voxel::Pattern* pattern = m_original.empty() ? nullptr : world.plans->Find(m_original);
		if(pattern) Select(*pattern);
		else{ m_pattern = {}; m_original.clear(); m_dirty = false; m_history.clear(); }
		Say("");
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::Checkbox("Reload the world after saving", &m_reload);
	Tip("世界を作り直して、構造物が出る様子を確かめる。積んだり掘ったりした所は残る");
	ImGui::SameLine();
	if(ImGui::Button("Reload now")) reload = true;
	std::error_code failed;
	const bool own = !m_original.empty() && voxel::IsStructureName(m_original) && std::filesystem::exists(FileOf(m_original), failed);
	ImGui::SameLine();
	ImGui::BeginDisabled(!own);
	if(ImGui::Button("Delete file...")) ImGui::OpenPopup("Delete structure");
	ImGui::EndDisabled();
	Tip(own ? "このファイルを消す" : "付属の構造物は消せません");
	if(ImGui::BeginPopupModal("Delete structure", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
		ImGui::Text("%s を消します。元に戻せません。", project::PathToUtf8(FileOf(m_original)).c_str());
		if(ImGui::Button("Delete") && std::filesystem::remove(FileOf(m_original), failed)){
			done = "Deleted " + m_original;
			Say(done);
			m_pattern = {};
			m_original.clear();
			m_history.clear();
			m_dirty = false;
			reload = true;                 // 一覧からも消す
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	SaveState();
	if(!reload || !system) return;
	// ここから先、world は使わない (作り直されて消える)。
	if(!system->Reload(scene)){ Say("世界の規則が読めないので、前のままです。Debug Log を見てください。", true); return; }
	const VoxelWorldInstance* fresh = system->Find(scene);
	if(!fresh || m_original.empty()) return;
	if(!fresh->streamer->GetWorld().GetRules().patternIds.contains(m_original)) Say("書けましたが、この世界の規則が読んでいません。World の YAML の include に「- Asset/Voxel/Structures/*」を足してください。", true);
	else if(done.empty()) Say("Reloaded");
}

// ---------------------------------------------------------------- Editor View の中

bool VoxelStructurePanel::SceneView(const SceneViewState& view){
	if(!s_open || !view.draw || view.size.x <= 0.0f || view.size.y <= 0.0f) return false;
	VoxelWorldInstance* world = World();
	if(!world || !world->plans) return false;
	const voxel::Rules& rules = world->streamer->GetWorld().GetRules();
	const std::array<float, 3> origin{static_cast<float>(world->originX), static_cast<float>(world->originY), static_cast<float>(world->originZ)};
	const auto& m = view.viewProjection;
	const auto project = [&](float x, float y, float z, ImVec2& out){            // 世界の座標から
		x += origin[0]; y += origin[1]; z += origin[2];
		const float w = x * m[3] + y * m[7] + z * m[11] + m[15];
		if(w <= 0.05f) return false;
		out = ImVec2(view.position.x + ((x * m[0] + y * m[4] + z * m[8] + m[12]) / w * 0.5f + 0.5f) * view.size.x, view.position.y + (0.5f - (x * m[1] + y * m[5] + z * m[9] + m[13]) / w * 0.5f) * view.size.y);
		return true;
	};
	const auto box = [&](const std::array<float, 3>& low, const std::array<float, 3>& high, ImU32 color, float width){
		for(int edge = 0; edge < 12; ++edge){
			const int axis = edge / 4;
			std::array<float, 3> a = low, b;
			const std::size_t u = static_cast<std::size_t>((axis + 1) % 3), v = static_cast<std::size_t>((axis + 2) % 3);
			if(edge & 1) a[u] = high[u];
			if(edge & 2) a[v] = high[v];
			b = a;
			b[static_cast<std::size_t>(axis)] = high[static_cast<std::size_t>(axis)];
			ImVec2 p, q;
			if(project(a[0], a[1], a[2], p) && project(b[0], b[1], b[2], q)) view.draw->AddLine(p, q, color, width);
		}
	};
	// カーソルの下を通る線。逆行列の代わりに、x と y の式を満たす向きを 2 つの面の交わりから求める。
	const ImGuiIO& io = ImGui::GetIO();
	const float sx = (io.MousePos.x - view.position.x) / view.size.x * 2.0f - 1.0f, sy = 1.0f - (io.MousePos.y - view.position.y) / view.size.y * 2.0f;
	const std::array<float, 3> p{m[0] - sx * m[3], m[4] - sx * m[7], m[8] - sx * m[11]}, q{m[1] - sy * m[3], m[5] - sy * m[7], m[9] - sy * m[11]};
	std::array<float, 3> ray{p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]};
	const float length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]) * (ray[0] * m[3] + ray[1] * m[7] + ray[2] * m[11] < 0.0f ? -1.0f : 1.0f);
	if(std::abs(length) < 1.0e-12f) return false;
	for(float& value : ray) value /= length;
	const std::array<float, 3> eye{view.eye.x - origin[0], view.eye.y - origin[1], view.eye.z - origin[2]};
	const auto read = [&](int x, int y, int z){ return world->streamer->GetCell(x, y, z); };
	const bool busy = ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
	const bool ready = view.hovered && !busy, clicked = ready && ImGui::IsMouseClicked(ImGuiMouseButton_Left), pressed = clicked && !io.KeyAlt;
	const std::optional<voxel::RayHit> hit = m_tool != Tool::Off && ready ? voxel::CastRay(rules, eye, ray, 600.0f, read) : std::nullopt;

	if(clicked && io.KeyAlt && hit && !m_palette.items.empty()){      // 世界から拾う
		m_palette.items.back().cell = {hit->block.block, voxel::WithLiquid(hit->block.state, 0)};
		m_brush = m_palette.items.back().cell;
		Say("picked " + rules.Of(hit->block.block).name);
	}
	view.draw->PushClipRect(view.position, ImVec2(view.position.x + view.size.x, view.position.y + view.size.y), true);
	if(m_tool == Tool::Select){
		if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)){ m_boxing = false; m_handle = -1; }
		int over = -1;
		std::array<float, 3> low{}, high{};
		const auto bounds = [&]{ for(std::size_t k = 0; k < 3; ++k){ low[k] = static_cast<float>((std::min)(m_a[k], m_b[k])); high[k] = static_cast<float>((std::max)(m_a[k], m_b[k]) + 1); } };
		const auto handle = [&](int side){
			std::array<float, 3> at{(low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f};
			at[static_cast<std::size_t>(side / 2)] = side % 2 ? low[static_cast<std::size_t>(side / 2)] : high[static_cast<std::size_t>(side / 2)];
			return at;
		};
		bounds();
		if(m_hasBox && !m_boxing) for(int side = 0; side < 6; ++side){
			const std::array<float, 3> at = handle(side);
			ImVec2 screen;
			if(project(at[0], at[1], at[2], screen) && std::hypot(screen.x - io.MousePos.x, screen.y - io.MousePos.y) < 11.0f) over = side;
		}
		if(pressed && over >= 0){
			m_handle = over;
			for(std::size_t k = 0; k < 3; ++k) if(m_a[k] > m_b[k]) std::swap(m_a[k], m_b[k]);
		}
		else if(pressed && hit){
			if(io.KeyCtrl){
				if(const auto around = voxel::BuiltAround(hit->cell, read, [&](int x, int y, int z){ return world->streamer->GetWorld().Natural(x, y, z); })){ m_a = around->low; m_b = around->high; m_hasBox = true; Say(""); }
				else Say("人が置いた物をクリックしてください。", true);
			}
			else if(io.KeyShift && m_hasBox) for(std::size_t k = 0; k < 3; ++k){
				const int least = (std::min)({m_a[k], m_b[k], hit->cell[k]}), most = (std::max)({m_a[k], m_b[k], hit->cell[k]});
				m_a[k] = least; m_b[k] = most;
			}
			else{ m_a = m_b = hit->cell; m_hasBox = m_boxing = true; }
		}
		else if(m_boxing && hit) m_b = hit->cell;
		if(m_handle >= 0){
			// 軸の線の、カーソルの線に一番近い所まで面を動かす。
			const std::size_t axis = static_cast<std::size_t>(m_handle / 2);
			const std::array<float, 3> at = handle(m_handle);
			const float along = ray[axis], apart = 1.0f - along * along;
			float dot = 0.0f;
			for(std::size_t k = 0; k < 3; ++k) dot += (at[k] - eye[k]) * ray[k];
			if(apart > 1.0e-4f){
				const int edge = static_cast<int>(std::lround(at[axis] + (along * dot - (at[axis] - eye[axis])) / apart));
				if(m_handle % 2) m_a[axis] = std::clamp(edge, m_b[axis] - 127, m_b[axis]);
				else m_b[axis] = std::clamp(edge - 1, m_a[axis], m_a[axis] + 127);
			}
		}
		if(hit && !m_boxing && over < 0 && m_handle < 0){
			const std::array<float, 3> at{static_cast<float>(hit->cell[0]), static_cast<float>(hit->cell[1]), static_cast<float>(hit->cell[2])};
			box(at, {at[0] + 1, at[1] + 1, at[2] + 1}, IM_COL32(255, 255, 255, 180), 1.5f);
		}
		bounds();
		if(m_hasBox) for(int side = 0; side < 6; ++side){
			const std::array<float, 3> at = handle(side);
			if(ImVec2 screen; project(at[0], at[1], at[2], screen)){
				view.draw->AddCircleFilled(screen, side == over || side == m_handle ? 8.0f : 6.0f, side == over || side == m_handle ? IM_COL32_WHITE : kBoxColor);
				view.draw->AddCircle(screen, side == over || side == m_handle ? 8.0f : 6.0f, IM_COL32(20, 20, 20, 255));
			}
		}
	}
	if(m_hasBox){
		std::array<float, 3> low{}, high{};
		for(std::size_t k = 0; k < 3; ++k){ low[k] = static_cast<float>((std::min)(m_a[k], m_b[k])); high[k] = static_cast<float>((std::max)(m_a[k], m_b[k]) + 1); }
		box(low, high, m_tool == Tool::Select ? kBoxColor : IM_COL32(255, 200, 60, 90), m_tool == Tool::Select ? 2.5f : 1.0f);
		ImVec2 screen;
		if(m_tool == Tool::Select && project(low[0], high[1], low[2], screen)){
			char text[48];
			std::snprintf(text, sizeof(text), "%.0f x %.0f x %.0f", high[0] - low[0], high[1] - low[1], high[2] - low[2]);
			view.draw->AddText(ImVec2(screen.x + 1, screen.y - 17), IM_COL32(0, 0, 0, 255), text);
			view.draw->AddText(ImVec2(screen.x, screen.y - 18), kBoxColor, text);
		}
	}
	if(m_tool == Tool::Build && hit && !m_palette.items.empty()){
		std::array<int, 3> at = hit->before;
		voxel::Cell cell = m_palette.Pick(at);
		// ふつうに置く時の決まり (水に浸かる、スラブを重ねる、丸太の向き) は、形を選んでいない時とスラブだけに使う。
		if(const voxel::State form = voxel::FormOf(cell.state); form == voxel::kFull || form == voxel::kSlab)
			if(const auto placing = voxel::Aim(rules, *hit, cell.block, form == voxel::kSlab ? voxel::Build::Slab : voxel::Build::Block, ray[0], ray[2], read)){ at = placing->cell; cell = placing->block; }
		const std::array<float, 3> low{static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])};
		box(low, {low[0] + 1, low[1] + 1, low[2] + 1}, kGhostColor, 2.0f);
		if(pressed) Change(*world, {{at, cell, false}}, "Place");
	}
	if(m_tool == Tool::Brush){
		if(ready && !ImGui::GetIO().WantTextInput){
			if(ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) m_paint.radius = (std::max)(m_paint.radius - 1, 0);
			if(ImGui::IsKeyPressed(ImGuiKey_RightBracket)) m_paint.radius = (std::min)(m_paint.radius + 1, 32);
		}
		if(ready) Stroke(*world, eye, ray, pressed);
		if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)){ m_stroke = false; m_strokeOld.clear(); }
		if(hit){
			const std::array<float, 3> middle{static_cast<float>(hit->cell[0]) + 0.5f, static_cast<float>(hit->cell[1]) + 0.5f, static_cast<float>(hit->cell[2]) + 0.5f};
			const float r = static_cast<float>(m_paint.radius) + 0.5f;
			const auto line = [&](const auto& point, int count){
				ImVec2 last, now;
				bool seen = false;
				for(int n = 0; n <= count; ++n){
					const std::array<float, 3> at = point(static_cast<float>(n) / static_cast<float>(count) * 6.2831853f);
					const bool visible = project(at[0], at[1], at[2], now);
					if(visible && seen) view.draw->AddLine(last, now, kGhostColor, 2.0f);
					last = now; seen = visible;
				}
			};
			const auto ring = [&](std::size_t u, std::size_t v, float up){ line([&](float angle){ std::array<float, 3> at = middle; at[1] += up; at[u] += std::cos(angle) * r; at[v] += std::sin(angle) * r; return at; }, 40); };
			using Shape = voxel::Brush::Shape;
			const bool square = m_paint.shape == Shape::Cube || m_paint.shape == Shape::Diamond;
			if(m_paint.Land()){
				if(square){
					const float turn = m_paint.shape == Shape::Cube ? 0.78539816f : 0.0f, far_ = m_paint.shape == Shape::Cube ? r * 1.41421356f : r;
					line([&](float angle){ return std::array<float, 3>{middle[0] + std::cos(angle + turn) * far_, middle[1] + 0.6f, middle[2] + std::sin(angle + turn) * far_}; }, 4);
				}
				else ring(0, 2, 0.6f);
			}
			else if(m_paint.shape == Shape::Cube) box({middle[0] - r, middle[1] - r, middle[2] - r}, {middle[0] + r, middle[1] + r, middle[2] + r}, kGhostColor, 2.0f);
			else if(m_paint.shape == Shape::Cylinder){ ring(0, 2, -0.5f); ring(0, 2, static_cast<float>(m_paint.height) - 0.5f); }
			else if(m_paint.shape == Shape::Diamond) for(const auto& [u, v] : {std::pair<std::size_t, std::size_t>{0, 2}, {0, 1}, {1, 2}}) line([&](float angle){ std::array<float, 3> at = middle; at[u] += std::cos(angle) * r; at[v] += std::sin(angle) * r; return at; }, 4);
			else{ ring(0, 2, 0.0f); ring(0, 1, 0.0f); ring(1, 2, 0.0f); }
		}
	}
	if(m_tool == Tool::Extrude && hit && hit->normal != Place{}){
		if(m_face.empty() || m_faceNormal != hit->normal || m_faceRevision != world->plans->Revision() || (m_faceCell != hit->cell && std::find(m_face.begin(), m_face.end(), hit->cell) == m_face.end())){
			m_faceRevision = world->plans->Revision();
			m_faceCell = hit->cell;
			m_faceNormal = hit->normal;
			m_face = voxel::FaceOf(rules, hit->cell, hit->normal, m_extrudeSame, ActiveMask(), 4096, read, [&](int x, int y, int z){ return world->streamer->GetWorld().Natural(x, y, z); });
		}
		const std::size_t axis = m_faceNormal[0] ? 0 : m_faceNormal[1] ? 1 : 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
		if(m_face.size() <= 3000) for(const Place& at : m_face){
			std::array<float, 3> low{static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])};
			low[axis] += m_faceNormal[axis] > 0 ? 1.02f : -0.02f;
			ImVec2 corners[4];
			bool seen = true;
			for(int n = 0; n < 4 && seen; ++n){ std::array<float, 3> corner = low; corner[u] += n == 1 || n == 2 ? 1.0f : 0.0f; corner[v] += n >= 2 ? 1.0f : 0.0f; seen = project(corner[0], corner[1], corner[2], corners[n]); }
			if(seen) view.draw->AddQuadFilled(corners[0], corners[1], corners[2], corners[3], IM_COL32(110, 220, 255, 90));
		}
		if(pressed) Change(*world, voxel::Extrude(rules, m_face, m_faceNormal, io.KeyShift ? -m_extrude : m_extrude, read), io.KeyShift ? "Push in" : "Extrude");
	}
	if(m_tool == Tool::Break && hit){
		const std::array<float, 3> low{static_cast<float>(hit->cell[0]), static_cast<float>(hit->cell[1]), static_cast<float>(hit->cell[2])};
		box(low, {low[0] + 1, low[1] + 1, low[2] + 1}, IM_COL32(255, 90, 80, 255), 2.0f);
		if(pressed) Change(*world, {{hit->cell, rules.Drained(hit->block), false}}, "Remove");
	}
	if(m_tool == Tool::Stamp && hit && !StampShape().cells.empty()){
		const voxel::Pattern& shape = StampShape();
		if(!io.WantTextInput){
			if(ImGui::IsKeyPressed(ImGuiKey_Period, false)) m_turn = (m_turn + 1) & 3;
			if(ImGui::IsKeyPressed(ImGuiKey_Comma, false)) m_turn = (m_turn + 3) & 3;
		}
		if(m_stampCopy && m_copyFaces.empty()) m_copyFaces = Faces(rules, m_copy);
		if(!m_stampCopy && m_facesOld){ m_faces = Faces(rules, m_pattern); m_facesOld = false; }
		const std::vector<Face>& faces = m_stampCopy ? m_copyFaces : m_faces;
		// 構造物の角からの座標を、置いた時の世界の座標にする (ForEachPlaced と同じ回し方。点はマスの角なので、中心へずらして回す)。
		const auto placed = [&](const std::array<float, 3>& point){
			float dx = point[0] - static_cast<float>(shape.width / 2) - 0.5f, dz = point[2] - static_cast<float>(shape.depth / 2) - 0.5f;
			for(int n = 0; n < m_turn; ++n){ const float old = dx; dx = -dz; dz = old; }
			return std::array<float, 3>{static_cast<float>(hit->before[0]) + 0.5f + dx, static_cast<float>(hit->before[1] - shape.sink) + point[1], static_cast<float>(hit->before[2]) + 0.5f + dz};
		};
		if(faces.size() <= 12000){
			std::vector<std::pair<float, const Face*>> order;
			for(const Face& face : faces){
				const std::array<float, 3> a = placed(face.corners[0]), c = placed(face.corners[2]);
				const float x = (a[0] + c[0]) * 0.5f - eye[0], y = (a[1] + c[1]) * 0.5f - eye[1], z = (a[2] + c[2]) * 0.5f - eye[2];
				float nx = static_cast<float>(kNormals[face.normal][0]), nz = static_cast<float>(kNormals[face.normal][2]);
				for(int n = 0; n < m_turn; ++n){ const float old = nx; nx = -nz; nz = old; }
				if(x * nx + y * static_cast<float>(kNormals[face.normal][1]) + z * nz < 0.0f) order.push_back({x * x + y * y + z * z, &face});
			}
			std::sort(order.begin(), order.end(), [](const auto& a, const auto& b){ return a.first > b.first; });
			const ImDrawListFlags flags = view.draw->Flags;
			view.draw->Flags &= ~ImDrawListFlags_AntiAliasedFill;
			for(const auto& [distance, face] : order){
				ImVec2 corners[4];
				bool seen = true;
				for(std::size_t n = 0; n < 4 && seen; ++n){ const std::array<float, 3> at = placed(face->corners[n]); seen = project(at[0], at[1], at[2], corners[n]); }
				if(seen) view.draw->AddQuadFilled(corners[0], corners[1], corners[2], corners[3], (face->color & 0x00ffffffu) | 0xb0000000u);
			}
			view.draw->Flags = flags;
		}
		const std::array<float, 3> a = placed({0, 0, 0}), b = placed({static_cast<float>(shape.width), static_cast<float>(shape.height), static_cast<float>(shape.depth)});
		box({(std::min)(a[0], b[0]), a[1], (std::min)(a[2], b[2])}, {(std::max)(a[0], b[0]), b[1], (std::max)(a[2], b[2])}, kGhostColor, 2.0f);
		if(pressed){
			if(const int count = Change(*world, world->plans->PutEdits(shape, hit->before, m_turn, m_paste), m_stampCopy ? "Paste" : "Stamp " + shape.name)) Say("Placed " + std::to_string(count) + " blocks");
			else Say("ここには置けません。地形がまだ読み込まれていないか、もう同じ物があります。", true);
		}
	}
	// 対称の軸。ねらった所か、箱の高さに描く。
	if(m_symmetry.kind != voxel::Symmetry::Kind::None && m_tool != Tool::Off){
		const float x = static_cast<float>(m_symmetry.x2) * 0.5f + 0.5f, z = static_cast<float>(m_symmetry.z2) * 0.5f + 0.5f, y = m_hasBox ? static_cast<float>((std::min)(m_a[1], m_b[1])) : hit ? static_cast<float>(hit->before[1]) : eye[1] - 10.0f;
		const auto line = [&](const std::array<float, 3>& a, const std::array<float, 3>& b){ ImVec2 from, to; if(project(a[0], a[1], a[2], from) && project(b[0], b[1], b[2], to)) view.draw->AddLine(from, to, IM_COL32(255, 110, 200, 255), 2.0f); };
		line({x, y, z}, {x, y + 24.0f, z});
		for(int n = -4; n < 4; ++n){      // 視点の後ろへ回る線が消えないように、分けて描く
			if(m_symmetry.kind != voxel::Symmetry::Kind::Z) line({x, y, z + static_cast<float>(n) * 8.0f}, {x, y, z + static_cast<float>(n + 1) * 8.0f});
			if(m_symmetry.kind != voxel::Symmetry::Kind::X) line({x + static_cast<float>(n) * 8.0f, y, z}, {x + static_cast<float>(n + 1) * 8.0f, y, z});
		}
	}
	view.draw->PopClipRect();
	const bool taken = m_tool != Tool::Off && view.hovered;
	if(taken) ImGui::SetHoveredID(ImGui::GetID("##VoxelTool"));      // 浮かせた窓が、ドラッグで動かないように
	return taken;
}

// 筆を引いている間、少し進むたびに 1 度塗る。引き始めてから離すまでが、1 度の Undo になる。
constexpr float kDab = 0.09f;                    // 地面の筆を当てる間 (秒)

void VoxelStructurePanel::Stroke(VoxelWorldInstance& world, const std::array<float, 3>& eye, const std::array<float, 3>& ray, bool pressed){
	const voxel::Rules& rules = world.streamer->GetWorld().GetRules();
	const auto read = [&](int x, int y, int z){ return world.streamer->GetCell(x, y, z); };
	if(pressed){ m_stroke = true; m_strokeChanged = false; m_strokeOld.clear(); m_strokeWait = 0.0f; }
	else if(!m_stroke || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
	const bool land = m_paint.Land();
	// 盛った物の上へ盛り続けないように、引き始める前の世界をねらう。
	const auto before = [&](int x, int y, int z) -> std::optional<voxel::Cell> { const auto old = m_strokeOld.find({x, y, z}); return old != m_strokeOld.end() ? old->second : read(x, y, z); };
	const std::optional<voxel::RayHit> hit = voxel::CastRay(rules, eye, ray, 600.0f, before);
	if(!hit) return;
	m_strokeWait -= ImGui::GetIO().DeltaTime;
	const Place at = hit->cell;
	const float moved = std::hypot(static_cast<float>(at[0] - m_strokeLast[0]), static_cast<float>(at[1] - m_strokeLast[1]), static_cast<float>(at[2] - m_strokeLast[2]));
	if(!pressed && (land ? m_strokeWait > 0.0f : moved < (std::max)(1.0f, static_cast<float>(m_paint.radius) * 0.34f))) return;
	if(!pressed && m_paint.action == voxel::Brush::Action::Roughen && moved < (std::max)(1.0f, static_cast<float>(m_paint.radius) * 0.6f)) return;      // 同じ所を荒らし続けない
	m_strokeLast = at;
	m_strokeWait = kDab;
	m_paint.step = pressed ? 0 : m_paint.step + 1;
	if(pressed){
		if(const auto height = voxel::detail::LandHeight(rules, at[0], at[1], at[2], read)) m_paint.level = *height;
		m_paint.seed = voxel::Hash(m_paint.seed, at[0], at[1], at[2]);
	}
	voxel::Brush brush = m_paint;
	Place centre = at;
	if(land) if(const auto height = voxel::detail::LandHeight(rules, at[0], at[1], at[2], read)) centre[1] = static_cast<int>(std::ceil(*height)) - 1;      // 今の地面
	if(brush.action == voxel::Brush::Action::Raise || brush.action == voxel::Brush::Action::Lower) brush.strength = m_raiseSpeed * kDab;
	const std::vector<voxel::CellEdit> edits = voxel::BrushEdits(rules, brush, centre, m_palette, ActiveMask(), read, [&](int x, int y, int z){ return world.streamer->GetWorld().Natural(x, y, z); });
	for(const voxel::CellEdit& edit : edits) if(const auto old = read(edit.at[0], edit.at[1], edit.at[2])) m_strokeOld.try_emplace(edit.at, *old);
	if(Change(world, edits, voxel::kBrushActions[static_cast<std::size_t>(m_paint.action)], m_strokeChanged)) m_strokeChanged = true;
}
