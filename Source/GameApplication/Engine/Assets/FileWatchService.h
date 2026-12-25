// =======================================================================
//
// FileWatchService.h
//
// ISSUE-054。フォルダの変更を監視し、まとめた変更一覧を Main Thread へ届ける汎用 Service。
// engine.editor Module が登録する (Editor ビルドのみ)。
//
//   - Root (フォルダ) ごとに ReadDirectoryChangesW (サブフォルダ含む) を 1 本の Worker Thread で待つ
//   - 生イベントは FileChangeDebouncer (FileWatchDebounce.h) で quiet 期間ごとにまとめる
//     (一時ファイル + rename の保存も Modified 1 つになる)
//   - Pump() (Engine::Run がフレーム先頭で呼ぶ) が、Ready になった一覧を購読者へ渡す。
//     購読者のコールバックは Main Thread・Update の前に呼ばれるので、Resource / Scene を触ってよい
//   - Worker Thread は最初の AddRoot で起動する (誰も監視しなければ Thread も作らない)
//
// 使い方 (ISSUE-068 ScriptHotReloadService もこの形で購読する):
//
//   FileWatchService* watch = context.Get<FileWatchService>().get();
//   watch->AddRoot("project.script", project::ProjectRoot() / "Script");
//   int id = watch->Subscribe([](const assets::filewatch::FileChangeBatch& batch){ ... }, { "project.script" });
//   ...
//   watch->Unsubscribe(id);
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Service/IService.h"
#include "Assets/FileWatchDebounce.h"

class FileWatchService final : public IService {
public:
	using Callback = std::function<void(const assets::filewatch::FileChangeBatch&)>;

	struct RootInfo {
		std::string id;
		std::filesystem::path directory;
		bool active = false;   // ハンドルを開いて監視中
		std::string error;     // 開けなかった理由など
	};

	FileWatchService();
	~FileWatchService() override;
	void Shutdown() override;

	// フォルダを監視に加える (サブフォルダを含む)。同じ id は置き換える。無いフォルダは false。
	bool AddRoot(const std::string& id, const std::filesystem::path& directory);
	void RemoveRoot(const std::string& id);
	std::vector<RootInfo> Roots() const;

	// roots が空なら全 Root。返した id で Unsubscribe する。
	int Subscribe(Callback callback, std::vector<std::string> roots = {});
	void Unsubscribe(int id);

	// Main Thread (フレーム先頭)。Ready な変更一覧があれば購読者へ渡す。渡した変更の数を返す。
	size_t Pump();

	// 既定 quiet 200 ms / maxDelay 2000 ms。
	void SetTiming(std::chrono::milliseconds quiet, std::chrono::milliseconds maxDelay);

	std::uint64_t DeliveredBatches() const { return m_deliveredBatches; }

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;

	struct Subscriber {
		int id = 0;
		Callback callback;
		std::vector<std::string> roots;
	};

	assets::filewatch::FileChangeDebouncer m_debouncer;
	std::vector<Subscriber> m_subscribers;
	int m_nextSubscriberId = 1;
	std::uint64_t m_deliveredBatches = 0;
};
