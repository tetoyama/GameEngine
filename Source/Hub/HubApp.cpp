// =======================================================================
//
// HubApp.cpp
//
// =======================================================================
#include "HubApp.h"

#include "HubText.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <set>

namespace hub {

namespace {

constexpr ImVec4 kAccent      = ImVec4(0.33f, 0.58f, 0.98f, 1.00f);
constexpr ImVec4 kTextDim     = ImVec4(0.58f, 0.61f, 0.67f, 1.00f);
constexpr ImVec4 kTextWarn    = ImVec4(0.98f, 0.76f, 0.35f, 1.00f);
constexpr ImVec4 kTextError   = ImVec4(0.98f, 0.45f, 0.45f, 1.00f);
constexpr ImVec4 kTextOk      = ImVec4(0.45f, 0.85f, 0.55f, 1.00f);
constexpr ImVec4 kBadgeCore   = ImVec4(0.45f, 0.35f, 0.75f, 1.00f);
constexpr ImVec4 kBadgeReq    = ImVec4(0.62f, 0.30f, 0.30f, 1.00f);
constexpr ImVec4 kBadgeCap    = ImVec4(0.20f, 0.36f, 0.48f, 1.00f);

void Badge(const char* text, ImVec4 color) {
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImVec2 padding(6.0f, 1.0f);
	const ImVec2 textSize = ImGui::CalcTextSize(text);
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const ImVec2 size(textSize.x + padding.x * 2.0f, textSize.y + padding.y * 2.0f);
	draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::GetColorU32(color), size.y * 0.5f);
	draw->AddText(ImVec2(pos.x + padding.x, pos.y + padding.y), IM_COL32(240, 240, 245, 255), text);
	ImGui::Dummy(size);
}

void DimText(const std::string& text) {
	ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
	ImGui::TextUnformatted(text.c_str());
	ImGui::PopStyleColor();
}

void ColoredWrapped(ImVec4 color, const std::string& text) {
	ImGui::PushStyleColor(ImGuiCol_Text, color);
	ImGui::TextWrapped("%s", text.c_str());
	ImGui::PopStyleColor();
}

bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0)) {
	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.45f, 0.85f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.54f, 0.95f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.18f, 0.38f, 0.75f, 1.0f));
	const bool pressed = ImGui::Button(label, size);
	ImGui::PopStyleColor(3);
	return pressed;
}

std::string Join(const std::vector<std::string>& items, const char* separator = ", ") {
	std::string result;
	for(size_t i = 0; i < items.size(); ++i){
		if(i) result += separator;
		result += items[i];
	}
	return result;
}

int CategoryOrder(const std::string& category) {
	if(category == "Core") return 0;
	if(category == "Feature") return 1;
	if(category == "Editor") return 2;
	if(category == "Game") return 3;
	return 4;
}

std::string EngineDisplayName(const EngineInstall& engine) {
	if(!engine.label.empty()) return engine.label;
	return PathToUtf8(engine.exePath.parent_path().filename()) + " / " + PathToUtf8(engine.exePath.filename());
}

} // namespace

// ======================================================================= setup

HubApp::HubApp(HWND window, std::filesystem::path settingsFile)
	: window_(window)
	, settingsFile_(std::move(settingsFile))
	, catalogs_(settingsFile_.parent_path() / L"Catalogs") {
	std::string error;
	if(!LoadSettings(settingsFile_, settings_, &error)){
		SetStatus(error + " — starting with empty settings", true);
	}
	if(settings_.engines.empty()) AutoDetectEngines();
	modulesEngine_ = settings_.defaultEngine;
	RefreshProjectRows();
}

HubApp::~HubApp() {
	// 順番待ち中の Quick check は中断する (実行中なら Engine の自動終了を待つ)。
	if(quickCheck_.phase){
		int expected = static_cast<int>(QuickCheckPhase::Queued);
		quickCheck_.phase->compare_exchange_strong(expected, static_cast<int>(QuickCheckPhase::Cancelled));
	}
	if(quickCheck_.pending.valid()) quickCheck_.pending.wait();
}

std::filesystem::path HubApp::PreferredEngineRoot() const {
	if(const EngineInstall* engine = settings_.DefaultEngine()) return EffectiveEngineRoot(*engine);
	return {};
}

void HubApp::AutoDetectEngines() {
	int added = 0;
	for(const auto& candidate : DetectEngineCandidates(CurrentExecutablePath())){
		EngineInstall engine;
		engine.exePath = candidate;
		const std::string config = PathToUtf8(candidate.parent_path().filename());
		engine.label = (config == "Debug" || config == "Release") ? "GameEngine (" + config + ")" : "GameEngine";
		if(settings_.AddEngine(engine)) ++added;
	}
	if(added > 0){
		Save();
		SetStatus("Registered " + std::to_string(added) + " engine install(s) found next to the Hub");
	}
}

void HubApp::Save() {
	std::string error;
	if(!SaveSettings(settings_, settingsFile_, &error)) SetStatus(error, true);
}

