// =======================================================================
//
// EngineBuild.h
//
// エンジン (GameEngine.exe と Script.dll) をソースからビルドする。UI には依存しない。
//
//   - GameEngine.sln の GameEngine ターゲットを MSBuild で作る。Script は依存として一緒に作られ、
//     Hub 自身は (実行中で書き換えられないので) 作らない
//   - 出力はログファイルへ書き、Poll が増えた分を読んで進み具合とエラーを取り出す
//   - Cancel は MSBuild とその子プロセス (cl.exe など) を終わらせる
//
// =======================================================================
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace hub {

// GameEngine.sln と GameEngine.vcxproj があるフォルダか。
bool IsEngineSourceRoot(const std::filesystem::path& root);
// ビルドで出来る GameEngine.exe。
std::filesystem::path EngineOutputPath(const std::filesystem::path& root, const std::string& configuration);

// C++ ツールを含む Visual Studio の MSBuild.exe。無ければ空と理由。
std::filesystem::path FindMSBuild(std::string* error);

// 1 行の出力から分かること。
enum class BuildLineKind { Other, SourceFile, Warning, Error };
BuildLineKind ClassifyBuildLine(const std::string& line);

class EngineBuild {
public:
	enum class State { Idle, Running, Succeeded, Failed, Cancelled };

	~EngineBuild();

	bool Start(const std::filesystem::path& root, const std::string& configuration, bool rebuild,
		const std::filesystem::path& logFile, std::string* error);
	void Cancel();
	// 毎フレーム呼ぶ。この呼び出しで終わったら true。
	bool Poll();

	State CurrentState() const { return state_; }
	bool Running() const { return state_ == State::Running; }
	const std::filesystem::path& Root() const { return root_; }
	const std::string& Configuration() const { return configuration_; }
	const std::filesystem::path& LogFile() const { return logFile_; }
	double Seconds() const;
	int CompiledFiles() const { return compiled_; }
	int TotalFiles() const { return rebuild_ ? total_ : 0; } // 全部作り直すときだけ分かる
	const std::string& LastLine() const { return lastLine_; }
	const std::vector<std::string>& Errors() const { return errors_; } // 重複なし、先頭から最大 50 件
	const std::string& Message() const { return message_; }            // 失敗の理由と直し方

private:
	struct Outcome {
		bool started = false;
		bool cancelled = false;
		std::uint32_t exitCode = 0;
		std::string error;
	};
	void ReadLog();
	void HandleLine(std::string bytes);

	State state_ = State::Idle;
	std::filesystem::path root_;
	std::string configuration_;
	bool rebuild_ = false;
	std::filesystem::path logFile_;
	std::shared_ptr<std::atomic<bool>> cancel_;
	std::future<Outcome> pending_;
	std::chrono::steady_clock::time_point started_;
	std::chrono::steady_clock::time_point lastRead_;
	double seconds_ = 0.0;
	std::uintmax_t readOffset_ = 0;
	std::string partial_;
	int compiled_ = 0;
	int total_ = 0;
	std::string lastLine_;
	std::vector<std::string> errors_;
	std::string message_;
};

} // namespace hub
