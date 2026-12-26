// =======================================================================
// 
// sceneManager.cpp
// 
// =======================================================================
#include <memory>
#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>

#include "buildSetting.h"
#include "gameApplication.h"

#include "sceneManager.h"
#include "scene.h"
#include "SceneBackgroundLoad.h"

#include "DebugTools/debugSystem.h"
#include "Resources/resourceService.h"

#include "Registry/systemRegistry.h"

#include "Service/Config/configSystem.h"

#include "System/Transform/transformSystem.h"
#include "System/Transform/followSystem.h"
#include "System/Animation/SequenceSystem.h"
#include "System/Network/NetworkSystem.h"
#include "System/Animation/FootIKSystem.h"
#include "System/Render/Tilemap/TilemapSystem.h"

#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/StaticBatch/StaticBatchUploadSystem.h"
#include "System/Render/Camera/CameraSystem.h"
#include "System/Render/Culling/CullingSystem.h"
#include "System/Render/Effect/effectSystem.h"
#include "System/Render/Terrain/waveSystem.h"
#include "System/Render/Terrain/terrainSystem.h"
#include "System/Render/Particle/particleSystem.h"

#include "System/Script/CustomScriptSystem.h"
#include "System/UI/UISystem.h"

#include "System/Audio/audioSystem.h"

#include "System/Physic/physicSystem.h"
#include "System/Voxel/voxelSystem.h"
#include "System/Script/ScriptSystem.h"

#include "Editor/editorService.h"
#include "Project/ProjectPaths.h"
#include "Project/ProjectAssetPaths.h"
#include "Diagnostics/StartupTimeline.h"
#include <Editor/UI/Inspector.h>
#include <Editor/UI/Hierarchy.h>

SceneManager::SceneManager() = default;

SceneManager::~SceneManager() = default;

void SceneManager::Initialize(SceneManagerContext sceneContext){
	
	#ifdef _DEBUG_BUILD

#ifndef _EDITOR
	State = SceneManagerState::Playing;
	OldState = SceneManagerState::Stopped;
#endif // !_EDITOR

	#else
	State = SceneManagerState::Playing;
	OldState = SceneManagerState::Stopped;
	#endif // DEBUG



	// `--play`: 最初の Update で通常の再生開始経路 (TempSave → StartAll) を通る。
	if(project::LaunchOptions().playOnStart){
		State = SceneManagerState::Playing;
		OldState = SceneManagerState::Stopped;
	}

	m_SceneContext = sceneContext;
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("SceneManager の初期化を開始します");
	}

	m_systemRegistry = std::make_unique<SystemRegistry>();

	m_systemRegistry->RegisterSystem(std::make_unique<NetworkSystem>(&m_SceneContext));  // Script が始まる時に、もう持ち主が決まっているように先に置く
	m_systemRegistry->RegisterSystem(std::make_unique<ScriptSystem>(&m_SceneContext));

	m_systemRegistry->RegisterSystem(std::make_unique<TransformSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<FollowSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<SequenceSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<FootIKSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<TilemapSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<CameraSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<CullingSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<RenderSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<StaticBatchUploadSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<AudioSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<ParticleSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<EffectSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<TerrainSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<VoxelSystem>(&m_SceneContext));   // 当たり判定の形を持つので、PhysicSystem より先に終える
	m_systemRegistry->RegisterSystem(std::make_unique<PhysicSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<CustomScriptSystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<UISystem>(&m_SceneContext));
	m_systemRegistry->RegisterSystem(std::make_unique<WaveSystem>(&m_SceneContext));

	// システムの初期化
	m_systemRegistry->InitializeAll();
	m_systemRegistry->DecodeAll(m_SceneContext.config->editorConfig);

	m_SceneContext.systemRegistry = m_systemRegistry.get();

	for (auto& [name, scene] : m_activeScenes) {
		scene->Initialize(&m_SceneContext);
	}

	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("SceneManager の初期化が完了しました");
	}
}

