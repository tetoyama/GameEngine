// =======================================================================
//
// HubBuildPanel.cpp
//
// Engines 画面の "Build from source": エンジンをビルドして、出来た GameEngine.exe を登録する。
//
// =======================================================================
#include "HubApp.h"

#include "HubText.h"
#include "HubWidgets.h"

#include "imgui.h"

#include <algorithm>

namespace hub {

namespace {

std::string Duration(double seconds) {
	const int total = static_cast<int>(seconds);
	char text[32] = {};
	if(total >= 60) std::snprintf(text, sizeof(text), "%d min %02d s", total / 60, total % 60);
	else std::snprintf(text, sizeof(text), "%d s", total);
	return text;
}

} // namespace

// 前に選んだものが使えなければ、登録済みエンジンの Engine Root、Hub の置き場所の親の順で探す。
void HubApp::DetectSourceRoot() {
	if(IsEngineSourceRoot(settings_.sourceRoot)) return;
	settings_.sourceRoot.clear();
	for(const auto& engine : settings_.engines){
		if(const std::filesystem::path root = EffectiveEngineRoot(engine); IsEngineSourceRoot(root)){
			settings_.sourceRoot = root;
			return;
		}
	}
	for(std::filesystem::path current = CurrentExecutablePath().parent_path(); current.has_relative_path(); current = current.parent_path()){
		if(IsEngineSourceRoot(current)){
			settings_.sourceRoot = current;
			return;
		}
	}
}

void HubApp::StartEngineBuild(bool rebuild) {
	std::string error;
	const std::filesystem::path log = settingsFile_.parent_path() / L"Logs" / (L"build-" + Widen(settings_.buildConfiguration) + L".log");
	if(!engineBuild_.Start(settings_.sourceRoot, settings_.buildConfiguration, rebuild, log, &error)){
		SetStatus(error, true);
		return;
	}
	Save();
	SetStatus("Building the engine (" + settings_.buildConfiguration + ")…");
}

void HubApp::BuildEngine(const std::string& configuration) {
	screen_ = Screen::Engines;
	settings_.buildConfiguration = configuration == "Debug" ? "Debug" : "Release";
	DetectSourceRoot();
	StartEngineBuild(false);
}

void HubApp::PollEngineBuild() {
	if(!engineBuild_.Poll()) return;
	if(engineBuild_.CurrentState() != EngineBuild::State::Succeeded){
		SetStatus(engineBuild_.CurrentState() == EngineBuild::State::Cancelled ? "Engine build cancelled" : "Engine build failed: " + engineBuild_.Message(),
			engineBuild_.CurrentState() != EngineBuild::State::Cancelled);
		return;
	}
	EngineInstall engine;
	engine.exePath = EngineOutputPath(engineBuild_.Root(), engineBuild_.Configuration());
	engine.label = "GameEngine (" + engineBuild_.Configuration() + ")";
	const bool added = settings_.AddEngine(engine);
	if(added) Save();
	SetStatus("Engine built in " + Duration(engineBuild_.Seconds()) + (added ? " and registered: " : ": ") + PathToUtf8(engine.exePath));
}

void HubApp::DrawBuildPanel() {
	if(!engineBuild_.Running()) DetectSourceRoot();

	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.13f, 0.14f, 0.165f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 12));
	ImGui::BeginChild("##build", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);

	const bool running = engineBuild_.Running();
	ImGui::TextUnformatted("Build from source");
	ImGui::SameLine();
	DimText(settings_.sourceRoot.empty() ? "Choose the folder that contains GameEngine.sln." : PathToUtf8(settings_.sourceRoot));
	ImGui::SameLine();
	ImGui::BeginDisabled(running);
	if(ImGui::SmallButton("Change…")){
		if(auto folder = PickFolder(window_, L"Select the engine source folder (contains GameEngine.sln)", settings_.sourceRoot)){
			if(IsEngineSourceRoot(*folder)){
				settings_.sourceRoot = *folder;
				Save();
			} else {
				SetStatus(PathToUtf8(*folder) + " has no GameEngine.sln", true);
			}
		}
	}

	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
	if(ImGui::BeginCombo("##configuration", settings_.buildConfiguration.c_str())){
		if(ImGui::Selectable("Release", settings_.buildConfiguration == "Release")) settings_.buildConfiguration = "Release";
		ImGui::SetItemTooltip("Fast. Use it to make and play games.");
		if(ImGui::Selectable("Debug", settings_.buildConfiguration == "Debug")) settings_.buildConfiguration = "Debug";
		ImGui::SetItemTooltip("Slow, with extra checks. Use it to work on the engine itself.");
		ImGui::EndCombo();
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(settings_.sourceRoot.empty());
	if(PrimaryButton("Build")) StartEngineBuild(false);
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
		ImGui::SetTooltip("Builds GameEngine.exe and Script.dll with MSBuild (only what changed).");
	}
	ImGui::SameLine();
	if(ImGui::Button("Rebuild all")) StartEngineBuild(true);
	ImGui::SetItemTooltip("Deletes the intermediate files and builds everything again.");
	ImGui::EndDisabled();
	ImGui::EndDisabled();
	if(running){
		ImGui::SameLine();
		if(ImGui::Button("Cancel")) engineBuild_.Cancel();
	}
	if(engineBuild_.CurrentState() != EngineBuild::State::Idle){
		ImGui::SameLine();
		if(ImGui::Button("Open log")) OpenWithShell(engineBuild_.LogFile());
	}

	switch(engineBuild_.CurrentState()){
		case EngineBuild::State::Idle:
			break;
		case EngineBuild::State::Running:{
			std::string text = Duration(engineBuild_.Seconds()) + " · " + std::to_string(engineBuild_.CompiledFiles());
			float fraction = -static_cast<float>(ImGui::GetTime()); // 量が分からないときは動くだけのバー
			if(engineBuild_.TotalFiles() > 0){
				fraction = (std::min)(static_cast<float>(engineBuild_.CompiledFiles()) / static_cast<float>(engineBuild_.TotalFiles()), 0.99f);
				text += " / " + std::to_string(engineBuild_.TotalFiles());
			}
			text += " files compiled";
			ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), "");
			DimText(text + (engineBuild_.LastLine().empty() ? "" : "   " + engineBuild_.LastLine()));
			break;
		}
		case EngineBuild::State::Succeeded:
			ImGui::TextColored(kTextOk, "%s built in %s (%d files compiled)", engineBuild_.Configuration().c_str(),
				Duration(engineBuild_.Seconds()).c_str(), engineBuild_.CompiledFiles());
			break;
		case EngineBuild::State::Failed:
		case EngineBuild::State::Cancelled:
			ColoredWrapped(engineBuild_.CurrentState() == EngineBuild::State::Failed ? kTextError : kTextWarn, engineBuild_.Message());
			break;
	}
	if(!engineBuild_.Errors().empty()){
		ImGui::BeginChild("##errors", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 6.0f), ImGuiChildFlags_Borders);
		for(const std::string& error : engineBuild_.Errors()) ColoredWrapped(kTextError, error);
		ImGui::EndChild();
		if(ImGui::SmallButton("Copy errors")){
			std::string text;
			for(const std::string& error : engineBuild_.Errors()) text += error + "\n";
			ImGui::SetClipboardText(text.c_str());
		}
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
	ImGui::Dummy(ImVec2(0, 8));
}

} // namespace hub
