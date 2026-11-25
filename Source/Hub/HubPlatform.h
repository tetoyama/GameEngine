// =======================================================================
//
// HubPlatform.h
//
// Win32依存の処理 (プロセス起動、Explorer、ファイルダイアログ)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct HWND__;
using HWND = HWND__*;

namespace hub {

struct ProcessOptions {
	std::filesystem::path executable;
	std::vector<std::wstring> arguments;
	std::filesystem::path workingDirectory;
	// trueなら Console / Window を出さない。
	bool hidden = false;
};

// 起動して即座に戻る (Engine起動用)。
bool LaunchDetached(const ProcessOptions& options, std::string* error = nullptr);

struct ProcessResult {
	bool started = false;
	bool timedOut = false;
	std::uint32_t exitCode = 0;
	std::string error;
};

// 終了まで最大 timeoutMs 待つ。タイムアウト時はプロセスツリーごと終了させる。
ProcessResult RunAndWait(const ProcessOptions& options, std::uint32_t timeoutMs);

void RevealInExplorer(const std::filesystem::path& path);

std::optional<std::filesystem::path> PickFolder(HWND owner, const wchar_t* title, const std::filesystem::path& initial = {});
std::optional<std::filesystem::path> PickFile(HWND owner, const wchar_t* title, const wchar_t* filterName,
	const wchar_t* filterSpec, const std::filesystem::path& initial = {});

std::filesystem::path CurrentExecutablePath();

// Explorer / CreateProcess用のクォート付きコマンドライン引数。
std::wstring QuoteArgument(const std::wstring& argument);

} // namespace hub
