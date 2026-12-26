// =======================================================================
//
// CommandPalette.cpp
//
// =======================================================================
#include "CommandPalette.h"

#include <algorithm>
#include <cctype>
#include <memory>

#include "Backends/ImGui/imgui.h"
#include "Assets/AssetDatabase.h"
#include "DebugTools/DebugSystem.h"
#include "Editor/editorService.h"
#include "Editor/Selection/SelectionOperations.h"
#include "Editor/UI/AnimatorEditorPanel.h"
#include "Editor/UI/ClipEditorPanel.h"
#include "Scene/System/Animation/ClipEditYaml.h"
#include "Editor/UI/AssetsBrowser.h"
#include "Editor/UI/GameExportPanel.h"
#include "Editor/UI/InputActionsInspector.h"
#include "Editor/UI/MaterialGraphPanel.h"
#include "Editor/UI/VoxelStructurePanel.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ModernImGui/ModernImGui.h"
#include "Editor/UI/PrefabInspectorPanel.h"
#include "Editor/UI/SceneViewTools.h"
#include "Editor/UI/ViewWindow.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"

namespace {

constexpr const char* kPopup = "##CommandPalette";
constexpr const char* kUnsaved = "保存していない変更";
constexpr std::size_t kMaxShown = 100;

char Lower(char c){ return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

} // namespace

int CommandPalette::Match(const std::string& text, const std::string& query){
	if(query.empty()) return 0;
	const auto isBreak = [&](std::size_t index){
		if(index == 0) return true;
		const unsigned char before = static_cast<unsigned char>(text[index - 1]), here = static_cast<unsigned char>(text[index]);
		return (before < 0x80 && !std::isalnum(before)) || (std::isupper(here) && std::islower(before));
	};
	// 続いた一致を優先する。語の頭から始まる物、短い名前ほど上。
	int best = -1;
	for(std::size_t start = 0; start + query.size() <= text.size(); ++start){
		std::size_t length = 0;
		while(length < query.size() && Lower(text[start + length]) == Lower(query[length])) ++length;
		if(length == query.size()) best = (std::max)(best, 2000 + (start == 0 ? 500 : isBreak(start) ? 300 : 0));
	}
	if(best < 0){
		// 飛び飛びの一致 ("plctl" → PlayerController)。UTF-8 の途中で切れないよう、英数字だけで使う。
		std::size_t at = 0;
		int score = 1000;
		for(const char wanted : query){
			if(static_cast<unsigned char>(wanted) >= 0x80) return -1;
			if(wanted == ' ') continue;
			const std::size_t from = at;
			while(at < text.size() && Lower(text[at]) != Lower(wanted)) ++at;
			if(at == text.size()) return -1;
			score += isBreak(at) ? 40 : at == from ? 20 : 0;
			score -= static_cast<int>((std::min)(at - from, std::size_t(20)));
			++at;
		}
		best = score;
	}
	return best - static_cast<int>((std::min)(text.size(), std::size_t(200)));
}

void CommandPalette::Open(const std::string& text){
	strncpy_s(m_text, text.c_str(), _TRUNCATE);
	m_openRequested = true;
}

void CommandPalette::Collect(){
	m_items.clear();
	EditorService* editor = m_editor;
	MenuBar* menu = editor->GetUI<MenuBar>();
	SceneManager* scenes = editor->sceneManager;
	const bool stopped = scenes && scenes->State == SceneManagerState::Stopped;
	const auto command = [&](const char* label, const char* detail, std::function<void()> run){
		m_items.push_back({ Kind::Command, label, detail, std::move(run) });
	};

	if(scenes){
		if(!stopped) command("Stop", "再生を止める", [scenes]{ scenes->State = SceneManagerState::Stopped; });
		if(scenes->State != SceneManagerState::Playing) command("Play", "再生する", [scenes]{ scenes->State = SceneManagerState::Playing; ImGui::SetWindowFocus("Play View"); });
		else command("Pause", "一時停止", [scenes]{ scenes->State = SceneManagerState::Paused; });
	}
	if(menu){
		command("Save Scene", "Ctrl+S", [menu]{ menu->Invoke(MenuEvent::File_Save); });
		command("New Scene", "Ctrl+N", [menu]{ menu->Invoke(MenuEvent::File_New); });
		command("Undo", "Ctrl+Z", [menu]{ menu->Invoke(MenuEvent::Edit_Undo); });
		command("Redo", "Ctrl+Y", [menu]{ menu->Invoke(MenuEvent::Edit_Redo); });
		command("Reset Layout", "ウィンドウの並びを戻す", [menu]{ menu->Invoke(MenuEvent::Window_ResetLayout); });
		command("Export Game", "配れるフォルダへ書き出す", []{ GameExportPanel::Open(); });
		const std::pair<const char*, bool*> windows[] = {
			{ "Hierarchy", &menu->showSceneHierarchy }, { "Inspector", &menu->showInspector }, { "Assets Browser", &menu->showAssetsBrowser },
			{ "Debug Log", &menu->showConsole }, { "Editor View", &menu->showEditorView }, { "Player View", &menu->showPlayerView },
			{ "Performance Monitor", &menu->showPerformanceMonitor }, { "Profiler", &menu->showProfiler }, { "Scene Settings", &menu->showSceneSettings },
			{ "Project Settings", &menu->showProjectSettings }, { "Module Manager", &menu->showModuleManager }, { "Audio Mixer", &menu->showAudioMixer },
			{ "B.R.A.I.N.", &menu->showBRAIN } };
		for(const auto& [name, shown] : windows){
			command(name, *shown ? "ウィンドウを閉じる" : "ウィンドウを開く", [shown]{ *shown = !*shown; });
		}
	}
	command("Animator Editor", "ウィンドウを開く", []{ AnimatorEditorPanel::Open(""); });
	command("Clip Editor", "ウィンドウを開く", []{ ClipEditorPanel::Open(""); });
	command("Material Graph", "ウィンドウを開く", []{ MaterialGraphPanel::Open(""); });
	command("Voxel Structures", "ブロックの世界の構造物を作る", []{ VoxelStructurePanel::Open(); });
	if(!editor->selection.Empty()){
		command("Duplicate Selection", "Ctrl+D", [editor]{ SelectionOperations::DuplicateSelection(editor); });
		command("Delete Selection", "Delete", [editor]{ SelectionOperations::DeleteSelection(editor); });
		command("Unparent Selection", "親を外す", [editor]{ SelectionOperations::ParentSelection(editor, Entity()); });
		command("Snap to Ground", "End: 真下の床に置く", [editor]{ SceneViewTools::SnapSelectionToGround(editor); });
		command("Frame Selection", "F: カメラを合わせる", [editor]{ if(ViewWindow* view = editor->GetUI<ViewWindow>()) view->FrameSelected(); });
		if(const std::string copied = SelectionOperations::CopiedComponentName(); !copied.empty()){
			command("Paste Component", copied.c_str(), [editor]{ SelectionOperations::PasteComponent(editor); });
		}
		ComponentRegistry* registry = editor->selection.Context()->component;
		for(const auto& [name, add] : registry->GetAddableComponentList()){
			if(registry->GetComponentByID(editor->selection.Active(), registry->GetComponentIDByName(name))) continue;
			m_items.push_back({ Kind::Component, name, "選択中の Entity に足す", [editor, name = name]{ SelectionOperations::SetTagOnSelection(editor, name, true); } });
		}
	}
	if(scenes) for(const auto& [sceneName, scene] : scenes->GetActiveScenes()){
		SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
		if(!context || !context->entity || !context->component) continue;
		for(const Entity entity : context->entity->GetAllAlive()){
			const NameComponent* name = context->component->GetComponent<NameComponent>(entity);
			if(!name || name->name.empty()) continue;
			m_items.push_back({ Kind::Entity, name->name, sceneName, [editor, context, entity]{
				editor->selection.Select(context, entity);
				if(ViewWindow* view = editor->GetUI<ViewWindow>()) view->FrameSelected();
			} });
		}
	}
	if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()) for(const assets::AssetRecord& record : database->All()){
		const std::string file = project::PathToUtf8(database->ToFileSystemPath(record));
		m_items.push_back({ Kind::Asset, record.path.substr(record.path.find_last_of('/') + 1), record.path, [this, file]{ OpenAsset(file); } });
	}
}