void HubApp::SetStatus(std::string message, bool error) {
	statusMessage_ = std::move(message);
	statusIsError_ = error;
	statusTime_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

void HubApp::RefreshProjectRows() {
	rows_.clear();
	for(const auto& project : settings_.recentProjects){
		ProjectRow row;
		row.root = project.root;
		row.summary = LoadProjectSummary(project.root);
		rows_.push_back(std::move(row));
	}
}

HubApp::ProjectRow* HubApp::FindRow(const std::filesystem::path& root) {
	for(auto& row : rows_){
		if(SamePath(row.root, root)) return &row;
	}
	return nullptr;
}

const EngineInstall* HubApp::ActiveEngine() const {
	return settings_.DefaultEngine();
}

// ======================================================================= actions

void HubApp::OpenProject(const std::filesystem::path& root) {
	const EngineInstall* engine = ActiveEngine();
	if(!engine){
		SetStatus("No engine registered. Add GameEngine.exe on the Engines screen first.", true);
		screen_ = Screen::Engines;
		return;
	}
	std::string error;
	if(!LaunchEngine(*engine, root, &error, settings_.launchInBackground)){
		SetStatus(error, true);
		return;
	}
	ProjectSummary summary = LoadProjectSummary(root);
	RecentProject& recent = settings_.UpsertProject(root, summary.name);
	recent.lastOpened = NowUnixSeconds();
	// 最近開いたものを先頭へ。
	std::stable_sort(settings_.recentProjects.begin(), settings_.recentProjects.end(),
		[](const RecentProject& a, const RecentProject& b) { return a.lastOpened > b.lastOpened; });
	Save();
	RefreshProjectRows();
	SetStatus("Launched " + EngineDisplayName(*engine) + " with --project \"" + PathToUtf8(root) + "\"" +
		(settings_.launchInBackground ? " --background" : ""));
}

void HubApp::AddExistingProject() {
	auto folder = PickFolder(window_, L"Select a project folder (must contain Project.geproject)", settings_.lastProjectLocation);
	if(!folder) return;
	if(!project::IsProjectDirectory(*folder)){
		SetStatus("Not a project: " + PathToUtf8(*folder) + " has no Project.geproject", true);
		return;
	}
	const ProjectSummary summary = LoadProjectSummary(*folder);
	if(!summary.exists){
		SetStatus("Cannot read Project.geproject: " + summary.error, true);
		return;
	}
	const bool known = settings_.FindProject(*folder) != nullptr;
	settings_.UpsertProject(*folder, summary.name);
	settings_.lastProjectLocation = folder->parent_path();
	Save();
	RefreshProjectRows();
	selectedProject_ = *folder;
	SetStatus(known ? "Project already in the list: " + summary.name : "Added project " + summary.name);
}

void HubApp::RemoveProject(const std::filesystem::path& root) {
	settings_.RemoveProject(root);
	Save();
	RefreshProjectRows();
	if(SamePath(selectedProject_, root)) selectedProject_.clear();
	if(SamePath(modulesProject_, root)){
		modulesProject_.clear();
		modulesManifest_.reset();
	}
	SetStatus("Removed from list (files were not deleted): " + PathToUtf8(root));
}

void HubApp::AddEngineFromFile() {
	auto file = PickFile(window_, L"Select GameEngine.exe", L"Executable", L"*.exe");
	if(!file) return;
	EngineInstall engine;
	engine.exePath = *file;
	engine.label = PathToUtf8(file->stem());
	const std::string config = PathToUtf8(file->parent_path().filename());
	if(config == "Debug" || config == "Release") engine.label += " (" + config + ")";
	if(!settings_.AddEngine(engine)){
		SetStatus("Engine already registered", true);
		return;
	}
	Save();
	SetStatus("Registered engine " + PathToUtf8(*file));
}

void HubApp::SelectProjectForModules(const std::filesystem::path& root) {
	modulesProject_ = root;
	modulesManifest_.reset();
	modulesError_.clear();
	if(root.empty()) return;
	std::string error;
	auto manifest = project::LoadManifest(project::ManifestPathFor(root), &error);
	if(manifest) modulesManifest_ = std::move(*manifest);
	else modulesError_ = error;
}

bool HubApp::SaveModulesManifest(const std::string& summary) {
	if(!modulesManifest_) return false;
	const project::ManifestResult result = project::SaveManifest(*modulesManifest_, project::ManifestPathFor(modulesProject_));
	if(!result.ok){
		SetStatus("Failed to save Project.geproject: " + result.error, true);
		return false;
	}
	if(ProjectRow* row = FindRow(modulesProject_)) row->summary = LoadProjectSummary(modulesProject_);
	SetStatus(summary);
	return true;
}

void HubApp::ApplyModuleToggle(const std::string& id, bool enable) {
	const EngineInstall* engine = settings_.FindEngine(modulesEngine_);
	if(!engine || !modulesManifest_) return;
	const CatalogEntry& entry = catalogs_.Request(*engine);
	if(entry.state != CatalogState::Ready) return;
	const ModuleCatalog& catalog = entry.catalog;

	if(enable){
		const ModuleChange change = EnableModule(catalog, *modulesManifest_, id);
		if(!change.ok){
			SetStatus(change.error, true);
			return;
		}
		std::vector<std::string> extra(change.changed.begin(), change.changed.end());
		std::erase(extra, id);
		std::string message = "Enabled " + id;
		if(!extra.empty()) message += " (+ dependencies: " + Join(extra) + ")";
		SaveModulesManifest(message);
		return;
	}

	const std::vector<std::string> dependents = CollectEnabledDependents(catalog, *modulesManifest_, id);
	if(!dependents.empty()){
		pendingDisableId_ = id;
		pendingDependents_ = dependents;
		openDisableConfirm_ = true;
		return;
	}
	const ModuleChange change = DisableModuleAndDependents(catalog, *modulesManifest_, id);
	if(!change.ok){
		SetStatus(change.error, true);
		return;
	}
	SaveModulesManifest("Disabled " + id);
}

void HubApp::OpenModulesFor(const std::filesystem::path& projectRoot) {
	if(!project::IsProjectDirectory(projectRoot)){
		SetStatus("Not a project: " + PathToUtf8(projectRoot), true);
		return;
	}
	const ProjectSummary summary = LoadProjectSummary(projectRoot);
	if(!settings_.FindProject(projectRoot)){
		settings_.UpsertProject(projectRoot, summary.name);
		Save();
		RefreshProjectRows();
	}
	selectedProject_ = projectRoot;
	SelectProjectForModules(projectRoot);
	screen_ = Screen::Modules;
}

// ======================================================================= frame

void HubApp::Draw() {
	catalogs_.Poll();
	PollQuickCheck();

	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->WorkPos);
	ImGui::SetNextWindowSize(viewport->WorkSize);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
	ImGui::Begin("##HubRoot", nullptr, flags);
	ImGui::PopStyleVar(3);

	const float sidebarWidth = ImGui::GetFontSize() * 13.0f;
	const float statusHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 2.0f;

	DrawSidebar(sidebarWidth);
	ImGui::SameLine(0, 0);

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24, 20));
	ImGui::BeginChild("##Content", ImVec2(0, -statusHeight), ImGuiChildFlags_AlwaysUseWindowPadding);
	switch(screen_){
		case Screen::Projects: DrawProjectsScreen(); break;
		case Screen::Modules:  DrawModulesScreen(); break;
		case Screen::Engines:  DrawEnginesScreen(); break;
	}
	DrawNewProjectDialog();
	DrawDisableConfirmDialog();
	ImGui::EndChild();
	ImGui::PopStyleVar();

	DrawStatusBar();
	ImGui::End();
}

