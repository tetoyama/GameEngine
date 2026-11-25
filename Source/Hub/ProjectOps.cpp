// =======================================================================
//
// ProjectOps.cpp
//
// =======================================================================
#include "ProjectOps.h"

#include "HubPlatform.h"
#include "HubText.h"
#include "ModuleCatalog.h"

#include "Engine/Project/ProjectManifest.h"

#include <algorithm>

namespace hub {

namespace {

bool IsEngineRootCandidate(const std::filesystem::path& directory) {
	std::error_code ec;
	return std::filesystem::is_directory(directory / L"Templates", ec) ||
		std::filesystem::is_directory(directory / L"Asset" / L"Shader", ec);
}

} // namespace

std::filesystem::path DetectEngineRoot(const std::filesystem::path& exePath) {
	const std::filesystem::path exeDirectory = exePath.parent_path();
	std::filesystem::path current = exeDirectory;
	for(int depth = 0; depth < 5 && !current.empty(); ++depth){
		if(IsEngineRootCandidate(current)) return current;
		const std::filesystem::path parent = current.parent_path();
		if(parent == current) break;
		current = parent;
	}
	return exeDirectory;
}

std::filesystem::path EffectiveEngineRoot(const EngineInstall& engine) {
	return engine.engineRoot.empty() ? DetectEngineRoot(engine.exePath) : engine.engineRoot;
}

std::vector<std::filesystem::path> DetectEngineCandidates(const std::filesystem::path& hubExePath) {
	std::vector<std::filesystem::path> result;
	auto consider = [&](const std::filesystem::path& candidate) {
		std::error_code ec;
		if(!std::filesystem::is_regular_file(candidate, ec)) return;
		const std::filesystem::path normalized = candidate.lexically_normal();
		for(const auto& existing : result){
			if(SamePath(existing, normalized)) return;
		}
		result.push_back(normalized);
	};

	std::filesystem::path current = hubExePath.parent_path();
	for(int depth = 0; depth < 5 && !current.empty(); ++depth){
		consider(current / L"GameEngine.exe");
		consider(current / L"GameEngine" / L"x64" / L"Release" / L"GameEngine.exe");
		consider(current / L"GameEngine" / L"x64" / L"Debug" / L"GameEngine.exe");
		const std::filesystem::path parent = current.parent_path();
		if(parent == current) break;
		current = parent;
	}
	return result;
}

std::vector<ProjectTemplate> ListTemplates(const std::filesystem::path& engineRoot) {
	std::vector<ProjectTemplate> result;
	std::error_code ec;
	const std::filesystem::path templates = engineRoot / L"Templates";
	if(!std::filesystem::is_directory(templates, ec)) return result;
	for(const auto& entry : std::filesystem::directory_iterator(templates, ec)){
		if(!entry.is_directory(ec)) continue;
		result.push_back(ProjectTemplate{ PathToUtf8(entry.path().filename()), entry.path() });
	}
	std::sort(result.begin(), result.end(), [](const ProjectTemplate& a, const ProjectTemplate& b) {
		// BlankProject を先頭に。
		const bool aBlank = a.name == "BlankProject";
		const bool bBlank = b.name == "BlankProject";
		if(aBlank != bBlank) return aBlank;
		return a.name < b.name;
	});
	return result;
}

std::string ValidateProjectName(const std::string& name) {
	if(name.empty()) return "Enter a project name.";
	if(name.size() > 64) return "Project name is too long (max 64 bytes).";
	if(name.front() == ' ' || name.back() == ' ' || name.back() == '.') return "Project name must not start/end with a space or end with a dot.";
	for(char c : name){
		if(static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos){
			return "Project name contains a character that is not allowed in folder names.";
		}
	}
	static const char* kReserved[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "LPT1", "LPT2", "LPT3" };
	for(const char* reserved : kReserved){
		if(_stricmp(name.c_str(), reserved) == 0) return "That name is reserved by Windows.";
	}
	return {};
}

CreateProjectResult CreateProject(const CreateProjectRequest& request) {
	CreateProjectResult result;
	if(std::string nameError = ValidateProjectName(request.name); !nameError.empty()){
		result.error = std::move(nameError);
		return result;
	}
	std::error_code ec;
	if(request.location.empty() || !std::filesystem::is_directory(request.location, ec)){
		result.error = "Location folder does not exist.";
		return result;
	}

	const std::filesystem::path root = request.location / PathFromUtf8(request.name);
	if(std::filesystem::exists(root, ec) && !std::filesystem::is_empty(root, ec)){
		result.error = "Folder already exists and is not empty: " + PathToUtf8(root);
		return result;
	}
	std::filesystem::create_directories(root, ec);
	if(ec){
		result.error = "Cannot create project folder: " + ec.message();
		return result;
	}

	project::ProjectManifest manifest;
	bool usedTemplateManifest = false;

	if(request.templateDirectory && std::filesystem::is_directory(*request.templateDirectory, ec)){
		std::filesystem::copy(*request.templateDirectory, root,
			std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
		if(ec){
			result.error = "Failed to copy template: " + ec.message();
			return result;
		}
		const std::filesystem::path templateManifest = project::ManifestPathFor(root);
		if(std::filesystem::is_regular_file(templateManifest, ec)){
			std::string error;
			if(auto loaded = project::LoadManifest(templateManifest, &error)){
				manifest = std::move(*loaded);
				usedTemplateManifest = true;
			} else {
				result.notes.push_back("Template manifest ignored: " + error);
			}
		}
		result.notes.push_back("Copied template " + PathToUtf8(request.templateDirectory->filename()));
	} else {
		std::filesystem::create_directories(root / L"Asset" / L"Scene", ec);
		if(ec){
			result.error = "Cannot create Asset/Scene: " + ec.message();
			return result;
		}
		result.notes.push_back("No template available: created a minimal Asset/Scene skeleton");
	}

	manifest.formatVersion = project::kManifestFormatVersion;
	manifest.name = request.name;
	manifest.engineVersion = request.engineVersion;
	if(manifest.assetDirectory.empty()) manifest.assetDirectory = "Asset";
	if(!usedTemplateManifest) manifest.modules.clear();

	if(request.catalog){
		ApplyDefaultModules(*request.catalog, manifest);
	} else {
		result.notes.push_back("Module catalog unavailable: Modules left as the engine defaults");
	}

	const project::ManifestResult saved = project::SaveManifest(manifest, project::ManifestPathFor(root));
	if(!saved.ok){
		result.error = saved.error;
		return result;
	}
	result.ok = true;
	result.root = root;
	return result;
}

ProjectSummary LoadProjectSummary(const std::filesystem::path& root) {
	ProjectSummary summary;
	if(!project::IsProjectDirectory(root)){
		summary.error = "Project.geproject not found";
		return summary;
	}
	std::string error;
	auto manifest = project::LoadManifest(project::ManifestPathFor(root), &error);
	if(!manifest){
		summary.error = error;
		return summary;
	}
	summary.exists = true;
	summary.name = manifest->name;
	summary.engineVersion = manifest->engineVersion;
	summary.moduleCount = manifest->modules.size();
	return summary;
}

bool LaunchEngine(const EngineInstall& engine, const std::filesystem::path& projectRoot, std::string* error) {
	std::error_code ec;
	if(!std::filesystem::is_regular_file(engine.exePath, ec)){
		if(error) *error = "Engine executable not found: " + PathToUtf8(engine.exePath);
		return false;
	}
	if(!project::IsProjectDirectory(projectRoot)){
		if(error) *error = "Project.geproject not found in " + PathToUtf8(projectRoot);
		return false;
	}
	const std::filesystem::path engineRoot = EffectiveEngineRoot(engine);

	ProcessOptions options;
	options.executable = engine.exePath;
	options.arguments = { L"--project", projectRoot.wstring() };
	// 開発レイアウト (exe が Engine Root の下にある) では Engine Root を明示する。
	if(!SamePath(engineRoot, engine.exePath.parent_path())){
		options.arguments.push_back(L"--engine-root");
		options.arguments.push_back(engineRoot.wstring());
	}
	options.workingDirectory = engineRoot;
	return LaunchDetached(options, error);
}

} // namespace hub
