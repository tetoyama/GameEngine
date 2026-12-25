// =======================================================================
//
// HubSelfTest.cpp
//
// =======================================================================
#include "HubSelfTest.h"

#include "EngineBuild.h"
#include "HubPlatform.h"
#include "HubSettings.h"
#include "HubText.h"
#include "ModuleCatalog.h"
#include "ProjectOps.h"

#include "Service/Project/ProjectManifest.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <Windows.h>

namespace hub {

namespace {

class Log {
public:
	explicit Log(const std::filesystem::path& file) : stream_(file, std::ios::binary | std::ios::trunc) {}

	void Info(const std::string& message) { Write("      ", message); }
	void Check(bool condition, const std::string& message) {
		Write(condition ? "[ OK ] " : "[FAIL] ", message);
		if(!condition) ++failures_;
	}
	int Failures() const { return failures_; }

private:
	void Write(const char* prefix, const std::string& message) {
		stream_ << prefix << message << "\n";
		stream_.flush();
		OutputDebugStringW(Widen(std::string(prefix) + message + "\n").c_str());
	}
	std::ofstream stream_;
	int failures_ = 0;
};

const CatalogModule* PickModuleWithDependencies(const ModuleCatalog& catalog) {
	for(const auto& module : catalog.modules){
		if(module.required || module.dependencies.empty()) continue;
		for(const auto& dependency : module.dependencies){
			const CatalogModule* dependencyModule = catalog.Find(dependency);
			if(dependencyModule && !dependencyModule->required) return &module;
		}
	}
	return nullptr;
}

} // namespace

int RunSelfTest(const std::vector<std::wstring>& arguments) {
	if(arguments.size() < 2) return 2;
	const std::filesystem::path workDirectory = std::filesystem::absolute(arguments[1]);
	std::filesystem::path enginePath;
	std::filesystem::path catalogPath;
	bool quickCheck = false;
	std::string templateName;
	std::string regressionTemplate;
	std::string buildConfiguration;
	for(size_t i = 2; i < arguments.size(); ++i){
		if(arguments[i] == L"--engine" && i + 1 < arguments.size()) enginePath = std::filesystem::absolute(arguments[++i]);
		else if(arguments[i] == L"--catalog" && i + 1 < arguments.size()) catalogPath = std::filesystem::absolute(arguments[++i]);
		else if(arguments[i] == L"--quick-check") quickCheck = true;
		else if(arguments[i] == L"--template" && i + 1 < arguments.size()) templateName = Narrow(arguments[++i]);
		else if(arguments[i] == L"--build" && i + 1 < arguments.size()) buildConfiguration = Narrow(arguments[++i]);
		else if(arguments[i] == L"--regression" && i + 1 < arguments.size()) regressionTemplate = Narrow(arguments[++i]);
	}

	std::error_code ec;
	std::filesystem::create_directories(workDirectory, ec);
	Log log(workDirectory / L"selftest.log");
	log.Info("GameEngineHub self-test in " + PathToUtf8(workDirectory));

	// ---- settings (isolated)
	const std::filesystem::path home = workDirectory / L"HubHome";
	SetEnvironmentVariableW(L"GAMEENGINEHUB_HOME", home.c_str());
	log.Check(SamePath(SettingsDirectory(), home), "GAMEENGINEHUB_HOME redirects settings to " + PathToUtf8(SettingsDirectory()));

	HubSettings settings;
	std::string error;
	log.Check(LoadSettings(SettingsFilePath(), settings, &error), "Load settings (fresh) " + error);

	if(enginePath.empty()){
		const auto candidates = DetectEngineCandidates(CurrentExecutablePath());
		if(!candidates.empty()) enginePath = candidates.front();
	}
	log.Check(!enginePath.empty(), "Engine executable: " + PathToUtf8(enginePath));
	if(enginePath.empty()) return 1;

	EngineInstall engine;
	engine.exePath = enginePath;
	engine.label = "SelfTest Engine";
	settings.AddEngine(engine);
	log.Info("Engine root (auto): " + PathToUtf8(EffectiveEngineRoot(engine)));

	// ---- engine build
	log.Check(ClassifyBuildLine("C:\\a\\b.cpp(12,3): error C2065: 'x': undeclared") == BuildLineKind::Error &&
		ClassifyBuildLine("LINK : fatal error LNK1104: cannot open file") == BuildLineKind::Error &&
		ClassifyBuildLine("b.cpp(3): warning C4100: unused") == BuildLineKind::Warning &&
		ClassifyBuildLine("  renderSystem.cpp") == BuildLineKind::SourceFile &&
		ClassifyBuildLine("  Script.vcxproj -> C:\\Script.dll") == BuildLineKind::Other, "Build output lines are recognised");
	EngineBuild build;
	const bool refused = !build.Start(workDirectory, "Release", false, workDirectory / L"build.log", &error) && !error.empty();
	log.Check(refused, "A folder without GameEngine.sln is refused: " + error);
	if(!buildConfiguration.empty()){
		const std::filesystem::path root = EffectiveEngineRoot(engine);
		error.clear();
		const bool started = build.Start(root, buildConfiguration, false, workDirectory / L"build.log", &error);
		log.Check(started, "Start engine build " + error);
		while(build.Running() && !build.Poll()) Sleep(50);
		log.Check(build.CurrentState() == EngineBuild::State::Succeeded, "Engine build " + buildConfiguration + ": " +
			std::to_string(build.CompiledFiles()) + " files, " + std::to_string(static_cast<int>(build.Seconds())) + " s " + build.Message());
		for(const std::string& line : build.Errors()) log.Info(line);
	}

	// ---- catalog
	CatalogCache catalogs(home / L"Catalogs");
	catalogs.timeoutMs = 15000;
	const CatalogEntry* catalogEntry = nullptr;
	if(!catalogPath.empty()){
		log.Check(catalogs.ImportFromFile(engine, catalogPath, &error), "Import catalog " + PathToUtf8(catalogPath) + " " + error);
		catalogEntry = &catalogs.Request(engine);
		CatalogCache reloaded(home / L"Catalogs");
		log.Check(reloaded.Request(engine).state == CatalogState::Ready, "Imported catalog is served from disk cache");
	} else {
		catalogEntry = &catalogs.RequestBlocking(engine);
	}
	if(catalogEntry->state == CatalogState::Ready){
		log.Info("Catalog ready: engine " + catalogEntry->catalog.engineVersion + ", " +
			std::to_string(catalogEntry->catalog.modules.size()) + " modules (" + catalogEntry->message + ")");
		for(const auto& warning : catalogEntry->catalog.warnings) log.Info("catalog warning: " + warning);
	} else {
		log.Info("Catalog unavailable (handled): " + catalogEntry->message);
	}
	const ModuleCatalog* catalog = catalogEntry->state == CatalogState::Ready ? &catalogEntry->catalog : nullptr;
	if(catalog){
		// オプトイン External Module (ISSUE-104): Engine Root の Modules/Hello が catalog に出ること。
		if(const CatalogModule* hello = catalog->Find("sample.hello")){
			log.Check(hello->external && !hello->enabledByDefault && hello->library == "HelloModule.dll" &&
				hello->scriptTables.size() == 1 && hello->scriptTables[0] == "sample.hello@1" &&
				hello->shipInPlayer && !hello->shipInPortable,
				"Catalog describes the opt-in module sample.hello (" + hello->directory + ")");
		} else {
			log.Info("Catalog has no sample.hello (engine without Modules/Hello)");
		}
	}

	// ---- create project
	const std::filesystem::path projectsDirectory = workDirectory / L"Projects";
	std::filesystem::create_directories(projectsDirectory, ec);
	const std::string projectName = "SelfTestプロジェクト";
	std::filesystem::remove_all(projectsDirectory / PathFromUtf8(projectName), ec);

	log.Check(!ValidateProjectName("Bad:Name").empty(), "Invalid project name rejected");
	log.Check(ValidateProjectName(projectName).empty(), "Japanese project name accepted");

	const auto templates = LoadTemplates(EffectiveEngineRoot(engine));
	log.Info("Templates found: " + std::to_string(templates.size()));
	for(const auto& projectTemplate : templates){
		log.Info("  [" + projectTemplate.category + "] " + projectTemplate.name + " \"" + projectTemplate.displayName + "\" order=" +
			std::to_string(projectTemplate.order) + " tags=" + std::to_string(projectTemplate.tags.size()) +
			" cases=" + std::to_string(projectTemplate.verification.size()) +
			(projectTemplate.thumbnail.empty() ? "" : " thumbnail") + (projectTemplate.loadWarning.empty() ? "" : " WARN " + projectTemplate.loadWarning));
	}
	int templateIndex = FindDefaultTemplate(templates);
	if(!templateName.empty()){
		templateIndex = -1;
		for(size_t i = 0; i < templates.size(); ++i){
			if(templates[i].name == templateName) templateIndex = static_cast<int>(i);
		}
		log.Check(templateIndex >= 0, "Template " + templateName + " found");
	}
	const ProjectTemplate* chosen = templateIndex >= 0 ? &templates[static_cast<size_t>(templateIndex)] : nullptr;
	if(chosen) log.Info("Using template " + chosen->name);

	// ---- render regression (Tools/Verify/Invoke-RenderRegression.ps1)
	if(!regressionTemplate.empty()){
		const std::filesystem::path script = FindRegressionScript(EffectiveEngineRoot(engine));
		log.Check(!script.empty(), "Regression script: " + PathToUtf8(script));
		if(!script.empty()){
			const RegressionResult regression = RunRenderRegression(EffectiveEngineRoot(engine), regressionTemplate,
				workDirectory / L"regression.log");
			char line[128] = {};
			std::snprintf(line, sizeof(line), "Regression %s exit=%u in %.1f s", regressionTemplate.c_str(), regression.exitCode, regression.seconds);
			log.Check(regression.Passed(), line + (regression.error.empty() ? std::string{} : " " + regression.error));
			log.Info("summary:\n" + regression.summary);
			log.Check(!regression.report.empty(), "HTML report found: " + PathToUtf8(regression.report));
		}
	}

	CreateProjectRequest request;
	request.name = projectName;
	request.location = projectsDirectory;
	if(chosen) request.templateDirectory = chosen->directory;
	request.catalog = catalog;
	request.engineVersion = catalog ? catalog->engineVersion : std::string{};
	const CreateProjectResult created = CreateProject(request);
	log.Check(created.ok, "Create project " + PathToUtf8(created.root) + " " + created.error);
	for(const auto& note : created.notes) log.Info("note: " + note);
	if(!created.ok) return 1;

	log.Check(project::IsProjectDirectory(created.root), "Project.geproject written");
	log.Check(std::filesystem::is_directory(created.root / L"Asset", ec), "Asset/ exists");
	auto manifest = project::LoadManifest(project::ManifestPathFor(created.root), &error);
	log.Check(manifest.has_value(), "Manifest loads " + error);
	if(!manifest) return 1;
	log.Check(manifest->name == projectName, "Manifest Name = " + manifest->name);
	log.Check(manifest->engineVersion == request.engineVersion, "Manifest EngineVersion = " + manifest->engineVersion);
	if(catalog){
		bool defaultsMatch = true;
		for(const auto& module : catalog->modules){
			const project::ModuleReference* reference = manifest->FindModule(module.id);
			if(!reference) defaultsMatch = false;
		}
		log.Check(defaultsMatch, "Manifest lists every catalog module (" + std::to_string(manifest->modules.size()) + ")");
		for(const auto& module : catalog->modules){
			log.Info("  " + module.id + " = " + (IsModuleEnabled(*catalog, *manifest, module.id) ? "on" : "off"));
		}
	}

	// ---- recent list
	settings.UpsertProject(created.root, manifest->name).lastOpened = 0;
	log.Check(SaveSettings(settings, SettingsFilePath(), &error), "Save Hub.yaml " + error);
	HubSettings reloaded;
	log.Check(LoadSettings(SettingsFilePath(), reloaded, &error), "Reload Hub.yaml " + error);
	log.Check(reloaded.FindProject(created.root) != nullptr, "Project is in the recent list after reload");
	log.Check(reloaded.DefaultEngine() && SamePath(reloaded.DefaultEngine()->exePath, enginePath), "Default engine persisted");
	reloaded.lastProjectLocation = projectsDirectory;
	log.Check(reloaded.DiscoverProjects() == 0, "Known projects are not listed twice");
	reloaded.RemoveProject(created.root);
	log.Check(reloaded.DiscoverProjects() == 0 && !reloaded.FindProject(created.root), "A removed project stays off the list");
	reloaded.hiddenProjects.clear();
	log.Check(reloaded.DiscoverProjects() == 1 && reloaded.FindProject(created.root), "A new project in the folder is listed by itself");
	const ProjectSummary summary = LoadProjectSummary(created.root);
	log.Check(summary.exists && summary.name == projectName, "Project summary: " + summary.name + " / engine " + summary.engineVersion);

	// ---- module editing
	if(catalog){
		const CatalogModule* target = PickModuleWithDependencies(*catalog);
		log.Check(target != nullptr, "Catalog has an optional module with optional dependencies");
		if(target){
			std::string dependencyId;
			for(const auto& dependency : target->dependencies){
				const CatalogModule* dependencyModule = catalog->Find(dependency);
				if(dependencyModule && !dependencyModule->required){ dependencyId = dependency; break; }
			}
			log.Info("Toggle target " + target->id + " (dependency " + dependencyId + ")");

			// 依存を無効化 → target も巻き込まれる
			EnableModule(*catalog, *manifest, target->id);
			const auto dependents = CollectEnabledDependents(*catalog, *manifest, dependencyId);
			log.Check(std::find(dependents.begin(), dependents.end(), target->id) != dependents.end(),
				"Disabling " + dependencyId + " warns about dependent " + target->id);
			ModuleChange change = DisableModuleAndDependents(*catalog, *manifest, dependencyId);
			log.Check(change.ok && !IsModuleEnabled(*catalog, *manifest, target->id) && !IsModuleEnabled(*catalog, *manifest, dependencyId),
				"Disable cascades to dependents");

			// target を有効化 → 依存も自動で有効化
			change = EnableModule(*catalog, *manifest, target->id);
			log.Check(change.ok && IsModuleEnabled(*catalog, *manifest, dependencyId),
				"Enabling " + target->id + " auto-enables " + dependencyId);

			log.Check(project::SaveManifest(*manifest, project::ManifestPathFor(created.root)).ok, "Save manifest after toggles");
			auto again = project::LoadManifest(project::ManifestPathFor(created.root), &error);
			log.Check(again && again->IsModuleEnabled(target->id) && again->IsModuleEnabled(dependencyId), "Toggles persisted in Project.geproject");
		}
		for(const auto& module : catalog->modules){
			if(!module.required) continue;
			const ModuleChange change = DisableModuleAndDependents(*catalog, *manifest, module.id);
			log.Check(!change.ok && IsModuleEnabled(*catalog, *manifest, module.id), "Required " + module.id + " cannot be disabled");
			break;
		}
	}

	// ---- quick check (Global\GameEngineVerifyQueue で直列化した --hidden 起動)
	if(quickCheck){
		const QuickCheckResult check = RunQuickCheck(engine, created.root, 10.0);
		char line[256] = {};
		std::snprintf(line, sizeof(line), "Quick check exit=%u run=%.1f s queue=%.1f s %s", check.exitCode, check.runSeconds,
			check.queueSeconds, check.error.c_str());
		log.Check(check.Ok(), line);
	}

	log.Info(log.Failures() == 0 ? "ALL PASSED" : std::to_string(log.Failures()) + " FAILURE(S)");
	return log.Failures() == 0 ? 0 : 1;
}

} // namespace hub
