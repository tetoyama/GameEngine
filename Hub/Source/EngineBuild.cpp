// =======================================================================
//
// EngineBuild.cpp
//
// =======================================================================
#include "EngineBuild.h"

#include "HubPlatform.h"
#include "HubText.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <regex>

namespace hub {

namespace {

constexpr size_t kMaxErrors = 50;
constexpr std::uint32_t kBuildTimeoutMs = 3u * 60u * 60u * 1000u;

// MSBuild / cl の出力: UTF-8 として正しければそのまま、そうでなければコンソールのコードページとみなす。
std::string ToolOutputToUtf8(const std::string& bytes) {
	if(bytes.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) > 0) return bytes;
	const int length = MultiByteToWideChar(CP_OEMCP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
	std::wstring wide(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_OEMCP, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), length);
	return Narrow(wide);
}

int CountSourceFiles(const std::filesystem::path& project) {
	std::ifstream file(project, std::ios::binary);
	int count = 0;
	for(std::string line; std::getline(file, line);){
		if(line.find("<ClCompile Include=") != std::string::npos) ++count;
	}
	return count;
}

// 実行中の exe には書き込めない。始める前に分かれば、長いビルドの最後でリンクに失敗せずに済む。
bool IsLockedForWriting(const std::filesystem::path& file) {
	std::error_code ec;
	if(!std::filesystem::is_regular_file(file, ec)) return false;
	const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if(handle != INVALID_HANDLE_VALUE){
		CloseHandle(handle);
		return false;
	}
	return GetLastError() == ERROR_SHARING_VIOLATION;
}

} // namespace

bool IsEngineSourceRoot(const std::filesystem::path& root) {
	std::error_code ec;
	return !root.empty() && std::filesystem::is_regular_file(root / L"GameEngine.sln", ec) &&
		std::filesystem::is_regular_file(root / L"GameEngine.vcxproj", ec);
}

std::filesystem::path EngineOutputPath(const std::filesystem::path& root, const std::string& configuration) {
	return root / L"GameEngine" / L"x64" / PathFromUtf8(configuration) / L"GameEngine.exe";
}

