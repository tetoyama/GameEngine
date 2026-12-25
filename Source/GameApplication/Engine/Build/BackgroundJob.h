// =======================================================================
//
// BackgroundJob.h
//
// Editor から裏で走らせる外部プロセス (MSBuild / Asset Packer) の共通部分。
//
//   - Automation の script.build / project.export (ISSUE-099) と、Script の自動ビルド (ISSUE-068) が使う
//   - Job は 1 つの一覧に入る。同じ kind の実行中 Job を RunningJob で調べて二重起動を防ぎ、
//     自動ビルドの Job も job.status から見える
//   - Job の中身は Worker Thread が書く。読むときは job->mutex を取るか、Running() / Read() を使う
//
// =======================================================================
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace jobs {

inline constexpr const char* kScriptBuildKind = "script-build";

struct Job {
	std::uint64_t id = 0;
	std::string kind;          // script-build / export
	std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

	mutable std::mutex mutex;
	std::string state = "running"; // running / succeeded / failed
	int exitCode = -1;
	double seconds = 0.0;
	std::string error;
	std::deque<std::string> lines;
	std::vector<std::string> artifacts;

	void AppendLine(std::string line){
		std::lock_guard lock(mutex);
		while(!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		lines.push_back(std::move(line));
		while(lines.size() > 2000) lines.pop_front();
	}
	void Finish(bool ok, int code, std::string message){
		std::lock_guard lock(mutex);
		state = ok ? "succeeded" : "failed";
		exitCode = code;
		error = std::move(message);
		seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
	}
	bool Running() const {
		std::lock_guard lock(mutex);
		return state == "running";
	}
};

std::shared_ptr<Job> NewJob(const std::string& kind);
std::shared_ptr<Job> RunningJob(const std::string& kind);
std::shared_ptr<Job> FindJob(std::uint64_t id);

std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& text);
std::wstring Quote(const std::filesystem::path& path);

// commandLine を窓なし・低優先度で実行し、標準出力 / エラーを 1 行ずつ onLine へ渡す。終了コード (起動失敗は -1)。
int RunProcess(const std::wstring& commandLine, const std::filesystem::path& workingDirectory,
	const std::function<void(const std::string&)>& onLine, std::string* error);

// Visual Studio の MSBuild.exe を vswhere で探す。無ければ空と理由。
std::filesystem::path FindMSBuild(std::string* error);

// Project に Script/ があれば Project 専用の DLL を作る (Build/ScriptLocation.h)。
// Script.vcxproj を Engine と同じ構成 (Debug / Release)・x64 で裏でビルドする。
// 始められなければ nullptr と理由 (プロジェクトや vswhere が無い、実行中の Script ビルドがある)。
std::shared_ptr<Job> StartScriptBuild(std::string* error);

} // namespace jobs