void CommandPalette::Filter(){
	std::string query = m_text;
	int kind = -1;
	if(!query.empty()){
		constexpr char marks[] = { '>', '@', '+', '/' };   // Kind の並び
		for(int i = 0; i < 4; ++i) if(query[0] == marks[i]) kind = i;
		if(kind >= 0) query.erase(0, 1);
	}
	query.erase(0, query.find_first_not_of(' ') == std::string::npos ? query.size() : query.find_first_not_of(' '));

	std::vector<std::pair<int, const Item*>> ranked;
	for(const Item& item : m_items){
		if(kind >= 0 && static_cast<int>(item.kind) != kind) continue;
		// 何も打っていない時は、操作だけを並べる。
		if(kind < 0 && query.empty() && item.kind != Kind::Command) continue;
		int score = Match(item.label, query);
		if(score < 0 && item.kind == Kind::Asset) if(const int path = Match(item.detail, query); path >= 1500) score = path - 1200;
		if(score < 0 && !query.empty()) continue;
		// 同じくらい合う時の並び。シーンは資産の中で先に出す。
		if(item.kind == Kind::Command) score += 60;
		if(item.kind == Kind::Entity) score += 40;
		if(item.kind == Kind::Asset && item.label.ends_with(".scene")) score += 80;
		ranked.emplace_back(score, &item);
	}
	const std::size_t count = (std::min)(ranked.size(), kMaxShown);
	std::partial_sort(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(count), ranked.end(), [](const auto& a, const auto& b){
		return a.first != b.first ? a.first > b.first : a.second < b.second;   // 同点は集めた順
	});
	m_shown.clear();
	for(std::size_t i = 0; i < count; ++i) m_shown.push_back(ranked[i].second);
	m_selected = 0;
	m_scroll = true;
}

