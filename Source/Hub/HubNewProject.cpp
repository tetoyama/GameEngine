// =======================================================================
//
// HubNewProject.cpp
//
// New Project ダイアログ (Unity Hub 風のテンプレートギャラリー)。
//   - Starter / Sample / Test のカテゴリタブ (Test は "Show test templates" で表示)
//   - 名前・タグ検索、サムネイル付きカード、詳細ペイン (README / Verification ケース)
//   - 作成 (コピー + generate_*.py) と Run regression はワーカースレッドで実行し、UIを止めない
//
// =======================================================================
#include "HubApp.h"

#include "HubPlatform.h"
#include "HubText.h"
#include "HubWidgets.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>

namespace hub {

namespace {

const char* const kCategories[] = { "Starter", "Sample", "Test" };

ImU32 NameColor(const std::string& name, float value) {
	std::uint32_t hash = 2166136261u;
	for(char c : name){
		hash ^= static_cast<unsigned char>(c);
		hash *= 16777619u;
	}
	const float hue = static_cast<float>(hash % 360) / 360.0f;
	float r, g, b;
	ImGui::ColorConvertHSVtoRGB(hue, 0.45f, value, r, g, b);
	return ImGui::GetColorU32(ImVec4(r, g, b, 1.0f));
}

// 先頭の1〜2文字 (UTF-8 を壊さない)。
std::string Initials(const std::string& name) {
	std::string result;
	size_t count = 0;
	for(size_t i = 0; i < name.size() && count < 2;){
		const unsigned char c = static_cast<unsigned char>(name[i]);
		const size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
		if(c == ' ' || c == '_' || c == '-'){ ++i; continue; }
		// 2文字目は大文字か非ASCIIのときだけ使う (例: "BlankProject" → "BP")
		if(count == 1 && c < 0x80 && !(c >= 'A' && c <= 'Z')){ i += length; continue; }
		result.append(name, i, length);
		i += length;
		++count;
	}
	return result.empty() ? "?" : result;
}

std::string GeneratorLabel(const ProjectTemplate& projectTemplate) {
	return PathToUtf8(projectTemplate.generator.filename());
}

} // namespace

// ======================================================================= state

void HubApp::BeginNewProject() {
	openNewProject_ = true;
	newName_ = "NewProject";
	newLocation_ = PathToUtf8(settings_.lastProjectLocation);
	newEngine_ = settings_.DefaultEngine() ? settings_.DefaultEngine()->exePath : std::filesystem::path{};
	newError_.clear();
	templateSearch_.clear();
	ReloadTemplates(true);
	const int index = FindDefaultTemplate(templates_);
	selectedTemplate_ = index >= 0 ? templates_[static_cast<size_t>(index)].name : std::string{};
	if(const ProjectTemplate* selected = SelectedTemplate()){
		activeCategory_ = selected->category;
		if(activeCategory_ == "Test") showTestTemplates_ = true;
	} else {
		activeCategory_ = "Starter";
	}
	selectCategoryTab_ = true;
}

void HubApp::OpenNewProject(const std::string& templateName) {
	BeginNewProject();
	for(const auto& projectTemplate : templates_){
		if(projectTemplate.name != templateName) continue;
		selectedTemplate_ = projectTemplate.name;
		activeCategory_ = projectTemplate.category;
		if(activeCategory_ == "Test") showTestTemplates_ = true;
		selectCategoryTab_ = true;
	}
}

void HubApp::ReloadTemplates(bool force) {
	const EngineInstall* engine = settings_.FindEngine(newEngine_);
	if(!engine) engine = settings_.DefaultEngine();
	const std::filesystem::path root = engine ? EffectiveEngineRoot(*engine) : std::filesystem::path{};
	if(!force && SamePath(root, templatesRoot_)) return;
	templatesRoot_ = root;
	templates_ = root.empty() ? std::vector<ProjectTemplate>{} : LoadTemplates(root);
	textures_.Clear();
	if(!SelectedTemplate()){
		const int index = FindDefaultTemplate(templates_);
		selectedTemplate_ = index >= 0 ? templates_[static_cast<size_t>(index)].name : std::string{};
	}
}

const ProjectTemplate* HubApp::SelectedTemplate() const {
	for(const auto& projectTemplate : templates_){
		if(projectTemplate.name == selectedTemplate_) return &projectTemplate;
	}
	return nullptr;
}

// ======================================================================= create

void HubApp::StartCreateProject() {
	if(createJob_.pending.valid()) return;
	newError_.clear();

	if(std::string nameError = ValidateProjectName(newName_); !nameError.empty()){
		newError_ = std::move(nameError);
		return;
	}
	const EngineInstall* engine = settings_.FindEngine(newEngine_);
	if(!engine) engine = settings_.DefaultEngine();

	CreateProjectRequest request;
	request.name = newName_;
	request.location = PathFromUtf8(newLocation_);
	const ProjectTemplate* selected = SelectedTemplate();
	std::optional<ProjectTemplate> templateCopy;
	if(selected){
		templateCopy = *selected;
		request.templateDirectory = selected->directory;
	}

	std::optional<ModuleCatalog> catalog;
	if(engine){
		const CatalogEntry& entry = catalogs_.Request(*engine);
		if(entry.state == CatalogState::Ready){
			catalog = entry.catalog;
			request.engineVersion = entry.catalog.engineVersion;
		}
	}

	createJob_.projectName = newName_;
	createJob_.generatorName = selected && !selected->generator.empty() ? GeneratorLabel(*selected) : std::string{};
	createJob_.step = std::make_shared<std::atomic<int>>(0);
	createJob_.cancel = std::make_shared<std::atomic<bool>>(false);
	createJob_.startedAt = ImGui::GetTime();
	auto step = createJob_.step;
	auto cancel = createJob_.cancel;
	createJob_.pending = std::async(std::launch::async, [request, catalog, templateCopy, step, cancel]() mutable {
		CreateOutcome outcome;
		if(catalog) request.catalog = &*catalog;
		outcome.project = CreateProject(request);
		if(outcome.project.ok && templateCopy && !templateCopy->generator.empty() && !cancel->load()){
			step->store(1);
			outcome.generator = RunTemplateGenerator(*templateCopy, outcome.project.root, cancel.get());
		}
		return outcome;
	});
}

void HubApp::PollCreateProject() {
	if(!createJob_.pending.valid()) return;
	if(createJob_.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	const CreateOutcome outcome = createJob_.pending.get();

	if(!outcome.project.ok){
		newError_ = outcome.project.error;
		return;
	}
	settings_.UpsertProject(outcome.project.root, createJob_.projectName);
	settings_.lastProjectLocation = outcome.project.root.parent_path();
	Save();
	RefreshProjectRows();
	selectedProject_ = outcome.project.root;

	if(outcome.generator.ran && !outcome.generator.ok){
		// Project は作成済み。生成だけ失敗したことをダイアログに残して知らせる。
		newError_ = "Project created, but scene generation failed: " + outcome.generator.message +
			(outcome.generator.outputTail.empty() ? "" : "\n" + outcome.generator.outputTail);
		SetStatus("Created " + PathToUtf8(outcome.project.root) + " — " + outcome.generator.message, true);
		return;
	}
	std::string message = "Created " + PathToUtf8(outcome.project.root);
	if(outcome.generator.ran){
		char seconds[32] = {};
		std::snprintf(seconds, sizeof(seconds), " (%.1f s)", outcome.generator.seconds);
		message += " — " + outcome.generator.message + seconds;
	} else if(!outcome.project.notes.empty()){
		message += " — " + Join(outcome.project.notes, "; ");
	}
	SetStatus(message);
	closeNewProject_ = true;
}

// ======================================================================= regression

void HubApp::StartRegression(const ProjectTemplate& projectTemplate) {
	if(regressionJob_.pending.valid()) return;
	regressionJob_.templateName = projectTemplate.name;
	regressionJob_.result.reset();
	regressionJob_.cancel = std::make_shared<std::atomic<bool>>(false);
	regressionJob_.startedAt = ImGui::GetTime();
	const std::filesystem::path engineRoot = templatesRoot_;
	const std::string name = projectTemplate.name;
	const std::filesystem::path log = SettingsDirectory() / L"Logs" / PathFromUtf8("regression-" + name + ".log");
	auto cancel = regressionJob_.cancel;
	regressionJob_.pending = std::async(std::launch::async, [engineRoot, name, log, cancel]() {
		return RunRenderRegression(engineRoot, name, log, cancel.get());
	});
	SetStatus("Render regression started for " + name + " (waits for the verify queue)");
}

void HubApp::PollRegression() {
	if(!regressionJob_.pending.valid()) return;
	if(regressionJob_.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	regressionJob_.result = regressionJob_.pending.get();
	const RegressionResult& result = *regressionJob_.result;
	if(!result.report.empty()) OpenWithShell(result.report);
	if(result.Passed()){
		SetStatus("Render regression " + regressionJob_.templateName + ": PASSED" +
			(result.report.empty() ? "" : " — opened " + PathToUtf8(result.report.filename())));
	} else {
		SetStatus("Render regression " + regressionJob_.templateName + ": FAILED (exit " + std::to_string(result.exitCode) + ")" +
			(result.error.empty() ? "" : " — " + result.error), true);
	}
}

// ======================================================================= gallery

void HubApp::DrawTemplateThumbnail(const ProjectTemplate& projectTemplate, ImVec2 min, ImVec2 max, float rounding) {
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const HubTexture& texture = projectTemplate.thumbnail.empty() ? HubTexture{} : textures_.Get(projectTemplate.thumbnail);
	if(texture.view){
		// アスペクト比を保ったまま枠を埋める (中央をクロップ)。
		const float boxAspect = (max.x - min.x) / std::max(1.0f, max.y - min.y);
		const float imageAspect = static_cast<float>(texture.width) / std::max(1, texture.height);
		ImVec2 uv0(0, 0), uv1(1, 1);
		if(imageAspect > boxAspect){
			const float crop = (1.0f - boxAspect / imageAspect) * 0.5f;
			uv0.x = crop; uv1.x = 1.0f - crop;
		} else {
			const float crop = (1.0f - imageAspect / boxAspect) * 0.5f;
			uv0.y = crop; uv1.y = 1.0f - crop;
		}
		draw->AddImageRounded(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(texture.view))),
			min, max, uv0, uv1, IM_COL32_WHITE, rounding, ImDrawFlags_RoundCornersTop);
		return;
	}
	// 既定画像: 名前から決まる色のグラデーション + イニシャル。
	const ImU32 top = NameColor(projectTemplate.name, 0.42f);
	const ImU32 bottom = NameColor(projectTemplate.name, 0.22f);
	draw->AddRectFilled(min, max, bottom, rounding, ImDrawFlags_RoundCornersTop);
	draw->AddRectFilledMultiColor(ImVec2(min.x, min.y + rounding), max, top, top, bottom, bottom);
	draw->AddRectFilled(min, ImVec2(max.x, min.y + rounding + 1.0f), top, rounding, ImDrawFlags_RoundCornersTop);

	const std::string initials = Initials(projectTemplate.displayName);
	const float size = (max.y - min.y) * 0.38f;
	ImFont* font = ImGui::GetFont();
	const ImVec2 textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, initials.c_str());
	draw->AddText(font, size, ImVec2((min.x + max.x - textSize.x) * 0.5f, (min.y + max.y - textSize.y) * 0.5f),
		IM_COL32(255, 255, 255, 200), initials.c_str());
}

