// =======================================================================
//
// ScriptHotReloadService.h
//
// ISSUE-068。Script のソースを保存すると Script.dll を裏でビルドし、成功したら読み直す。
// engine.editor Module が登録する (Editor ビルドのみ)。
//
//   監視する Root (FileWatchService の Root ID): "engine.script" = <Engine Root>/Script
//
//   1. .cpp / .h / .hpp / .inl / Script.vcxproj が変わったら MSBuild を裏で走らせる (jobs::StartScriptBuild)。
//      ビルド中の変更は、そのビルドが終わってからもう 1 回ビルドする。
//   2. 成功して Script.dll が新しくなっていれば ScriptSystem::ReloadScriptDLL (Script の状態は保たれる)。
//      失敗したらエラー行を Console に出し、今の Script.dll を使い続ける。
//   3. Visual Studio など外で Script.dll がビルドされたときも読み直す。
//
//   再生中 (Playing / Paused / Step) はビルドだけ行い、読み直しは停止してから行う。
//   すべて Main Thread のフレーム先頭で行う (MSBuild だけが別プロセス)。
//
//   有効/無効: 対話起動の Editor は既定で有効。非対話起動 (--hidden 等の検証) は既定で無効。
//   `--script-auto-build on|off` で上書き。Main Menu の Scripts > Auto Build で切り替え。
//   無効の間のソースの変更は覚えておき、有効にしたときにビルドする。
//
// =======================================================================
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "Service/IService.h"
#include "Assets/FileWatchDebounce.h"

class DebugLogService;
class FileWatchService;
class SceneManager;
namespace jobs { struct Job; }

class ScriptHotReloadService final : public IService {
public:
	struct Dependencies {
		DebugLogService* debug = nullptr;
		SceneManager* scenes = nullptr;
		FileWatchService* watch = nullptr;
	};

	struct Status {
		bool available = false;      // 監視を始められる (Script.vcxproj がある)
		bool enabled = false;
		bool building = false;       // 自動 / 手動 / Automation のどれかの Script ビルドが実行中
		bool sourcesDirty = false;   // まだビルドしていない変更がある
		bool reloadPending = false;  // 新しい Script.dll があり、読み直し待ち (再生の停止待ちなど)
		std::uint64_t lastJob = 0;   // この Service が最後に始めたビルド (job.status で見られる)
		std::uint64_t builds = 0;    // 成功したビルド
		std::uint64_t failures = 0;  // 失敗したビルドと読み直し
		std::uint64_t reloads = 0;   // 成功した読み直し
		std::string message;         // 最後の結果
	};

	ScriptHotReloadService();
	~ScriptHotReloadService() override;
	void Shutdown() override;

	// Engine::Initialize (Scene 初期化の後) で 1 回呼ぶ。
	void Initialize(const Dependencies& dependencies);
	// Main Thread・フレーム先頭 (FileWatchService::Pump の後)。
	void Update();

	bool IsEnabled() const { return m_enabled; }
	void SetEnabled(bool enabled);
	// 有効/無効に関係なく、ビルドして読み直す。
	void BuildNow();
	// ビルドせずに今すぐ読み直す (再生中でも行う)。
	bool ReloadNow();

	// Script のソースを足した、取り消した (script.create)。Project の Script の有無が変われば、使う DLL を切り替える。
	void OnSourcesChanged();

	Status GetStatus() const;

	// 登録中なら返す (Scripts メニュー、automation)。
	static ScriptHotReloadService* Active();

private:
	using FileTime = std::filesystem::file_time_type;

	void Locate();
	void EnsureWatching();
	void StopWatching();
	bool IsSource(const std::filesystem::path& path) const;
	void OnBatch(const assets::filewatch::FileChangeBatch& batch);
	void StartBuild();
	void FinishBuild();
	void RequestReloadIfNewer();
	bool Reload();
	FileTime ModuleTime() const;
	FileTime NewestSourceTime() const;
	void Report(bool ok, const std::string& message);

	Dependencies m_deps;
	std::filesystem::path m_root;      // <Engine Root>/Script
	std::filesystem::path m_projectRoot; // <Project>/Script (Project が自分の Script を持つときだけ)
	std::filesystem::path m_module;    // Script.dll
	bool m_available = false;
	bool m_enabled = false;
	int m_subscription = 0;

	bool m_dirty = false;
	FileTime m_buildStart{};           // 最後に始めたビルドの開始時刻 (監視があふれたときの判定用)
	std::shared_ptr<jobs::Job> m_job;  // この Service が始めた、結果をまだ処理していないビルド

	bool m_reloadPending = false;
	int m_reloadAttempt = 0;
	std::chrono::steady_clock::time_point m_reloadDue{};
	bool m_waitingForStop = false;     // 停止待ちを Log に出したか
	FileTime m_loadedTime{};           // 読み込み済みの Script.dll の更新時刻

	Status m_status;
};
