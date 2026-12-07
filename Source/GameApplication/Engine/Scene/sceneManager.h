// =======================================================================
// 
// sceneManager.h
// 
// =======================================================================
#pragma once
#include "buildSetting.h"
#include <filesystem>
#include <memory>
#include <Windows.h>
#include <string>
#include <vector>
#include <unordered_map>
#include "Service/IService.h"
#include "Backends/myVector2.h"
#include "Graphics/mainRenderer.h"

class GraphicsContext;
class AudioContext;
class InputService;
class ResourceService;
class DebugLogService;
class ImGuiService;
class ConfigService;
class EditorService;
class SystemRegistry;
class LLAMAService;

struct SceneContext;
class SceneManager;
class Scene;

struct SceneManagerContext {
	SceneManager* sceneManager = nullptr;
	SystemRegistry* systemRegistry = nullptr;

	Vector2 PlayerScreenSize = { 1280.0f, 720.0f };
	Vector2 EditorScreenSize = { 1280.0f, 720.0f };

	GraphicsContext* graphics  = nullptr;
	AudioContext*    audio     = nullptr;
	MainRenderer*    renderer  = nullptr;
	InputService*    input     = nullptr;
	ResourceService* resource  = nullptr;
	DebugLogService* debug     = nullptr;
	ImGuiService*    imgui     = nullptr;
	ConfigService*   config    = nullptr;
	EditorService*   editor    = nullptr;
	LLAMAService*    llama     = nullptr;
	HWND             hwnd      = nullptr;
};

enum SceneManagerState
{
	Playing,
	Paused,
	Stopped,
	Step,
};

class SceneManager: public IService {
public:
	SceneManager();
	~SceneManager() override;

	SceneManager(const SceneManager&) = delete;
	SceneManager& operator=(const SceneManager&) = delete;

	void Initialize(SceneManagerContext sceneContext);
	void Update(float deltaTime);
	void FixedUpdate(float fixedDeltaTime);
	void Draw();
	void Shutdown() override;

	SceneManagerContext* GetContext() noexcept {
		return &m_SceneContext;
	}

	const SceneManagerContext* GetContext() const noexcept {
		return &m_SceneContext;
	}

	SystemRegistry* GetSystemRegistry() noexcept {
		return m_systemRegistry.get();
	}

	const SystemRegistry* GetSystemRegistry() const noexcept {
		return m_systemRegistry.get();
	}

	uint32_t GetIDFromContext(SceneContext* ctx);
	SceneContext* GetContextFromID(uint32_t id);
	void UnregisterContext(SceneContext* ctx);

	void AddScene(std::shared_ptr<Scene> scene);
	void LoadScene(std::shared_ptr<Scene> scene);
	void DeferredLoadScene(std::shared_ptr<Scene> scene);

	// ECS schedule中はScene::InitializeによるStorage登録を行えない。
	// AdditiveなファイルSceneはここへ予約し、Engineの次フレーム境界で処理する。
	bool QueueAdditiveSceneLoadFromFilePath(const std::string& filePath) {
		if(filePath.empty()){
			return false;
		}
		for(const std::string& pendingPath : m_pendingAdditiveScenePaths){
			if(pendingPath == filePath){
				return true;
			}
		}
		m_pendingAdditiveScenePaths.push_back(filePath);
		return true;
	}

	void ProcessQueuedAdditiveSceneLoads() {
		if(m_pendingAdditiveScenePaths.empty()){
			return;
		}

		std::vector<std::string> pendingPaths;
		pendingPaths.swap(m_pendingAdditiveScenePaths);
		for(const std::string& filePath : pendingPaths){
			LoadFromFilePath(filePath);
		}
	}

	void SaveScenes();
	// Active Scene の登録名を from から to へ変える (名前を付けて保存したとき Scene::SceneName と揃える、ISSUE-099)。
	// from が無い / to が既にある場合は false。
	bool RenameActiveScene(const std::string& from, const std::string& to);

	// DeferredLoadScene / QueueAdditiveSceneLoadFromFilePath で予約され、まだ処理されていない読み込みがあるか。
	// 起動計測 (ISSUE-095) の "interactive" 判定に使う。
	bool HasPendingSceneLoads() const noexcept {
		return m_NeedSceneChange || !m_pendingAdditiveScenePaths.empty();
	}

	const std::unordered_map<std::string, std::shared_ptr<Scene>>& GetActiveScenes() const{
		return m_activeScenes;
	}

	std::shared_ptr<Scene> OpenFromYAMLFile();
	std::shared_ptr<Scene> LoadFromFilePath(const std::string& filePath);

	SceneManagerState State = SceneManagerState::Stopped;
	SceneManagerState OldState = SceneManagerState::Stopped;

	// Play 開始時の一時保存 / Stop 時の復元に使うフォルダ。通常は Asset/Temp/ (TEMP_SAVE_PATH)。
	// 非対話起動 (自動検証・Automation) では追跡ファイルを書き換えないよう %TEMP%\GameEngine\play-<pid>\ を使い、
	// プロセス終了時に削除する。保存と復元の内容・手順は対話起動と同じ。
	static std::filesystem::path TempSaveDirectory();

	// ---- ISSUE-056: Prefab 編集モード ----
	// 開いている Scene を退避し、Prefab だけを置いた Scene に切り替える。要求は次の Update の先頭で処理する。
	void RequestOpenPrefabStage(const std::string& prefabPath);
	// save = true なら Prefab を保存してから閉じる。退避していた Scene に戻る。
	void RequestClosePrefabStage(bool save);
	bool IsPrefabStageOpen() const noexcept { return m_prefabStage != nullptr; }
	const std::string& GetPrefabStagePath() const noexcept { return m_prefabStagePath; }
	std::shared_ptr<Scene> GetPrefabStageScene() const noexcept { return m_prefabStage; }
	// Active Scene と、Prefab 編集モード中に退避している Scene の SceneContext (ソース変更の伝搬に使う)。
	std::vector<SceneContext*> GetAllSceneContexts();

private:
	void ProcessPrefabStageRequests();
	void OpenPrefabStageNow(const std::string& prefabPath);
	void ClosePrefabStageNow(bool save);

	void TempSave();
	void TempLoad();

	std::unique_ptr<SystemRegistry> m_systemRegistry;

	std::unordered_map<std::string, std::shared_ptr<Scene>> m_activeScenes;
	SceneManagerContext m_SceneContext;

	std::unordered_map<uint32_t, SceneContext*> m_contextRegistry;
	uint32_t m_nextContextID = 1;

	bool m_NeedSceneChange = false;
	std::shared_ptr<Scene> m_NextScene;
	std::vector<std::string> m_pendingAdditiveScenePaths;

	// ISSUE-056: Prefab 編集モード
	std::unordered_map<std::string, std::shared_ptr<Scene>> m_stashedScenes;
	std::shared_ptr<Scene> m_prefabStage;
	std::string m_prefabStagePath;
	std::string m_pendingPrefabStageOpen;
	bool m_pendingPrefabStageClose = false;
	bool m_pendingPrefabStageCloseSave = false;
};
