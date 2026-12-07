// =======================================================================
//
// OptInModuleSmokeTest.cpp  (ISSUE-104)
//
// オプトイン Module の仕組みの検証。
//
//  1. (常に) Script API Table の窓口: ScriptModuleTableRegistry と SceneContext::scriptModules 相当の
//     ScriptModuleTablesAPI / FindScriptModuleTable<T> (登録・version・二重登録・解除 = Module 無効で nullptr)。
//  2. (GameEngine\x64\Debug\GameEngine.exe があるとき) 空の Project で実際に起動する:
//     a. --dump-module-catalog に Modules/Hello (sample.hello) が External として出る
//     b. sample.hello を追加して起動 → DLL を読み、Table を登録し、正常終了する
//     c. --list-module-deployment: Player には同梱、Portable には同梱しない、Project の Ship: false で外れる
//     d. sample.hello を削除して起動 → DLL を読まずに正常終了する。同時に --module-path で
//        「DLL が存在しない無効な Module」(test.missing) と「依存 DLL を先読みする Module」(test.native) を足す
//     e. test.missing を有効にすると、依存 DLL が無いことを示すエラーで起動を中止する (クラッシュしない)
//     CI (Engine をビルドしない) では 2 を SKIP する。
//
// Engine の起動は Tools/Verify と同じ名前付き Mutex (Global\GameEngineVerifyQueue) で直列化し、
// --hidden + CREATE_NO_WINDOW で非表示・非フォーカスにする。LLM / AgentOS / Audio は外す (メモリ節約)。
//
// smoke: memory 3072
// smoke: timeout 900
//
// =======================================================================
#include "Scene/System/Script/ScriptModuleAPI.h"
#include "Module/ScriptModuleTables.h"
#include "Module/ModulePluginAPI.h"
#include "../Modules/Hello/Include/HelloModuleAPI.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message){
	std::printf("[%s] %s\n", condition ? "ok" : "FAIL", message.c_str());
	std::fflush(stdout);
	if(!condition) ++g_failures;
}

// ---------------------------------------------------------------- 1. table registry

uint32_t FakeGreet(const char* name, char* buffer, uint32_t size){
	return static_cast<uint32_t>(std::snprintf(buffer, size, "Hi %s", name ? name : "?"));
}
int32_t FakeAdd(int32_t a, int32_t b){ return a + b; }
uint32_t FakeCount(){ return 7; }

void TestScriptTables(){
	module::ScriptModuleTableRegistry& registry = module::ScriptModuleTableRegistry::Instance();
	ScriptModuleTablesAPI api{};
	Check(FindScriptModuleTable<HelloScriptAPI>(api) == nullptr, "unset SceneContext::scriptModules yields nullptr");

	int sceneTag = 0;
	api = ScriptModuleTablesAPI{ &sceneTag, &module::ScriptModuleTableRegistry::FindForScript };
	Check(api.IsValid(), "scriptModules API is valid once installed");
	Check(FindScriptModuleTable<HelloScriptAPI>(api) == nullptr, "disabled module (no table) yields nullptr");

	static const HelloScriptAPI table{ sizeof(HelloScriptAPI), &FakeGreet, &FakeAdd, &FakeCount };
	std::string error;
	Check(registry.Register(HelloScriptAPI::kTableId, 1, &table, "sample.hello", &error), "register sample.hello@1");
	const HelloScriptAPI* found = FindScriptModuleTable<HelloScriptAPI>(api);
	Check(found == &table, "enabled module table is found by id");
	if(found){
		char text[32] = {};
		found->greet("x", text, sizeof(text));
		Check(std::string(text) == "Hi x" && found->add(2, 3) == 5 && found->structSize == sizeof(HelloScriptAPI),
			"table functions are callable through the C ABI");
	}
	const bool duplicateRejected = !registry.Register(HelloScriptAPI::kTableId, 1, &table, "other.module", &error);
	Check(duplicateRejected && error.find("already registered") != std::string::npos, "duplicate table id is rejected (" + error + ")");
	Check(registry.Find(HelloScriptAPI::kTableId, 2) == nullptr, "older table version than requested yields nullptr");
	Check(!registry.Register("broken", 0, &table, "x", &error), "version 0 is rejected");
	registry.UnregisterOwner("sample.hello");
	Check(FindScriptModuleTable<HelloScriptAPI>(api) == nullptr, "table is gone after the module stops");
	Check(registry.Entries().empty(), "registry is empty after unregister");
}

