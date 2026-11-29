// =======================================================================
//
// DebugOutput.h
//
// Engine 共有コード (EngineContext / ModuleRegistry) のデバッガ出力。
// Windows Editor ビルドは従来どおり OutputDebugStringA、Portable ビルド
// (GAMEENGINE_PORTABLE: CMake の GameEnginePlayer) は stderr へ出す。
//
// =======================================================================
#pragma once

#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
#include <windows.h>
#else
#include <cstdio>
#endif

namespace platform {

inline void DebugOutput(const char* text){
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	OutputDebugStringA(text);
#else
	std::fputs(text, stderr);
#endif
}

} // namespace platform
