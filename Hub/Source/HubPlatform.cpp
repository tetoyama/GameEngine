// =======================================================================
//
// HubPlatform.cpp
//
// =======================================================================
#include "HubPlatform.h"

#include "HubText.h"

#include <algorithm>
#include <cwctype>

#include <Windows.h>
#include <ShlObj.h>
#include <ShObjIdl.h>
#include <shellapi.h>

namespace hub {

// ---------------------------------------------------------------- text

std::wstring Widen(std::string_view utf8) {
	if(utf8.empty()) return {};
	const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
	std::wstring result(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), length);
	return result;
}

std::string Narrow(std::wstring_view wide) {
	if(wide.empty()) return {};
	const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
	std::string result(static_cast<size_t>(length), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), result.data(), length, nullptr, nullptr);
	return result;
}

std::wstring PathKey(const std::filesystem::path& path) {
	if(path.empty()) return {};
	std::error_code ec;
	std::filesystem::path normalized = std::filesystem::absolute(path, ec);
	if(ec) normalized = path;
	std::wstring text = normalized.lexically_normal().make_preferred().wstring();
	while(text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
	CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
	return text;
}

bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b) {
	if(a.empty() || b.empty()) return a.empty() && b.empty();
	return PathKey(a) == PathKey(b);
}

bool ContainsInsensitive(std::string_view haystack, std::string_view needle) {
	if(needle.empty()) return true;
	auto lower = [](char c){ return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
	auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
		[&](char x, char y){ return lower(x) == lower(y); });
	return it != haystack.end();
}

// ---------------------------------------------------------------- process

std::wstring QuoteArgument(const std::wstring& argument) {
	if(!argument.empty() && argument.find_first_of(L" \t\"") == std::wstring::npos) return argument;
	// CommandLineToArgvW 互換のクォート。
	std::wstring result = L"\"";
	size_t backslashes = 0;
	for(wchar_t c : argument){
		if(c == L'\\'){
			++backslashes;
		} else if(c == L'"'){
			result.append(backslashes * 2 + 1, L'\\');
			result.push_back(c);
			backslashes = 0;
		} else {
			result.append(backslashes, L'\\');
			result.push_back(c);
			backslashes = 0;
		}
	}
	result.append(backslashes * 2, L'\\');
	result.push_back(L'"');
	return result;
}

