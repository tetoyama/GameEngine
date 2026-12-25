// =======================================================================
//
// ScriptHotReloadService.cpp
//
// =======================================================================
#include "Build/ScriptHotReloadService.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

#include "Assets/FileWatchService.h"
#include "Build/BackgroundJob.h"
#include "Build/ScriptLocation.h"
#include "DebugTools/DebugSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Script/ScriptSystem.h"

namespace fs = std::filesystem;
using namespace assets::filewatch;

namespace {

constexpr const char* kLogSource = "ScriptHotReload";
constexpr const char* kEngineRootId = "engine.script";
constexpr const char* kProjectRootId = "project.script";
constexpr const char* kModuleRootId = "script.module";
constexpr int kMaxReloadAttempts = 3;
constexpr auto kRetryDelay = std::chrono::milliseconds(300);
constexpr size_t kMaxErrorLines = 20;

ScriptHotReloadService* g_active = nullptr;

// `--script-auto-build on|off` (無ければ nullopt)。
std::optional<bool> LaunchOverride(){
	std::optional<bool> result;
	int argc = 0;
	if(LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)){
		for(int i = 0; i + 1 < argc; ++i){
			if(std::wstring_view(argv[i]) != L"--script-auto-build") continue;
			const std::wstring_view value(argv[i + 1]);
			if(value == L"on" || value == L"1" || value == L"true") result = true;
			else if(value == L"off" || value == L"0" || value == L"false") result = false;
		}
		LocalFree(argv);
	}
	return result;
}

} // namespace

ScriptHotReloadService* ScriptHotReloadService::Active(){
	return g_active;
}

ScriptHotReloadService::ScriptHotReloadService(){
	g_active = this;
}

ScriptHotReloadService::~ScriptHotReloadService(){
	Shutdown();
}

void ScriptHotReloadService::Shutdown(){
	StopWatching();
	m_available = false;
	m_enabled = false;
	m_job.reset();
	m_deps = {};
	if(g_active == this) g_active = nullptr;
}

void ScriptHotReloadService::Initialize(const Dependencies& dependencies){
	m_deps = dependencies;
	Locate();
	// 配布された Engine などでソースが無ければ何もしない。
	m_available = m_deps.scenes && m_deps.watch && scriptbuild::HasScriptProject();
	if(!m_available) return;
	m_loadedTime = ModuleTime(); // ScriptSystem::Initialize が読み込んだもの

	// 非対話起動 (検証) は既定で無効: 検証中にビルドを走らせない。
	bool enabled = project::IsInteractiveLaunch();
	if(const std::optional<bool> launch = LaunchOverride()) enabled = *launch;
	SetEnabled(enabled);

	// 無い、または別の構成や別のビルドの Engine 用で読み込めなかった。自動ビルドが有効なら作り直す。
	SystemRegistry* systems = m_deps.scenes->GetSystemRegistry();
	const ScriptSystem* scripts = systems ? systems->GetSystem<ScriptSystem>() : nullptr;
	if(scripts && !scripts->GetScriptModule()){
		m_loadedTime = {};
		if(m_enabled) m_dirty = true;
	}
}

void ScriptHotReloadService::Locate(){
	m_root = scriptbuild::EngineScriptRoot();
	m_projectRoot = scriptbuild::ProjectScriptRoot();
	m_module = scriptbuild::ModulePath();
}

void ScriptHotReloadService::OnSourcesChanged(){
	if(!m_available) return;
	const fs::path before = m_module;
	Locate();
	if(m_module == before) return;
	// Project の最初の Script ができた (か無くなった)。使う DLL が変わる。
	StopWatching();
	if(m_enabled) EnsureWatching();
	m_loadedTime = {};
	m_dirty = true;
}