void HubApp::Heading(const char* text) {
	ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.55f);
	ImGui::TextUnformatted(text);
	ImGui::PopFont();
}

void HubApp::DrawSidebar(float width) {
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.075f, 0.08f, 0.095f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 18));
	ImGui::BeginChild("##Sidebar", ImVec2(width, 0), ImGuiChildFlags_AlwaysUseWindowPadding);

	ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.45f);
	ImGui::TextColored(kAccent, "GameEngine");
	ImGui::PopFont();
	DimText("Hub");
	ImGui::Dummy(ImVec2(0, 14));

	auto navItem = [&](const char* label, Screen screen) {
		const bool active = screen_ == screen;
		ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.20f, 0.30f, 0.48f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.17f, 0.20f, 0.27f, 1.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
		if(ImGui::Selectable(label, active, 0, ImVec2(0, ImGui::GetFrameHeight() * 1.25f))){
			screen_ = screen;
			if(screen == Screen::Modules && modulesProject_.empty() && !selectedProject_.empty()){
				SelectProjectForModules(selectedProject_);
			}
		}
		ImGui::PopStyleVar();
		ImGui::PopStyleColor(2);
	};
	navItem("  Projects", Screen::Projects);
	navItem("  Modules", Screen::Modules);
	navItem("  Engines", Screen::Engines);

	// 下部: 既定Engine
	const float bottom = ImGui::GetWindowHeight() - ImGui::GetTextLineHeightWithSpacing() * 3.5f;
	if(ImGui::GetCursorPosY() < bottom) ImGui::SetCursorPosY(bottom);
	ImGui::Separator();
	DimText("Default engine");
	if(const EngineInstall* engine = settings_.DefaultEngine()){
		ImGui::TextWrapped("%s", EngineDisplayName(*engine).c_str());
	} else {
		ImGui::TextColored(kTextWarn, "(none)");
	}

	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
}

