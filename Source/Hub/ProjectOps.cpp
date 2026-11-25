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
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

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

namespace {

ProcessOptions EngineProcessOptions(const EngineInstall& engine, const std::filesystem::path& projectRoot) {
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
	return options;
}

std::string JsonEscape(const std::string& text) {
	std::string out;
	for(char c : text){
		if(c == '"' || c == '\\'){ out.push_back('\\'); out.push_back(c); }
		else if(static_cast<unsigned char>(c) < 0x20){ char buffer[8]; std::snprintf(buffer, sizeof(buffer), "\\u%04x", c); out += buffer; }
		else out.push_back(c);
	}
	return out;
}

// Invoke-EngineCheck.ps1 と同じ %LOCALAPPDATA%\\GameEngineVerify\\history.jsonl へ1行追記する。
void AppendVerifyHistory(const EngineInstall& engine, const std::filesystem::path& projectRoot, double seconds, const QuickCheckResult& result) {
	const char* localAppData = std::getenv("LOCALAPPDATA");
	if(!localAppData) return;
	const std::filesystem::path directory = std::filesystem::path(Widen(localAppData)) / L"GameEngineVerify";
	std::error_code ec;
	std::filesystem::create_directories(directory, ec);
	const std::time_t now = std::time(nullptr);
	std::tm local{};
	localtime_s(&local, &now);
	char time[40] = {};
	std::strftime(time, sizeof(time), "%Y-%m-%dT%H:%M:%S", &local);
	const std::string configuration = PathToUtf8(engine.exePath.parent_path().filename());
	std::ostringstream line;
	line.setf(std::ios::fixed);
	line.precision(1);
	line << "{\"time\":\"" << time << "\",\"label\":\"hub quick check\",\"repository\":\"" << JsonEscape(PathToUtf8(EffectiveEngineRoot(engine)))
		<< "\",\"configuration\":\"" << JsonEscape(configuration) << "\",\"project\":\"" << JsonEscape(PathToUtf8(projectRoot))
		<< "\",\"mode\":\"Hidden\",\"seconds\":" << seconds << ",\"queueWait\":" << result.queueSeconds
		<< ",\"runSeconds\":" << result.runSeconds << ",\"exitCode\":" << result.exitCode
		<< ",\"timedOut\":" << (result.timedOut ? "true" : "false") << "}";
	std::ofstream stream(directory / L"history.jsonl", std::ios::binary | std::ios::app);
	stream << line.str() << "\n";
}

} // namespace

bool LaunchEngine(const EngineInstall& engine, const std::filesystem::path& projectRoot, std::string* error, bool background) {
	std::error_code ec;
	if(!std::filesystem::is_regular_file(engine.exePath, ec)){
		if(error) *error = "Engine executable not found: " + PathToUtf8(engine.exePath);
		return false;
	}
	if(!project::IsProjectDirectory(projectRoot)){
		if(error) *error = "Project.geproject not found in " + PathToUtf8(projectRoot);
		return false;
	}
	ProcessOptions options = EngineProcessOptions(engine, projectRoot);
	if(background) options.arguments.push_back(L"--background");
	return LaunchDetached(options, error);
}

QuickCheckResult RunQuickCheck(const EngineInstall& engine, const std::filesystem::path& projectRoot,
	double quitAfterSeconds, std::uint32_t runTimeoutMs, std::uint32_t queueTimeoutMs, std::atomic<int>* phase) {
	using Clock = std::chrono::steady_clock;
	auto setPhase = [&](QuickCheckPhase value) { if(phase) phase->store(static_cast<int>(value)); };
	QuickCheckResult result;

	std::error_code ec;
	if(!std::filesystem::is_regular_file(engine.exePath, ec)){
		result.error = "Engine executable not found: " + PathToUtf8(engine.exePath);
		setPhase(QuickCheckPhase::Finished);
		return result;
	}

	setPhase(QuickCheckPhase::Queued);
	const auto queueStart = Clock::now();
	NamedMutexGuard queue;
	bool acquired = false;
	bool cancelled = false;
	// 中断できるよう短い間隔で取得を試みる。
	while(!acquired){
		std::string attemptError;
		acquired = queue.Acquire(kVerifyQueueMutexName, 250, &attemptError);
		if(acquired) break;
		if(attemptError != "Timed out waiting for the verify queue"){
			result.error = attemptError;
			break;
		}
		if(phase && phase->load() == static_cast<int>(QuickCheckPhase::Cancelled)){
			cancelled = true;
			result.error = "Cancelled while waiting in the verify queue";
			break;
		}
		if(Clock::now() - queueStart > std::chrono::milliseconds(queueTimeoutMs)){
			result.error = "Timed out waiting for the verify queue";
			break;
		}
	}
	result.queueSeconds = std::chrono::duration<double>(Clock::now() - queueStart).count();
	if(cancelled){
		setPhase(QuickCheckPhase::Finished);
		return result;
	}
	if(!acquired){
		result.queueTimedOut = true;
		result.exitCode = 125;
		setPhase(QuickCheckPhase::Finished);
		return result;
	}

	if(phase){
		int expected = static_cast<int>(QuickCheckPhase::Queued);
		if(!phase->compare_exchange_strong(expected, static_cast<int>(QuickCheckPhase::Running))){
			result.error = "Cancelled while waiting in the verify queue";
			setPhase(QuickCheckPhase::Finished);
			return result;
		}
	}
	ProcessOptions options = EngineProcessOptions(engine, projectRoot);
	char seconds[32] = {};
	std::snprintf(seconds, sizeof(seconds), "%g", quitAfterSeconds);
	options.arguments.push_back(L"--hidden");
	options.arguments.push_back(L"--quit-after-seconds");
	options.arguments.push_back(Widen(seconds));

	const auto runStart = Clock::now();
	const ProcessResult process = RunAndWait(options, runTimeoutMs);
	result.runSeconds = std::chrono::duration<double>(Clock::now() - runStart).count();
	result.started = process.started;
	if(!process.started){
		result.error = process.error;
	} else {
		result.timedOut = process.timedOut;
		result.exitCode = process.timedOut ? 124u : process.exitCode;
		AppendVerifyHistory(engine, projectRoot, quitAfterSeconds, result);
	}
	setPhase(QuickCheckPhase::Finished);
	return result;
}

} // namespace hub
