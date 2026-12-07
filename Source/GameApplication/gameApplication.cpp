// =======================================================================
//
// gameApplication.cpp
//
// =======================================================================
#include <windows.h>
#include "gameApplication.h"

#include <filesystem>
#include <string>
#include <system_error>

#include "engine.h"
#include "engineContext.h"
#include "Module/ModuleRegistry.h"
#include "Module/ExternalModules.h"
#include "Project/ProjectPaths.h"
#include "Scene/Schema/SchemaLaunchTools.h"
#include "Diagnostics/StartupTimeline.h"

#include <cstdio>

namespace {

std::wstring Utf8ToWide(const std::string& text){
	if(text.empty()) return {};
	const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(static_cast<size_t>(size), L' ');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
	return result;
}

// 対話起動ではダイアログ、--hidden / --background ではデバッガ出力とstderrへ書く。
// どちらの場合も呼び出し側が非0の終了コードで終了する。
void ShowProjectError(const std::wstring& message){
	if(project::IsInteractiveLaunch()){
		MessageBoxW(nullptr, message.c_str(), L"GameEngine - Project Error", MB_OK | MB_ICONERROR);
		return;
	}
	OutputDebugStringW((L"Project Error: " + message + L"\n").c_str());
	const std::u8string utf8 = std::filesystem::path(message).u8string();
	std::fprintf(stderr, "Project Error: %s\n", reinterpret_cast<const char*>(utf8.c_str()));
	std::fflush(stderr);
}

// `--project <root>` を解釈し、Engine Root / Project Root を確定する。
// `--project` が無い場合は従来互換 (カレントディレクトリ = 両Root) で何も変えない。
bool InitializeProject(){
	const project::ProjectLaunchOptions options = project::ParseLaunchOptions(GetCommandLineW());

	std::string error;
	if(!project::Initialize(options, &error)){
		ShowProjectError(
			L"Project を開けませんでした。\n\n" +
			options.projectRoot.wstring() + L"\n\n" + Utf8ToWide(error));
		return false;
	}
	if(!project::HasProject()) return true;

	// Engine同梱DLL (llama / ggml 等の遅延ロード) はカレントディレクトリが
	// Project Rootへ移っても Engine Root から解決させる。
	SetDllDirectoryW(project::EngineRoot().c_str());

	// 従来の相対 "Asset/..." を Project 所有資産として解決させるため、
	// カレントディレクトリを Project Root にする。
	// Engine同梱資産は project::EngineAssetPath() で明示的に解決する。
	std::error_code ec;
	std::filesystem::current_path(project::ProjectRoot(), ec);
	if(ec){
		ShowProjectError(L"Project Root へ移動できませんでした。\n\n" + project::ProjectRoot().wstring());
		return false;
	}
	return true;
}

} // namespace

int GameApplication::Run(HINSTANCE hInstance, int nCmdShow){
	if(auto code = module::TryRunCatalogDump()) return *code; // --dump-module-catalog: Window/Device生成前に終了
	HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	diagnostics::startup::Mark("comInitialized");
	if(FAILED(hr)){
		OutputDebugStringA("CoInitializeEx failed\n");
		return -1;
	}

	int exitCode = 0;

	bool projectOk = false;
	{
		diagnostics::startup::Scope scope("app.project");
		projectOk = InitializeProject();
	}
	if(!projectOk){
		CoUninitialize();
		return -1;
	}
	// --list-module-deployment: Project の有効 Module から配布物へ同梱するファイル一覧を書いて終了 (ISSUE-104)。
	if(auto code = module::TryRunModuleDeploymentList()){
		CoUninitialize();
		return *code;
	}

	EngineContextBuilder builder;
	std::unique_ptr<EngineContext> context = builder.Build();
	if(!context){
		CoUninitialize();
		return -1;
	}
	diagnostics::startup::Mark("modulesRegistered");

	Engine engine;
	bool initialized = false;
	{
		diagnostics::startup::Scope scope("engine.initialize");
		initialized = engine.Initialize(context.get(), hInstance, nCmdShow);
	}
	if(initialized){
		diagnostics::startup::Mark("engineInitialized");
		engine.Run(context.get());
	}
	else{
		exitCode = -1;
		OutputDebugStringA("GameApplication::Run aborted because Engine::Initialize failed\n");
	}

	engine.Shutdown(context.get());
	context.reset();
	// --export-schema / --validate-scene の結果 (問題があれば非0)。
	if(exitCode == 0) exitCode = schema::SchemaLaunchTools::ExitCode();

	CoUninitialize();
	return exitCode;
}
