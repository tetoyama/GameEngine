// =======================================================================
//
// GameExportPanel.cpp
//
// =======================================================================
#include "GameExportPanel.h"

#include <windows.h>
#include <shellapi.h>

#include "Backends/ImGui/imgui.h"
#include "Backends/ImGui/imgui_stdlib.h"
#include "Build/BackgroundJob.h"
#include "Editor/editorService.h"
#include "Export/GameExporter.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"

void GameExportPanel::Load(){
	m_loaded = true;
	m_message.clear();
	m_manifest = project::ActiveManifest();
	if(m_output.empty()) m_output = project::PathToUtf8(gameexport::DefaultOutput());
}

bool GameExportPanel::Save(){
	// 開いている間に Module Manager が変えた Modules などを上書きしない。
	project::ProjectManifest manifest = project::ActiveManifest();
	manifest.game = m_manifest.game;
	manifest.startScene = m_manifest.startScene;
	const project::ManifestResult result = project::SaveActiveManifest(manifest);
	m_message = result.ok ? "Saved Project.geproject." : "Save failed: " + result.error;
	return result.ok;
}

void GameExportPanel::Draw(const EditorDrawContext){
	if(!s_open){
		m_loaded = false;
		return;
	}
	if(!m_loaded) Load();
	ImGui::SetNextWindowSize(ImVec2(620.0f, 520.0f), ImGuiCond_FirstUseEver);
	if(!ImGui::Begin("Export Game", &s_open)){
		ImGui::End();
		return;
	}
	if(!project::HasProject()){
		ImGui::TextWrapped("Projectを開いていません。書き出しは Hub などで作った Project から行います。");
		ImGui::End();
		return;
	}

	const bool running = m_job && m_job->Running();
	ImGui::BeginDisabled(running);
	ImGui::Text("%s", m_manifest.name.c_str());
	ImGui::InputText("Start Scene", &m_manifest.startScene);
	ImGui::InputText("Version", &m_manifest.game.version);
	ImGui::InputText("Company", &m_manifest.game.company);
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("セーブデータの場所 %%APPDATA%%/<Company>/<Project> に使う。発売後は変えないこと");
	int appId = static_cast<int>(m_manifest.game.steamAppId);
	if(ImGui::InputInt("Steam App ID", &appId, 0)) m_manifest.game.steamAppId = appId > 0 ? static_cast<uint32_t>(appId) : 0;
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("0 = Steam を使わない。使うときは Steamworks SDK の steam_api64.dll を Project のフォルダに置く");
	ImGui::InputText("Icon (.ico)", &m_manifest.game.icon);
	ImGui::InputText("Output", &m_output);
	ImGui::Checkbox("Check that the exported game starts", &m_check);

	const bool changed = m_manifest.game != project::ActiveManifest().game || m_manifest.startScene != project::ActiveManifest().startScene;
	ImGui::BeginDisabled(!changed);
	if(ImGui::Button("Save")) Save();
	ImGui::EndDisabled();
	ImGui::SameLine();
	if(ImGui::Button("Export") && (!changed || Save())){
		gameexport::Options options;
		options.output = project::PathFromEngineString(m_output);
		options.check = m_check;
		std::string error;
		m_job = gameexport::StartGameExport(options, &error);
		m_message = error;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::TextDisabled("Scene は先に保存しておくこと");
	if(!m_message.empty()) ImGui::TextWrapped("%s", m_message.c_str());

	if(m_job){
		ImGui::Separator();
		std::lock_guard lock(m_job->mutex);
		if(m_job->state == "running") ImGui::Text("Exporting...");
		else if(m_job->state == "succeeded"){
			ImGui::Text("Done.");
			ImGui::SameLine();
			if(ImGui::Button("Open Folder") && !m_job->artifacts.empty()){
				const std::wstring folder = project::PathFromEngineString(m_job->artifacts.front()).parent_path().wstring();
				ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			}
		} else ImGui::TextWrapped("Failed: %s", m_job->error.c_str());
		if(ImGui::BeginChild("Log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)){
			for(const std::string& line : m_job->lines) ImGui::TextUnformatted(line.c_str());
			if(ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) ImGui::SetScrollHereY(1.0f);
		}
		ImGui::EndChild();
	}
	ImGui::End();
}
