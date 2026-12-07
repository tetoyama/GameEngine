// =======================================================================
//
// ExternalModules.cpp
//
// =======================================================================
#include "Module/ExternalModules.h"

#include <windows.h>

#include <cstdio>
#include <memory>
#include <set>

#include "engineContext.h"
#include "DebugTools/DebugSystem.h"
#include "Module/ModuleManifest.h"
#include "Module/ModulePluginAPI.h"
#include "Module/ModuleRegistry.h"
#include "Module/ScriptModuleTables.h"
#include "Platform/Abstraction/DebugOutput.h"
#include "Project/ProjectPaths.h"

namespace module {

namespace {

std::string Utf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::filesystem::path FromUtf8(const std::string& text){
	return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string Win32ErrorText(DWORD code){
	char* buffer = nullptr;
	const DWORD length = FormatMessageA(
		FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
		nullptr, code, MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT), reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
	std::string text = length && buffer ? std::string(buffer, length) : std::string();
	if(buffer) LocalFree(buffer);
	while(!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
	return "Win32 error " + std::to_string(code) + (text.empty() ? "" : " (" + text + ")");
}

// Module ディレクトリの DLL を、そのディレクトリを依存解決の起点にして読む。
// (LoadLibraryEx + LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR: 依存 DLL は Module ディレクトリ → アプリ → System32 の順)
HMODULE LoadFromModuleDirectory(const std::filesystem::path& path, std::string* error){
	std::error_code ec;
	if(!std::filesystem::is_regular_file(path, ec)){
		if(error) *error = "library not found: " + Utf8(path);
		return nullptr;
	}
	HMODULE handle = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	if(!handle && error) *error = "cannot load " + Utf8(path) + ": " + Win32ErrorText(GetLastError());
	return handle;
}

void EmitLog(DebugLogService* log, const std::string& id, int level, const std::string& message){
	const std::string line = "[" + id + "] " + message;
	if(log){
		const LogLevel logLevel = level >= GameEngineModuleLog_Error ? LogLevel::Error
			: level == GameEngineModuleLog_Warning ? LogLevel::Warning : LogLevel::Info;
		log->Log(logLevel, line, "ExternalModule", id, 0);
	} else{
		platform::DebugOutput((line + "\n").c_str());
	}
	if(!project::IsInteractiveLaunch()){
		// 非対話起動 (自動検証) では stderr にも出す。
		std::fprintf(stderr, "ExternalModule %s\n", line.c_str());
		std::fflush(stderr);
	}
}

struct LoadedModule {
	ModuleDescriptor descriptor;
	DebugLogService* log = nullptr;
	std::string directoryUtf8;
	std::string projectRootUtf8;
	GameEngineModuleHost host{};
	std::vector<void*> natives;
	HMODULE library = nullptr;
	GameEngineModuleShutdownFunction shutdown = nullptr;
	bool started = false;
	std::vector<std::string> registeredTables;
};

void HostLog(void* context, int level, const char* message){
	auto* loaded = static_cast<LoadedModule*>(context);
	if(!loaded) return;
	EmitLog(loaded->log, loaded->descriptor.id, level, message ? message : "");
}

int HostRegisterScriptTable(void* context, const char* tableId, uint32_t version, const void* table){
	auto* loaded = static_cast<LoadedModule*>(context);
	if(!loaded || !tableId) return 0;
	const std::string id = tableId;
	const ScriptTableDescriptor* declared = nullptr;
	for(const ScriptTableDescriptor& entry : loaded->descriptor.scriptTables){
		if(entry.id == id) declared = &entry;
	}
	if(!declared){
		// module.yaml の ScriptTables が Hub / catalog に出る一覧なので、宣言していない Table は受け付けない。
		EmitLog(loaded->log, loaded->descriptor.id, GameEngineModuleLog_Error,
			"script table '" + id + "' is not declared in module.yaml ScriptTables (rejected)");
		return 0;
	}
	if(version < declared->version){
		EmitLog(loaded->log, loaded->descriptor.id, GameEngineModuleLog_Warning,
			"script table '" + id + "' registered as version " + std::to_string(version) +
			" but module.yaml declares " + std::to_string(declared->version));
	}
	std::string error;
	if(!ScriptModuleTableRegistry::Instance().Register(id, version, table, loaded->descriptor.id, &error)){
		EmitLog(loaded->log, loaded->descriptor.id, GameEngineModuleLog_Error, error);
		return 0;
	}
	loaded->registeredTables.push_back(id);
	return 1;
}

// 有効な External Module の DLL を保持する Service。EngineContext に 1 つ。
// Shutdown (登録の逆順で呼ばれる) で Module を止めて Table を外し、FreeLibrary は EngineContext の破棄時に行う
// (他 Service の Shutdown 中にスクリプトが Table を引いても nullptr が返るだけで、DLL のコードは残っている)。
class ExternalModuleHostService final : public IService {
public:
	~ExternalModuleHostService() override;
	void Shutdown() override;
	bool Load(const ModuleDescriptor& descriptor, DebugLogService* log, std::string* error);

	static ExternalModuleHostService* For(EngineContext& context);

private:
	void Stop(LoadedModule& module);
	static void Free(LoadedModule& module);

	std::vector<std::unique_ptr<LoadedModule>> m_modules;
};

struct HostBinding {
	EngineContext* context = nullptr;
	ExternalModuleHostService* host = nullptr;
};
HostBinding g_binding;

ExternalModuleHostService* ExternalModuleHostService::For(EngineContext& context){
	if(g_binding.context == &context && g_binding.host) return g_binding.host;
	ExternalModuleHostService* host = context.Register<ExternalModuleHostService>(std::make_unique<ExternalModuleHostService>());
	if(!host) return nullptr;
	g_binding = HostBinding{ &context, host };
	return host;
}

ExternalModuleHostService::~ExternalModuleHostService(){
	Shutdown();
	for(auto iterator = m_modules.rbegin(); iterator != m_modules.rend(); ++iterator) Free(**iterator);
	m_modules.clear();
	if(g_binding.host == this) g_binding = HostBinding{};
}

void ExternalModuleHostService::Shutdown(){
	for(auto iterator = m_modules.rbegin(); iterator != m_modules.rend(); ++iterator) Stop(**iterator);
}

void ExternalModuleHostService::Stop(LoadedModule& module){
	if(module.started){
		module.started = false;
		if(module.shutdown) module.shutdown();
		EmitLog(module.log, module.descriptor.id, GameEngineModuleLog_Info, "stopped");
	}
	ScriptModuleTableRegistry::Instance().UnregisterOwner(module.descriptor.id);
	module.registeredTables.clear();
}

void ExternalModuleHostService::Free(LoadedModule& module){
	if(module.library){
		FreeLibrary(module.library);
		module.library = nullptr;
	}
	for(auto iterator = module.natives.rbegin(); iterator != module.natives.rend(); ++iterator){
		if(*iterator) FreeLibrary(static_cast<HMODULE>(*iterator));
	}
	module.natives.clear();
}

bool ExternalModuleHostService::Load(const ModuleDescriptor& descriptor, DebugLogService* log, std::string* error){
	auto loaded = std::make_unique<LoadedModule>();
	loaded->descriptor = descriptor;
	loaded->log = log;
	loaded->directoryUtf8 = Utf8(descriptor.directory);
	loaded->projectRootUtf8 = Utf8(project::HasProject() ? project::ProjectRoot() : project::EngineRoot());

	auto fail = [&](const std::string& message){
		Stop(*loaded);
		Free(*loaded);
		if(error) *error = message;
		EmitLog(log, descriptor.id, GameEngineModuleLog_Error, message);
		return false;
	};

	std::string nativeError;
	if(!LoadModuleNativeLibraries(descriptor, loaded->natives, &nativeError)) return fail(nativeError);

	if(descriptor.library.empty()){
		EmitLog(log, descriptor.id, GameEngineModuleLog_Info,
			"enabled (no module library; " + std::to_string(loaded->natives.size()) + " native libraries loaded)");
		m_modules.push_back(std::move(loaded));
		return true;
	}

	std::string libraryError;
	loaded->library = LoadFromModuleDirectory(descriptor.directory / FromUtf8(descriptor.library), &libraryError);
	if(!loaded->library) return fail(libraryError);

	auto startup = reinterpret_cast<GameEngineModuleStartupFunction>(
		GetProcAddress(loaded->library, GAMEENGINE_MODULE_STARTUP_SYMBOL));
	if(!startup) return fail(descriptor.library + " does not export " GAMEENGINE_MODULE_STARTUP_SYMBOL);
	loaded->shutdown = reinterpret_cast<GameEngineModuleShutdownFunction>(
		GetProcAddress(loaded->library, GAMEENGINE_MODULE_SHUTDOWN_SYMBOL));

	GameEngineModuleHost& host = loaded->host;
	host.abiVersion = GAMEENGINE_MODULE_ABI_VERSION;
	host.structSize = sizeof(GameEngineModuleHost);
	host.moduleId = loaded->descriptor.id.c_str();
	host.moduleDirectory = loaded->directoryUtf8.c_str();
	host.projectRoot = loaded->projectRootUtf8.c_str();
	host.context = loaded.get();
	host.log = &HostLog;
	host.registerScriptTable = &HostRegisterScriptTable;

	if(!startup(&host)) return fail(std::string(GAMEENGINE_MODULE_STARTUP_SYMBOL) + " returned failure");
	loaded->started = true;

	for(const ScriptTableDescriptor& table : descriptor.scriptTables){
		bool registered = false;
		for(const std::string& id : loaded->registeredTables) registered |= id == table.id;
		if(!registered){
			EmitLog(log, descriptor.id, GameEngineModuleLog_Warning,
				"declared script table '" + table.id + "' was not registered by the module");
		}
	}
	EmitLog(log, descriptor.id, GameEngineModuleLog_Info,
		"loaded " + descriptor.library + " (" + std::to_string(loaded->natives.size()) + " native libraries, " +
		std::to_string(loaded->registeredTables.size()) + " script tables)");
	m_modules.push_back(std::move(loaded));
	return true;
}

class ExternalModule final : public IEngineModule {
public:
	explicit ExternalModule(ModuleDescriptor descriptor) : m_descriptor(std::move(descriptor)){}

	const ModuleDescriptor& Descriptor() const override { return m_descriptor; }

	bool RegisterServices(EngineContext& context) override {
		m_lastError.clear();
		ExternalModuleHostService* host = ExternalModuleHostService::For(context);
		if(!host){
			m_lastError = "cannot register the external module host service";
			return false;
		}
		DebugLogService* log = context.Get<DebugLogService>().get();
		return host->Load(m_descriptor, log, &m_lastError);
	}

	std::string LastError() const override { return m_lastError; }

private:
	ModuleDescriptor m_descriptor;
	std::string m_lastError;
};

} // namespace

std::vector<std::filesystem::path> ExternalModuleRoots(){
	std::vector<std::filesystem::path> roots;
	const std::filesystem::path engineRoot = project::EngineRootForModules();
	if(!engineRoot.empty()) roots.push_back(engineRoot / kModulesDirectoryName);
	for(const std::filesystem::path& path : project::LaunchOptions().modulePaths) roots.push_back(path);
	return roots;
}

void RegisterExternalModules(ModuleRegistry& registry, const std::vector<std::filesystem::path>& roots){
	ModuleManifestScan scan = ScanModuleManifests(roots);
	for(std::string& warning : scan.warnings) registry.AddLoadWarning("External module: " + warning);

	// 依存がすべて登録済みの Module から順に登録する (未知の依存・循環を含む Module は最後まで残る)。
	// ModuleRegistry::Resolve は未知の依存や循環を起動エラーにするので、ここで弾いて起動を守る。
	std::vector<ModuleDescriptor> pending = std::move(scan.modules);
	bool progressed = true;
	while(progressed && !pending.empty()){
		progressed = false;
		for(auto iterator = pending.begin(); iterator != pending.end();){
			bool ready = true;
			for(const std::string& dependency : iterator->dependencies) ready &= registry.Find(dependency) != nullptr;
			if(!ready){
				++iterator;
				continue;
			}
			const std::string id = iterator->id;
			if(registry.Find(id)){
				registry.AddLoadWarning("External module '" + id + "' has the same id as a built-in module (ignored)");
			} else if(!registry.Add(std::make_unique<ExternalModule>(std::move(*iterator)))){
				registry.AddLoadWarning("External module '" + id + "' could not be registered");
			}
			iterator = pending.erase(iterator);
			progressed = true;
		}
	}
	for(const ModuleDescriptor& descriptor : pending){
		std::string missing;
		for(const std::string& dependency : descriptor.dependencies){
			if(!registry.Find(dependency)) missing += (missing.empty() ? "" : ", ") + dependency;
		}
		registry.AddLoadWarning("External module '" + descriptor.id + "' ignored: unresolved dependencies (" + missing + ")");
	}
}

bool LoadModuleNativeLibraries(const ModuleDescriptor& descriptor, std::vector<void*>& handles, std::string* error){
	const std::filesystem::path directory = descriptor.directory.empty() ? project::EngineRootForModules() : descriptor.directory;
	for(const std::string& name : descriptor.nativeLibraries){
		std::string loadError;
		HMODULE handle = LoadFromModuleDirectory(directory / FromUtf8(name), &loadError);
		if(!handle){
			if(error) *error = "native " + loadError;
			return false;
		}
		handles.push_back(handle);
	}
	return true;
}

std::optional<int> TryRunModuleDeploymentList(){
	const project::ProjectLaunchOptions& options = project::LaunchOptions();
	if(options.moduleDeploymentPath.empty()) return std::nullopt;

	DeployTarget target = DeployTarget::Player;
	if(options.deployTarget == "portable") target = DeployTarget::Portable;
	else if(options.deployTarget != "player"){
		std::fprintf(stderr, "--deploy-target must be player or portable (got '%s')\n", options.deployTarget.c_str());
		return 2;
	}

	const ModuleRegistry& registry = ModuleRegistry::Builtin();
	const ModuleResolution resolution = registry.Resolve(project::ActiveManifest(), project::HasProject(), options.disabledModules);
	if(!resolution.ok){
		for(const std::string& message : resolution.errors) std::fprintf(stderr, "EngineModule error: %s\n", message.c_str());
		return 1;
	}
	const ModuleDeployment deployment = CollectModuleDeployment(registry, resolution, project::ActiveManifest(), project::HasProject(), target);
	std::string error;
	if(!WriteModuleDeployment(deployment, options.moduleDeploymentPath, &error)){
		std::fprintf(stderr, "--list-module-deployment failed: %s\n", error.c_str());
		return 1;
	}
	for(const std::string& message : deployment.errors) std::fprintf(stderr, "Module deployment error: %s\n", message.c_str());
	return deployment.errors.empty() ? 0 : 3;
}

} // namespace module
