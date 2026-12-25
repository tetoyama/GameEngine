#include "SceneRecovery.h"

#include <algorithm>
#include <ctime>
#include <fstream>

#include <Windows.h>

#include "Backends/ImGui/imgui.h"
#include "Backends/yaml-cpp/yaml.h"
#include "DebugTools/DebugSystem.h"
#include "Editor/editorService.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Prefab/PrefabSystem.h"
#include "Scene/SceneDocument.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"

namespace fs = std::filesystem;

namespace {

constexpr auto kQuiet = std::chrono::seconds(2);   // 手が止まったと見なすまで
constexpr double kDefaultInterval = 60.0;
constexpr const char* kIndex = "Recovery.yaml";
constexpr const char* kDialog = "編集の復元";

fs::path RecoveryRoot(){
	const fs::path& project = project::ProjectRoot();
	std::error_code error;
	return (project.empty() ? fs::current_path(error) : project) / "Library" / "Recovery";
}

// 同じ Project を別の Editor で開いている間は、その写しを「残された物」と見なさない。
bool IsEditorRunning(DWORD process){
	const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
	if(!handle) return false;
	wchar_t path[MAX_PATH * 4]{};
	DWORD length = static_cast<DWORD>(std::size(path));
	DWORD code = 0;
	const bool running = GetExitCodeProcess(handle, &code) && code == STILL_ACTIVE &&
		QueryFullProcessImageNameW(handle, 0, path, &length) && fs::path(path).filename() == L"GameEngine.exe";
	CloseHandle(handle);
	return running;
}

std::string Now(){
	const std::time_t now = std::time(nullptr);
	std::tm local{};
	localtime_s(&local, &now);
	char text[32];
	std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
	return text;
}

// index は最後に書く。途中で落ちた写しは index が無いので使われない。
bool WriteIndex(const fs::path& directory, const std::vector<SceneRecovery::SavedScene>& scenes){
	YAML::Node root;
	root["Time"] = Now();
	for(const SceneRecovery::SavedScene& scene : scenes){
		YAML::Node entry;
		entry["Name"] = scene.name;
		entry["Path"] = scene.path;
		entry["File"] = project::PathToUtf8(scene.file.filename());
		root["Scenes"].push_back(entry);
	}
	return Scene::WriteFileSafely(directory / kIndex, root);
}

} // namespace

void SceneRecovery::Initialize(EditorService* editor){
	m_editor = editor;
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	m_interval = launch.autosaveSeconds >= 0.0 ? launch.autosaveSeconds : project::IsInteractiveLaunch() ? kDefaultInterval : 0.0;
	if(launch.gameMode) m_interval = 0.0;
	if(m_interval <= 0.0) return;

	const fs::path root = RecoveryRoot();
	m_directory = root / std::to_wstring(GetCurrentProcessId());
	std::error_code error;
	fs::file_time_type newest{};
	for(fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error)){
		const std::wstring name = it->path().filename().wstring();
		if(name.empty() || name.find_first_not_of(L"0123456789") != std::wstring::npos) continue;
		if(it->path() != m_directory && IsEditorRunning(std::wcstoul(name.c_str(), nullptr, 10))) continue;
		m_foundDirectories.push_back(it->path());
		std::error_code ignored;
		const fs::file_time_type time = fs::last_write_time(it->path() / kIndex, ignored);
		if(ignored || (!m_found.empty() && time <= newest)) continue;
		try {
			std::ifstream stream(it->path() / kIndex);
			const YAML::Node index = YAML::Load(stream);
			std::vector<SavedScene> scenes;
			for(const YAML::Node& entry : index["Scenes"]){
				scenes.push_back({ entry["Name"].as<std::string>(), entry["Path"].as<std::string>(""),
					it->path() / project::PathFromEngineString(entry["File"].as<std::string>()) });
			}
			if(scenes.empty()) continue;
			m_found = std::move(scenes);
			m_foundTime = index["Time"].as<std::string>("");
			newest = time;
		}
		catch(const std::exception&){} // 読めない写しは、無い物として扱う
	}
	if(m_found.empty()) Discard();
}

void SceneRecovery::Draw(){
	if(m_interval <= 0.0 || !m_editor || !m_editor->sceneManager) return;
	DrawDialog();

	CommandManager& commands = m_editor->commandManager;
	const auto now = std::chrono::steady_clock::now();
	if(!commands.HasUnsavedChanges()){
		if(m_writtenRevision != 0) RemoveOwn();
		m_seenRevision = commands.Revision();
		m_lastWrite = now;
		return;
	}
	if(commands.Revision() != m_seenRevision){
		m_seenRevision = commands.Revision();
		m_lastEdit = now;
	}
	SceneManager* scenes = m_editor->sceneManager;
	if(m_seenRevision == m_writtenRevision || !m_found.empty() || scenes->IsPrefabStageOpen() ||
		scenes->State != SceneManagerState::Stopped || scenes->OldState != SceneManagerState::Stopped) return;
	if(now - m_lastEdit < (std::min)(std::chrono::duration<double>(kQuiet), std::chrono::duration<double>(m_interval)) || ImGui::IsAnyMouseDown()) return;
	if(std::chrono::duration<double>(now - m_lastWrite).count() < m_interval) return;
	m_lastWrite = now;
	Write();
}

