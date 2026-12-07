// =======================================================================
//
// HelloModuleAPI.h
//
// sample.hello Module のスクリプト API Table (ISSUE-104)。Script 側はこのヘッダーを include し、
//
//   if(const HelloScriptAPI* hello = GetModuleTable<HelloScriptAPI>()){
//       char text[64];
//       hello->greet("player", text, sizeof(text));
//   }
//
// のように使う。Module が無効なら GetModuleTable は nullptr を返す。
// 拡張は末尾への追加だけ。追加したら kTableVersion と module.yaml の ScriptTables Version を上げる。
//
// =======================================================================
#pragma once

#include <stdint.h>

struct HelloScriptAPI {
	uint32_t structSize;
	// "Hello, <name>!" (name が NULL / 空なら "World") を buffer へ NUL 終端で書き、全体の長さ (NUL 除く) を返す。
	uint32_t (*greet)(const char* name, char* buffer, uint32_t bufferSize);
	int32_t (*add)(int32_t a, int32_t b);
	// greet / add が呼ばれた回数 (Module 内の状態の確認用)。
	uint32_t (*callCount)(void);

#ifdef __cplusplus
	static constexpr const char* kTableId = "sample.hello";
	static constexpr uint32_t kTableVersion = 1;
#endif
};