void CommandPalette::Draw(const EditorDrawContext ctx){
	(void)ctx;
	LoadPendingScene();
	DrawUnsavedDialog();

	const ImGuiIO& io = ImGui::GetIO();
	if(io.KeyCtrl && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_P, false) &&
		!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) Open();
	if(m_openRequested){
		m_openRequested = false;
		m_focus = true;
		Collect();
		Filter();
		ImGui::OpenPopup(kPopup);
	}

	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	const float width = (std::min)(640.0f, viewport->WorkSize.x * 0.8f);
	ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - width) * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.12f));
	ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
	if(!ImGui::BeginPopup(kPopup, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) return;

	if(m_focus) ImGui::SetKeyboardFocusHere();
	m_focus = false;
	if(MImGui::SearchField("##PaletteText", "名前で探す   > 操作   @ Entity   + Component   / 資産", m_text, sizeof(m_text))) Filter();

	const int count = static_cast<int>(m_shown.size());
	if(count > 0){
		const int before = m_selected;
		if(ImGui::IsKeyPressed(ImGuiKey_DownArrow)) m_selected = (m_selected + 1) % count;
		if(ImGui::IsKeyPressed(ImGuiKey_UpArrow)) m_selected = (m_selected + count - 1) % count;
		if(m_selected != before) m_scroll = true;
	}
	const Item* chosen = nullptr;
	if(count > 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) chosen = m_shown[m_selected];

	static constexpr const char* kKinds[] = { "操作", "Entity", "Component", "資産" };
	ImGui::BeginChild("PaletteList", ImVec2(0.0f, 360.0f));
	for(int i = 0; i < count; ++i){
		const Item& item = *m_shown[i];
		ImGui::PushID(i);
		if(ImGui::Selectable("##Row", i == m_selected)) chosen = &item;
		if(m_scroll && i == m_selected) ImGui::SetScrollHereY(0.5f);
		ImGui::SameLine(8.0f);
		ImGui::TextDisabled("%s", kKinds[static_cast<int>(item.kind)]);
		ImGui::SameLine(96.0f);
		ImGui::TextUnformatted(item.label.c_str());
		ImGui::SameLine(0.0f, 14.0f);
		ImGui::TextDisabled("%s", item.detail.c_str());
		ImGui::PopID();
	}
	m_scroll = false;
	if(count == 0) ImGui::TextDisabled("見つかりません");
	ImGui::EndChild();

	std::function<void()> run;
	if(chosen){
		run = chosen->run;
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
	if(run) run();
}

bool CommandPalette::OpenAsset(const std::string& path){
	const std::filesystem::path file = project::PathFromEngineString(path);
	std::string extension = project::PathToUtf8(file.extension());
	std::transform(extension.begin(), extension.end(), extension.begin(), Lower);
	if(extension == ".scene"){
		OpenScene(path);
	} else if(extension == ".prefab"){
		m_editor->sceneManager->RequestOpenPrefabStage(path);
		PrefabInspectorPanel::Invalidate();
	} else if(InputActionsInspector::IsInputActionsFile(file)){
		InputActionsInspector::Inspect(file);
		m_editor->selection.Clear();
	} else if(AnimatorEditorPanel::IsAnimatorFile(file)){
		AnimatorEditorPanel::Open(path);
	} else if(clipedit::IsClipFile(file)){
		ClipEditorPanel::Open(path);
	} else if(MaterialGraphPanel::IsGraphFile(file)){
		MaterialGraphPanel::Open(path);
	} else{
		// 専用の開き方が無い物は、一覧の中のその場所を見せる。
		if(AssetsBrowser* browser = m_editor->GetUI<AssetsBrowser>()) browser->Reveal(path);
		return false;
	}
	return true;
}

void CommandPalette::OpenScene(const std::string& path){
	if(m_editor->sceneManager->State != SceneManagerState::Stopped){
		if(m_editor->debugLogSystem) m_editor->debugLogSystem->LOG_WARNING("再生中は別の Scene を開けません。停止してから開いてください");
	} else if(m_editor->commandManager.HasUnsavedChanges()) m_sceneToAsk = path;
	else m_sceneToLoad = path;
}

void CommandPalette::DrawUnsavedDialog(){
	if(!m_sceneToAsk.empty() && !ImGui::IsPopupOpen(kUnsaved)) ImGui::OpenPopup(kUnsaved);
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	if(!ImGui::BeginPopupModal(kUnsaved, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
	ImGui::TextUnformatted("今の Scene に、保存していない変更があります。");
	ImGui::TextDisabled("開く Scene: %s", m_sceneToAsk.c_str());
	ImGui::Dummy(ImVec2(0.0f, 4.0f));
	bool close = false;
	if(MImGui::PrimaryButton("保存して開く")){
		m_editor->GetUI<MenuBar>()->Invoke(MenuEvent::File_Save);
		// 保存先を選ぶのをやめた時などは、開かずに残す。
		if(!m_editor->commandManager.HasUnsavedChanges()) m_sceneToLoad = m_sceneToAsk;
		close = true;
	}
	ImGui::SameLine();
	if(MImGui::Button("保存せずに開く", ImVec2(0, 0), MImGui::ButtonKind::Danger)){
		m_sceneToLoad = m_sceneToAsk;
		close = true;
	}
	ImGui::SameLine();
	if(MImGui::Button("やめる")) close = true;
	if(close){
		m_sceneToAsk.clear();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

// 画面を描いている途中で Scene を消すと、その Frame の絵が消えた画像を指す。次の Frame の、他の画面を描く前に入れ替える。
void CommandPalette::LoadPendingScene(){
	if(m_sceneToLoad.empty()) return;
	const std::string path = std::exchange(m_sceneToLoad, {});
	if(m_editor->sceneManager->State != SceneManagerState::Stopped) return;
	auto scene = std::make_shared<Scene>();
	scene->ScenePath = path;
	scene->SceneName = project::PathToUtf8(project::PathFromEngineString(path).stem());
	m_editor->sceneManager->LoadScene(scene);
}