bool SceneRecovery::Write(){
	std::error_code error;
	fs::create_directories(m_directory, error);
	std::vector<SavedScene> saved;
	for(const auto& [name, scene] : m_editor->sceneManager->GetActiveScenes()){
		if(!scene) continue;
		const fs::path file = m_directory / project::PathFromEngineString(name + ".scene");
		if(!Scene::WriteFileSafely(file, scene->Encode())){
			if(m_editor->debugLogSystem) m_editor->debugLogSystem->LOG_WARNING(("編集の写しを書けません: " + project::PathToUtf8(file)).c_str());
			return false;
		}
		saved.push_back({ name, scene->ScenePath, file });
	}
	if(!WriteIndex(m_directory, saved)) return false;
	m_writtenRevision = m_editor->commandManager.Revision();
	return true;
}

void SceneRecovery::CopyPlayStart(const fs::path& directory){
	if(m_interval <= 0.0 || !m_editor || !m_found.empty()) return;
	const CommandManager& commands = m_editor->commandManager;
	if(!commands.HasUnsavedChanges() || commands.Revision() == m_writtenRevision) return;
	std::error_code error;
	fs::create_directories(m_directory, error);
	std::vector<SavedScene> saved;
	for(const auto& [name, scene] : m_editor->sceneManager->GetActiveScenes()){
		const fs::path file = m_directory / project::PathFromEngineString(name + ".scene");
		if(!fs::copy_file(directory / project::PathFromEngineString("Temp_" + scene->SceneName + ".yaml"), file, fs::copy_options::overwrite_existing, error)) return;
		saved.push_back({ name, scene->ScenePath, file });
	}
	if(WriteIndex(m_directory, saved)) m_writtenRevision = m_seenRevision = commands.Revision();
}

bool SceneRecovery::Restore(std::string* error){
	const auto fail = [&](const std::string& message){
		if(m_editor && m_editor->debugLogSystem) m_editor->debugLogSystem->LOG_ERROR(message.c_str());
		if(error) *error = message;
		return false;
	};
	if(m_found.empty()) return fail("復元できる編集はありません");
	SceneManager* scenes = m_editor->sceneManager;
	if(scenes->State != SceneManagerState::Stopped || scenes->OldState != SceneManagerState::Stopped) return fail("再生を止めてから復元してください");

	// 全部読めることを確かめてから、今の Scene を閉じる。
	std::vector<std::shared_ptr<SceneDocument>> documents;
	for(const SavedScene& saved : m_found){
		documents.push_back(SceneDocument::Read(project::PathToUtf8(saved.file), PrefabSystem::PrivateLoader()));
		if(!documents.back()->valid) return fail("編集の写しを読めません: " + project::PathToUtf8(saved.file));
	}
	for(size_t i = 0; i < m_found.size(); ++i){
		auto scene = std::make_shared<Scene>();
		scene->SceneName = m_found[i].name;
		scene->ScenePath = m_found[i].path.empty() ? project::PathToUtf8(m_found[i].file) : m_found[i].path;
		scene->SetDocument(documents[i]);
		if(i == 0) scenes->LoadScene(scene);
		else scenes->AddScene(scene);
		scene->SceneName = m_found[i].name;
		if(m_found[i].path.empty()) scene->ScenePath.clear(); // 保存先はまだ決まっていない
	}
	// 復元した中身も、まだ保存していない編集。新しい写しを書いてから、古い写しを消す。
	m_editor->commandManager.MarkEdited();
	if(Write()) Discard();
	else m_found.clear();
	if(m_editor->debugLogSystem) m_editor->debugLogSystem->LOG_INFO("保存していなかった編集を復元しました");
	return true;
}

void SceneRecovery::Discard(){
	std::error_code error;
	for(const fs::path& directory : m_foundDirectories) if(directory != m_directory || m_writtenRevision == 0) fs::remove_all(directory, error);
	m_foundDirectories.clear();
	m_found.clear();
}

void SceneRecovery::RemoveOwn(){
	std::error_code error;
	if(!m_directory.empty()) fs::remove_all(m_directory, error);
	m_writtenRevision = 0;
}

// 尋ねた写しに答えずに終了したら、次の起動でもう一度尋ねる。
void SceneRecovery::Finish(){
	if(m_interval > 0.0 && m_writtenRevision != 0) RemoveOwn();
}

void SceneRecovery::DrawDialog(){
	if(m_found.empty()) return;
	if(!ImGui::IsPopupOpen(kDialog)) ImGui::OpenPopup(kDialog);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	if(!ImGui::BeginPopupModal(kDialog, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
	ImGui::TextUnformatted("前回、エディタが正しく終了しませんでした。保存していない編集が残っています。");
	ImGui::Spacing();
	for(const SavedScene& scene : m_found) ImGui::BulletText("%s", scene.name.c_str());
	ImGui::TextDisabled("%s の時点", m_foundTime.c_str());
	ImGui::Spacing();
	if(ImGui::Button("復元する", ImVec2(140, 0)) && Restore(nullptr)) ImGui::CloseCurrentPopup();
	ImGui::SetItemDefaultFocus();
	ImGui::SameLine();
	if(ImGui::Button("捨てる", ImVec2(140, 0))){
		Discard();
		ImGui::CloseCurrentPopup();
	}
	ImGui::TextDisabled("復元しても、保存するまで元のファイルは変わりません。");
	ImGui::EndPopup();
}