void SceneManager::Update(float deltaTime, float unscaledDeltaTime){
	m_SceneContext.unscaledDeltaTime = unscaledDeltaTime;

	// ISSUE-056: Prefab 編集モード中は Play しない (編集中の Prefab と退避中の Scene を守る)。
	if(m_prefabStage && OldState == SceneManagerState::Stopped &&
		(State == SceneManagerState::Playing || State == SceneManagerState::Step)){
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_WARNING("Prefab 編集モード中は Play できません。Prefab を閉じてください。");
		}
		State = SceneManagerState::Stopped;
	}
	if(State == SceneManagerState::Stopped && OldState == SceneManagerState::Stopped){
		ProcessPrefabStageRequests();
	}

	if (OldState != State) {
		if (State == SceneManagerState::Paused) {

			if(m_SceneContext.debug){
				m_SceneContext.debug->LOG_INFO("シーンを一時停止します");
			}
			OldState = State;

		} else if (State == SceneManagerState::Stopped) {

			if(m_SceneContext.debug){
				m_SceneContext.debug->LOG_INFO("シーンを停止します");
			}

			m_systemRegistry->StopAll();

			CancelBackgroundSceneLoad();
			TempLoad(); // 一時保存の読み込み
			// プレイ中に積まれたコマンドは TempLoad 後に無効なため全クリア
			if (m_SceneContext.editor) {
				m_SceneContext.editor->commandManager.Clear();
			}

			OldState = State;

		} else if (State == SceneManagerState::Playing) {

			if (OldState == SceneManagerState::Stopped) {

				{
					// 起動計測 (ISSUE-096): `--play` の最初の Frame の内訳。interactive 以降は記録されない。
					diagnostics::startup::Scope scope("play.tempSave");
					TempSave(); // 一時保存
					if(m_SceneContext.editor) m_SceneContext.editor->recovery.CopyPlayStart(TempSaveDirectory());
				}
				// プレイ開始前のエディタ操作コマンドをクリア（プレイ中は Undo/Redo 無効）
				if (m_SceneContext.editor) {
					m_SceneContext.editor->commandManager.Clear();
				}

				if(m_SceneContext.debug){
					m_SceneContext.debug->LOG_INFO("シーンを開始します");
				}
				{
					diagnostics::startup::Scope scope("play.startAll");
					m_systemRegistry->StartAll();
				}

			} else {
				if(m_SceneContext.debug){
					m_SceneContext.debug->LOG_INFO("シーンを再開します");
				}
			}
			OldState = State;

		} else if (State == SceneManagerState::Step) {

			if(m_SceneContext.debug){
				m_SceneContext.debug->LOG_INFO("シーンを1フレーム進めます");
			}

			if (OldState == SceneManagerState::Stopped) {
				TempSave(); // 一時保存
				if (m_SceneContext.editor) {
					m_SceneContext.editor->recovery.CopyPlayStart(TempSaveDirectory());
					m_SceneContext.editor->commandManager.Clear();
				}
				if(m_SceneContext.debug){
					m_SceneContext.debug->LOG_INFO("シーンを開始します");
				}
				m_systemRegistry->StartAll();
			}

			// Scene固有処理は各Sceneに対して実行する。
			for (auto& [name, scene] : m_activeScenes) {
				scene->Update(deltaTime);
			}

			// System側が全Active Sceneを処理するため、Sceneループ外で一度だけ実行する。
			m_systemRegistry->UpdateAll(deltaTime);

			const float fixedDeltaTime = 1.0f / TARGET_FPS;
			for (auto& [name, scene] : m_activeScenes) {
				scene->FixedUpdate(fixedDeltaTime);
			}

			// FixedUpdate系Systemも1ステップにつき一度だけ実行する。
			m_systemRegistry->FixedUpdateAll(fixedDeltaTime);

			OldState = State;
			State = SceneManagerState::Paused;
		} else {
			OldState = State;
		}
	}

	if (State == SceneManagerState::Playing) {
		for (auto& [name, scene] : m_activeScenes) {
			scene->Update(deltaTime);
		}
		m_systemRegistry->UpdateAll(deltaTime);
	}
	m_systemRegistry->EditorUpdateAll(unscaledDeltaTime);

	for (auto it = m_activeScenes.begin(); it != m_activeScenes.end(); ) {
		if (it->second->isDestroy) {

			// シーン破棄前に CommandManager をクリアする。
			// シーンの SceneContext* やコンポーネントポインタを保持するコマンドが
			// Shutdown 後に Undo/Redo されてダングリングポインタ参照を起こすことを防ぐ。
			if (m_SceneContext.editor) {
				m_SceneContext.editor->commandManager.Clear();
			}

			it->second->Shutdown();
			it->second.reset();
			if(m_SceneContext.debug){
				m_SceneContext.debug->LOG_INFO(("シーンを破棄しました: " + it->first).c_str());
			}

			it = m_activeScenes.erase(it);

		} else {
			++it;
		}
	}

	PollBackgroundSceneLoad();

	if(m_NeedSceneChange){
		if(m_SceneContext.debug && m_NextScene){
			m_SceneContext.debug->LOG_INFO(("遅延シーン切り替えを適用します: " + m_NextScene->SceneName).c_str());
		}

		// 先に取り出す: 新しい Scene の Start() が、さらに次の Scene を予約してもよい。
		m_NeedSceneChange = false;
		const std::shared_ptr<Scene> next = std::move(m_NextScene);
		m_NextScene = nullptr;

		// 再生中の切り替えは、再生の停止と開始と同じ手順を通す。通さないと、古い Scene の Stop と
		// 新しい Scene の Start (Script / 物理 / 音 / パーティクル) が呼ばれない。
		const bool running = next && OldState != SceneManagerState::Stopped;
		const auto began = std::chrono::steady_clock::now();
		if(running) m_systemRegistry->StopAll();
		const auto stopped = std::chrono::steady_clock::now();
		LoadScene(next);
		const auto loaded = std::chrono::steady_clock::now();
		if(running) m_systemRegistry->StartAll();
		if(next && m_SceneContext.debug){
			const auto ms = [](auto from, auto to){ return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count()); };
			const auto ended = std::chrono::steady_clock::now();
			m_SceneContext.debug->LOG_INFO(("Scene change: " + next->SceneName + " " + ms(began, ended) + " ms (stop " + ms(began, stopped) +
				", load " + ms(stopped, loaded) + ", start " + ms(loaded, ended) + ")").c_str());
		}
	}
}