namespace {

std::wstring BuildCommandLine(const ProcessOptions& options) {
	std::wstring commandLine = QuoteArgument(options.executable.wstring());
	for(const auto& argument : options.arguments){
		commandLine.push_back(L' ');
		commandLine += QuoteArgument(argument);
	}
	return commandLine;
}

std::string LastErrorMessage(const char* prefix) {
	const DWORD code = GetLastError();
	wchar_t* buffer = nullptr;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
		nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
	std::string message = prefix;
	message += " (";
	message += std::to_string(code);
	message += ")";
	if(buffer){
		std::wstring text(buffer);
		while(!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
		message += ": " + Narrow(text);
		LocalFree(buffer);
	}
	return message;
}

bool StartProcess(const ProcessOptions& options, DWORD extraFlags, PROCESS_INFORMATION& info, std::string* error) {
	std::wstring commandLine = BuildCommandLine(options);
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	if(options.hidden){
		startup.dwFlags = STARTF_USESHOWWINDOW;
		startup.wShowWindow = SW_HIDE;
	}
	DWORD flags = extraFlags | CREATE_UNICODE_ENVIRONMENT;
	if(options.hidden) flags |= CREATE_NO_WINDOW;

	HANDLE output = INVALID_HANDLE_VALUE;
	HANDLE input = INVALID_HANDLE_VALUE;
	if(!options.outputFile.empty()){
		SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
		output = CreateFileW(options.outputFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
		if(output != INVALID_HANDLE_VALUE){
			startup.dwFlags |= STARTF_USESTDHANDLES;
			startup.hStdOutput = output;
			startup.hStdError = output;
			startup.hStdInput = input;
		}
	}
	const BOOL inheritHandles = output != INVALID_HANDLE_VALUE ? TRUE : FALSE;

	const std::wstring workingDirectory = options.workingDirectory.wstring();
	const BOOL created = CreateProcessW(options.executable.c_str(), commandLine.data(), nullptr, nullptr, inheritHandles, flags, nullptr,
		workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup, &info);
	if(!created && error) *error = LastErrorMessage("CreateProcess failed");
	if(output != INVALID_HANDLE_VALUE) CloseHandle(output);
	if(input != INVALID_HANDLE_VALUE) CloseHandle(input);
	return created != FALSE;
}

} // namespace

bool LaunchDetached(const ProcessOptions& options, std::string* error) {
	PROCESS_INFORMATION info{};
	if(!StartProcess(options, 0, info, error)) return false;
	CloseHandle(info.hThread);
	CloseHandle(info.hProcess);
	return true;
}

ProcessResult RunAndWait(const ProcessOptions& options, std::uint32_t timeoutMs, const std::atomic<bool>* cancel) {
	ProcessResult result;

	// タイムアウト時に子プロセスごと確実に終了できるよう Job Object に入れる。
	HANDLE job = CreateJobObjectW(nullptr, nullptr);
	if(job){
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
	}

	PROCESS_INFORMATION info{};
	if(!StartProcess(options, CREATE_SUSPENDED, info, &result.error)){
		if(job) CloseHandle(job);
		return result;
	}
	result.started = true;
	if(job) AssignProcessToJobObject(job, info.hProcess);
	ResumeThread(info.hThread);
	CloseHandle(info.hThread);

	// cancel を見られるよう短い間隔で待つ。
	const ULONGLONG deadline = GetTickCount64() + timeoutMs;
	DWORD wait = WAIT_TIMEOUT;
	for(;;){
		const ULONGLONG now = GetTickCount64();
		if(now >= deadline) break;
		wait = WaitForSingleObject(info.hProcess, static_cast<DWORD>(std::min<ULONGLONG>(200, deadline - now)));
		if(wait != WAIT_TIMEOUT) break;
		if(cancel && cancel->load()){
			result.cancelled = true;
			break;
		}
	}
	if(wait == WAIT_TIMEOUT){
		result.timedOut = !result.cancelled;
		if(job) TerminateJobObject(job, 1);
		else TerminateProcess(info.hProcess, 1);
		WaitForSingleObject(info.hProcess, 5000);
	}
	DWORD exitCode = 0;
	GetExitCodeProcess(info.hProcess, &exitCode);
	result.exitCode = exitCode;
	CloseHandle(info.hProcess);
	if(job) CloseHandle(job);
	return result;
}

// ---------------------------------------------------------------- mutex

NamedMutexGuard::~NamedMutexGuard() {
	if(handle_){
		if(owned_) ReleaseMutex(handle_);
		CloseHandle(handle_);
	}
}

bool NamedMutexGuard::Acquire(const wchar_t* name, std::uint32_t timeoutMs, std::string* error) {
	if(owned_) return true;
	if(!handle_){
		handle_ = CreateMutexW(nullptr, FALSE, name);
		if(!handle_){
			if(error) *error = LastErrorMessage("CreateMutex failed");
			return false;
		}
	}
	const DWORD wait = WaitForSingleObject(handle_, timeoutMs);
	owned_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
	if(!owned_ && error) *error = wait == WAIT_TIMEOUT ? "Timed out waiting for the verify queue" : LastErrorMessage("WaitForSingleObject failed");
	return owned_;
}

// ---------------------------------------------------------------- shell

std::filesystem::path FindOnPath(const wchar_t* fileName) {
	wchar_t buffer[MAX_PATH * 2] = {};
	const DWORD length = SearchPathW(nullptr, fileName, nullptr, static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
	if(length == 0 || length >= std::size(buffer)) return {};
	return std::filesystem::path(buffer);
}

void OpenWithShell(const std::filesystem::path& path) {
	ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void RevealInExplorer(const std::filesystem::path& path) {
	std::error_code ec;
	if(std::filesystem::is_directory(path, ec)){
		ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		return;
	}
	const std::wstring arguments = L"/select," + QuoteArgument(path.wstring());
	ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

namespace {

std::optional<std::filesystem::path> RunFileDialog(HWND owner, const wchar_t* title, bool folders,
	const wchar_t* filterName, const wchar_t* filterSpec, const std::filesystem::path& initial) {
	IFileOpenDialog* dialog = nullptr;
	if(FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return std::nullopt;

	DWORD options = 0;
	dialog->GetOptions(&options);
	options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
	if(folders) options |= FOS_PICKFOLDERS;
	else options |= FOS_FILEMUSTEXIST;
	dialog->SetOptions(options);
	if(title) dialog->SetTitle(title);
	if(!folders && filterName && filterSpec){
		const COMDLG_FILTERSPEC specs[] = { { filterName, filterSpec }, { L"All files", L"*.*" } };
		dialog->SetFileTypes(2, specs);
	}

	std::error_code ec;
	std::filesystem::path folder = initial;
	if(!folder.empty() && !std::filesystem::is_directory(folder, ec)) folder = folder.parent_path();
	if(!folder.empty() && std::filesystem::is_directory(folder, ec)){
		IShellItem* item = nullptr;
		if(SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item)))){
			dialog->SetFolder(item);
			item->Release();
		}
	}

	std::optional<std::filesystem::path> result;
	if(SUCCEEDED(dialog->Show(owner))){
		IShellItem* item = nullptr;
		if(SUCCEEDED(dialog->GetResult(&item))){
			PWSTR path = nullptr;
			if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path){
				result = std::filesystem::path(path);
				CoTaskMemFree(path);
			}
			item->Release();
		}
	}
	dialog->Release();
	return result;
}

} // namespace

std::optional<std::filesystem::path> PickFolder(HWND owner, const wchar_t* title, const std::filesystem::path& initial) {
	return RunFileDialog(owner, title, true, nullptr, nullptr, initial);
}

std::optional<std::filesystem::path> PickFile(HWND owner, const wchar_t* title, const wchar_t* filterName,
	const wchar_t* filterSpec, const std::filesystem::path& initial) {
	return RunFileDialog(owner, title, false, filterName, filterSpec, initial);
}

std::filesystem::path CurrentExecutablePath() {
	std::wstring buffer(MAX_PATH, L'\0');
	for(;;){
		const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
		if(length == 0) return {};
		if(length < buffer.size()){
			buffer.resize(length);
			return std::filesystem::path(buffer);
		}
		buffer.resize(buffer.size() * 2);
	}
}

} // namespace hub
