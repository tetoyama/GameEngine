// =======================================================================
// 
// main.cpp
// 
// =======================================================================

// -----------------------------------------------------------------------
// インクルード
// -----------------------------------------------------------------------
#include <windows.h>
#include "buildSetting.h"
#include "gameApplication.h"

//デバッグ用
#ifdef _DEBUG_BUILD
#define _CRTDBG_MAP_ALLOC  
#include <cstdlib>  
#include <crtdbg.h>
#endif
#include <exception>
#include <cstdio>
#include <cstdlib>
#include <crtdbg.h>
#include "GameApplication/Service/Project/ProjectPaths.h"
#include "GameApplication/Engine/Diagnostics/StartupTimeline.h"

// 致命的エラーの通知。--hidden / --background 起動ではダイアログで停止させず、
// デバッガ出力とstderrへ書いて終了コードで知らせる。
static void ReportFatalError(const char* message) {
    if(project::IsInteractiveLaunch()){
        MessageBoxA(nullptr, message, "Fatal Error", MB_OK | MB_ICONERROR);
        return;
    }
    OutputDebugStringA("Fatal Error: ");
    OutputDebugStringA(message);
    OutputDebugStringA("\n");
    std::fprintf(stderr, "Fatal Error: %s\n", message);
}

// 非対話起動では、CRTのassert / エラーダイアログ ("Debug Assertion Failed" 等) と
// WERのクラッシュダイアログを出さず、stderr / デバッガ出力へ流して異常終了させる。
static void SuppressSystemDialogsIfNonInteractive() {
    if(project::IsInteractiveLaunch()) return;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_error_mode(_OUT_TO_STDERR); // assert() は _CrtSetReportMode を見ない
    for(int type : { _CRT_ERROR, _CRT_ASSERT }){ // _CRT_WARN (leak dump) stays debugger-only
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
}

// -----------------------------------------------------------------------
// Windowsアプリケーションのエントリーポイント
// -----------------------------------------------------------------------
int WINAPI WinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ LPSTR lpCmdLine, _In_ int nCmdShow) {
    // 起動計測 (ISSUE-095): ここまでがプロセス生成からの DLL ロードと静的初期化。
    diagnostics::startup::Mark("main");

    #ifdef _DEBUG_BUILD
    // メモリリークチェックを有効にする（アプリ終了時にリークを報告）
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
    #endif

    SuppressSystemDialogsIfNonInteractive();

    try {
        // アプリケーションインスタンスの生成
        GameApplication app;

        // アプリケーションの実行（初期化 → メインループ → 終了処理）
        int exitCode = app.Run(hInstance, nCmdShow);

        // アプリケーションの終了コードを返す
        return exitCode;

    } catch (const std::exception& e) {
        ReportFatalError(e.what());
        return -1;
    } catch (...) {
        ReportFatalError("Unknown Exception");
        return -1;
    }
}