void SceneManager::FixedUpdate(float fixedDeltaTime){
	if (State == SceneManagerState::Playing) {
		for (auto& [name, scene] : m_activeScenes) {
			scene->FixedUpdate(fixedDeltaTime);
		}
		m_systemRegistry->FixedUpdateAll(fixedDeltaTime);
	}
}

void SceneManager::Draw(){
	for(auto& [name, scene] : m_activeScenes){
		scene->Draw();
	}
	m_systemRegistry->DrawAll();
}

void SceneManager::Shutdown(){
	// 裏の読み込みは資産の Cache を使うので、最初に終わらせる。
	m_backgroundLoad.reset();
	m_cancelledLoads.clear();
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("SceneManager を終了します");
	}
	// ゲームモード: ウィンドウを閉じたときも Script の Stop() を呼ぶ (オートセーブなど)。
	if(project::LaunchOptions().gameMode && m_systemRegistry && OldState != SceneManagerState::Stopped){
		m_systemRegistry->StopAll();
		OldState = State = SceneManagerState::Stopped;
	}

	// Prefab 編集モード中に退避している Scene も終了する。
	for(auto& [name, scene] : m_stashedScenes){
		if(scene){
			scene->Shutdown();
			scene.reset();
		}
	}
	m_stashedScenes.clear();
	m_prefabStage.reset();

	for(auto& [name, scene] : m_activeScenes){
		if(scene){
			scene->Shutdown();
			scene.reset();
		}
	}
	m_activeScenes.clear();

	// Scene::Shutdown() が個別登録を解除するが、異常終了経路で残った
	// Contextもここで確実に無効化する。
	m_contextRegistry.clear();

	if(m_systemRegistry){
		m_systemRegistry->EncodeAll(m_SceneContext.config->editorConfig);
		m_systemRegistry->FinalizeAll();
		m_systemRegistry.reset();
	}
	m_SceneContext.systemRegistry = nullptr;
}