void HubApp::DrawTemplateCard(const ProjectTemplate& projectTemplate, float width) {
	const ImGuiStyle& style = ImGui::GetStyle();
	const float imageHeight = width * 9.0f / 16.0f;
	const float lineHeight = ImGui::GetTextLineHeight();
	const float height = imageHeight + style.FramePadding.y * 2.0f + lineHeight * 3.2f;
	const bool selected = projectTemplate.name == selectedTemplate_;

	ImGui::PushID(projectTemplate.name.c_str());
	const ImVec2 min = ImGui::GetCursorScreenPos();
	const ImVec2 max(min.x + width, min.y + height);
	if(ImGui::InvisibleButton("##card", ImVec2(width, height))) selectedTemplate_ = projectTemplate.name;
	const bool hovered = ImGui::IsItemHovered();
	if(hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
		selectedTemplate_ = projectTemplate.name;
		StartCreateProject();
	}

	ImDrawList* draw = ImGui::GetWindowDrawList();
	const float rounding = 6.0f;
	draw->AddRectFilled(min, max, ImGui::GetColorU32(hovered ? ImVec4(0.18f, 0.19f, 0.23f, 1.0f) : ImVec4(0.15f, 0.155f, 0.18f, 1.0f)), rounding);
	DrawTemplateThumbnail(projectTemplate, min, ImVec2(max.x, min.y + imageHeight), rounding);

	const float padding = style.FramePadding.x;
	const ImVec2 textPos(min.x + padding, min.y + imageHeight + style.FramePadding.y);
	const ImVec4 clip(min.x + padding, textPos.y, max.x - padding, max.y - 2.0f);
	draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), textPos, ImGui::GetColorU32(ImGuiCol_Text),
		projectTemplate.displayName.c_str(), nullptr, 0.0f, &clip);
	if(!projectTemplate.description.empty()){
		// 説明は2行までに切り詰める。
		const float smallSize = ImGui::GetFontSize() * 0.86f;
		const ImVec2 descriptionPos(textPos.x, textPos.y + lineHeight * 1.15f);
		const ImVec4 descriptionClip(clip.x, descriptionPos.y, clip.z, std::min(clip.w, descriptionPos.y + lineHeight * 0.86f * 2.0f));
		draw->AddText(ImGui::GetFont(), smallSize, descriptionPos, ImGui::GetColorU32(kTextDim),
			projectTemplate.description.c_str(), nullptr, width - padding * 2.0f, &descriptionClip);
	}
	if(selected){
		draw->AddRect(min, max, ImGui::GetColorU32(kAccent), rounding, 0, 2.5f);
	} else if(hovered){
		draw->AddRect(min, max, ImGui::GetColorU32(ImVec4(0.35f, 0.38f, 0.45f, 1.0f)), rounding, 0, 1.0f);
	}
	if(hovered && !projectTemplate.tags.empty()) ImGui::SetTooltip("%s", Join(projectTemplate.tags).c_str());
	ImGui::PopID();
}

