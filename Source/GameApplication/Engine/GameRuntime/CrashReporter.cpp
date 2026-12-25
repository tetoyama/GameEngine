// =======================================================================
//
// CrashReporter.cpp
//
// =======================================================================
#include "CrashReporter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <exception>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

#include "DebugTools/DebugSystem.h"

namespace game {

namespace {

class FileLogSink final : public ILogSink {
public:
	explicit FileLogSink(const std::filesystem::path& path) : m_stream(path, std::ios::binary | std::ios::trunc) {}
	bool Good() const { return m_stream.good(); }

	void Write(const LogEntry& entry) override {
		if(entry.level < LogLevel::Info) return;
		static const char* const names[] = { "trace", "debug", "info", "warning", "error", "critical" };
		const std::time_t time = std::chrono::system_clock::to_time_t(entry.timestamp);
		std::tm local{};
		localtime_s(&local, &time);
		char stamp[32];
		std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
		std::lock_guard lock(m_mutex);
		// 毎フレーム同じ警告を出すゲームでも Disk を埋めない。
		if(m_written > kMaxBytes) return;
		const std::string line = std::string(stamp) + " [" + names[static_cast<int>(entry.level)] + "] " + entry.message + "\n";
		m_stream << line;
		m_written += line.size();
		if(m_written > kMaxBytes) m_stream << "(log truncated)\n";
		m_stream.flush();
	}

private:
	static constexpr size_t kMaxBytes = 8 * 1024 * 1024;
	std::mutex m_mutex;
	std::ofstream m_stream;
	size_t m_written = 0;
};

// クラッシュ中に Heap を触らないよう、必要な文字列は導入時に固定長へ作っておく。
wchar_t g_directory[1024];
wchar_t g_title[128];
bool g_showDialog = false;
std::atomic_flag g_crashed = ATOMIC_FLAG_INIT;

void WriteDump(EXCEPTION_POINTERS* pointers){
	if(g_crashed.test_and_set()) return; // ダンプ中の再クラッシュ
	SYSTEMTIME now;
	GetLocalTime(&now);
	wchar_t path[1100];
	swprintf_s(path, L"%s\\%04u%02u%02u-%02u%02u%02u.dmp", g_directory, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
	bool written = false;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if(file != INVALID_HANDLE_VALUE){
		// スタックを使い切った例外でも書けるよう、別スレッドから呼び出し元スレッドを撮る。
		struct Request { HANDLE file; DWORD thread; EXCEPTION_POINTERS* pointers; BOOL ok; } request{ file, GetCurrentThreadId(), pointers, FALSE };
		const HANDLE worker = CreateThread(nullptr, 256 * 1024, [](void* argument) -> DWORD {
			auto& r = *static_cast<Request*>(argument);
			MINIDUMP_EXCEPTION_INFORMATION information{ r.thread, r.pointers, FALSE };
			r.ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), r.file,
				static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
				r.pointers ? &information : nullptr, nullptr, nullptr);
			return 0;
		}, &request, 0, nullptr);
		if(worker){
			WaitForSingleObject(worker, 30000);
			CloseHandle(worker);
		}
		written = request.ok != FALSE;
		CloseHandle(file);
	}
	std::fprintf(stderr, "[log] critical CrashReporter: crashed; minidump %s\n", written ? "written" : "failed");
	std::fflush(stderr);
	if(g_showDialog){
		wchar_t message[1400];
		swprintf_s(message, L"予期しないエラーで終了しました。\nThe game stopped because of an unexpected error.\n\n%s", written ? path : L"");
		MessageBoxW(nullptr, message, g_title, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
	}
}

LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* pointers){
	WriteDump(pointers);
	return EXCEPTION_EXECUTE_HANDLER; // WER のダイアログは出さず終了
}

void WriteCurrentThreadDump(){
	CONTEXT context{};
	RtlCaptureContext(&context);
	EXCEPTION_RECORD record{};
	record.ExceptionCode = 0xE0000001;
	EXCEPTION_POINTERS pointers{ &record, &context };
	WriteDump(&pointers);
}

} // namespace

std::shared_ptr<ILogSink> OpenPlayerLog(const std::filesystem::path& logDirectory){
	std::error_code ec;
	std::filesystem::create_directories(logDirectory, ec);
	std::filesystem::rename(logDirectory / "Player.log", logDirectory / "Player-prev.log", ec);
	auto sink = std::make_shared<FileLogSink>(logDirectory / "Player.log");
	if(!sink->Good()) return nullptr;
	return sink;
}

void InstallCrashReporter(const std::filesystem::path& crashDirectory, bool showDialog, const std::wstring& gameName){
	std::error_code ec;
	std::filesystem::create_directories(crashDirectory, ec);
	std::vector<std::filesystem::path> dumps;
	for(std::filesystem::directory_iterator it(crashDirectory, ec), end; !ec && it != end; it.increment(ec)){
		if(it->path().extension() == ".dmp") dumps.push_back(it->path());
	}
	std::sort(dumps.begin(), dumps.end()); // 名前 = 日時順
	for(size_t i = 0; i + 4 < dumps.size(); ++i) std::filesystem::remove(dumps[i], ec);

	const std::wstring directory = crashDirectory.wstring();
	if(directory.size() >= std::size(g_directory)) return;
	wcscpy_s(g_directory, directory.c_str());
	wcsncpy_s(g_title, gameName.c_str(), _TRUNCATE);
	g_showDialog = showDialog;

	SetUnhandledExceptionFilter(&OnUnhandledException);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	std::signal(SIGABRT, [](int){ WriteCurrentThreadDump(); });
	std::set_terminate([]{
		WriteCurrentThreadDump();
		TerminateProcess(GetCurrentProcess(), 3);
	});
	// 重い処理 (LoadLibrary 等) を後回しにしない: スタック溢れ時の余裕を確保する。
	ULONG guarantee = 64 * 1024;
	SetThreadStackGuarantee(&guarantee);
}

} // namespace game