uint32_t SceneManager::GetIDFromContext(SceneContext* ctx){
	if(ctx == nullptr) return 0;

	// SceneContext自身が保持するIDを使い、線形探索を避ける。
	if(ctx->contextID != 0){
		auto it = m_contextRegistry.find(ctx->contextID);
		if(it != m_contextRegistry.end() && it->second == ctx){
			return ctx->contextID;
		}

		// Context側だけに古いIDが残っていた場合は再登録する。
		ctx->contextID = 0;
	}

	const uint32_t newID = m_nextContextID++;
	m_contextRegistry[newID] = ctx;
	ctx->contextID = newID;
	return newID;
}

SceneContext* SceneManager::GetContextFromID(uint32_t id){
	if(id == 0) return nullptr;

	auto it = m_contextRegistry.find(id);
	return it != m_contextRegistry.end() ? it->second : nullptr;
}

void SceneManager::UnregisterContext(SceneContext* ctx){
	if(ctx == nullptr) return;

	if(ctx->contextID != 0){
		auto it = m_contextRegistry.find(ctx->contextID);
		if(it != m_contextRegistry.end() && it->second == ctx){
			m_contextRegistry.erase(it);
		}
		ctx->contextID = 0;
		return;
	}

	// 旧データや不整合状態に対するフォールバック。
	for(auto it = m_contextRegistry.begin(); it != m_contextRegistry.end(); ++it){
		if(it->second == ctx){
			m_contextRegistry.erase(it);
			break;
		}
	}
}

void SceneManager::AddScene(std::shared_ptr<Scene> scene) {
	if (!scene) {
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_WARNING("追加対象のシーンが nullptr です");
		}
		return;
	}

	auto existing = m_activeScenes.find(scene->SceneName);
	if (existing != m_activeScenes.end() && existing->second) {
		// 既存シーンを上書きする際は CommandManager をクリアする。
		// 古いシーンのポインタを保持するコマンドが残ると Undo/Redo でクラッシュする。
		if (m_SceneContext.editor) {
			m_SceneContext.editor->commandManager.Clear();
		}
		existing->second->Shutdown();
	}

	m_activeScenes[scene->SceneName] = scene;
	scene->Initialize(&m_SceneContext);
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("シーンを追加しました: " + scene->SceneName).c_str());
	}
}

void SceneManager::LoadScene(std::shared_ptr<Scene> scene){
	if(!scene){
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_ERROR("LoadScene に nullptr が渡されました");
		}
		return;
	}
	CancelBackgroundSceneLoad();

	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("Sceneを読み込みます...");
	}

	// シーン全置換前に CommandManager をクリアする（ダングリングポインタ防止）
	if (m_SceneContext.editor) {
		m_SceneContext.editor->commandManager.Clear();
		// 編集中に別の Scene を開いたら、前の編集は手放した物。再生中の切り替えは、停止で元の編集へ戻る。
		if(State == SceneManagerState::Stopped && OldState == SceneManagerState::Stopped) m_SceneContext.editor->commandManager.MarkSaved();
	}
	// Prefab 編集モード中なら (保存せず) 閉じ、退避していた Scene も含めて置き換える。
	if(m_prefabStage){
		ClosePrefabStageNow(false);
	}
	
	for (auto& [name, scene] : m_activeScenes) {
		scene->Shutdown();
		scene.reset();
	}
	m_activeScenes.clear();

	m_activeScenes[scene->SceneName] = scene;

	scene->Initialize(&m_SceneContext);
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("シーンの読み込みが完了しました: " + scene->SceneName).c_str());
	}

	m_SceneContext.resource->ClearAllUnused();
}