void HubApp::DrawTemplateDetails(const ProjectTemplate& projectTemplate) {
	// 詳細ペインでは画像を高さの1/3程度に抑え、Verification まで見えるようにする。
	const float paneWidth = ImGui::GetContentRegionAvail().x;
	const float imageHeight = std::min(paneWidth * 9.0f / 16.0f, ImGui::GetWindowHeight() * 0.34f);
	const float width = imageHeight * 16.0f / 9.0f;
	const ImVec2 min = ImGui::GetCursorScreenPos();
	DrawTemplateThumbnail(projectTemplate, min, ImVec2(min.x + width, min.y + imageHeight), 6.0f);
	ImGui::Dummy(ImVec2(width, imageHeight));

	ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.3f);
	ImGui::TextWrapped("%s", projectTemplate.displayName.c_str());
	ImGui::PopFont();
	DimText(projectTemplate.name + "  ·  " + projectTemplate.category);

	if(!projectTemplate.tags.empty()){
		float lineWidth = 0.0f;
		for(size_t i = 0; i < projectTemplate.tags.size(); ++i){
			const float tagWidth = ImGui::CalcTextSize(projectTemplate.tags[i].c_str()).x + 12.0f;
			if(i > 0 && lineWidth + tagWidth + 6.0f < paneWidth){
				ImGui::SameLine(0, 6.0f);
				lineWidth += tagWidth + 6.0f;
			} else {
				lineWidth = tagWidth;
			}
			Badge(projectTemplate.tags[i].c_str(), kBadgeCap);
		}
	}
	ImGui::Spacing();
	if(!projectTemplate.description.empty()) ImGui::TextWrapped("%s", projectTemplate.description.c_str());

	if(!projectTemplate.generator.empty()){
		ImGui::Spacing();
		ColoredWrapped(kAccent, "Scene is generated on create: python -I " + GeneratorLabel(projectTemplate) + " --out <StartScene>");
	}
	if(!projectTemplate.generatorWarning.empty()) ColoredWrapped(kTextWarn, projectTemplate.generatorWarning);
	if(!projectTemplate.loadWarning.empty()) ColoredWrapped(kTextWarn, projectTemplate.loadWarning);
	if(!projectTemplate.hasTemplateYaml && projectTemplate.loadWarning.empty()){
		DimText("No Template.yaml — name, category and description use folder defaults.");
	}

	// Verification
	if(!projectTemplate.verification.empty() || projectTemplate.category == "Test"){
		ImGui::Spacing();
		ImGui::SeparatorText("Verification");
		if(projectTemplate.verification.empty()) ColoredWrapped(kTextWarn, "Category Test requires Verification cases in Template.yaml.");
		for(const auto& verification : projectTemplate.verification){
			std::string detail;
			if(!verification.captureView.empty()) detail += verification.captureView;
			if(verification.captureFrame > 0) detail += (detail.empty() ? "" : ", ") + std::string("frame ") + std::to_string(verification.captureFrame);
			if(!verification.scene.empty()) detail += (detail.empty() ? "" : ", ") + verification.scene;
			ImGui::BulletText("%s", verification.name.c_str());
			if(!detail.empty()){
				ImGui::SameLine();
				DimText(detail);
			}
		}

		// Run regression (スクリプトがあり、Test カテゴリのときだけ)
		const std::filesystem::path script = projectTemplate.category == "Test" ? FindRegressionScript(templatesRoot_) : std::filesystem::path{};
		if(!script.empty()){
			const bool running = regressionJob_.pending.valid();
			const bool thisTemplate = regressionJob_.templateName == projectTemplate.name;
			ImGui::Spacing();
			ImGui::BeginDisabled(running);
			if(ImGui::Button("Run regression")) StartRegression(projectTemplate);
			ImGui::EndDisabled();
			if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
				ImGui::SetTooltip("Tools/Verify/Invoke-RenderRegression.ps1 -Template %s\n(Debug, runs through the verify queue)", projectTemplate.name.c_str());
			}
			if(running){
				ImGui::SameLine();
				if(ImGui::SmallButton("Cancel##regression") && regressionJob_.cancel) regressionJob_.cancel->store(true);
				ImGui::SameLine();
				ImGui::TextColored(kAccent, "%s %s… %d s", thisTemplate ? "Running" : "Busy with", regressionJob_.templateName.c_str(),
					static_cast<int>(ImGui::GetTime() - regressionJob_.startedAt));
			} else if(thisTemplate && regressionJob_.result){
				const RegressionResult& result = *regressionJob_.result;
				ImGui::SameLine();
				if(result.Passed()) ImGui::TextColored(kTextOk, "PASSED in %.0f s", result.seconds);
				else if(result.cancelled) ImGui::TextColored(kTextWarn, "Cancelled");
				else if(result.timedOut) ImGui::TextColored(kTextError, "TIMEOUT after %.0f s", result.seconds);
				else ImGui::TextColored(kTextError, "FAILED  exit %u", result.exitCode);
				if(!result.error.empty()) ColoredWrapped(kTextError, result.error);
				if(!result.summary.empty()){
					ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.085f, 0.10f, 1.0f));
					ImGui::BeginChild("##regsummary", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 5.5f), ImGuiChildFlags_Borders);
					ImGui::TextUnformatted(result.summary.c_str());
					ImGui::EndChild();
					ImGui::PopStyleColor();
				}
				if(!result.report.empty()){
					if(ImGui::SmallButton("Open report")) OpenWithShell(result.report);
					ImGui::SameLine();
				}
				if(ImGui::SmallButton("Open log")) OpenWithShell(result.log);
			}
		}
	}

	// README
	if(!projectTemplate.readme.empty()){
		ImGui::Spacing();
		ImGui::SeparatorText("README");
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.78f, 0.80f, 0.84f, 1.0f));
		ImGui::TextWrapped("%s", projectTemplate.readme.c_str());
		ImGui::PopStyleColor();
	}
}

