// =======================================================================
// 
// scene.h
// 
// =======================================================================
#pragma once
#include <memory>
#include <vector>
#include <cstdint>
#include <d3d11.h>
#include <filesystem>
#include <string>
#include "Backends/myVector2.h"
#include "Backends/yaml-cpp/yaml.h"
#include "Entity/Entity.h"
#include "System/Script/ScriptModuleAPI.h"
#include "Config/SceneStorageConfig.h"

// 前方宣言
enum RenderLayer;

struct SceneManagerContext;

class EntityRegistry;
class ComponentRegistry;
class SystemRegistry;
class PrefabSystem;
class EntityCommandBuffer;
struct SceneDocument;

struct SceneContext;
using SceneContextResolver = SceneContext* (*)(void* owner, uint32_t contextID);

// シーン内の各レジストリ・マネージャへのポインタをまとめたコンテキスト
struct SceneContext{
	SceneManagerContext* manager = nullptr;
	uint32_t contextID = 0;

	void* resolverOwner = nullptr;
	SceneContextResolver resolver = nullptr;

	EntityRegistry* entity = nullptr;
	ComponentRegistry* component = nullptr;
	SystemRegistry* system = nullptr;

	// Scene自身が所有するStorage初期確保設定。
	SceneStorageConfig storageConfig{};

	EntityCommandBuffer* commands = nullptr;
	ScriptCommandAPI scriptCommands{};
	// Script DLL 用の Input Action 窓口 (Scene::Initialize で InputService から設定する)。
	ScriptInputAPI scriptInput{};
	// Script DLL 用の Animator 窓口 (ISSUE-060。Scene::Initialize で設定する、owner = この SceneContext)。
	ScriptAnimatorAPI scriptAnimator{};
	PrefabSystem* prefab = nullptr;
	// Script DLL 用の Runtime UI 窓口 (ISSUE-059、Scene::Initialize で設定)。
	// 既存の Script.dll とメンバ位置を変えないよう末尾に置く。
	ScriptUIAPI scriptUI{};
	// Script DLL 用の Audio 窓口 (ISSUE-061、Scene::Initialize で設定)。同じく末尾に追加。
	ScriptAudioAPI scriptAudio{};
	// Script DLL 用の Profiler 窓口 (ISSUE-073、Scene::Initialize で設定)。同じく末尾に追加。
	ScriptProfilerAPI scriptProfiler{};
	// オプトイン Module の API Table 窓口 (ISSUE-104、Scene::Initialize で設定)。
	// 以後 Module ごとの Table はここに id で登録し、SceneContext へメンバーを足さない。
	// 末尾に置くのは既存 Script.dll とメンバー位置を変えないため。
	ScriptModuleTablesAPI scriptModules{};
};

// シーンの生成・読み込み・保存・破棄を行うクラス
class Scene {
public:
	Scene();
	~Scene();

	Scene(const Scene&) = delete;
	Scene& operator=(const Scene&) = delete;

	void Initialize(SceneManagerContext* set);
	void Update(float deltaTime);
	void FixedUpdate(float fixedDeltaTime);
	void Draw();
	void Shutdown();

	void BuildDefaultScene();
	void ResetAll();
	bool LoadFromYAMLFile();
	bool Save();   // 書けなければ false。元のファイルは壊さない
	YAML::Node Encode(size_t* prefabEntities = nullptr);   // 保存する中身
	void TempSave();
	// 隣に書き終えてから置き換える。途中で落ちても、前の中身が残る。
	static bool WriteFileSafely(const std::filesystem::path& file, const YAML::Node& root);

	SceneContext* GetSceneContext(){return &m_SceneContext;}
	SceneStorageConfig& GetStorageConfig() noexcept {
		return m_SceneContext.storageConfig;
	}
	const SceneStorageConfig& GetStorageConfig() const noexcept {
		return m_SceneContext.storageConfig;
	}

	void LoadSceneFromYAML(std::string path);
	// 先に読んでおいた ScenePath の中身。Initialize 前に渡すと、ファイルを読み直さない。
	void SetDocument(std::shared_ptr<SceneDocument> document){ m_document = std::move(document); }
	RenderLayer GetRenderLayerFromEntity(Entity entity);

	// どちらも UTF-8。ファイルを開くときは project::PathFromEngineString() で std::filesystem::path にする。
	std::string SceneName = "Untitled";
	std::string ScenePath = "";
	bool isDestroy = false;

	// ISSUE-056: Prefab 編集モード。Initialize 前に設定すると、既定 Scene / ファイルの代わりにこの Prefab を開く。
	// Save はこの Prefab へ保存する (Scene ファイルは書かない)。
	std::string prefabStagePath;
	Entity prefabStageRoot{};
	bool IsPrefabStage() const { return !prefabStagePath.empty(); }

private:
	// Scene::Initialize()はYAML decodeやResource loadを含み、途中で例外が
	// 発生し得る。明示Shutdown前にshared_ptrが巻き戻された場合でも、登録済み
	// SceneContextとRegistryを残さないよう、他の所有Memberより先に破棄される
	// GuardからShutdownを実行する。
	//
	// 正常経路ではShutdown()がm_SceneManagerContextをnullptrへ戻すためno-op。
	// 部分初期化がRegistry生成前で止まった場合はContext登録前なのでno-op。
	struct LifecycleGuard {
		Scene* owner = nullptr;

		~LifecycleGuard() noexcept {
			if(!owner || !owner->m_SceneManagerContext){
				return;
			}
			if(!owner->m_entityRegistry || !owner->m_componentRegistry){
				return;
			}
			try {
				owner->Shutdown();
			}catch(...){
				// Destructorから例外を送出しない。通常の停止経路では
				// Shutdownを明示実行するため、これは異常初期化時の最終防御。
			}
		}
	};

	std::string LoadSceneFileDialog();
	bool SaveSceneFileDialog(std::wstring& outPath);
	void RebuildTransformChildren();
	void ApplyStorageConfig();
	void BuildPrefabStage();
	std::shared_ptr<SceneDocument> ReadDocument(const std::string& path);

	SceneManagerContext* m_SceneManagerContext = nullptr;
	SceneContext m_SceneContext{};

	std::unique_ptr<EntityRegistry> m_entityRegistry;
	std::unique_ptr<ComponentRegistry> m_componentRegistry;
	std::unique_ptr<PrefabSystem> m_prefabSystem;

	std::shared_ptr<SceneDocument> m_document;          // 読んだだけで、まだ Entity にしていない物
	std::vector<std::shared_ptr<void>> m_resources;     // 裏で先に読んだ資産

	// Memberは宣言の逆順で破棄されるため、最後に置いて最初に実行する。
	LifecycleGuard m_lifecycleGuard{this};
};