void SceneManager::DeferredLoadScene(std::shared_ptr<Scene> scene){
	CancelBackgroundSceneLoad();
	m_NextScene.reset();
	m_NeedSceneChange = true;
	m_NextScene = scene;
	if(m_SceneContext.debug && scene){
		m_SceneContext.debug->LOG_DEBUG(("シーン切り替えを予約しました: " + scene->SceneName).c_str());
	}
}

void SceneManager::LoadSceneInBackground(const std::string& path){
	if(m_backgroundLoad && m_backgroundLoad->Path() == path) return;
	CancelBackgroundSceneLoad();
	if(m_SceneContext.debug) m_SceneContext.debug->LOG_INFO(("Scene を裏で読み込みます: " + path).c_str());
	m_backgroundLoad = std::make_unique<SceneBackgroundLoad>(path, m_SceneContext.resource);
}

void SceneManager::CancelBackgroundSceneLoad(){
	if(!m_backgroundLoad) return;
	m_backgroundLoad->Cancel();
	m_cancelledLoads.push_back(std::move(m_backgroundLoad));
}

float SceneManager::BackgroundSceneLoadProgress() const {
	return m_backgroundLoad ? m_backgroundLoad->Progress() : -1.0f;
}

void SceneManager::PollBackgroundSceneLoad(){
	std::erase_if(m_cancelledLoads, [](const auto& load){ return load->Done(); });
	if(!m_backgroundLoad || !m_backgroundLoad->Done() || State == SceneManagerState::Paused) return;
	const std::unique_ptr<SceneBackgroundLoad> load = std::move(m_backgroundLoad);
	std::shared_ptr<SceneDocument> document = load->Take();
	if(!document->valid){
		if(m_SceneContext.debug){
			for(const SceneDocument::Message& message : document->messages) m_SceneContext.debug->LOG_ERROR(message.text.c_str());
		}
		return;
	}
	auto next = std::make_shared<Scene>();
	next->ScenePath = document->path;
	next->SceneName = project::PathToUtf8(project::PathFromEngineString(document->path).stem());
	next->SetDocument(std::move(document));
	DeferredLoadScene(std::move(next));
}

void SceneManager::SaveScenes(){
	if(State != SceneManagerState::Stopped){
		// 試遊で動いた後の状態を Scene ファイルへ書かない。
		if(m_SceneContext.debug) m_SceneContext.debug->LOG_WARNING("再生中は保存しません。停止してから保存してください。");
		return;
	}
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("アクティブシーンの保存を開始します");
	}
	bool saved = true;
	for (auto& [name, scene] : m_activeScenes) {
		if(!scene->Save()) saved = false;
	}
	SyncSceneNames();
	if(!saved) return; // 理由は Scene::Save が Log に出している
	if(m_SceneContext.editor) m_SceneContext.editor->commandManager.MarkSaved();
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO("アクティブシーンの保存が完了しました");
	}
}

// Scene::Save は SceneName をファイル名にする。登録名が古いままだと、再生を止めた時に一時保存のファイルが見つからない。
void SceneManager::SyncSceneNames(){
	std::vector<std::pair<std::string, std::string>> renames;
	for(const auto& [name, scene] : m_activeScenes) if(scene && scene->SceneName != name) renames.emplace_back(name, scene->SceneName);
	for(const auto& [from, to] : renames) RenameActiveScene(from, to);
}

bool SceneManager::RenameActiveScene(const std::string& from, const std::string& to){
	if(from == to) return true;
	auto existing = m_activeScenes.find(from);
	if(existing == m_activeScenes.end() || to.empty() || m_activeScenes.contains(to)) return false;
	std::shared_ptr<Scene> scene = existing->second;
	m_activeScenes.erase(existing);
	m_activeScenes[to] = std::move(scene);
	return true;
}

namespace {
// YAML::LoadFile は char* のパスを ANSI として開くので、日本語を含む UTF-8 のパスは開けない。
YAML::Node LoadYamlFile(const std::filesystem::path& file){
	std::ifstream stream(file);
	if(!stream) throw YAML::BadFile(project::PathToUtf8(file));
	return YAML::Load(stream);
}
}

