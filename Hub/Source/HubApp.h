// =======================================================================
//
// HubApp.h
//
// GameEngine Hub のUI本体 (Projects / Modules / Engines の3画面)。
// Window・D3D・ImGuiの初期化は HubMain.cpp が行い、毎フレーム Draw() を呼ぶ。
//
// =======================================================================
#pragma once

#include "EngineBuild.h"
#include "HubPlatform.h"
#include "HubSettings.h"
#include "HubTextures.h"
#include "ModuleCatalog.h"
#include "ProjectOps.h"

#include "Service/Project/ProjectManifest.h"

#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct ID3D11Device;
struct ImVec2;

namespace hub {

class HubApp {
public:
	HubApp(HWND window, std::filesystem::path settingsFile);

	~HubApp();

	// サムネイル用テクスチャの作成に使う。
	void SetDevice(ID3D11Device* device) { textures_.SetDevice(device); }

	void Draw();
	// `--modules <projectRoot>`: 起動直後にそのProjectのModules画面を開く (未登録なら一覧にも追加)。
	void OpenModulesFor(const std::filesystem::path& projectRoot);
	// `--new-project [template]`: New Project ダイアログを開き、指定テンプレートを選択する。
	void OpenNewProject(const std::string& templateName);
	// `--engines`: Engines 画面で起動する。
	void OpenEngines() { screen_ = Screen::Engines; }
	// `--build <Debug|Release>`: Engines 画面でビルドを始める。
	void BuildEngine(const std::string& configuration);
	// フォント読み込み用。既定Engine の Engine Root を返す (無ければ空)。
	std::filesystem::path PreferredEngineRoot() const;

private:
	enum class Screen { Projects, Modules, Engines };

	struct ProjectRow {
		std::filesystem::path root;
		ProjectSummary summary;
	};

	// ---- state helpers
	void Save();
	void SetStatus(std::string message, bool error = false);
	void RefreshProjectRows();
	void DiscoverProjects();        // 保存先フォルダに増えた Project を一覧へ (2 秒ごと)
	double nextDiscovery_ = 0.0;
	ProjectRow* FindRow(const std::filesystem::path& root);
	const EngineInstall* ActiveEngine() const;
	void AutoDetectEngines();

	// ---- actions
	void OpenProject(const std::filesystem::path& root);
	void AddExistingProject();
	void RemoveProject(const std::filesystem::path& root);
	void StartQuickCheck(const std::filesystem::path& root);
	void PollQuickCheck();
	void DrawLaunchOptions();
	void AddEngineFromFile();
	void DetectSourceRoot();
	void StartEngineBuild(bool rebuild);
	void PollEngineBuild();
	void SelectProjectForModules(const std::filesystem::path& root);
	void ApplyModuleToggle(const std::string& id, bool enable);
	bool SaveModulesManifest(const std::string& summary);

	// ---- UI
	void DrawSidebar(float width);
	void DrawProjectsScreen();
	void DrawModulesScreen();
	void DrawEnginesScreen();
	void DrawBuildPanel();
	void DrawNewProjectDialog();
	void BeginNewProject();
	void ReloadTemplates(bool force);
	const ProjectTemplate* SelectedTemplate() const;
	void DrawTemplateCard(const ProjectTemplate& projectTemplate, float width);
	void DrawTemplateThumbnail(const ProjectTemplate& projectTemplate, ImVec2 min, ImVec2 max, float rounding);
	void DrawTemplateDetails(const ProjectTemplate& projectTemplate);
	void StartCreateProject();
	void PollCreateProject();
	void StartRegression(const ProjectTemplate& projectTemplate);
	void PollRegression();
	void DrawDisableConfirmDialog();
	void DrawStatusBar();
	void DrawEngineCombo(const char* label, std::filesystem::path& selection, float width);
	void DrawCatalogStatus(const EngineInstall& engine, const CatalogEntry& entry);
	void Heading(const char* text);

	HWND window_ = nullptr;
	std::filesystem::path settingsFile_;
	HubSettings settings_;
	CatalogCache catalogs_;

	Screen screen_ = Screen::Projects;
	std::string statusMessage_;
	bool statusIsError_ = false;
	double statusTime_ = 0.0;

	// Projects
	std::vector<ProjectRow> rows_;
	std::filesystem::path selectedProject_;
	std::string search_;

	// Quick check (Global\GameEngineVerifyQueue で直列化、1件ずつ)
	struct QuickCheck {
		std::filesystem::path root;
		std::string projectName;
		std::shared_ptr<std::atomic<int>> phase;
		std::future<QuickCheckResult> pending;
		std::optional<QuickCheckResult> result;
		double startedAt = 0.0;
	};
	QuickCheck quickCheck_;

	// New Project dialog
	bool openNewProject_ = false;
	bool closeNewProject_ = false;          // 作成成功時にダイアログを閉じる
	std::string newName_;
	std::string newLocation_;
	std::filesystem::path newEngine_;
	std::string newError_;

	// Template gallery (HubNewProject.cpp)
	std::vector<ProjectTemplate> templates_;
	std::filesystem::path templatesRoot_;
	std::string selectedTemplate_;          // ProjectTemplate::name
	std::string templateSearch_;
	std::string activeCategory_ = "Starter";
	bool showTestTemplates_ = false;
	bool selectCategoryTab_ = false;        // 次フレームでタブを activeCategory_ に合わせる
	TextureCache textures_;

	// New Project の作成 (コピー) はワーカースレッドで行う。
	struct CreateJob {
		std::string projectName;
		std::future<CreateProjectResult> pending;
	};
	CreateJob createJob_;

	// Test テンプレートの Run regression
	struct RegressionJob {
		std::string templateName;
		std::shared_ptr<std::atomic<bool>> cancel;
		std::future<RegressionResult> pending;
		std::optional<RegressionResult> result;
		double startedAt = 0.0;
	};
	RegressionJob regressionJob_;

	// Engines 画面の "Build from source" (HubBuildPanel.cpp)
	EngineBuild engineBuild_;

	// Modules
	std::filesystem::path modulesProject_;
	std::optional<project::ProjectManifest> modulesManifest_;
	std::string modulesError_;
	std::string moduleFilter_;
	std::filesystem::path modulesEngine_;

	// Disable confirmation
	bool openDisableConfirm_ = false;
	std::string pendingDisableId_;
	std::vector<std::string> pendingDependents_;
};

} // namespace hub
