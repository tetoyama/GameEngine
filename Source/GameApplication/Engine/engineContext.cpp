// =======================================================================
//
// engineContext.cpp
//
// =======================================================================

#include <memory>
#include <cstdio>
#include <string>
#include "engineContext.h"

#include "Module/ModuleRegistry.h"
#include "Module/ScriptModuleTables.h"
#include "Project/ProjectPaths.h"
#ifndef GAMEENGINE_PORTABLE
#include "Automation/AutomationService.h"
#endif
#include "Platform/Abstraction/DebugOutput.h"

// Service の生成と登録は Engine Module (Module/BuiltinModules.cpp) が行う。
// 登録順は ModuleRegistry が依存関係から決め、同順位は宣言順を保つ。
// EngineContext::Shutdown() は登録の逆順に終了するので、依存先は依存元より後に終了する。
// (RHI は Graphics の後、AgentOS は LLAMA の後に登録される)

std::unique_ptr<EngineContext> EngineContextBuilder::Build(){
	return Build(project::ActiveManifest(), project::HasProject());
}

std::unique_ptr<EngineContext> EngineContextBuilder::Build(const project::ProjectManifest& manifest, bool hasProject){
	module::ModuleRegistry& registry = module::ModuleRegistry::Builtin();
	// `--automation-port <port>` は engine.automation を起動オプションで有効化する。
	std::vector<std::string> launchEnabled;
#ifndef GAMEENGINE_PORTABLE
	if(automation::ParsePortFromCommandLine()) launchEnabled.push_back("engine.automation");
#endif
	module::ModuleResolution resolution = registry.Resolve(manifest, hasProject, project::LaunchOptions().disabledModules, launchEnabled);

	for(const std::string& warning : resolution.warnings){
		platform::DebugOutput(("EngineModule warning: " + warning + "\n").c_str());
	}
	for(const std::string& error : resolution.errors){
		platform::DebugOutput(("EngineModule error: " + error + "\n").c_str());
	}

	if(!project::IsInteractiveLaunch()){
		// 非対話起動 (自動検証) ではstderrへも出す。Invoke-EngineCheck.ps1 がログに残す。
		for(const std::string& warning : resolution.warnings) std::fprintf(stderr, "EngineModule warning: %s\n", warning.c_str());
		std::string active;
		for(const std::string& id : resolution.order) active += " " + id;
		std::fprintf(stderr, "EngineModule active:%s\n", active.c_str());
	}

	module::SetBootResolution(resolution);
	if(!resolution.ok){
		std::string message = "Engine module configuration is invalid:\n";
		for(const std::string& error : resolution.errors) message += "- " + error + "\n";
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
		if(project::IsInteractiveLaunch()) MessageBoxA(nullptr, message.c_str(), "GameEngine", MB_OK | MB_ICONERROR);
		else{ OutputDebugStringA(message.c_str()); std::fputs(message.c_str(), stderr); }
#else
		std::fputs(message.c_str(), stderr);
#endif // Invoke-EngineCheck.ps1 captures stderr
		return nullptr;
	}

	std::unique_ptr<EngineContext> context = std::make_unique<EngineContext>();
	std::string error;
	if(!registry.RegisterServices(*context, resolution, &error)){
		platform::DebugOutput(("EngineContextBuilder::Build failed: " + error + "\n").c_str());
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
		if(project::IsInteractiveLaunch()) MessageBoxA(nullptr, error.c_str(), "GameEngine", MB_OK | MB_ICONERROR);
#endif
		if(!project::IsInteractiveLaunch()) std::fprintf(stderr, "EngineContextBuilder::Build failed: %s\n", error.c_str());
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
		// ここまでの Service は生成されただけで Engine::Initialize 前。Shutdown() は初期化済みを前提にするもの
		// (ImGuiService は ImGui Context の破棄でアクセス違反) があるので呼ばず、破棄だけする。
		// Module (External Module の DLL 不足など) の登録失敗で起動を止めたときに落ちないように (ISSUE-104)。
		context.reset();
#else
		context->Shutdown();
#endif
		return nullptr;
	}
	if(!project::IsInteractiveLaunch()){
		// オプトイン Module がスクリプトへ公開した API Table (ISSUE-104)。自動検証が読む。
		std::string tables;
		for(const module::ScriptTableEntry& entry : module::ScriptModuleTableRegistry::Instance().Entries()){
			tables += " " + entry.id + "@" + std::to_string(entry.version) + "(" + entry.owner + ")";
		}
		std::fprintf(stderr, "EngineModule script tables:%s\n", tables.empty() ? " (none)" : tables.c_str());
	}
	return context;
}

EngineContext::~EngineContext(){
	for(auto iterator = m_serviceOrder.rbegin(); iterator != m_serviceOrder.rend(); ++iterator){
		m_services.erase(*iterator);
	}
}

void EngineContext::Shutdown(){
	for(auto iterator = m_serviceOrder.rbegin();
		iterator != m_serviceOrder.rend();
		++iterator){
		auto found = m_services.find(*iterator);
		if(found != m_services.end() && found->second){
			found->second->Shutdown();
		}
	}

	for(auto iterator = m_serviceOrder.rbegin();
		iterator != m_serviceOrder.rend();
		++iterator){
		m_services.erase(*iterator);
	}
	m_serviceOrder.clear();
}