std::shared_ptr<Scene>  SceneManager::OpenFromYAMLFile(){
	auto scene = std::make_shared<Scene>();

	scene->Initialize(&m_SceneContext);
	if(scene->LoadFromYAMLFile()){
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_INFO(("YAML からシーンを読み込みました: " + scene->SceneName).c_str());
		}
		m_SceneContext.resource->ClearAllUnused();
		return scene;
	}
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_WARNING("YAML シーンの読み込みに失敗しました");
	}
	scene->Shutdown();
	scene.reset();
	return nullptr;
}

std::shared_ptr<Scene> SceneManager::LoadFromFilePath(const std::string& filePath){

	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("Scene[" + filePath + "]を読み込みます...").c_str());
	}

	auto scene = std::make_shared<Scene>();
	// Initializeより前にPathを設定し、Storage設定の先読みと
	// Default Scene生成を挟まない直接ロードを成立させる。
	scene->ScenePath = filePath;
	scene->Initialize(&m_SceneContext);

	m_activeScenes[scene->SceneName] = scene;
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("ファイルパスからシーンを読み込みました: " + scene->SceneName).c_str());
	}

	m_SceneContext.resource->ClearAllUnused();

	return scene;
}

std::filesystem::path SceneManager::TempSaveDirectory() {
	if(project::IsInteractiveLaunch()) return std::filesystem::path(TEMP_SAVE_PATH);

	// 非対話起動: プロセス専用の一時フォルダ。静的オブジェクトの破棄 (プロセス終了) で丸ごと消す。
	struct PlayTempDirectory {
		std::filesystem::path path;
		PlayTempDirectory() {
			std::error_code ec;
			std::filesystem::path base = std::filesystem::temp_directory_path(ec);
			if(ec || base.empty()) base = std::filesystem::current_path(ec) / "Logs";
			path = base / "GameEngine" / ("play-" + std::to_string(GetCurrentProcessId()));
		}
		~PlayTempDirectory() {
			std::error_code ec;
			std::filesystem::remove_all(path, ec);
		}
	};
	static PlayTempDirectory directory;
	return directory.path;
}

void SceneManager::TempSave() {
	// ゲームモードは再生を止めて編集へ戻ることがないので、書き込めないかもしれないインストール先へ一時保存しない。
	if(project::LaunchOptions().gameMode) return;
	SyncSceneNames();
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_TRACE("シーンの一時保存を開始します");
		if(!project::IsInteractiveLaunch()){
			m_SceneContext.debug->LOG_INFO(("非対話起動のため一時保存先を Asset/Temp ではなく " +
				project::PathToUtf8(TempSaveDirectory()) + " にします").c_str());
		}
	}
	// 新規ProjectにはAsset/Tempが無い場合があるため作成しておく。
	{
		std::error_code directoryError;
		std::filesystem::create_directories(TempSaveDirectory(), directoryError);
	}
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "Scenes" << YAML::Value << YAML::BeginSeq;

	for (auto& [name, scene] : m_activeScenes) {
		scene->TempSave(); // 各シーンの個別セーブ

		out << YAML::BeginMap;
		out << YAML::Key << "Name" << YAML::Value << name;
		out << YAML::Key << "Path" << YAML::Value << scene->ScenePath;
		out << YAML::EndMap;
	}

	out << YAML::EndSeq;
	out << YAML::EndMap;

	std::ofstream fout(TempSaveDirectory() / "TempSave.yaml");
	fout << out.c_str();
	fout.close();
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_TRACE("シーンの一時保存が完了しました");
	}
}