std::filesystem::path FindMSBuild(std::string* error) {
	const char* const kInstall = "Install Visual Studio 2022 (or its Build Tools) with the \"Desktop development with C++\" workload.";
	wchar_t programFiles[MAX_PATH] = {};
	if(!GetEnvironmentVariableW(L"ProgramFiles(x86)", programFiles, MAX_PATH)) wcscpy_s(programFiles, L"C:\\Program Files (x86)");
	ProcessOptions options;
	options.executable = std::filesystem::path(programFiles) / L"Microsoft Visual Studio" / L"Installer" / L"vswhere.exe";
	std::error_code ec;
	if(!std::filesystem::is_regular_file(options.executable, ec)){
		if(error) *error = std::string("Visual Studio was not found. ") + kInstall;
		return {};
	}
	options.arguments = { L"-latest", L"-prerelease", L"-products", L"*",
		L"-requires", L"Microsoft.Component.MSBuild", L"-requires", L"Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
		L"-find", L"MSBuild\\**\\Bin\\MSBuild.exe", L"-utf8" };
	options.hidden = true;
	options.outputFile = std::filesystem::temp_directory_path(ec) / (L"GameEngineHub-vswhere-" + std::to_wstring(GetCurrentProcessId()) + L".txt");
	const ProcessResult result = RunAndWait(options, 30000);
	std::string line;
	{
		std::ifstream file(options.outputFile, std::ios::binary);
		std::getline(file, line);
	}
	std::filesystem::remove(options.outputFile, ec);
	while(!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
	const std::filesystem::path msbuild = PathFromUtf8(line);
	if(!result.started || result.exitCode != 0 || line.empty() || !std::filesystem::is_regular_file(msbuild, ec)){
		if(error) *error = std::string("Visual Studio has no C++ build tools. ") + kInstall;
		return {};
	}
	return msbuild;
}

BuildLineKind ClassifyBuildLine(const std::string& line) {
	// 例: "C:\a.cpp(12,3): error C2065: ...", "LINK : fatal error LNK1104: ...", "MSBUILD : error MSB1009: ..."
	static const std::regex kError(R"((^|[\s:])(fatal )?error [A-Z]+[0-9]+\s*:)", std::regex::ECMAScript | std::regex::optimize);
	static const std::regex kWarning(R"((^|[\s:])warning [A-Z]+[0-9]+\s*:)", std::regex::ECMAScript | std::regex::optimize);
	if(line.size() < 4096){
		if(std::regex_search(line, kError)) return BuildLineKind::Error;
		if(std::regex_search(line, kWarning)) return BuildLineKind::Warning;
	}
	// cl.exe はコンパイルするファイルの名前だけを 1 行に出す。
	const size_t begin = line.find_first_not_of(" \t");
	const size_t end = line.find_last_not_of(" \t\r\n");
	if(begin == std::string::npos) return BuildLineKind::Other;
	std::string name = line.substr(begin, end - begin + 1);
	std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if(name.find_first_of(":\\/>") == std::string::npos &&
		(name.ends_with(".cpp") || name.ends_with(".c") || name.ends_with(".cc") || name.ends_with(".cxx"))) return BuildLineKind::SourceFile;
	return BuildLineKind::Other;
}

EngineBuild::~EngineBuild() {
	Cancel();
	if(pending_.valid()) pending_.wait();
}

bool EngineBuild::Start(const std::filesystem::path& root, const std::string& configuration, bool rebuild,
	const std::filesystem::path& logFile, std::string* error) {
	auto fail = [error](std::string message) {
		if(error) *error = std::move(message);
		return false;
	};
	if(Running()) return fail("A build is already running.");
	if(configuration != "Debug" && configuration != "Release") return fail("Unknown configuration " + configuration);
	if(!IsEngineSourceRoot(root)) return fail(PathToUtf8(root) + " has no GameEngine.sln. Choose the folder of the engine source.");
	if(IsLockedForWriting(EngineOutputPath(root, configuration))){
		return fail("GameEngine.exe (" + configuration + ") is running. Close the editor, then build again.");
	}

	root_ = root;
	configuration_ = configuration;
	rebuild_ = rebuild;
	logFile_ = logFile;
	readOffset_ = 0;
	partial_.clear();
	lastLine_.clear();
	errors_.clear();
	message_.clear();
	compiled_ = 0;
	total_ = CountSourceFiles(root / L"GameEngine.vcxproj") + CountSourceFiles(root / L"Script" / L"Script.vcxproj") +
		CountSourceFiles(root / L"Source" / L"GameApplication" / L"Backends" / L"Effekseer" / L"Effekseer.vcxproj");
	std::error_code ec;
	std::filesystem::create_directories(logFile.parent_path(), ec);
	std::ofstream(logFile, std::ios::binary | std::ios::trunc).close(); // 前回のログを読まない
	started_ = lastRead_ = std::chrono::steady_clock::now();
	cancel_ = std::make_shared<std::atomic<bool>>(false);
	state_ = State::Running;
	pending_ = std::async(std::launch::async, [root, configuration, rebuild, logFile, cancel = cancel_]() {
		Outcome outcome;
		ProcessOptions options;
		options.executable = FindMSBuild(&outcome.error);
		if(options.executable.empty()) return outcome;
		// -m: プロジェクトを並列に。-nr:false: 終わった後に MSBuild を常駐させない。
		options.arguments = { (root / L"GameEngine.sln").wstring(), rebuild ? L"-t:GameEngine:Rebuild" : L"-t:GameEngine",
			L"-p:Configuration=" + Widen(configuration), L"-p:Platform=x64", L"-m", L"-nr:false", L"-low:true", L"-nologo", L"-v:minimal" };
		options.workingDirectory = root;
		options.hidden = true;
		options.outputFile = logFile;
		const ProcessResult result = RunAndWait(options, kBuildTimeoutMs, cancel.get());
		outcome.started = result.started;
		outcome.cancelled = result.cancelled;
		outcome.exitCode = result.exitCode;
		outcome.error = result.timedOut ? "The build did not finish within 3 hours." : result.error;
		return outcome;
	});
	return true;
}

void EngineBuild::Cancel() {
	if(cancel_) cancel_->store(true);
}

double EngineBuild::Seconds() const {
	return Running() ? std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count() : seconds_;
}

bool EngineBuild::Poll() {
	if(!Running()) return false;
	const auto now = std::chrono::steady_clock::now();
	const bool finished = pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
	if(!finished){
		if(now - lastRead_ >= std::chrono::milliseconds(200)){
			lastRead_ = now;
			ReadLog();
		}
		return false;
	}
	const Outcome outcome = pending_.get();
	ReadLog();
	if(!partial_.empty()) HandleLine(std::move(partial_));
	partial_.clear();
	seconds_ = std::chrono::duration<double>(now - started_).count();
	if(outcome.cancelled){
		state_ = State::Cancelled;
		message_ = "Build cancelled.";
	} else if(outcome.started && outcome.error.empty() && outcome.exitCode == 0){
		state_ = State::Succeeded;
	} else {
		state_ = State::Failed;
		auto mentions = [this](const char* code) {
			return std::any_of(errors_.begin(), errors_.end(), [code](const std::string& line) { return line.find(code) != std::string::npos; });
		};
		if(!outcome.error.empty()) message_ = outcome.error;
		else if(mentions("MSB8020")) message_ = "The C++ toolset v143 is missing. Add \"MSVC v143 - VS 2022 C++ x64/x86 build tools\" in the Visual Studio Installer.";
		else if(mentions("MSB8036")) message_ = "The Windows SDK is missing. Add a Windows 10 or 11 SDK in the Visual Studio Installer.";
		else if(mentions("LNK1104") || mentions("LNK1168")) message_ = "A file could not be written. Close the editor (GameEngine.exe) and build again.";
		else message_ = errors_.empty() ? "MSBuild failed (exit " + std::to_string(outcome.exitCode) + "). See the log." :
			std::to_string(errors_.size()) + " error(s).";
	}
	return true;
}

void EngineBuild::ReadLog() {
	std::ifstream file(logFile_, std::ios::binary);
	if(!file) return;
	file.seekg(static_cast<std::streamoff>(readOffset_));
	const std::string added((std::istreambuf_iterator<char>(file)), {});
	readOffset_ += added.size();
	partial_ += added;
	size_t begin = 0;
	for(size_t newline; (newline = partial_.find('\n', begin)) != std::string::npos; begin = newline + 1){
		HandleLine(partial_.substr(begin, newline - begin));
	}
	partial_.erase(0, begin);
}

void EngineBuild::HandleLine(std::string bytes) {
	while(!bytes.empty() && (bytes.back() == '\r' || bytes.back() == ' ')) bytes.pop_back();
	const size_t begin = bytes.find_first_not_of(" \t");
	if(begin == std::string::npos) return;
	const std::string line = ToolOutputToUtf8(bytes.substr(begin));
	lastLine_ = line;
	switch(ClassifyBuildLine(line)){
		case BuildLineKind::SourceFile:
			++compiled_;
			break;
		case BuildLineKind::Error:
			if(errors_.size() < kMaxErrors && std::find(errors_.begin(), errors_.end(), line) == errors_.end()) errors_.push_back(line);
			break;
		default:
			break;
	}
}

} // namespace hub
