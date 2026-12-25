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
#include "Export/GameExporter.h"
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

// `--help`: 使えるオプションを標準出力へ書く。ウィンドウは開かない。
// GUI アプリなので、出力先が渡されていない時だけ起動元のコンソールへつなぐ。
bool PrintHelpIfRequested(){
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	bool requested = false;
	for(int i = 1; argv && i < argc; ++i){
		const std::wstring_view option = argv[i];
		requested = requested || option == L"--help" || option == L"-h" || option == L"/?";
	}
	if(argv) LocalFree(argv);
	if(!requested) return false;

	static constexpr char text[] =
		"Usage: GameEngine.exe [options]\n"
		"  --project <dir>              Open a project (folder with Project.geproject)\n"
		"  --scene <path>               Start with this scene\n"
		"  --play                       Start playing at once\n"
		"  --game                       Run as a game, without the editor\n"
		"  --language <code>            Start in this language (ja, en, ...)\n"
		"  --user-data <dir>            Folder for saves, settings and logs\n"
		"  --export-game <dir>          Build a standalone game and exit\n"
		"  --export-configuration <c>   Release (default) or Debug\n"
		"  --validate-scene <path>      Check a scene file and exit\n"
		"  --hidden | --background      Run without showing / without focusing the window\n"
		"  --quit-after-seconds <s>     Exit by itself\n"
		"  --quit-after-frames <n>      Exit by itself\n"
		"  --capture-frame <n> --capture-path <png>   Save a picture\n"
		"  --perf-report <json>         Save frame and GPU timings\n"
		"See Docs/Design/Hub_Project_Module_Platform.md and Tools/Verify/README.md for the rest.\n";
	HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
	if(!out || out == INVALID_HANDLE_VALUE){
		AttachConsole(ATTACH_PARENT_PROCESS);
		out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
	}
	DWORD written = 0;
	if(out && out != INVALID_HANDLE_VALUE) WriteFile(out, text, sizeof(text) - 1, &written, nullptr);
	return true;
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
	if(PrintHelpIfRequested()) return 0; // --help: 何も開かずに終了
	if(auto code = module::TryRunCatalogDump()) return *code; // --dump-module-catalog: Window/Device生成前に終了
	// ゲームは表示スケール (125% など) で引き伸ばされないよう、実ピクセルで描く。Editor は従来どおり。
	if(project::LaunchOptions().gameMode) SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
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

	// --export-game: Project を配れるゲームとして書き出して終了。
	if(auto code = gameexport::TryRunExport()){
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