void SceneManager::TempLoad() {
	if(project::LaunchOptions().gameMode) return;
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_TRACE("シーンの一時復元を開始します");
	}

	const auto logRestoreError = [this](const std::string& message){
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_ERROR(message.c_str());
		}
	};

	// Manifestの読み込みに失敗しても、現在のSceneを破棄しない。
	const std::filesystem::path manifestPath = TempSaveDirectory() / "TempSave.yaml";
	YAML::Node data;
	try {
		data = LoadYamlFile(manifestPath);
	}catch(const YAML::Exception& exception){
		logRestoreError(
			"TempSave manifestの読み込みに失敗しました: " +
			std::string(exception.what())
		);
		return;
	}catch(const std::exception& exception){
		logRestoreError(
			"TempSave manifestの復元準備に失敗しました: " +
			std::string(exception.what())
		);
		return;
	}

	YAML::Node sceneNodes;
	try {
		sceneNodes = data["Scenes"];
		if(!sceneNodes || !sceneNodes.IsSequence()){
			logRestoreError(
				"TempSave manifestのScenesが存在しないかSequenceではありません"
			);
			return;
		}
	}catch(const YAML::Exception& exception){
		logRestoreError(
			"TempSave manifestのScenes解析に失敗しました: " +
			std::string(exception.what())
		);
		return;
	}

	// 旧Sceneを保持したまま、復元先Sceneを全件構築する。
	// 途中で失敗した場合、stagedScenesの破棄時にSceneのLifecycleGuardが
	// 部分初期化済みRegistry / ContextをShutdownし、現在Sceneは維持される。
	std::unordered_map<std::string, std::shared_ptr<Scene>> stagedScenes;
	stagedScenes.reserve(sceneNodes.size());

	try {
		for(const auto& sceneNode : sceneNodes){
			if(!sceneNode.IsMap()){
				logRestoreError(
					"TempSave manifestにMapではないScene Entryがあります"
				);
				return;
			}

			const std::string name =
				sceneNode["Name"].as<std::string>();
			const std::string path =
				sceneNode["Path"].as<std::string>();
			if(name.empty()){
				logRestoreError(
					"TempSave manifestに空のScene名があります"
				);
				return;
			}
			if(stagedScenes.contains(name)){
				logRestoreError(
					"TempSave manifestに重複Scene名があります: " + name
				);
				return;
			}

			const std::filesystem::path tempSceneFile =
				TempSaveDirectory() / project::PathFromEngineString("Temp_" + name + ".yaml");
			const std::string tempScenePath = project::PathToUtf8(tempSceneFile);
			if(!std::filesystem::exists(tempSceneFile)){
				logRestoreError(
					"一時Sceneファイルが存在しません: " + tempScenePath
				);
				return;
			}

			// Initialize後に空Sceneへ差し替わることを防ぐため、Root構造を
			// 先に検証する。Component decode自体の例外はInitializeから捕捉する。
			YAML::Node tempSceneRoot = LoadYamlFile(tempSceneFile);
			YAML::Node entities = tempSceneRoot["Entities"];
			if(!entities || !entities.IsSequence()){
				logRestoreError(
					"一時SceneのEntitiesが存在しないかSequenceではありません: " +
					tempScenePath
				);
				return;
			}

			auto newScene = std::make_shared<Scene>();
			newScene->ScenePath = tempScenePath;
			newScene->Initialize(&m_SceneContext);
			newScene->SceneName = name;
			newScene->ScenePath = path;
			stagedScenes.emplace(name, std::move(newScene));
		}
	}catch(const YAML::Exception& exception){
		logRestoreError(
			"一時Scene YAMLの復元に失敗しました: " +
			std::string(exception.what())
		);
		return;
	}catch(const std::exception& exception){
		logRestoreError(
			"一時Sceneの初期化に失敗しました: " +
			std::string(exception.what())
		);
		return;
	}catch(...){
		logRestoreError(
			"一時Sceneの初期化中に不明な例外が発生しました"
		);
		return;
	}

	// すべての復元先Sceneが構築できた後だけAtomicに所有Mapを交換する。
	// swap後、stagedScenesは旧Sceneを保持するため、active Sceneが空になる
	// 中間状態を作らずに旧SceneをShutdownできる。
	if(m_SceneContext.editor){
		m_SceneContext.editor->commandManager.Clear();
	}
	m_activeScenes.swap(stagedScenes);

	for(auto& [name, oldScene] : stagedScenes){
		if(!oldScene){
			continue;
		}
		try {
			oldScene->Shutdown();
		}catch(const std::exception& exception){
			logRestoreError(
				"旧Sceneの終了処理に失敗しました[" + name + "]: " +
				std::string(exception.what())
			);
		}catch(...){
			logRestoreError(
				"旧Sceneの終了処理中に不明な例外が発生しました[" +
				name + "]"
			);
		}
		oldScene.reset();
	}
	stagedScenes.clear();

	if(m_SceneContext.resource){
		m_SceneContext.resource->ClearAllUnused();
	}
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_TRACE("シーンの一時復元が完了しました");
	}
}

