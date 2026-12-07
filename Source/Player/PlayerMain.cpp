// =======================================================================
//
// PlayerMain.cpp
//
// Portable Player のエントリポイント (CMake: GameEnginePlayer)。
// Win32 の WinMain / MessageBox / COM を使わない。致命的エラーは stderr と終了コードで返す。
//
// =======================================================================
#include "Player/PlayerApplication.h"
#include "Diagnostics/StartupTimeline.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>

#if defined(_MSC_VER)
#include <crtdbg.h>
#endif

namespace {

// --hidden / --background (自動検証) では MSVC CRT の assert / abort ダイアログを出さず stderr へ流す。
// Engine (Source/main.cpp) の SuppressSystemDialogsIfNonInteractive と同じ方針。
void SuppressCrtDialogs(int argc, char** argv){
#if defined(_MSC_VER)
	bool nonInteractive = false;
	for(int i = 1; i < argc; ++i){
		if(std::strcmp(argv[i], "--hidden") == 0 || std::strcmp(argv[i], "--background") == 0) nonInteractive = true;
	}
	if(!nonInteractive) return;
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	for(int type : { _CRT_ERROR, _CRT_ASSERT }){
		_CrtSetReportMode(type, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
	}
#else
	(void)argc; (void)argv;
#endif
}

} // namespace

int main(int argc, char** argv){
	diagnostics::startup::Mark("main"); // 起動計測 (ISSUE-095): ここまでが DLL ロードと静的初期化
	SuppressCrtDialogs(argc, argv);
	try {
		return player::RunPlayer(argc, argv);
	} catch(const std::exception& exception){
		std::fprintf(stderr, "Fatal Error: %s\n", exception.what());
		return -1;
	} catch(...){
		std::fprintf(stderr, "Fatal Error: unknown exception\n");
		return -1;
	}
}
