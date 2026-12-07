// =======================================================================
//
// ChangeTrackingSettings.cpp
//
// =======================================================================
#include "ChangeTrackingSettings.h"

#include <atomic>
#include <cstdio>
#include <string_view>

#include <Windows.h>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace ChangeTracking {
namespace {

Mode ParseCommandLineMode() noexcept {
	Mode mode = Mode::Incremental;
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if(!argv) return mode;
	for(int index = 0; index + 1 < argc; ++index){
		if(std::wstring_view(argv[index]) != L"--render-change-tracking") continue;
		const std::wstring_view value(argv[index + 1]);
		if(value == L"off" || value == L"full"){
			mode = Mode::FullRebuild;
		}else if(value == L"verify"){
			mode = Mode::Verify;
		}else{
			mode = Mode::Incremental;
		}
	}
	LocalFree(argv);
	return mode;
}

std::atomic<int>& ModeStorage() noexcept {
	static std::atomic<int> mode{static_cast<int>(ParseCommandLineMode())};
	return mode;
}

std::atomic<std::uint64_t> g_mismatchCount{0};

} // namespace

Mode GetMode() noexcept {
	return static_cast<Mode>(ModeStorage().load(std::memory_order_relaxed));
}

void SetMode(Mode mode) noexcept {
	ModeStorage().store(static_cast<int>(mode), std::memory_order_relaxed);
}

const char* ModeName(Mode mode) noexcept {
	switch(mode){
		case Mode::Incremental: return "on";
		case Mode::FullRebuild: return "off";
		case Mode::Verify: return "verify";
		default: return "?";
	}
}

void ReportMismatch(const char* where, const char* detail) noexcept {
	const std::uint64_t count = ++g_mismatchCount;
	if(count <= 20){
		std::fprintf(
			stderr,
			"[change-tracking] mismatch #%llu in %s: %s\n",
			static_cast<unsigned long long>(count),
			where ? where : "?",
			detail ? detail : ""
		);
		std::fflush(stderr);
	}
}

std::uint64_t MismatchCount() noexcept {
	return g_mismatchCount.load(std::memory_order_relaxed);
}

} // namespace ChangeTracking