void ScriptHotReloadService::EnsureWatching(){
	if(m_subscription != 0) return;
	std::error_code error;
	fs::create_directories(m_module.parent_path(), error); // まだビルドしていなくても監視できるように
	std::vector<std::string> roots;
	const auto add = [&](const char* id, const fs::path& folder){
		if(folder.empty()) return;
		if(m_deps.watch->AddRoot(id, folder)) roots.push_back(id);
		else if(m_deps.debug) m_deps.debug->Log(LogLevel::Warning, "Script auto build: cannot watch " + project::PathToUtf8(folder), kLogSource, __FILE__, __LINE__);
	};
	add(kEngineRootId, m_root);
	add(kProjectRootId, m_projectRoot);
	if(!m_projectRoot.empty()) add(kModuleRootId, m_module.parent_path()); // Engine の DLL は m_root の中
	if(!roots.empty()) m_subscription = m_deps.watch->Subscribe([this](const FileChangeBatch& batch){ OnBatch(batch); }, roots);
}

void ScriptHotReloadService::StopWatching(){
	if(m_deps.watch && m_subscription != 0){
		m_deps.watch->Unsubscribe(m_subscription);
		for(const char* id : { kEngineRootId, kProjectRootId, kModuleRootId }) m_deps.watch->RemoveRoot(id);
	}
	m_subscription = 0;
}

void ScriptHotReloadService::SetEnabled(bool enabled){
	if(!m_available) return;
	const bool changed = m_enabled != enabled;
	m_enabled = enabled;
	if(enabled) EnsureWatching();
	if(changed && m_deps.debug) m_deps.debug->Info(std::string("Script auto build ") + (enabled ? "enabled" : "disabled"), kLogSource);
	if(changed && enabled) RequestReloadIfNewer();
}

void ScriptHotReloadService::BuildNow(){
	if(!m_available) return;
	OnSourcesChanged(); // 手で足した最初のソースも拾う
	if(jobs::RunningJob(jobs::kScriptBuildKind)){
		Report(false, "a script build is already running");
		return;
	}
	StartBuild();
}

bool ScriptHotReloadService::ReloadNow(){
	m_reloadPending = false;
	m_waitingForStop = false;
	const bool ok = Reload();
	if(ok){
		++m_status.reloads;
		Report(true, "Script.dll reloaded");
	} else{
		++m_status.failures;
		Report(false, "reloading Script.dll failed; the previous scripts stay loaded");
	}
	return ok;
}

void ScriptHotReloadService::OnBatch(const FileChangeBatch& batch){
	bool moduleChanged = false;
	for(const FileChange& change : batch.changes){
		if(scriptbuild::SamePath(change.path, m_module)) moduleChanged = true;
		else if(IsSource(change.path)) m_dirty = true;
	}
	if(!batch.overflowRoots.empty()){
		// どのファイルか分からない。ビルドの出力であふれただけなら、またビルドしない。
		if(NewestSourceTime() > m_buildStart) m_dirty = true;
		moduleChanged = true;
	}
	// 自分のビルドの出力は FinishBuild が見る。
	if(moduleChanged && m_enabled && !m_job) RequestReloadIfNewer();
}

void ScriptHotReloadService::Update(){
	if(!m_available) return;
	if(m_job && !m_job->Running()) FinishBuild();

	const bool building = jobs::RunningJob(jobs::kScriptBuildKind) != nullptr;
	if(m_reloadPending && !building && std::chrono::steady_clock::now() >= m_reloadDue){
		// State は停止の要求時に変わり、再生前の Scene への復元は次の Update。復元が済む (OldState が揃う) まで待つ。
		const SceneManager& scenes = *m_deps.scenes;
		if(scenes.State != SceneManagerState::Stopped || scenes.OldState != scenes.State){
			if(!m_waitingForStop){
				m_waitingForStop = true;
				Report(true, "Script.dll is ready; it is reloaded when play mode stops");
			}
		} else if(Reload()){
			m_reloadPending = false;
			m_waitingForStop = false;
			++m_status.reloads;
			Report(true, "Script.dll reloaded");
		} else if(++m_reloadAttempt >= kMaxReloadAttempts){
			m_reloadPending = false;
			++m_status.failures;
			Report(false, "reloading Script.dll failed; the previous scripts stay loaded");
		} else{
			m_reloadDue = std::chrono::steady_clock::now() + kRetryDelay; // リンカやウイルス対策がまだ掴んでいる
		}
	}
	if(m_enabled && m_dirty && !building) StartBuild();
}

