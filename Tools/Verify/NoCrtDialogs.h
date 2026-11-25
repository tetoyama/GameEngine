// =======================================================================
//
// NoCrtDialogs.h
//
// Invoke-SmokeTest.ps1 が /FI で強制インクルードする。テストのソースには書かないこと。
//
// Debug CRT (/MTd) の "Debug Error! abort() has been called" / "Debug Assertion Failed" /
// "Microsoft Visual C++ Runtime Library" ダイアログと、WER のクラッシュダイアログを出さずに、
// メッセージを stderr (とデバッガ出力) へ流して終了コードで失敗を返すようにする。
//
// テスト本体の静的初期化子 (.CRT$XCU) より前に走るよう、CRT の初期化子テーブル .CRT$XCT に
// 関数ポインタを置く。
//
// =======================================================================
#pragma once

#ifdef _WIN32

#include <stdio.h>
#include <stdlib.h>
#include <crtdbg.h>

extern "C" __declspec(dllimport) unsigned int __stdcall SetErrorMode(unsigned int mode);

namespace ge_verify_no_crt_dialogs {

inline int __cdecl ReportHook(int reportType, char* message, int* returnValue) {
	if(reportType == _CRT_WARN) return 0; // 通常どおり (デバッガ出力のみ)
	const char* kind = reportType == _CRT_ASSERT ? "CRT assert" : "CRT error";
	fprintf(stderr, "[%s] %s\n", kind, message ? message : "(no message)");
	fflush(stdout);
	fflush(stderr);
	if(returnValue) *returnValue = 0;
	// 失敗した assert の後で続行させない。ダイアログもデバッガ起動も無しで即終了 (abort と同じ 3)。
	_exit(3);
}

inline void Install() {
	// SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX
	SetErrorMode(0x0001 | 0x0002 | 0x8000);
	// abort(): メッセージボックスも WER レポートも出さない (終了コード 3)。
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	// <assert.h> の assert() と CRT のエラーメッセージは stderr へ。
	_set_error_mode(_OUT_TO_STDERR);
#ifdef _DEBUG
	_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
	_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
	_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
	_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
	_CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, ReportHook);
#endif
}

} // namespace ge_verify_no_crt_dialogs

extern "C" inline void __cdecl ge_verify_no_crt_dialogs_entry(void) {
	ge_verify_no_crt_dialogs::Install();
}

// .CRT$XCT は C++ の静的初期化子 (.CRT$XCU) より前、main より前に CRT が呼ぶ。
// ポインタは定数初期化でなければならない (ラムダ変換だと動的初期化になり、表に null が入って呼ばれない)。
#pragma section(".CRT$XCT", read)
extern "C" __declspec(allocate(".CRT$XCT")) __declspec(selectany)
	void (__cdecl* ge_verify_no_crt_dialogs_init)(void) = &ge_verify_no_crt_dialogs_entry;
#pragma comment(linker, "/include:ge_verify_no_crt_dialogs_init")

#endif // _WIN32
