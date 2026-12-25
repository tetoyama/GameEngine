// =======================================================================
//
// ScriptEditorPanel.cpp
//
// =======================================================================
#include "ScriptEditorPanel.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Build/ScriptHotReloadService.h"
#include "Editor/editorService.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Script/ScriptSystem.h"
#include "Scene/Component/ScriptParameterInspector.h"

namespace {

struct EditorItem {
	size_t index = 0;
	std::string path;
	ScriptEditorItemKind kind = ScriptEditorItemKind::MenuItem;
};

// ウィンドウの開閉 (タイトル → 開いているか)。ホットリロードをまたいで覚える。
std::map<std::string, bool>& OpenWindows(){
	static std::map<std::string, bool> windows;
	return windows;
}

ScriptSystem* FindScriptSystem(EditorService* editor){
	if(!editor || !editor->sceneManager) return nullptr;
	SystemRegistry* registry = editor->sceneManager->GetSystemRegistry();
	return registry ? registry->GetSystem<ScriptSystem>() : nullptr;
}

// メニュー項目・ウィンドウに渡す Scene: 選択中の Scene、無ければ最初の Scene。
SceneContext* TargetScene(EditorService* editor){
	if(!editor) return nullptr;
	if(SceneContext* selected = editor->selection.Context()) return selected;
	if(!editor->sceneManager) return nullptr;
	for(const auto& [name, scene] : editor->sceneManager->GetActiveScenes()){
		if(scene) return scene->GetSceneContext();
	}
	return nullptr;
}

std::vector<EditorItem> CollectItems(const ScriptModuleAPI& api){
	std::vector<EditorItem> items;
	if(!api.HasEditorItems()) return items;
	const size_t count = api.editorItemCount();
	for(size_t index = 0; index < count; ++index){
		ScriptEditorItemData data{};
		if(!api.getEditorItem(index, &data) || !data.path || !data.path[0]) continue;
		items.push_back({ index, data.path, data.kind });
	}
	return items;
}

bool Invoke(const ScriptModuleAPI& api, size_t index, SceneContext* scene){
	script_inspector::GuiOwner owner{ nullptr, &api, scene };
	const ScriptEditorGUIAPI gui = script_inspector::MakeGUIAPI(&owner);
	return api.invokeEditorItem(index, &gui, scene);
}

// '/' 区切りのメニュー木。
struct MenuNode {
	std::string name;
	const EditorItem* item = nullptr;
	std::vector<std::unique_ptr<MenuNode>> children;

	MenuNode* Child(const std::string& childName){
		for(auto& child : children){
			if(child->name == childName && !child->item) return child.get();
		}
		children.push_back(std::make_unique<MenuNode>());
		children.back()->name = childName;
		return children.back().get();
	}
};

void InsertMenuItem(MenuNode& root, const EditorItem& item){
	MenuNode* node = &root;
	size_t start = 0;
	while(true){
		const size_t slash = item.path.find('/', start);
		const std::string part = item.path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
		if(slash == std::string::npos){
			node->children.push_back(std::make_unique<MenuNode>());
			node->children.back()->name = part.empty() ? item.path : part;
			node->children.back()->item = &item;
			return;
		}
		if(!part.empty()) node = node->Child(part);
		start = slash + 1;
	}
}

void DrawMenuNode(const MenuNode& node, const ScriptModuleAPI& api, SceneContext* scene){
	for(const auto& child : node.children){
		if(child->item){
			if(ImGui::MenuItem(child->name.c_str())) Invoke(api, child->item->index, scene);
		} else if(ImGui::BeginMenu(child->name.c_str())){
			DrawMenuNode(*child, api, scene);
			ImGui::EndMenu();
		}
	}
}

} // namespace

void ScriptEditorPanel::DrawMenu(EditorService* editor){
	if(!ImGui::BeginMenu("Scripts")) return;

	ScriptSystem* system = FindScriptSystem(editor);
	if(!system){
		ImGui::TextDisabled("ScriptSystem is not available.");
		ImGui::EndMenu();
		return;
	}

	const ScriptModuleAPI& api = system->GetModuleAPI();
	const std::vector<EditorItem> items = CollectItems(api);

	MenuNode root;
	bool hasWindows = false;
	for(const EditorItem& item : items){
		if(item.kind == ScriptEditorItemKind::MenuItem) InsertMenuItem(root, item);
		else hasWindows = true;
	}

	SceneContext* scene = TargetScene(editor);
	DrawMenuNode(root, api, scene);
	if(root.children.empty()) ImGui::TextDisabled("No script menu items");

	if(hasWindows && ImGui::BeginMenu("Windows")){
		for(const EditorItem& item : items){
			if(item.kind != ScriptEditorItemKind::Window) continue;
			bool& open = OpenWindows()[item.path];
			if(ImGui::MenuItem(item.path.c_str(), nullptr, open)) open = !open;
		}
		ImGui::EndMenu();
	}

	ImGui::Separator();
	// ISSUE-068: ソースを保存したら裏でビルドして読み直す。
	ScriptHotReloadService* hotReload = ScriptHotReloadService::Active();
	const ScriptHotReloadService::Status status = hotReload ? hotReload->GetStatus() : ScriptHotReloadService::Status{};
	if(status.available){
		if(ImGui::MenuItem("Auto Build", nullptr, status.enabled)) hotReload->SetEnabled(!status.enabled);
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Script のソースを保存したら裏でビルドし、停止中に読み直す");
		if(ImGui::MenuItem("Build Now", nullptr, false, !status.building)) hotReload->BuildNow();
	}
	if(ImGui::MenuItem("Reload Script DLL", nullptr, false, !status.building)){
		if(hotReload) hotReload->ReloadNow();
		else system->ReloadScriptDLL(ScriptSystem::DefaultScriptDllPath().c_str());
	}
	if(status.building) ImGui::TextDisabled("Building Script.dll...");
	else if(!status.message.empty()) ImGui::TextDisabled("%s", status.message.c_str());
	ImGui::EndMenu();
}

void ScriptEditorPanel::Draw(const EditorDrawContext){
	auto& windows = OpenWindows();
	bool anyOpen = false;
	for(const auto& [title, open] : windows) anyOpen = anyOpen || open;
	if(!anyOpen) return;

	ScriptSystem* system = FindScriptSystem(m_editor);
	if(!system) return;
	const ScriptModuleAPI& api = system->GetModuleAPI();
	if(!api.HasEditorItems()) return;

	SceneContext* scene = TargetScene(m_editor);
	for(const EditorItem& item : CollectItems(api)){
		if(item.kind != ScriptEditorItemKind::Window) continue;
		auto found = windows.find(item.path);
		if(found == windows.end() || !found->second) continue;

		ImGui::SetNextWindowSize(ImVec2(360.0f, 280.0f), ImGuiCond_FirstUseEver);
		if(ImGui::Begin(item.path.c_str(), &found->second)){
			ImGui::PushID(item.path.c_str());
			Invoke(api, item.index, scene);
			ImGui::PopID();
		}
		ImGui::End();
	}
}