// ---------------------------------------------------------------- 2. engine launches

std::string ReadText(const fs::path& path){
	std::ifstream stream(path, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

void WriteText(const fs::path& path, const std::string& text){
	fs::create_directories(path.parent_path());
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	stream << text;
}

bool Contains(const std::string& text, const std::string& needle){ return text.find(needle) != std::string::npos; }

std::string Line(const std::string& text, const std::string& prefix){
	const size_t begin = text.find(prefix);
	if(begin == std::string::npos) return {};
	const size_t end = text.find_first_of("\r\n", begin);
	return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

std::wstring Quote(const std::wstring& value){
	if(value.find_first_of(L" \t\"") == std::wstring::npos) return value;
	std::wstring result = L"\"";
	for(wchar_t c : value){
		if(c == L'"') result += L'\\';
		result += c;
	}
	return result + L"\"";
}

struct RunResult {
	bool started = false;
	bool timedOut = false;
	DWORD exitCode = 0;
	std::string output;
};

RunResult RunEngine(const fs::path& exe, const std::vector<std::wstring>& arguments, const fs::path& logPath, DWORD timeoutMs){
	RunResult result;
	std::wstring commandLine = Quote(exe.wstring());
	for(const std::wstring& argument : arguments) commandLine += L" " + Quote(argument);

	SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
	HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if(log == INVALID_HANDLE_VALUE) return result;

	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES | STARTF_FORCEOFFFEEDBACK;
	startup.wShowWindow = SW_HIDE;
	startup.hStdInput = nullptr;
	startup.hStdOutput = log;
	startup.hStdError = log;
	PROCESS_INFORMATION process{};
	std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
	buffer.push_back(L'\0');
	const BOOL created = CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, TRUE,
		CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, fs::current_path().c_str(), &startup, &process);
	CloseHandle(log);
	if(!created) return result;
	result.started = true;
	if(WaitForSingleObject(process.hProcess, timeoutMs) == WAIT_TIMEOUT){
		result.timedOut = true;
		TerminateProcess(process.hProcess, 124);
		WaitForSingleObject(process.hProcess, 10000);
	}
	GetExitCodeProcess(process.hProcess, &result.exitCode);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	result.output = ReadText(logPath);
	return result;
}

std::string ProjectManifest(const std::string& modules){
	return "FormatVersion: 1\nName: OptInModuleSmoke\nEngineVersion: 0.1.0\nStartScene: Asset/Scene/Main.scene\n"
		"AssetDirectory: Asset\nModules:" + modules + "\n";
}

void PrintTail(const RunResult& run){
	const std::string& text = run.output;
	const size_t start = text.size() > 3000 ? text.size() - 3000 : 0;
	std::printf("    --- engine output (tail) ---\n%s\n    ---\n", text.substr(start).c_str());
}

int TestEngineLaunches(){
	const fs::path root = fs::current_path();
	const fs::path exe = root / "GameEngine" / "x64" / "Debug" / "GameEngine.exe";
	if(!fs::is_regular_file(exe)){
		std::printf("[skip] %s not built: engine launch checks skipped\n", exe.string().c_str());
		return 0;
	}
	const fs::path helloDll = root / "Modules" / "Hello" / "HelloModule.dll";
	Check(fs::is_regular_file(helloDll), "Modules/Hello/HelloModule.dll is built (build HelloModule.vcxproj)");
	const fs::path blank = root / "Templates" / "BlankProject";
	Check(fs::is_directory(blank), "Templates/BlankProject exists");
	if(g_failures) return 0;

	const fs::path work = fs::temp_directory_path() / ("GameEngineOptInModuleSmoke-" + std::to_string(GetCurrentProcessId()));
	std::error_code ec;
	fs::remove_all(work, ec);
	const fs::path project = work / "Project";
	fs::create_directories(project);
	// 空の Project = Hub の New Project と同じ BlankProject の写し。
	fs::copy(blank, project, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
	Check(!ec && fs::is_regular_file(project / "Project.geproject"), "empty project created from BlankProject");

	// --module-path 用の External Module。
	const fs::path mods = work / "mods";
	WriteText(mods / "Missing" / "module.yaml",
		"Id: test.missing\nDisplayName: Missing DLL test\nEnabledByDefault: false\nDependencies: [engine.core.platform]\n"
		"Library: Missing.dll\nNativeLibraries: [MissingNative.dll]\n");
	WriteText(mods / "Native" / "module.yaml",
		"Id: test.native\nDisplayName: Native preload test\nEnabledByDefault: false\nDependencies: [engine.core.platform]\n"
		"Library: TestNativeModule.dll\nNativeLibraries: [TestNative.dll]\nScriptTables:\n  - Id: sample.hello\n    Version: 1\n"
		"Ship: {Player: false, Portable: false}\n");
	fs::copy_file(helloDll, mods / "Native" / "TestNativeModule.dll", fs::copy_options::overwrite_existing, ec);
	fs::copy_file(helloDll, mods / "Native" / "TestNative.dll", fs::copy_options::overwrite_existing, ec);
	Check(!ec, "test modules written to " + mods.string());

	HANDLE queue = CreateMutexW(nullptr, FALSE, L"Global\\GameEngineVerifyQueue");
	bool owned = false;
	if(queue){
		const DWORD wait = WaitForSingleObject(queue, 30 * 60 * 1000);
		owned = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
	}
	Check(owned, "acquired the engine verify queue");
	if(!owned){
		if(queue) CloseHandle(queue);
		return 0;
	}

	const std::vector<std::wstring> lowMemory = {
		L"--hidden", L"--disable-module", L"engine.llm.llama", L"--disable-module", L"engine.agentos",
		L"--disable-module", L"engine.audio.xaudio2" };
	auto launch = [&](const char* label, std::vector<std::wstring> extra){
		std::vector<std::wstring> arguments = { L"--project", project.wstring() };
		arguments.insert(arguments.end(), lowMemory.begin(), lowMemory.end());
		arguments.insert(arguments.end(), extra.begin(), extra.end());
		RunResult run = RunEngine(exe, arguments, work / (std::string(label) + ".log"), 300000);
		std::printf("    %s: exit=%ld%s\n", label, static_cast<long>(static_cast<LONG>(run.exitCode)), run.timedOut ? " (timeout)" : "");
		return run;
	};

	// a. catalog
	{
		const fs::path catalog = work / "catalog.yaml";
		RunResult run = RunEngine(exe, { L"--dump-module-catalog", catalog.wstring(), L"--module-path", mods.wstring() }, work / "catalog.log", 120000);
		const std::string text = ReadText(catalog);
		Check(run.started && run.exitCode == 0, "--dump-module-catalog exits 0");
		Check(Contains(text, "Id: sample.hello") && Contains(text, "Source: External") && Contains(text, "Library: HelloModule.dll"),
			"catalog lists sample.hello as an external module");
		Check(Contains(text, "Id: test.missing") && Contains(text, "Id: test.native"), "catalog lists --module-path modules");
	}

	// b. add sample.hello
	WriteText(project / "Project.geproject", ProjectManifest("\n  - Id: sample.hello\n    Enabled: true"));
	{
		RunResult run = launch("add", { L"--quit-after-frames", L"30" });
		const std::string active = Line(run.output, "EngineModule active:");
		const bool ok = run.started && !run.timedOut && run.exitCode == 0;
		Check(ok, "engine with sample.hello added: launch succeeds and exits 0");
		Check(Contains(active + " ", " sample.hello "), "sample.hello is active (" + active + ")");
		Check(Contains(run.output, "[sample.hello] started: Hello, module! (2 + 3 = 5)"), "HelloModule.dll was loaded and started");
		Check(Contains(run.output, "sample.hello@1(sample.hello)"), "script table sample.hello@1 registered");
		Check(Contains(run.output, "[sample.hello] shutdown after"), "module shut down cleanly");
		if(!ok) PrintTail(run);
	}

	// c. deployment list
	{
		const fs::path player = work / "deploy-player.yaml";
		RunResult run = launch("deploy-player", { L"--list-module-deployment", player.wstring() });
		const std::string text = ReadText(player);
		Check(run.exitCode == 0 && Contains(text, "Destination: Modules/Hello/HelloModule.dll") &&
			Contains(text, "Destination: Modules/Hello/module.yaml"), "Player deployment includes sample.hello files");
		const fs::path portable = work / "deploy-portable.yaml";
		run = launch("deploy-portable", { L"--list-module-deployment", portable.wstring(), L"--deploy-target", L"portable" });
		const std::string portableText = ReadText(portable);
		Check(run.exitCode == 0 && Contains(portableText, "Included: false") && !Contains(portableText, "HelloModule.dll"),
			"Portable deployment excludes sample.hello (module.yaml Ship.Portable: false)");
		WriteText(project / "Project.geproject", ProjectManifest("\n  - Id: sample.hello\n    Enabled: true\n    Ship: false"));
		const fs::path excluded = work / "deploy-excluded.yaml";
		run = launch("deploy-excluded", { L"--list-module-deployment", excluded.wstring() });
		Check(run.exitCode == 0 && Contains(ReadText(excluded), "excluded by the project"), "Project Ship: false excludes the module from Player");
	}

	// d. remove sample.hello (+ a disabled module whose DLL does not exist, + native preload module)
	WriteText(project / "Project.geproject", ProjectManifest("\n  - Id: test.native\n    Enabled: true"));
	{
		RunResult run = launch("remove", { L"--quit-after-frames", L"30", L"--module-path", mods.wstring() });
		const std::string active = Line(run.output, "EngineModule active:");
		const bool ok = run.started && !run.timedOut && run.exitCode == 0;
		Check(ok, "engine with sample.hello removed: launch succeeds and exits 0");
		Check(!Contains(active + " ", " sample.hello ") && !Contains(run.output, "[sample.hello]"), "sample.hello is not loaded");
		Check(!Contains(active + " ", " test.missing ") && !Contains(run.output, "Missing.dll"),
			"disabled module with a missing DLL is never loaded");
		Check(Contains(run.output, "[test.native] loaded TestNativeModule.dll (1 native libraries, 1 script tables)"),
			"native library is preloaded from the module directory before the module DLL");
		if(!ok) PrintTail(run);
	}

	// e. enabling a module whose native DLL is missing stops startup with a clear error
	WriteText(project / "Project.geproject", ProjectManifest("\n  - Id: test.missing\n    Enabled: true"));
	{
		RunResult run = launch("missing", { L"--quit-after-frames", L"5", L"--module-path", mods.wstring() });
		// GameApplication::Run は起動失敗で -1 を返す。アクセス違反 (0xC0000005) などのクラッシュは失敗扱い。
		Check(run.started && !run.timedOut && run.exitCode == 0xFFFFFFFFu && Contains(run.output, "native library not found") &&
			Contains(run.output, "MissingNative.dll"), "enabled module with a missing native DLL fails startup with an error (exit -1, no crash)");
		if(run.exitCode != 0xFFFFFFFFu || run.timedOut) PrintTail(run);
	}

	ReleaseMutex(queue);
	CloseHandle(queue);
	if(g_failures == 0) fs::remove_all(work, ec);
	else std::printf("    work directory kept: %s\n", work.string().c_str());
	return 0;
}

} // namespace

int main(){
	TestScriptTables();
	TestEngineLaunches();
	std::printf("OptInModuleSmokeTest: %s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
	return g_failures == 0 ? 0 : 1;
}
