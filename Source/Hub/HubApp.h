// =======================================================================
//
// HubApp.h
//
// GameEngine Hub のUI本体 (Projects / Modules / Engines の3画面)。
// Window・D3D・ImGuiの初期化は HubMain.cpp が行い、毎フレーム Draw() を呼ぶ。
//
// =======================================================================
#pragma once

#include "HubPlatform.h"
#include "HubSettings.h"
#include "ModuleCatalog.h"
#include "ProjectOps.h"

#include "Engine/Project/ProjectManifest.h"

#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hub {

class HubApp {
public:
	HubApp(HWND window, std::filesystem::path settingsFile);

	~HubApp();

	void Draw();
	// `--modules <projectRoot>`: 起動直後にそのProjectのModules画面を開く (未登録なら一覧にも追加)。
	void OpenModulesFor(const std::filesystem::path& projectRoot);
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
	void SelectProjectForModules(const std::filesystem::path& root);
	void ApplyModuleToggle(const std::string& id, bool enable);
	bool SaveModulesManifest(const std::string& summary);

	// ---- UI
	void DrawSidebar(float width);
	void DrawProjectsScreen();
	void DrawModulesScreen();
	void DrawEnginesScreen();
	void DrawNewProjectDialog();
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
	std::string newName_;
	std::string newLocation_;
	std::filesystem::path newEngine_;
	int newTemplateIndex_ = 0;
	std::string newError_;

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
