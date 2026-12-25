// =======================================================================
//
// BackgroundJob.cpp
//
// =======================================================================
#include "Build/BackgroundJob.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <thread>

#include "Project/ProjectPaths.h"
#include "Build/ScriptLocation.h"


namespace jobs {
namespace {

std::mutex g_jobsMutex;
std::vector<std::shared_ptr<Job>> g_jobs;
std::uint64_t g_nextJob = 1;

} // namespace

std::wstring Widen(const std::string& utf8){
	if(utf8.empty()) return {};
	const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
	std::wstring text(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), length);
	return text;
}

std::string Narrow(const std::wstring& text){
	if(text.empty()) return {};
	const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string utf8(static_cast<size_t>(length), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length, nullptr, nullptr);
	return utf8;
}

namespace {

// 外部ツールの出力: UTF-8 として正しければそのまま、そうでなければコンソールのコードページとみなす。
std::string ToolOutputToUtf8(const std::string& bytes){
	if(bytes.empty()) return bytes;
	if(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) > 0) return bytes;
	const UINT codePage = GetOEMCP();
	const int length = MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
	std::wstring wide(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), length);
	return Narrow(wide);
}

} // namespace

std::shared_ptr<Job> NewJob(const std::string& kind){
	auto job = std::make_shared<Job>();
	job->kind = kind;
	std::lock_guard lock(g_jobsMutex);
	job->id = g_nextJob++;
	g_jobs.push_back(job);
	while(g_jobs.size() > 32 && !g_jobs.front()->Running()) g_jobs.erase(g_jobs.begin());
	return job;
}

std::shared_ptr<Job> RunningJob(const std::string& kind){
	std::lock_guard lock(g_jobsMutex);
	for(const auto& job : g_jobs) if(job->kind == kind && job->Running()) return job;
	return nullptr;
}

std::shared_ptr<Job> FindJob(std::uint64_t id){
	std::lock_guard lock(g_jobsMutex);
	for(const auto& job : g_jobs) if(job->id == id) return job;
	return nullptr;
}

int RunProcess(const std::wstring& commandLine, const std::filesystem::path& workingDirectory,
	const std::function<void(const std::string&)>& onLine, std::string* error){
	SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
	HANDLE readPipe = nullptr, writePipe = nullptr;
	if(!CreatePipe(&readPipe, &writePipe, &security, 0)){
		*error = "CreatePipe failed";
		return -1;
	}
	SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
	HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);

	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = nullInput;
	startup.hStdOutput = writePipe;
	startup.hStdError = writePipe;
	PROCESS_INFORMATION process{};
	std::wstring mutableCommand = commandLine;
	const std::wstring directory = workingDirectory.wstring();
	BOOL created = FALSE;
	DWORD createError = 0;
	{
		// 子は親の DLL 検索先 (SetDllDirectory、ここでは EngineRoot) を受け継ぐ。書き出したゲームに DLL が足りなくても
		// 動いてしまい確認にならないので、作る間だけ既定に戻す。
		static std::mutex directoryMutex;
		std::lock_guard directoryLock(directoryMutex);
		std::array<wchar_t, 1024> dllDirectory{};
		const DWORD length = GetDllDirectoryW(static_cast<DWORD>(dllDirectory.size()), dllDirectory.data());
		SetDllDirectoryW(nullptr);
		created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE,
		CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, directory.empty() ? nullptr : directory.c_str(), &startup, &process);
		createError = GetLastError();
		if(length > 0 && length < dllDirectory.size()) SetDllDirectoryW(dllDirectory.data());
	}
	CloseHandle(writePipe);
	if(nullInput != INVALID_HANDLE_VALUE) CloseHandle(nullInput);
	if(!created){
		CloseHandle(readPipe);
		*error = "cannot start: " + Narrow(commandLine) + " (Win32 error " + std::to_string(createError) + ")";
		return -1;
	}
	std::string pending;
	std::array<char, 4096> buffer{};
	// パイプの終端は待たない: MSBuild が残す常駐プロセス (mspdbsrv など) が書き込み側を継承していると、
	// 本体が終わっても終端が来ない。本体の終了後に残りを読み切ったら終わる。
	bool exited = false;
	for(;;){
		DWORD available = 0;
		if(!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr)) break;
		if(available == 0){
			if(exited) break;
			exited = WaitForSingleObject(process.hProcess, 20) == WAIT_OBJECT_0;
			continue;
		}
		DWORD read = 0;
		if(!ReadFile(readPipe, buffer.data(), (std::min)(available, static_cast<DWORD>(buffer.size())), &read, nullptr) || read == 0) break;
		pending.append(buffer.data(), read);
		size_t newline;
		while((newline = pending.find('\n')) != std::string::npos){
			onLine(ToolOutputToUtf8(pending.substr(0, newline)));
			pending.erase(0, newline + 1);
		}
	}
	if(!pending.empty()) onLine(ToolOutputToUtf8(pending));
	CloseHandle(readPipe);
	WaitForSingleObject(process.hProcess, INFINITE);
	DWORD exitCode = 0;
	GetExitCodeProcess(process.hProcess, &exitCode);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return static_cast<int>(exitCode);
}