void ScriptHotReloadService::StartBuild(){
	m_dirty = false;
	m_buildStart = FileTime::clock::now();
	std::string error;
	m_job = jobs::StartScriptBuild(&error);
	if(!m_job){
		++m_status.failures;
		Report(false, "script build could not start: " + error);
		return;
	}
	m_status.lastJob = m_job->id;
	Report(true, "building Script.dll");
}

void ScriptHotReloadService::FinishBuild(){
	const std::shared_ptr<jobs::Job> job = std::move(m_job);
	m_job.reset();
	std::string state, error;
	double seconds = 0.0;
	std::vector<std::string> errors;
	{
		std::lock_guard lock(job->mutex);
		state = job->state;
		error = job->error;
		seconds = job->seconds;
		for(const std::string& line : job->lines){
			if(errors.size() < kMaxErrorLines && scriptbuild::IsErrorLine(line) &&
				std::find(errors.begin(), errors.end(), line) == errors.end()) errors.push_back(line);
		}
	}
	if(state != "succeeded"){
		++m_status.failures;
		for(const std::string& line : errors) if(m_deps.debug) m_deps.debug->Error(line, kLogSource);
		Report(false, "script build failed: " + error + "; the previous scripts stay loaded");
		return;
	}
	++m_status.builds;
	char duration[32];
	std::snprintf(duration, sizeof(duration), "%.1f s", seconds);
	Report(true, std::string("script build succeeded (") + duration + ")");
	RequestReloadIfNewer();
}

void ScriptHotReloadService::RequestReloadIfNewer(){
	const FileTime time = ModuleTime();
	if(time == FileTime{} || time == m_loadedTime) return;
	m_reloadPending = true;
	m_reloadAttempt = 0;
	m_reloadDue = {};
}

bool ScriptHotReloadService::Reload(){
	SystemRegistry* systems = m_deps.scenes ? m_deps.scenes->GetSystemRegistry() : nullptr;
	ScriptSystem* scripts = systems ? systems->GetSystem<ScriptSystem>() : nullptr;
	if(!scripts) return false;
	const FileTime time = ModuleTime(); // 読み込み中に書き換わったら、次の変更としてもう一度読む
	if(!scripts->ReloadScriptDLL(ScriptSystem::DefaultScriptDllPath().c_str())) return false;
	m_loadedTime = time;
	return true;
}

bool ScriptHotReloadService::IsSource(const fs::path& path) const {
	return scriptbuild::Classify(path, m_root) == scriptbuild::Category::Source ||
		(!m_projectRoot.empty() && scriptbuild::Classify(path, m_projectRoot) == scriptbuild::Category::Source);
}

ScriptHotReloadService::FileTime ScriptHotReloadService::ModuleTime() const {
	std::error_code error;
	const FileTime time = fs::last_write_time(m_module, error);
	return error ? FileTime{} : time;
}

ScriptHotReloadService::FileTime ScriptHotReloadService::NewestSourceTime() const {
	FileTime newest{};
	for(const fs::path& root : { m_root, m_projectRoot }){
		if(root.empty()) continue;
		std::error_code error;
		for(fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)){
			if(!IsSource(it->path())) continue;
			std::error_code timeError;
			const FileTime time = it->last_write_time(timeError);
			if(!timeError && time > newest) newest = time;
		}
	}
	return newest;
}

void ScriptHotReloadService::Report(bool ok, const std::string& message){
	m_status.message = message;
	if(!m_deps.debug) return;
	if(ok) m_deps.debug->Info(message, kLogSource);
	else m_deps.debug->Error(message, kLogSource);
}

ScriptHotReloadService::Status ScriptHotReloadService::GetStatus() const {
	Status status = m_status;
	status.available = m_available;
	status.enabled = m_enabled;
	status.building = jobs::RunningJob(jobs::kScriptBuildKind) != nullptr;
	status.sourcesDirty = m_dirty;
	status.reloadPending = m_reloadPending;
	return status;
}
