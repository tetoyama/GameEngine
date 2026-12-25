// =======================================================================
//
// SceneBackgroundLoad.h
//
// 次の Scene のファイルと資産を裏で読む。今の Scene はその間も動き続ける。
// 読み終わったら SceneManager が Take() で受け取り、いつもの手順で切り替える。
//
// =======================================================================
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "Scene/SceneDocument.h"

class ResourceService;

class SceneBackgroundLoad {
public:
	SceneBackgroundLoad(std::string path, ResourceService* resources);
	~SceneBackgroundLoad();   // Cancel して、動いている分の終わりを待つ

	SceneBackgroundLoad(const SceneBackgroundLoad&) = delete;
	SceneBackgroundLoad& operator=(const SceneBackgroundLoad&) = delete;

	const std::string& Path() const { return m_path; }
	void Cancel(){ m_cancel = true; }
	bool Done() const { return m_done; }
	float Progress() const { return m_progress; }   // 0..1。戻ることはない
	// Done() の後に 1 度だけ。
	std::shared_ptr<SceneDocument> Take();

private:
	void Run();
	void LoadAssets(SceneDocument& document);

	std::string m_path;
	ResourceService* m_resources = nullptr;
	std::shared_ptr<SceneDocument> m_document;
	std::atomic<bool> m_cancel{ false };
	std::atomic<bool> m_done{ false };
	std::atomic<float> m_progress{ 0.0f };
	std::thread m_thread;
};
