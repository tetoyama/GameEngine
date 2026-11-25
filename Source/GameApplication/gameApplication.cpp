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
#include "Project/ProjectPaths.h"

namespace {

std::wstring Utf8ToWide(const std::string& text){
	if(text.empty()) return {};
	const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(static_cast<size_t>(size), L' ');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
	return result;
}

void ShowProjectError(const std::wstring& message){
	MessageBoxW(nullptr, message.c_str(), L"GameEngine - Project Error", MB_OK | MB_ICONERROR);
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
	HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if(FAILED(hr)){
		OutputDebugStringA("CoInitializeEx failed\n");
		return -1;
	}

	int exitCode = 0;

	if(!InitializeProject()){
		CoUninitialize();
		return -1;
	}

	EngineContextBuilder builder;
	std::unique_ptr<EngineContext> context = builder.Build();
	if(!context){
		CoUninitialize();
		return -1;
	}

	Engine engine;
	if(engine.Initialize(context.get(), hInstance, nCmdShow)){
		engine.Run(context.get());
	}
	else{
		exitCode = -1;
		OutputDebugStringA("GameApplication::Run aborted because Engine::Initialize failed\n");
	}

	engine.Shutdown(context.get());
	context.reset();

	CoUninitialize();
	return exitCode;
}