void HubApp::DrawStatusBar() {
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.065f, 0.07f, 0.08f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 4));
	ImGui::BeginChild("##Status", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
	ImGui::AlignTextToFramePadding();
	if(statusMessage_.empty()){
		DimText("Ready");
	} else {
		ImGui::PushStyleColor(ImGuiCol_Text, statusIsError_ ? kTextError : ImVec4(0.80f, 0.83f, 0.88f, 1.0f));
		ImGui::TextUnformatted(statusMessage_.c_str());
		ImGui::PopStyleColor();
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
}

void HubApp::DrawEngineCombo(const char* label, std::filesystem::path& selection, float width) {
	const EngineInstall* current = settings_.FindEngine(selection);
	if(!current) current = settings_.DefaultEngine();
	const std::string preview = current ? EngineDisplayName(*current) : std::string("(no engine)");
	ImGui::SetNextItemWidth(width);
	if(ImGui::BeginCombo(label, preview.c_str())){
		for(const auto& engine : settings_.engines){
			const bool selected = current && SamePath(current->exePath, engine.exePath);
			ImGui::PushID(PathToUtf8(engine.exePath).c_str());
			if(ImGui::Selectable(EngineDisplayName(engine).c_str(), selected)) selection = engine.exePath;
			if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", PathToUtf8(engine.exePath).c_str());
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
}

// ======================================================================= projects

void HubApp::DrawProjectsScreen() {
	Heading("Projects");
	ImGui::Dummy(ImVec2(0, 4));

	// ツールバー
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
	ImGui::InputTextWithHint("##search", "Search projects…", &search_);
	ImGui::SameLine();
	if(PrimaryButton("+ New Project")){
		openNewProject_ = true;
		newName_ = "NewProject";
		newLocation_ = PathToUtf8(settings_.lastProjectLocation);
		newEngine_ = settings_.DefaultEngine() ? settings_.DefaultEngine()->exePath : std::filesystem::path{};
		newTemplateIndex_ = 0;
		newError_.clear();
	}
	ImGui::SameLine();
	if(ImGui::Button("Add Existing…")) AddExistingProject();
	ImGui::SameLine();
	if(ImGui::Button("Refresh")) RefreshProjectRows();

	ImGui::SameLine();
	const float comboWidth = ImGui::GetFontSize() * 14.0f;
	const float labelWidth = ImGui::CalcTextSize("Engine").x + ImGui::GetStyle().ItemInnerSpacing.x;
	const float right = ImGui::GetContentRegionMax().x - comboWidth - labelWidth;
	if(right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
	std::filesystem::path engineSelection = settings_.defaultEngine;
	DrawEngineCombo("Engine", engineSelection, comboWidth);
	if(!SamePath(engineSelection, settings_.defaultEngine) && !engineSelection.empty()){
		settings_.defaultEngine = engineSelection;
		Save();
	}

	ImGui::Dummy(ImVec2(0, 6));

	if(rows_.empty()){
		ImGui::Dummy(ImVec2(0, 30));
		DimText("No projects yet. Create a new project or add an existing folder that contains Project.geproject.");
		return;
	}

	const float actionsHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetStyle().ItemSpacing.y * 3.0f + 2.0f;
	const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX;
	if(ImGui::BeginTable("##projects", 4, tableFlags, ImVec2(0, -actionsHeight))){
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.2f);
		ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch, 2.6f);
		ImGui::TableSetupColumn("Engine", ImGuiTableColumnFlags_WidthStretch, 0.6f);
		ImGui::TableSetupColumn("Last Opened", ImGuiTableColumnFlags_WidthStretch, 0.9f);
		ImGui::TableHeadersRow();

		std::filesystem::path openRequest;
		std::filesystem::path removeRequest;
		for(size_t i = 0; i < rows_.size(); ++i){
			const ProjectRow& row = rows_[i];
			const RecentProject* recent = settings_.FindProject(row.root);
			const std::string name = row.summary.exists ? row.summary.name : (recent ? recent->name : std::string{});
			const std::string path = PathToUtf8(row.root);
			if(!ContainsInsensitive(name, search_) && !ContainsInsensitive(path, search_)) continue;

			ImGui::PushID(static_cast<int>(i));
			ImGui::TableNextRow(0, ImGui::GetFrameHeight() * 1.3f);
			ImGui::TableSetColumnIndex(0);
			const bool selected = SamePath(selectedProject_, row.root);
			ImGui::AlignTextToFramePadding();
			if(!row.summary.exists) ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
			if(ImGui::Selectable(name.empty() ? "(unnamed)" : name.c_str(), selected,
				ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, ImGui::GetFrameHeight()))){
				selectedProject_ = row.root;
				if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && row.summary.exists) openRequest = row.root;
			}
			if(!row.summary.exists) ImGui::PopStyleColor();
			if(ImGui::BeginPopupContextItem("##rowmenu")){
				selectedProject_ = row.root;
				if(ImGui::MenuItem("Open", nullptr, false, row.summary.exists)) openRequest = row.root;
				if(ImGui::MenuItem("Modules…", nullptr, false, row.summary.exists)){
					SelectProjectForModules(row.root);
					screen_ = Screen::Modules;
				}
				if(ImGui::MenuItem("Reveal in Explorer")) RevealInExplorer(row.root);
				ImGui::Separator();
				if(ImGui::MenuItem("Remove from list")) removeRequest = row.root;
				ImGui::EndPopup();
			}

			ImGui::TableSetColumnIndex(1);
			ImGui::AlignTextToFramePadding();
			DimText(path);
			if(!row.summary.exists){
				ImGui::SameLine();
				ImGui::TextColored(kTextError, "(missing: %s)", row.summary.error.c_str());
			}

			ImGui::TableSetColumnIndex(2);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(row.summary.engineVersion.empty() ? "—" : row.summary.engineVersion.c_str());

			ImGui::TableSetColumnIndex(3);
			ImGui::AlignTextToFramePadding();
			DimText(FormatTimestamp(recent ? recent->lastOpened : 0));
			ImGui::PopID();
		}
		ImGui::EndTable();
		if(!openRequest.empty()) OpenProject(openRequest);
		if(!removeRequest.empty()) RemoveProject(removeRequest);
	}

	// 選択中Projectの操作
	ImGui::Dummy(ImVec2(0, 2));
	ProjectRow* selected = selectedProject_.empty() ? nullptr : FindRow(selectedProject_);
	ImGui::BeginDisabled(!selected || !selected->summary.exists);
	if(PrimaryButton("Open")) OpenProject(selected->root);
	ImGui::SameLine();
	if(ImGui::Button("Modules…")){
		SelectProjectForModules(selected->root);
		screen_ = Screen::Modules;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	const bool checkRunning = quickCheck_.pending.valid();
	ImGui::BeginDisabled(!selected || !selected->summary.exists || checkRunning);
	if(ImGui::Button("Quick check")) StartQuickCheck(selected->root);
	ImGui::EndDisabled();
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
		ImGui::SetTooltip("Runs the engine hidden for 10 s (--hidden --quit-after-seconds 10)\n"
			"after waiting its turn in the machine-wide verify queue. Exit code 0 = OK.");
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(!selected);
	if(ImGui::Button("Reveal in Explorer")) RevealInExplorer(selected->root);
	ImGui::SameLine();
	if(ImGui::Button("Remove from List")) RemoveProject(selected->root);
	ImGui::EndDisabled();
	DrawLaunchOptions();
}

void HubApp::DrawLaunchOptions() {
	ImGui::Dummy(ImVec2(0, 2));
	DimText("Launch options");
	ImGui::SameLine(0, 16);
	if(ImGui::Checkbox("Background (don't steal focus)", &settings_.launchInBackground)) Save();
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Open passes --background to the engine.");

	if(!quickCheck_.pending.valid() && !quickCheck_.result) return;
	ImGui::SameLine(0, 24);
	const std::string target = quickCheck_.projectName.empty() ? PathToUtf8(quickCheck_.root.filename()) : quickCheck_.projectName;
	if(quickCheck_.pending.valid()){
		const auto phase = static_cast<QuickCheckPhase>(quickCheck_.phase->load());
		const int elapsed = static_cast<int>(ImGui::GetTime() - quickCheck_.startedAt);
		ImGui::TextColored(kAccent, "%s %s… %d s", phase == QuickCheckPhase::Queued ? "Waiting in verify queue:" : "Quick check running:",
			target.c_str(), elapsed);
		return;
	}
	const QuickCheckResult& result = *quickCheck_.result;
	char text[256] = {};
	if(!result.started && !result.queueTimedOut){
		std::snprintf(text, sizeof(text), "Quick check %s: could not start (%s)", target.c_str(), result.error.c_str());
	} else if(result.queueTimedOut){
		std::snprintf(text, sizeof(text), "Quick check %s: verify queue wait timed out after %.0f s", target.c_str(), result.queueSeconds);
	} else if(result.timedOut){
		std::snprintf(text, sizeof(text), "Quick check %s: TIMEOUT (killed after %.1f s, exit %u)", target.c_str(), result.runSeconds, result.exitCode);
	} else {
		std::snprintf(text, sizeof(text), "Quick check %s: %s  exit=%u (0x%08X)  run %.1f s  queue %.1f s", target.c_str(),
			result.Ok() ? "OK" : "FAILED", result.exitCode, result.exitCode, result.runSeconds, result.queueSeconds);
	}
	ImGui::TextColored(result.Ok() ? kTextOk : kTextError, "%s", text);
}

void HubApp::StartQuickCheck(const std::filesystem::path& root) {
	if(quickCheck_.pending.valid()) return;
	const EngineInstall* engine = ActiveEngine();
	if(!engine){
		SetStatus("No engine registered. Add GameEngine.exe on the Engines screen first.", true);
		return;
	}
	quickCheck_.root = root;
	const ProjectRow* row = FindRow(root);
	quickCheck_.projectName = row ? row->summary.name : std::string{};
	quickCheck_.result.reset();
	quickCheck_.phase = std::make_shared<std::atomic<int>>(static_cast<int>(QuickCheckPhase::Queued));
	quickCheck_.startedAt = ImGui::GetTime();
	const EngineInstall engineCopy = *engine;
	auto phase = quickCheck_.phase;
	quickCheck_.pending = std::async(std::launch::async, [engineCopy, root, phase]() {
		return RunQuickCheck(engineCopy, root, 10.0, 180000, 1800000, phase.get());
	});
	SetStatus("Quick check queued for " + PathToUtf8(root));
}

void HubApp::PollQuickCheck() {
	if(!quickCheck_.pending.valid()) return;
	if(quickCheck_.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	quickCheck_.result = quickCheck_.pending.get();
	const QuickCheckResult& result = *quickCheck_.result;
	if(result.Ok()) SetStatus("Quick check OK (" + std::to_string(static_cast<int>(result.runSeconds + 0.5)) + " s)");
	else SetStatus("Quick check failed: exit " + std::to_string(result.exitCode) + (result.error.empty() ? "" : " — " + result.error), true);
}

void HubApp::DrawNewProjectDialog() {
	if(openNewProject_){
		ImGui::OpenPopup("New Project");
		openNewProject_ = false;
	}
	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36.0f, 0), ImGuiCond_Appearing);
	if(!ImGui::BeginPopupModal("New Project", nullptr, 0)) return;

	const float fieldWidth = -ImGui::GetFontSize() * 6.0f;

	ImGui::TextUnformatted("Name");
	ImGui::SetNextItemWidth(fieldWidth);
	if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
	ImGui::InputText("##name", &newName_);

	ImGui::TextUnformatted("Location");
	ImGui::SetNextItemWidth(fieldWidth);
	ImGui::InputTextWithHint("##location", "Parent folder", &newLocation_);
	ImGui::SameLine();
	if(ImGui::Button("Browse…")){
		if(auto folder = PickFolder(window_, L"Project location", PathFromUtf8(newLocation_))){
			newLocation_ = PathToUtf8(*folder);
		}
	}

	ImGui::TextUnformatted("Engine");
	DrawEngineCombo("##engine", newEngine_, fieldWidth);
	const EngineInstall* engine = settings_.FindEngine(newEngine_);
	if(!engine) engine = settings_.DefaultEngine();

	// Template
	ImGui::TextUnformatted("Template");
	std::vector<ProjectTemplate> templates;
	if(engine) templates = ListTemplates(EffectiveEngineRoot(*engine));
	if(templates.empty()){
		ColoredWrapped(kTextDim, engine
			? "No templates in " + PathToUtf8(EffectiveEngineRoot(*engine) / L"Templates") + " — a minimal project (Asset/Scene/) will be created."
			: std::string("No engine selected — a minimal project (Asset/Scene/) will be created."));
	} else {
		newTemplateIndex_ = std::clamp(newTemplateIndex_, 0, static_cast<int>(templates.size()) - 1);
		ImGui::BeginChild("##templates", ImVec2(fieldWidth, ImGui::GetFrameHeight() * std::min<float>(4.5f, templates.size() + 0.5f)),
			ImGuiChildFlags_Borders);
		for(int i = 0; i < static_cast<int>(templates.size()); ++i){
			if(ImGui::Selectable(templates[i].name.c_str(), newTemplateIndex_ == i)) newTemplateIndex_ = i;
		}
		ImGui::EndChild();
	}

	// Modules (catalog)
	const CatalogEntry* catalogEntry = engine ? &catalogs_.Request(*engine) : nullptr;
	ImGui::Dummy(ImVec2(0, 4));
	if(!catalogEntry){
		DimText("Modules: no engine — module list will be empty");
	} else if(catalogEntry->state == CatalogState::Ready){
		int enabled = 0;
		for(const auto& module : catalogEntry->catalog.modules) enabled += (module.required || module.enabledByDefault) ? 1 : 0;
		ImGui::TextColored(kTextOk, "Modules: %d of %d enabled by default (engine %s)", enabled,
			static_cast<int>(catalogEntry->catalog.modules.size()), catalogEntry->catalog.engineVersion.c_str());
	} else if(catalogEntry->state == CatalogState::Loading){
		DimText("Modules: reading module catalog from the engine…");
	} else {
		ColoredWrapped(kTextWarn, "Module catalog unavailable — the project will be created without a module list (engine defaults apply).");
	}

	if(!newError_.empty()){
		ImGui::Dummy(ImVec2(0, 4));
		ColoredWrapped(kTextError, newError_);
	}

	const std::filesystem::path previewRoot = PathFromUtf8(newLocation_) / PathFromUtf8(newName_);
	ImGui::Dummy(ImVec2(0, 4));
	DimText("Will create: " + PathToUtf8(previewRoot));
	ImGui::Separator();

	const bool busy = catalogEntry && catalogEntry->state == CatalogState::Loading;
	ImGui::BeginDisabled(busy);
	if(PrimaryButton("Create", ImVec2(ImGui::GetFontSize() * 7.0f, 0))){
		CreateProjectRequest request;
		request.name = newName_;
		request.location = PathFromUtf8(newLocation_);
		if(!templates.empty()) request.templateDirectory = templates[newTemplateIndex_].directory;
		if(catalogEntry && catalogEntry->state == CatalogState::Ready){
			request.catalog = &catalogEntry->catalog;
			request.engineVersion = catalogEntry->catalog.engineVersion;
		}
		const CreateProjectResult result = CreateProject(request);
		if(result.ok){
			settings_.UpsertProject(result.root, newName_);
			settings_.lastProjectLocation = request.location;
			Save();
			RefreshProjectRows();
			selectedProject_ = result.root;
			SetStatus("Created " + PathToUtf8(result.root) + (result.notes.empty() ? "" : " — " + Join(result.notes, "; ")));
			ImGui::CloseCurrentPopup();
		} else {
			newError_ = result.error;
		}
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if(ImGui::Button("Cancel", ImVec2(ImGui::GetFontSize() * 7.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)){
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

// ======================================================================= modules

void HubApp::DrawCatalogStatus(const EngineInstall& engine, const CatalogEntry& entry) {
	switch(entry.state){
		case CatalogState::Ready:
			ImGui::TextColored(kTextOk, "Catalog ready");
			ImGui::SameLine();
			DimText("· engine " + (entry.catalog.engineVersion.empty() ? std::string("?") : entry.catalog.engineVersion) +
				" · " + std::to_string(entry.catalog.modules.size()) + " modules · " + entry.message);
			break;
		case CatalogState::Loading:
			ImGui::TextColored(kAccent, "Loading catalog…");
			ImGui::SameLine();
			DimText(entry.message);
			break;
		case CatalogState::Unavailable:
		case CatalogState::NotLoaded:
			ImGui::TextColored(kTextWarn, "Catalog unavailable");
			break;
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(entry.state == CatalogState::Loading);
	if(ImGui::SmallButton("Reload from engine")) catalogs_.Refresh(engine);
	ImGui::SameLine();
	if(ImGui::SmallButton("Load catalog file…")){
		if(auto file = PickFile(window_, L"Select a module catalog YAML", L"YAML", L"*.yaml;*.yml")){
			std::string error;
			if(catalogs_.ImportFromFile(engine, *file, &error)) SetStatus("Using module catalog " + PathToUtf8(*file));
			else SetStatus(error, true);
		}
	}
	ImGui::EndDisabled();
}

void HubApp::DrawModulesScreen() {
	Heading("Modules");
	ImGui::Dummy(ImVec2(0, 4));

	// Project選択
	const float comboWidth = ImGui::GetFontSize() * 16.0f;
	std::string preview = "(select a project)";
	if(ProjectRow* row = modulesProject_.empty() ? nullptr : FindRow(modulesProject_)){
		preview = row->summary.exists ? row->summary.name : PathToUtf8(row->root);
	} else if(!modulesProject_.empty()){
		preview = PathToUtf8(modulesProject_);
	}
	ImGui::SetNextItemWidth(comboWidth);
	if(ImGui::BeginCombo("Project", preview.c_str())){
		for(const auto& row : rows_){
			if(!row.summary.exists) continue;
			ImGui::PushID(PathToUtf8(row.root).c_str());
			if(ImGui::Selectable(row.summary.name.c_str(), SamePath(row.root, modulesProject_))) SelectProjectForModules(row.root);
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
	ImGui::SameLine(0, 24);
	DrawEngineCombo("Catalog from", modulesEngine_, comboWidth);
	ImGui::SameLine(0, 24);
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::InputTextWithHint("##modfilter", "Filter modules…", &moduleFilter_);

	const EngineInstall* engine = settings_.FindEngine(modulesEngine_);
	if(!engine) engine = settings_.DefaultEngine();
	if(engine) modulesEngine_ = engine->exePath;

	if(modulesProject_.empty()){
		ImGui::Dummy(ImVec2(0, 24));
		DimText("Select a project to edit which engine modules it uses.");
		return;
	}
	if(!modulesManifest_){
		ImGui::Dummy(ImVec2(0, 12));
		ColoredWrapped(kTextError, "Cannot read Project.geproject: " + modulesError_);
		if(ImGui::Button("Retry")) SelectProjectForModules(modulesProject_);
		return;
	}
	if(!engine){
		ImGui::Dummy(ImVec2(0, 12));
		ColoredWrapped(kTextWarn, "No engine registered. Add GameEngine.exe on the Engines screen to read its module catalog.");
		return;
	}

	ImGui::Dummy(ImVec2(0, 2));
	const CatalogEntry& entry = catalogs_.Request(*engine);
	DrawCatalogStatus(*engine, entry);
	ImGui::Separator();

	ImGui::BeginChild("##modulelist", ImVec2(0, 0), ImGuiChildFlags_None);

	if(entry.state == CatalogState::Loading){
		ImGui::Dummy(ImVec2(0, 20));
		DimText("Waiting for " + PathToUtf8(engine->exePath.filename()) + " --dump-module-catalog …");
		ImGui::EndChild();
		return;
	}

	if(entry.state != CatalogState::Ready){
		ImGui::Dummy(ImVec2(0, 12));
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.16f, 0.13f, 0.08f, 1.0f));
		ImGui::BeginChild("##unavailable", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::TextColored(kTextWarn, "Module catalog unavailable");
		ImGui::TextWrapped("%s", entry.message.c_str());
		ImGui::Spacing();
		DimText("Module toggles need the engine's catalog. Rebuild the engine with --dump-module-catalog support, "
			"or load a catalog YAML by hand with \"Load catalog file…\".");
		ImGui::EndChild();
		ImGui::PopStyleColor();

		ImGui::Dummy(ImVec2(0, 12));
		ImGui::TextUnformatted("Modules listed in Project.geproject");
		if(modulesManifest_->modules.empty()){
			DimText("(none — engine defaults apply)");
		}
		for(const auto& module : modulesManifest_->modules){
			ImGui::BulletText("%s", module.id.c_str());
			ImGui::SameLine();
			if(module.enabled) ImGui::TextColored(kTextOk, "enabled");
			else DimText("disabled");
		}
		ImGui::EndChild();
		return;
	}

	const ModuleCatalog& catalog = entry.catalog;
	for(const auto& warning : catalog.warnings) ColoredWrapped(kTextWarn, "! " + warning);

	// カテゴリ別
	std::vector<std::string> categories;
	for(const auto& module : catalog.modules){
		if(std::find(categories.begin(), categories.end(), module.category) == categories.end()) categories.push_back(module.category);
	}
	std::stable_sort(categories.begin(), categories.end(), [](const std::string& a, const std::string& b) {
		return CategoryOrder(a) < CategoryOrder(b);
	});

	std::string toggleId;
	bool toggleEnable = false;

	for(const auto& category : categories){
		int total = 0;
		int enabled = 0;
		for(const auto& module : catalog.modules){
			if(module.category != category) continue;
			++total;
			enabled += IsModuleEnabled(catalog, *modulesManifest_, module.id) ? 1 : 0;
		}
		const std::string header = category + "  (" + std::to_string(enabled) + "/" + std::to_string(total) + ")###" + category;
		ImGui::Dummy(ImVec2(0, 4));
		if(!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;

		for(const auto& module : catalog.modules){
			if(module.category != category) continue;
			if(!moduleFilter_.empty() && !ContainsInsensitive(module.displayName, moduleFilter_) &&
				!ContainsInsensitive(module.id, moduleFilter_) && !ContainsInsensitive(module.description, moduleFilter_)){
				bool capabilityMatch = false;
				for(const auto& capability : module.capabilities) capabilityMatch |= ContainsInsensitive(capability, moduleFilter_);
				if(!capabilityMatch) continue;
			}

			ImGui::PushID(module.id.c_str());
			const bool isEnabled = IsModuleEnabled(catalog, *modulesManifest_, module.id);
			const bool explicitEntry = modulesManifest_->FindModule(module.id) != nullptr;

			ImGui::Indent(8.0f);
			bool value = isEnabled;
			ImGui::BeginDisabled(module.required);
			if(ImGui::Checkbox("##enabled", &value)){
				toggleId = module.id;
				toggleEnable = value;
			}
			ImGui::EndDisabled();
			if(module.required && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
				ImGui::SetTooltip("Required modules are always enabled.");
			}
			ImGui::SameLine();
			ImGui::TextUnformatted(module.displayName.c_str());
			ImGui::SameLine();
			DimText(module.id + (module.version.empty() ? "" : "  v" + module.version));
			if(module.required){
				ImGui::SameLine();
				Badge("Required", kBadgeReq);
			} else if(!explicitEntry){
				ImGui::SameLine();
				Badge(module.enabledByDefault ? "default: on" : "default: off", ImVec4(0.25f, 0.27f, 0.32f, 1.0f));
			}

			ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
			if(!module.description.empty()){
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.76f, 0.78f, 0.82f, 1.0f));
				ImGui::TextWrapped("%s", module.description.c_str());
				ImGui::PopStyleColor();
			}
			if(!module.dependencies.empty()){
				DimText("Depends on:");
				for(const auto& dependency : module.dependencies){
					ImGui::SameLine();
					const CatalogModule* dependencyModule = catalog.Find(dependency);
					const bool dependencyEnabled = IsModuleEnabled(catalog, *modulesManifest_, dependency);
					const ImVec4 color = !dependencyModule ? kTextError : (dependencyEnabled ? kTextOk : kTextWarn);
					ImGui::TextColored(color, "%s", dependencyModule ? dependencyModule->displayName.c_str() : dependency.c_str());
					if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s", dependency.c_str(), !dependencyModule ? " (not in catalog)" : "");
				}
				if(isEnabled){
					bool broken = false;
					for(const auto& dependency : module.dependencies) broken |= !IsModuleEnabled(catalog, *modulesManifest_, dependency);
					if(broken){
						ImGui::SameLine();
						ImGui::TextColored(kTextError, "— missing dependency!");
					}
				}
			}
			if(!module.capabilities.empty()){
				DimText("Provides:");
				for(const auto& capability : module.capabilities){
					ImGui::SameLine();
					Badge(capability.c_str(), module.category == "Core" ? kBadgeCore : kBadgeCap);
				}
			}
			ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
			ImGui::Unindent(8.0f);
			ImGui::Dummy(ImVec2(0, 6));
			ImGui::PopID();
		}
	}

	// manifestにあるがcatalogに無いModule
	std::vector<const project::ModuleReference*> unknown;
	for(const auto& reference : modulesManifest_->modules){
		if(!catalog.Find(reference.id)) unknown.push_back(&reference);
	}
	if(!unknown.empty()){
		ImGui::Dummy(ImVec2(0, 4));
		if(ImGui::CollapsingHeader("Unknown to this engine", ImGuiTreeNodeFlags_DefaultOpen)){
			DimText("These modules are listed in Project.geproject but not in the engine's catalog.");
			std::string removeId;
			for(const auto* reference : unknown){
				ImGui::PushID(reference->id.c_str());
				ImGui::BulletText("%s (%s)", reference->id.c_str(), reference->enabled ? "enabled" : "disabled");
				ImGui::SameLine();
				if(ImGui::SmallButton("Remove entry")) removeId = reference->id;
				ImGui::PopID();
			}
			if(!removeId.empty()){
				std::erase_if(modulesManifest_->modules, [&](const project::ModuleReference& m) { return m.id == removeId; });
				SaveModulesManifest("Removed unknown module entry " + removeId);
			}
		}
	}

	ImGui::EndChild();

	if(!toggleId.empty()) ApplyModuleToggle(toggleId, toggleEnable);
}

void HubApp::DrawDisableConfirmDialog() {
	if(openDisableConfirm_){
		ImGui::OpenPopup("Disable module?");
		openDisableConfirm_ = false;
	}
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	if(!ImGui::BeginPopupModal("Disable module?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

	const EngineInstall* engine = settings_.FindEngine(modulesEngine_);
	const CatalogEntry* entry = engine ? &catalogs_.Request(*engine) : nullptr;
	auto nameOf = [&](const std::string& id) -> std::string {
		if(entry && entry->state == CatalogState::Ready){
			if(const CatalogModule* module = entry->catalog.Find(id)) return module->displayName;
		}
		return id;
	};

	ImGui::Text("%s is used by these enabled modules:", nameOf(pendingDisableId_).c_str());
	bool requiredDependent = false;
	for(const auto& dependent : pendingDependents_){
		const CatalogModule* module = (entry && entry->state == CatalogState::Ready) ? entry->catalog.Find(dependent) : nullptr;
		const bool required = module && module->required;
		requiredDependent |= required;
		ImGui::BulletText("%s%s", nameOf(dependent).c_str(), required ? "  (required)" : "");
	}
	ImGui::Spacing();
	if(requiredDependent){
		ColoredWrapped(kTextError, "A required module depends on it, so it cannot be disabled.");
	} else {
		DimText("Disabling it will also disable the modules above.");
	}
	ImGui::Separator();
	ImGui::BeginDisabled(requiredDependent);
	if(PrimaryButton("Disable all")){
		if(entry && entry->state == CatalogState::Ready && modulesManifest_){
			const ModuleChange change = DisableModuleAndDependents(entry->catalog, *modulesManifest_, pendingDisableId_);
			if(change.ok) SaveModulesManifest("Disabled " + Join(change.changed));
			else SetStatus(change.error, true);
		}
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

// ======================================================================= engines

void HubApp::DrawEnginesScreen() {
	Heading("Engines");
	ImGui::Dummy(ImVec2(0, 4));
	if(PrimaryButton("+ Add Engine…")) AddEngineFromFile();
	ImGui::SameLine();
	if(ImGui::Button("Detect")){
		const size_t before = settings_.engines.size();
		AutoDetectEngines();
		if(settings_.engines.size() == before) SetStatus("No new engine installs found near the Hub");
	}
	ImGui::Dummy(ImVec2(0, 6));

	if(settings_.engines.empty()){
		DimText("No engines registered. Add a GameEngine.exe build to create and open projects.");
		return;
	}

	std::filesystem::path removeRequest;
	const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
		ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_Resizable;
	if(ImGui::BeginTable("##engines", 5, tableFlags)){
		ImGui::TableSetupColumn("Default", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
		ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("Executable / Engine Root", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Catalog", ImGuiTableColumnFlags_WidthStretch, 1.2f);
		ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
		ImGui::TableHeadersRow();

		const EngineInstall* defaultEngine = settings_.DefaultEngine();
		bool changed = false;
		for(auto& engine : settings_.engines){
			ImGui::PushID(PathToUtf8(engine.exePath).c_str());
			ImGui::TableNextRow(0, ImGui::GetFrameHeight() * 2.2f);

			ImGui::TableSetColumnIndex(0);
			const bool isDefault = defaultEngine && SamePath(defaultEngine->exePath, engine.exePath);
			if(ImGui::RadioButton("##default", isDefault)){
				settings_.defaultEngine = engine.exePath;
				changed = true;
			}

			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputText("##label", &engine.label);
			if(ImGui::IsItemDeactivatedAfterEdit()) changed = true;

			ImGui::TableSetColumnIndex(2);
			std::error_code ec;
			const bool exists = std::filesystem::is_regular_file(engine.exePath, ec);
			ImGui::TextUnformatted(PathToUtf8(engine.exePath).c_str());
			if(!exists){
				ImGui::SameLine();
				ImGui::TextColored(kTextError, "(missing)");
			}
			DimText("Root: " + PathToUtf8(EffectiveEngineRoot(engine)) + (engine.engineRoot.empty() ? "  (auto)" : ""));

			ImGui::TableSetColumnIndex(3);
			const CatalogEntry& entry = catalogs_.Request(engine);
			switch(entry.state){
				case CatalogState::Ready:
					ImGui::TextColored(kTextOk, "v%s", entry.catalog.engineVersion.empty() ? "?" : entry.catalog.engineVersion.c_str());
					DimText(std::to_string(entry.catalog.modules.size()) + " modules");
					break;
				case CatalogState::Loading:
					ImGui::TextColored(kAccent, "Loading…");
					break;
				default:
					ImGui::TextColored(kTextWarn, "Unavailable");
					if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.message.c_str());
					break;
			}

			ImGui::TableSetColumnIndex(4);
			if(ImGui::SmallButton("Reveal")) RevealInExplorer(engine.exePath);
			if(ImGui::SmallButton("Remove")) removeRequest = engine.exePath;
			ImGui::PopID();
		}
		ImGui::EndTable();
		if(changed) Save();
	}

	if(!removeRequest.empty()){
		settings_.RemoveEngine(removeRequest);
		if(SamePath(modulesEngine_, removeRequest)) modulesEngine_ = settings_.defaultEngine;
		Save();
		SetStatus("Removed engine " + PathToUtf8(removeRequest));
	}

	ImGui::Dummy(ImVec2(0, 12));
	DimText("The Hub launches the default engine as:  GameEngine.exe --project \"<ProjectRoot>\"  (working directory = Engine Root).");
	DimText("Module lists come from:  GameEngine.exe --dump-module-catalog <file>  and are cached per engine build.");
}

} // namespace hub