void HubApp::DrawNewProjectDialog() {
	if(openNewProject_){
		ImGui::OpenPopup("New Project");
		openNewProject_ = false;
	}
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.88f, viewport->WorkSize.y * 0.88f), ImGuiCond_Appearing);
	if(!ImGui::BeginPopupModal("New Project", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;

	if(closeNewProject_){
		closeNewProject_ = false;
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}

	const bool creating = createJob_.pending.valid();
	ReloadTemplates(false);
	const float fontSize = ImGui::GetFontSize();

	// ---- header: tabs + search + test toggle
	if(ImGui::BeginTabBar("##categories")){
		for(const char* category : kCategories){
			if(std::string(category) == "Test" && !showTestTemplates_) continue;
			int count = 0;
			for(const auto& projectTemplate : templates_) count += projectTemplate.category == category ? 1 : 0;
			const std::string label = std::string(category) + " (" + std::to_string(count) + ")###" + category;
			ImGuiTabItemFlags flags = 0;
			if(selectCategoryTab_ && activeCategory_ == category) flags |= ImGuiTabItemFlags_SetSelected;
			if(ImGui::BeginTabItem(label.c_str(), nullptr, flags)){
				if(!selectCategoryTab_) activeCategory_ = category;
				ImGui::EndTabItem();
			}
		}
		selectCategoryTab_ = false;
		ImGui::EndTabBar();
	}
	// その他カテゴリの雛形は Sample タブに混ぜる。
	auto inActiveTab = [&](const ProjectTemplate& projectTemplate) {
		const std::string& category = projectTemplate.category;
		if(activeCategory_ == "Sample") return category == "Sample" || (category != "Starter" && category != "Test");
		return category == activeCategory_;
	};
	if(!showTestTemplates_ && activeCategory_ == "Test") activeCategory_ = "Starter";

	ImGui::SetNextItemWidth(fontSize * 18.0f);
	ImGui::InputTextWithHint("##templatesearch", "Search name or tag…", &templateSearch_);
	ImGui::SameLine();
	if(ImGui::Checkbox("Show test templates", &showTestTemplates_) && !showTestTemplates_ && activeCategory_ == "Test"){
		activeCategory_ = "Starter";
		selectCategoryTab_ = true;
	}
	ImGui::SameLine();
	if(ImGui::SmallButton("Reload")) ReloadTemplates(true);
	if(ImGui::IsItemHovered()){
		ImGui::SetTooltip("%s", templatesRoot_.empty() ? "(no engine)" : PathToUtf8(templatesRoot_ / L"Templates").c_str());
	}

	// ---- body: cards | details
	const ImGuiStyle& style = ImGui::GetStyle();
	const float errorLines = newError_.empty() ? 0.0f : 1.0f + static_cast<float>(std::count(newError_.begin(), newError_.end(), '\n'));
	const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 3.0f + ImGui::GetTextLineHeightWithSpacing() * (1.0f + errorLines) +
		style.ItemSpacing.y * 2.0f + style.WindowPadding.y;
	const float detailWidth = std::max(fontSize * 20.0f, ImGui::GetContentRegionAvail().x * 0.34f);
	ImGui::BeginChild("##cards", ImVec2(-detailWidth - ImGui::GetStyle().ItemSpacing.x, -footerHeight), ImGuiChildFlags_None);
	{
		const float spacing = ImGui::GetStyle().ItemSpacing.x * 1.4f;
		const float available = ImGui::GetContentRegionAvail().x;
		const float minimumCard = fontSize * 11.0f;
		const int columns = std::max(1, static_cast<int>((available + spacing) / (minimumCard + spacing)));
		const float cardWidth = std::floor((available - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns));
		int column = 0;
		int shown = 0;
		for(const auto& projectTemplate : templates_){
			if(!inActiveTab(projectTemplate) || !TemplateMatches(projectTemplate, templateSearch_)) continue;
			if(column > 0) ImGui::SameLine(0, spacing);
			DrawTemplateCard(projectTemplate, cardWidth);
			column = (column + 1) % columns;
			if(column == 0) ImGui::Dummy(ImVec2(0, spacing * 0.3f));
			++shown;
		}
		if(templates_.empty()){
			ImGui::Dummy(ImVec2(0, 20));
			ColoredWrapped(kTextDim, templatesRoot_.empty()
				? std::string("No engine registered. A minimal project (Asset/Scene/) will be created.")
				: "No templates in " + PathToUtf8(templatesRoot_ / L"Templates") + " — a minimal project (Asset/Scene/) will be created.");
		} else if(shown == 0){
			ImGui::Dummy(ImVec2(0, 20));
			DimText(templateSearch_.empty() ? "No templates in this category." : "No templates match \"" + templateSearch_ + "\".");
		}
	}
	ImGui::EndChild();
	ImGui::SameLine();
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.125f, 0.13f, 0.15f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 12));
	ImGui::BeginChild("##details", ImVec2(0, -footerHeight), ImGuiChildFlags_AlwaysUseWindowPadding);
	if(const ProjectTemplate* selected = SelectedTemplate()){
		DrawTemplateDetails(*selected);
	} else {
		DimText("Select a template.");
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	// ---- footer: name / location / engine / create
	ImGui::Separator();
	ImGui::BeginDisabled(creating);
	const float labelWidth = fontSize * 5.0f;
	const float fieldWidth = fontSize * 24.0f;
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Name");
	ImGui::SameLine(labelWidth);
	ImGui::SetNextItemWidth(fieldWidth);
	ImGui::InputText("##name", &newName_);
	ImGui::SameLine(0, 24);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Engine");
	ImGui::SameLine();
	DrawEngineCombo("##engine", newEngine_, fontSize * 14.0f);

	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Location");
	ImGui::SameLine(labelWidth);
	ImGui::SetNextItemWidth(fieldWidth);
	ImGui::InputTextWithHint("##location", "Parent folder", &newLocation_);
	ImGui::SameLine();
	if(ImGui::Button("Browse…")){
		if(auto folder = PickFolder(window_, L"Project location", PathFromUtf8(newLocation_))) newLocation_ = PathToUtf8(*folder);
	}
	ImGui::EndDisabled();

	const EngineInstall* engine = settings_.FindEngine(newEngine_);
	if(!engine) engine = settings_.DefaultEngine();
	const CatalogEntry* catalogEntry = engine ? &catalogs_.Request(*engine) : nullptr;
	const ProjectTemplate* selected = SelectedTemplate();
	std::string summary = "Will create: " + PathToUtf8(PathFromUtf8(newLocation_) / PathFromUtf8(newName_)) +
		"  from " + (selected ? selected->displayName : std::string("minimal skeleton"));
	DimText(summary);
	if(!catalogEntry){
		ImGui::SameLine();
		DimText("· modules: no engine");
	} else if(catalogEntry->state == CatalogState::Ready){
		ImGui::SameLine();
		ImGui::TextColored(kTextOk, "· modules: catalog %s", catalogEntry->catalog.engineVersion.c_str());
	} else if(catalogEntry->state == CatalogState::Loading){
		ImGui::SameLine();
		DimText("· reading module catalog…");
	} else {
		ImGui::SameLine();
		ImGui::TextColored(kTextWarn, "· module catalog unavailable (engine defaults)");
	}

	if(!newError_.empty()) ColoredWrapped(kTextError, newError_);

	if(creating){
		const int step = createJob_.step ? createJob_.step->load() : 0;
		const int elapsed = static_cast<int>(ImGui::GetTime() - createJob_.startedAt);
		const std::string label = step == 0 ? "Copying template…" :
			"Generating scene: python -I " + createJob_.generatorName + "  (" + std::to_string(elapsed) + " s)";
		ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(fieldWidth, 0), label.c_str());
		ImGui::SameLine();
		if(ImGui::Button("Cancel generation") && createJob_.cancel) createJob_.cancel->store(true);
	} else {
		const bool busy = catalogEntry && catalogEntry->state == CatalogState::Loading;
		ImGui::BeginDisabled(busy);
		if(PrimaryButton("Create", ImVec2(fontSize * 8.0f, 0))) StartCreateProject();
		ImGui::EndDisabled();
		ImGui::SameLine();
		if(ImGui::Button("Close", ImVec2(fontSize * 8.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)){
			ImGui::CloseCurrentPopup();
		}
	}
	ImGui::EndPopup();
}

} // namespace hub