std::wstring Quote(const std::filesystem::path& path){ return L"\"" + path.wstring() + L"\""; }

std::filesystem::path FindMSBuild(std::string* error){
	std::error_code ec;
	wchar_t programFiles[MAX_PATH]{};
	if(!GetEnvironmentVariableW(L"ProgramFiles(x86)", programFiles, MAX_PATH)) wcscpy_s(programFiles, L"C:\\Program Files (x86)");
	const std::filesystem::path vswhere = std::filesystem::path(programFiles) / L"Microsoft Visual Studio" / L"Installer" / L"vswhere.exe";
	if(!std::filesystem::is_regular_file(vswhere, ec)){
		*error = "vswhere.exe not found (install Visual Studio 2022 with the C++ workload)";
		return {};
	}
	std::string msbuild;
	std::string runError;
	const int found = RunProcess(Quote(vswhere) + L" -latest -prerelease -products * -requires Microsoft.Component.MSBuild "
		L"-find MSBuild\\**\\Bin\\MSBuild.exe", project::EngineRoot(),
		[&msbuild](const std::string& line){ if(msbuild.empty() && line.find("MSBuild.exe") != std::string::npos) msbuild = line; }, &runError);
	while(!msbuild.empty() && (msbuild.back() == '\r' || msbuild.back() == ' ')) msbuild.pop_back();
	if(found != 0 || msbuild.empty()){
		*error = "MSBuild not found through vswhere " + runError;
		return {};
	}
	return Widen(msbuild);
}

std::shared_ptr<Job> StartScriptBuild(std::string* error){
	const std::filesystem::path projectFile = project::EngineRoot() / "Script" / "Script.vcxproj";
	std::error_code ec;
	if(!std::filesystem::is_regular_file(projectFile, ec)){
		*error = "not available: Script/Script.vcxproj not found under the engine root";
		return nullptr;
	}
	if(std::shared_ptr<Job> running = RunningJob(kScriptBuildKind)){
		*error = "a script build is already running (job " + std::to_string(running->id) + ")";
		return nullptr;
	}
	std::shared_ptr<Job> job = NewJob(kScriptBuildKind);
	const std::filesystem::path engineRoot = project::EngineRoot();
	job->artifacts.push_back(project::PathToUtf8(scriptbuild::ModulePath()));
	const std::wstring projectArguments = scriptbuild::ProjectBuildArguments(scriptbuild::kConfiguration, scriptbuild::kConfiguration);
	std::thread([job, projectFile, engineRoot, projectArguments](){
		std::string error;
		const std::filesystem::path msbuild = FindMSBuild(&error);
		if(msbuild.empty()){
			job->Finish(false, -1, error);
			return;
		}
		job->AppendLine("[script.build] " + Narrow(msbuild.wstring()));
		// SolutionDir は Script.dll の出力先 ($(SolutionDir)Script\)。末尾の \ を 2 つにして引用符を閉じる。
		const std::wstring command = Quote(msbuild) + L" " + Quote(projectFile) +
			L" /p:Configuration=" + scriptbuild::kConfiguration + L" /p:Platform=x64 \"/p:SolutionDir=" + engineRoot.wstring() + L"\\\\\"" + projectArguments + L" /m:1 /nologo /v:minimal";
		const int exitCode = RunProcess(command, engineRoot, [&job](const std::string& line){ job->AppendLine(line); }, &error);
		job->Finish(exitCode == 0, exitCode, exitCode == 0 ? std::string{} : (error.empty() ? "MSBuild failed (exit " + std::to_string(exitCode) + ")" : error));
	}).detach();
	return job;
}

} // namespace jobs
