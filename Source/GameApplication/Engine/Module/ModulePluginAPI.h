// =======================================================================
//
// ModulePluginAPI.h
//
// External Module DLL (ISSUE-104) と Engine の間の C ABI。
// Module DLL はこのヘッダーだけを include する (Engine の C++ 型・CRT・STL を境界に出さない)。
//
// 読み込みの流れ (Engine 側: Module/ExternalModules.cpp):
//   1. <EngineRoot>/Modules/<dir>/module.yaml を起動時に走査し、Module として登録する
//      (DLL はまだ読まない。無効な Module の DLL は最後まで読まない = 遅延ロード)。
//   2. Project で有効なら、NativeLibraries を Module ディレクトリから順に LoadLibraryEx し、
//      最後に Library (Module 本体 DLL) を読む。
//   3. GameEngineModule_Startup(host) を呼ぶ。Module は host->registerScriptTable で
//      スクリプト用 API Table を登録する。0 を返すと起動を中止する。
//   4. 終了時は GameEngineModule_Shutdown() → Table の登録解除 → (EngineContext 破棄時に) FreeLibrary。
//
// Table の約束:
//   - 先頭は uint32_t structSize。以後は末尾への追加だけで拡張し、追加したら version を上げる。
//   - Table とその関数は Startup から Shutdown まで有効。スクリプトは毎回 GetModuleTable で引き直し、
//     ポインタを Frame をまたいで保持しない (Module 終了後は nullptr が返る)。
//
// =======================================================================
#pragma once

#include <stdint.h>

#define GAMEENGINE_MODULE_ABI_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

enum GameEngineModuleLogLevel {
	GameEngineModuleLog_Info = 0,
	GameEngineModuleLog_Warning = 1,
	GameEngineModuleLog_Error = 2,
};

typedef struct GameEngineModuleHost {
	uint32_t abiVersion;          // GAMEENGINE_MODULE_ABI_VERSION
	uint32_t structSize;          // sizeof(GameEngineModuleHost)。末尾への追加で拡張する
	const char* moduleId;         // module.yaml の Id
	const char* moduleDirectory;  // UTF-8 絶対パス
	const char* projectRoot;      // UTF-8 絶対パス。Project 無しの起動では Engine Root
	void* context;                // 下の関数へそのまま渡す

	void (*log)(void* context, int level, const char* message);
	// table は Shutdown まで有効であること。同じ tableId の二重登録は失敗 (0)。
	int (*registerScriptTable)(void* context, const char* tableId, uint32_t version, const void* table);
} GameEngineModuleHost;

// Module DLL が export する関数。
typedef int (*GameEngineModuleStartupFunction)(const GameEngineModuleHost* host);
typedef void (*GameEngineModuleShutdownFunction)(void);

#define GAMEENGINE_MODULE_STARTUP_SYMBOL "GameEngineModule_Startup"
#define GAMEENGINE_MODULE_SHUTDOWN_SYMBOL "GameEngineModule_Shutdown"

#if defined(_WIN32)
#define GAMEENGINE_MODULE_EXPORT __declspec(dllexport)
#else
#define GAMEENGINE_MODULE_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
}
#endif