// ---- ISSUE-056: Prefab 編集モード ------------------------------------------

void SceneManager::RequestOpenPrefabStage(const std::string& prefabPath){
	m_pendingPrefabStageOpen = prefabPath;
}

void SceneManager::RequestClosePrefabStage(bool save){
	m_pendingPrefabStageClose = true;
	m_pendingPrefabStageCloseSave = save;
}

std::vector<SceneContext*> SceneManager::GetAllSceneContexts(){
	std::vector<SceneContext*> contexts;
	for(auto* scenes : { &m_activeScenes, &m_stashedScenes }){
		for(auto& [name, scene] : *scenes){
			if(scene && scene->GetSceneContext() && scene->GetSceneContext()->component){
				contexts.push_back(scene->GetSceneContext());
			}
		}
	}
	return contexts;
}

void SceneManager::ProcessPrefabStageRequests(){
	if(m_pendingPrefabStageClose){
		m_pendingPrefabStageClose = false;
		if(m_prefabStage) ClosePrefabStageNow(m_pendingPrefabStageCloseSave);
	}
	if(!m_pendingPrefabStageOpen.empty()){
		const std::string path = m_pendingPrefabStageOpen;
		m_pendingPrefabStageOpen.clear();
		OpenPrefabStageNow(path);
	}
}

void SceneManager::OpenPrefabStageNow(const std::string& prefabPath){
	// 別の Prefab を開いていれば保存して閉じる。
	if(m_prefabStage) ClosePrefabStageNow(true);

	if(m_SceneContext.editor){
		m_SceneContext.editor->commandManager.Clear();
	}
	auto stage = std::make_shared<Scene>();
	stage->SceneName = "Prefab: " + project::PathToUtf8(project::PathFromEngineString(prefabPath).stem());
	stage->prefabStagePath = prefabPath;

	// 開いている Scene は終了せずに退避する (描画・更新の対象から外れるだけ)。
	m_stashedScenes.swap(m_activeScenes);
	m_activeScenes[stage->SceneName] = stage;
	try {
		stage->Initialize(&m_SceneContext);
	} catch(const std::exception& exception){
		if(m_SceneContext.debug){
			m_SceneContext.debug->LOG_ERROR((std::string("Prefab 編集モードを開けません: ") + exception.what()).c_str());
		}
	}
	if(!stage->prefabStageRoot){
		stage->Shutdown();
		m_activeScenes.clear();
		m_activeScenes.swap(m_stashedScenes);
		return;
	}
	m_prefabStage = stage;
	m_prefabStagePath = prefabPath;
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("Prefab 編集モードを開きました: " + prefabPath).c_str());
	}
}

void SceneManager::ClosePrefabStageNow(bool save){
	if(!m_prefabStage) return;
	if(save) m_prefabStage->Save();
	if(m_SceneContext.editor){
		m_SceneContext.editor->commandManager.Clear();
	}
	// 編集モード中に追加された Scene があれば一緒に終了する (Stage 自身も含む)。
	for(auto& [name, scene] : m_activeScenes){
		if(scene) scene->Shutdown();
	}
	m_prefabStage.reset();
	m_activeScenes.clear();
	m_activeScenes.swap(m_stashedScenes);
	if(m_SceneContext.debug){
		m_SceneContext.debug->LOG_INFO(("Prefab 編集モードを閉じました: " + m_prefabStagePath).c_str());
	}
	m_prefabStagePath.clear();
}
