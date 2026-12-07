// =======================================================================
//
// HelloModule.cpp  (HelloModule.dll)
//
// 最小の External Module (ISSUE-104)。Engine の型には一切依存せず、
// ModulePluginAPI.h の C ABI だけで Engine とやり取りする。
//
// =======================================================================
#include "Module/ModulePluginAPI.h"
#include "HelloModuleAPI.h"

#include <atomic>
#include <cstdio>

namespace {

std::atomic<uint32_t> g_calls{ 0 };
const GameEngineModuleHost* g_host = nullptr;

uint32_t Greet(const char* name, char* buffer, uint32_t bufferSize) {
	g_calls.fetch_add(1, std::memory_order_relaxed);
	const char* who = (name && name[0]) ? name : "World";
	const int length = std::snprintf(buffer, buffer ? bufferSize : 0, "Hello, %s!", who);
	return length < 0 ? 0u : static_cast<uint32_t>(length);
}

int32_t Add(int32_t a, int32_t b) {
	g_calls.fetch_add(1, std::memory_order_relaxed);
	return a + b;
}

uint32_t CallCount() {
	return g_calls.load(std::memory_order_relaxed);
}

const HelloScriptAPI kTable{ sizeof(HelloScriptAPI), &Greet, &Add, &CallCount };

void Log(int level, const char* message) {
	if(g_host && g_host->log) g_host->log(g_host->context, level, message);
}

} // namespace

extern "C" GAMEENGINE_MODULE_EXPORT int GameEngineModule_Startup(const GameEngineModuleHost* host) {
	if(!host || host->abiVersion != GAMEENGINE_MODULE_ABI_VERSION || host->structSize < sizeof(GameEngineModuleHost)) return 0;
	g_host = host;
	if(!host->registerScriptTable(host->context, HelloScriptAPI::kTableId, HelloScriptAPI::kTableVersion, &kTable)){
		Log(GameEngineModuleLog_Error, "could not register the sample.hello script table");
		g_host = nullptr;
		return 0;
	}
	char greeting[64];
	Greet("module", greeting, sizeof(greeting));
	char message[160];
	std::snprintf(message, sizeof(message), "started: %s (2 + 3 = %d)", greeting, static_cast<int>(Add(2, 3)));
	Log(GameEngineModuleLog_Info, message);
	return 1;
}

extern "C" GAMEENGINE_MODULE_EXPORT void GameEngineModule_Shutdown(void) {
	char message[96];
	std::snprintf(message, sizeof(message), "shutdown after %u calls", static_cast<unsigned>(CallCount()));
	Log(GameEngineModuleLog_Info, message);
	g_host = nullptr;
}
