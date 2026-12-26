// =======================================================================
// 
// scene.cpp
// 
// =======================================================================

#include "scene.h"
#include "System/Animation/SequenceSystem.h"

#include <commdlg.h> // GetOpenFileName
#include <filesystem>
#include <string>
#include <unordered_map>

#include "Backends/Taskbar/taskbar.h"

#include "gameApplication.h"

#include "DebugTools/debugSystem.h"

#include "Editor/editorService.h"
#include "Editor/UI/Hierarchy.h"

#include "Graphics/mainRenderer.h"

#include "Platform/InputSystem/InputSystem.h"

#include "Module/ScriptModuleTables.h"

#include "Resources/resourceService.h"
#include "Resources/Data/modelData.h"
#include "Resources/Loader/modelLoader.h"
#include "Resources/Loader/shaderLoader.h"
#include "Resources/Loader/textureLoader.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Data/pixelShaderData.h"

#include "sceneManager.h"
#include "Project/ProjectPaths.h"
#include "Project/ProjectAssetPaths.h"

#include "Registry/entityRegistry.h"
#include "Registry/componentRegistry.h"
#include "Registry/systemRegistry.h"
#include "Prefab/PrefabSystem.h"
#include "SceneDocument.h"

#include "Component/componentList.h"
#include "Config/SceneStorageRuntime.h"
#include "Config/SceneStorageYaml.h"
#include "Assets/AssetDatabase.h"
#include "System/UI/UISystem.h"
#include "System/Audio/audioSystem.h"
#include "Diagnostics/Profiler/EngineProfiler.h"

namespace {

// ScriptInputAPI の実体。owner = InputService。Script DLL は関数ポインタだけを呼ぶ。
input::InputActionSystem& ScriptActions(void* owner){
	return static_cast<InputService*>(owner)->Actions();
}
uint8_t ScriptWasPressed(void* owner, const char* name){
	return owner && name && ScriptActions(owner).WasPressed(name) ? 1 : 0;
}
uint8_t ScriptWasReleased(void* owner, const char* name){
	return owner && name && ScriptActions(owner).WasReleased(name) ? 1 : 0;
}
uint8_t ScriptIsHeld(void* owner, const char* name){
	return owner && name && ScriptActions(owner).IsHeld(name) ? 1 : 0;
}
float ScriptReadValue(void* owner, const char* name){
	return owner && name ? ScriptActions(owner).ReadValue(name) : 0.0f;
}
uint8_t ScriptReadVector2(void* owner, const char* name, float* x, float* y){
	if(!owner || !name) return 0;
	const input::Value2 value = ScriptActions(owner).ReadVector2(name);
	if(x) *x = value.x;
	if(y) *y = value.y;
	return ScriptActions(owner).HasAction(name) ? 1 : 0;
}
uint8_t ScriptEnableMap(void* owner, const char* map, uint8_t enable){
	return owner && map && ScriptActions(owner).EnableMap(map, enable != 0) ? 1 : 0;
}

} // namespace

Scene::Scene(){
}

Scene::~Scene(){
}

void Scene::Initialize(SceneManagerContext* set){
	
	m_SceneManagerContext = set;
	m_SceneManagerContext->debug->LOG_INFO(("Scene[" + SceneName + "]を初期化中...").c_str());

	m_SceneContext.system = m_SceneManagerContext->systemRegistry;
	// ISSUE-060: Script DLL から同じ Entity の AnimatorComponent を操作する窓口。
	m_SceneContext.scriptAnimator = AnimatorComponent::MakeScriptAPI(&m_SceneContext);
	if(m_SceneManagerContext->input){
		m_SceneContext.scriptInput = {
			m_SceneManagerContext->input,
			&ScriptWasPressed,
			&ScriptWasReleased,
			&ScriptIsHeld,
			&ScriptReadValue,
			&ScriptReadVector2,
			&ScriptEnableMap
		};
	}
	// Runtime UI (ISSUE-059): owner はこの SceneContext。UISystem は SystemRegistry から引く。
	UISystem::InstallScriptAPI(&m_SceneContext);
	// Audio (ISSUE-061): Source は Entity 名、Mixer Group は AudioSystem が持つ。
	AudioSystem::InstallScriptAPI(&m_SceneContext);
	// Profiler (ISSUE-073): Script の区間を Engine の Profiler window へ記録する。
	profiler::InstallScriptProfilerAPI(&m_SceneContext);
	// オプトイン Module の API Table (ISSUE-104)。Table は Module が Engine 共通の Registry に登録する。
	m_SceneContext.scriptModules = { &m_SceneContext, &module::ScriptModuleTableRegistry::FindForScript };

	// Scene固有のStorage設定は、Registry生成と最初のEntity生成より前に反映する。
	// 設定Nodeがない旧Sceneや解析失敗時は既定値を維持する。
	if(!ScenePath.empty() && !IsPrefabStage()){
		if(!m_document) m_document = ReadDocument(ScenePath);
		if(m_document->valid) SceneStorageYaml::DecodeFromRoot(m_document->root, m_SceneContext.storageConfig);
	}
	m_SceneContext.storageConfig.Normalize();

	m_entityRegistry = std::make_unique<EntityRegistry>();
	m_componentRegistry = std::make_unique<ComponentRegistry>(m_entityRegistry.get(), &m_SceneContext);
	m_prefabSystem = std::make_unique<PrefabSystem>();


	// コンポーネントの登録
#define REGISTER(T, STORAGE) \
    m_componentRegistry->RegisterYAMLComponent<T>(#T, STORAGE == COMPONENT_ARCHETYPE);
	COMPONENT_LIST(REGISTER)
#undef REGISTER

	// シーンコンテキストの初期化
	auto Renderer = m_SceneManagerContext->renderer;
	
	m_SceneContext.manager = m_SceneManagerContext;

	m_SceneContext.entity = m_entityRegistry.get();
	m_SceneContext.component = m_componentRegistry.get();
	m_SceneContext.prefab = m_prefabSystem.get();

	// 全Component Storage登録後、最初のEntity生成前にReserve / Page Preallocationを適用する。
	ApplyStorageConfig();

	// EntityRefはこの関数ポインタ経由でContext IDを解決する。
	// 呼び出し先はGameEngine側に置かれるため、Script DLLはSceneManager.cppを
	// 直接リンクする必要がない。
	m_SceneContext.resolverOwner = m_SceneManagerContext->sceneManager;
	m_SceneContext.resolver = [](void* owner, uint32_t contextID) -> SceneContext* {
		if(!owner || contextID == 0) return nullptr;
		return static_cast<SceneManager*>(owner)->GetContextFromID(contextID);
	};

	// Context IDを初期化時に発行し、描画や参照側で安定して利用できるようにする。
	if(m_SceneManagerContext->sceneManager){
		m_SceneManagerContext->sceneManager->GetIDFromContext(&m_SceneContext);
	}

	auto graphicsContext = Renderer->GetGraphicsContext();

	graphicsContext->SetDepthMode(DepthMode::Write);

	// デフォルトのシーンを構築
	if(IsPrefabStage()){
		BuildPrefabStage();
	} else if(ScenePath.empty()){
		BuildDefaultScene();
	} else{
		LoadSceneFromYAML(ScenePath);
	}
	m_SceneManagerContext->debug->LOG_INFO(("Scene[" + SceneName + "]を開始します").c_str());
}

void Scene::Update(float deltaTime){
}

void Scene::FixedUpdate(float fixedDeltaTime){
}

void Scene::Draw(){
}

void Scene::Shutdown(){
	sequence::preview::End();
	// 二重Shutdownを安全に無視する。
	if(!m_SceneManagerContext) return;

	SceneManagerContext* managerContext = m_SceneManagerContext;
	if(managerContext->debug){
		managerContext->debug->LOG_INFO(("Scene[" + SceneName + "]を終了中...").c_str());
	}

	if(managerContext->editor){
		managerContext->editor->selection.OnSceneDestroyed(&m_SceneContext);
	}

	// Registryを破棄する前にContext IDを無効化する。
	// これ以降、古いEntityRefやPick結果からこのSceneは解決されない。
	if(managerContext->sceneManager){
		managerContext->sceneManager->UnregisterContext(&m_SceneContext);
	}

	ResetAll();

	// ComponentRegistryはEntityRegistryを参照するため、Component側を先に破棄する。
	m_resources.clear();
	m_document.reset();
	m_componentRegistry.reset();
	m_prefabSystem.reset();
	m_entityRegistry.reset();

	// SceneContextが破棄済みRegistryを指し続けないように明示的に無効化する。
	m_SceneContext.entity = nullptr;
	m_SceneContext.component = nullptr;
	m_SceneContext.system = nullptr;
	m_SceneContext.prefab = nullptr;
	m_SceneContext.resolverOwner = nullptr;
	m_SceneContext.resolver = nullptr;
	m_SceneContext.manager = nullptr;

	if(managerContext->debug){
		managerContext->debug->LOG_INFO(("Scene[" + SceneName + "]を終了しました").c_str());
	}
	m_SceneManagerContext = nullptr;
}

void Scene::ApplyStorageConfig(){
	if(!m_entityRegistry || !m_componentRegistry) return;

	SceneStorageRuntime::Apply(
		*m_entityRegistry,
		*m_componentRegistry,
		m_SceneContext.storageConfig
	);
}

void Scene::BuildDefaultScene(){
	auto entityRegistry = m_SceneContext.entity;
	auto componentRegistry = m_SceneContext.component;

	auto renderer = m_SceneManagerContext->renderer;
	auto graphicsContext = renderer->GetGraphicsContext();

	graphicsContext->SetDepthMode(DepthMode::Write);

	{
		Entity entity = entityRegistry->Create();

		auto name = componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Field";

		// TransformComponentを追加
		auto transform = componentRegistry->AddComponent<TransformComponent>(entity);
		transform->scale = Vector3(50.0f, 50.0f, 50.0f);
		transform->position = Vector3(0.0f, -transform->scale.y * 0.5f, 0);
		transform->SetRotationEuler(Vector3(0.0f, 0.0f, 0.0f));

		// ModelRendererComponentを追加
		auto modelRenderer = componentRegistry->AddComponent<ModelRendererComponent>(entity);
		modelRenderer->modelFilePath = "Asset\\Model\\Basic\\block.obj";

		// TextureComponentを追加
		auto texture = componentRegistry->AddComponent<TextureComponent>(entity);
		texture->m_TextureData = m_SceneManagerContext->resource->Load<TextureData>("Asset\\Texture\\Surface\\Grid.png");
		texture->UV_Slice_X = 0.02f;	// 1 枚 = 1 m
		texture->UV_Slice_Y = 0.02f;

		// MaterialComponentを追加
		auto material = componentRegistry->AddComponent<MaterialComponent>(entity);
		material->ShaderID = 1;
		material->Material.BaseColor = DirectX::XMFLOAT4(0.92f, 0.92f, 0.92f, 1.0f);
		material->Material.Metallic = 0.0f;
		material->Material.Roughness = 1.0f;
		material->Material.MaterialFlags |= MATERIAL_FLAG_USE_ENVIRONMENT_MAP;

		// ColliderComponentを追加
		auto collider = componentRegistry->AddComponent<ColliderComponent>(entity);

		// ボックスコライダーを追加
		ColliderShape col;
		col.type = ColliderType::Box;
		col.offset = Vector3(0, 0, 0);
		col.size = Vector3(1, 1, 1);
		col.staticFriction = 0.0f;
		col.dynamicFriction = 0.0f;
		collider->colliders.push_back(col);
	}
	{
		Entity entity = entityRegistry->Create();

		auto name = componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Light";

		// TransformComponentを追加
		auto transform = componentRegistry->AddComponent<TransformComponent>(entity);
		transform->position = Vector3(0.0f, 0.0f,0.0f);
		transform->scale = Vector3(1.0f, 1.0f, 1.0f);
		transform->SetRotationEuler(Vector3(0.75f, 1.0f, 0.0f));

		// LightComponentを追加
		auto light = componentRegistry->AddComponent<LightComponent>(entity);
		light->light.LightType = LIGHT_TYPE_DIRECTIONAL_CSM;
		light->light.Diffuse = DirectX::XMFLOAT4(3.2f, 2.98f, 2.65f, 1.0f);
		light->light.Ambient = DirectX::XMFLOAT4(0.2f, 0.22f, 0.26f, 1.0f);
		light->light.Param = DirectX::XMFLOAT4(150.0f, 0.00f, 0.00f, 0.002f);
		light->light.CastShadow = true;
	}
	{
		Entity entity = entityRegistry->Create();

		auto name = componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Sky";

		componentRegistry->AddComponent<TransformComponent>(entity);

		// 太陽 (Light) の向きから空・環境光・映り込みを計算する。
		auto env = componentRegistry->AddComponent<EnvironmentMapComponent>(entity);
		env->enabled = true;
		env->sky = EnvironmentMapComponent::Sky::Procedural;
		env->fog = true;
	}
	{
		Entity entity = entityRegistry->Create();

		auto name = componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Player";

		// TransformComponentを追加
		auto transform = componentRegistry->AddComponent<TransformComponent>(entity);
		transform->position = Vector3(0.0f, 0.0f, 0.0f);
		transform->scale = Vector3(1.0f, 1.0f, 1.0f);
		transform->SetRotationEuler(Vector3(0.0f, 0.0f, 0.0f));


		// ModelRendererComponentを追加
		auto modelRenderer = componentRegistry->AddComponent<ModelRendererComponent>(entity);
		modelRenderer->modelFilePath = "Asset/Model/Characters/Explorer.glb";
		modelRenderer->isBlender = false;

		modelRenderer->animations.push_back(std::make_pair("Idle", "Asset/Model/Characters/Motion/Idle.glb"));
		modelRenderer->animations.push_back(std::make_pair("Run", "Asset/Model/Characters/Motion/Run.glb"));
		modelRenderer->CreateModel(&m_SceneContext);

		// ColliderComponentを追加
		auto collider = componentRegistry->AddComponent<ColliderComponent>(entity);
		collider->isDynamic = true;

		// カプセルコライダーを追加
		ColliderShape col;
		col.type = ColliderType::Capsule;
		col.offset = Vector3(0, 0.75f, 0);
		col.height = 1.0f;
		col.radius = 0.25f;
		col.rotationOffset = Vector3(0, 0, 90.0f);
		col.staticFriction = 0.0f;
		col.dynamicFriction = 0.0f;
		col.lockRotX = true;
		col.lockRotY = true;
		col.lockRotZ = true;
		col.collisionLayer = 1u << 1;	// Player レイヤー
		collider->colliders.push_back(col);

		// PlayerControllerスクリプトを追加
		auto player = componentRegistry->AddComponent<CharacterController>(entity);

		// マテリアルコンポーネントを追加
		auto material = componentRegistry->AddComponent<MaterialComponent>(entity);
		material->Material.BaseColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
		material->Material.Metallic = 1.0f;
		material->Material.Roughness = 1.0f;
		material->ShaderID = 1;
	}

	{
		Entity entity = entityRegistry->Create();

		auto name = componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Camera";

		// TransformComponentを追加
		auto transform = componentRegistry->AddComponent<TransformComponent>(entity);
		transform->position = Vector3(0.0f, 5.0f, -15.0f);
		transform->scale = Vector3(1.0f, 1.0f, 1.0f);
		transform->SetRotationEuler(Vector3(0.0f, 0.0f, 0.0f));

		// CameraComponentを追加
		auto CameraBuffer = componentRegistry->AddComponent<CameraComponent>(entity);

		// CameraControllerスクリプトを追加
		auto cameraController = componentRegistry->AddComponent<CameraController>(entity);
	}
}

// ISSUE-056: Prefab 編集モードの Scene。照明だけを置き、Prefab を (入れ子は入れ子のまま) 開く。
void Scene::BuildPrefabStage(){
	{
		Entity entity = m_entityRegistry->Create();
		auto name = m_componentRegistry->AddComponent<NameComponent>(entity);
		name->name = "Prefab Stage Light";
		auto transform = m_componentRegistry->AddComponent<TransformComponent>(entity);
		transform->position = Vector3(0.0f, 0.0f, 0.0f);
		transform->scale = Vector3(1.0f, 1.0f, 1.0f);
		transform->SetRotationEuler(Vector3(0.75f, 1.0f, 0.0f));
		auto light = m_componentRegistry->AddComponent<LightComponent>(entity);
		light->light.LightType = LIGHT_TYPE_DIRECTIONAL_CSM;
		light->light.Diffuse = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
		light->light.Ambient = DirectX::XMFLOAT4(0.25f, 0.25f, 0.25f, 1.0f);
		light->light.Param = DirectX::XMFLOAT4(500.0f, 0.00f, 0.00f, 0.02f);
		light->light.CastShadow = true;
	}
	std::string error;
	prefabStageRoot = PrefabSystem::OpenForEditing(&m_SceneContext, prefabStagePath, &error);
	if(!prefabStageRoot){
		m_SceneManagerContext->debug->LOG_ERROR(("Prefab を開けません: " + prefabStagePath + " " + error).c_str());
		return;
	}
	m_SceneManagerContext->debug->LOG_INFO(("Prefab 編集モード: " + prefabStagePath).c_str());
}

bool Scene::LoadFromYAMLFile(){
	SetTaskBarState(TBPF_INDETERMINATE); // タスクバーの状態をインジケーターに設定
	std::string filepath = LoadSceneFileDialog();
	if (filepath != "") {
		ResetAll();
		SceneName = project::PathToUtf8(project::PathFromEngineString(filepath).stem());  // 拡張子を除いたファイル名
		LoadSceneFromYAML(filepath);
		SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す
		return !ScenePath.empty(); // 読み込めなければ空
	}
	SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す
	return false;
}

bool Scene::Save(){
	// ISSUE-056: Prefab 編集モードでは Prefab へ保存し、依存するインスタンスへ伝搬する。
	if(IsPrefabStage()){
		std::string error;
		if(PrefabSystem::SaveEditing(&m_SceneContext, prefabStageRoot, prefabStagePath, &error)){
			m_SceneManagerContext->debug->LOG_INFO(("Prefab を保存しました: " + prefabStagePath).c_str());
		} else {
			m_SceneManagerContext->debug->LOG_ERROR(("Prefab を保存できません: " + prefabStagePath + " " + error).c_str());
		}
		return error.empty();
	}
	SetTaskBarState(TBPF_INDETERMINATE); // タスクバーの状態をインジケーターに設定
	std::wstring savePath;

	if (ScenePath == "") {

		if (!SaveSceneFileDialog(savePath)) {
			SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す
			m_SceneManagerContext->debug->LOG_INFO("ユーザーがキャンセルしました。");
			return false;
		}
	} else {
		savePath = project::PathFromEngineString(ScenePath).wstring();
	}
	std::filesystem::path filepath = std::filesystem::path(savePath);
	ScenePath = project::PathToUtf8(filepath);
	SceneName = project::PathToUtf8(filepath.stem());  // 拡張子を除いたファイル名

	m_SceneManagerContext->debug->LOG_INFO(("Scene[" + SceneName + "]を保存します").c_str());
	if(m_SceneManagerContext->systemRegistry) for(const auto& system : m_SceneManagerContext->systemRegistry->GetSystems()) if(system) system->BeforeSave(&m_SceneContext);
	size_t prefabEntries = 0;
	const YAML::Node root = Encode(&prefabEntries);
	m_SceneManagerContext->debug->LOG_INFO(("保存したエンティティ数: " + std::to_string(root["Entities"].size())).c_str());
	if(prefabEntries > 0){
		m_SceneManagerContext->debug->LOG_INFO(("Prefab インスタンスを差分で保存: " + std::to_string(prefabEntries) + " Entity").c_str());
	}

	const bool written = WriteFileSafely(filepath, root);
	SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す
	if(!written){
		m_SceneManagerContext->debug->LOG_ERROR(("ファイルの保存に失敗しました: " + ScenePath).c_str());
		return false;
	}
	// 複数の Scene を開いている時は、全部を保存する SceneManager::SaveScenes が印を付ける。
	if(m_SceneManagerContext->editor && m_SceneManagerContext->sceneManager->GetActiveScenes().size() == 1){
		m_SceneManagerContext->editor->commandManager.MarkSaved();
	}
	return true;
}

bool Scene::WriteFileSafely(const std::filesystem::path& file, const YAML::Node& root){
	std::filesystem::path temporary = file;
	temporary += L".tmp";
	{
		std::ofstream stream(temporary, std::ios::binary);
		stream << root;
		stream.close();
		if(!stream){
			std::error_code ignored;
			std::filesystem::remove(temporary, ignored);
			return false;
		}
	}
	if(MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
	std::error_code ignored;
	std::filesystem::remove(temporary, ignored);
	return false;
}

YAML::Node Scene::Encode(size_t* prefabEntities){
	sequence::preview::End();   // タイムラインの下見の姿を保存しない
	YAML::Node root;
	YAML::Node entitiesNode = YAML::Node(YAML::NodeType::Sequence);
	const auto& entities = m_entityRegistry->GetAllAlive();

	// ISSUE-056: Prefab インスタンスはソースの GUID と差分 (Override) だけを書く。
	PrefabSceneWriter prefabWriter(&m_SceneContext);
	size_t prefabEntries = 0;
	for (Entity e : entities) {
		YAML::Node entityNode;
		entityNode["Entity"] = static_cast<int>(e);
		if(prefabWriter.Write(e, entityNode)){
			entitiesNode.push_back(entityNode);
			++prefabEntries;
			continue;
		}
		YAML::Node componentsNode = YAML::Node(YAML::NodeType::Sequence);
		for(ComponentView component : m_componentRegistry->GetAllComponentsOfEntitySorted(e)){
			const std::string componentName = m_componentRegistry->GetComponentName(component);
			if(componentName.empty() || componentName == "PrefabLinkComponent") continue;

			YAML::Node componentNode;
			componentNode["Component"] = componentName;
			const YAML::Node encoded = m_componentRegistry->EncodeComponent(component);
			if(encoded && encoded.IsMap()){
				for(auto iterator = encoded.begin(); iterator != encoded.end(); ++iterator){
					componentNode[iterator->first.as<std::string>()] = iterator->second;
				}
			}
			componentsNode.push_back(componentNode);
		}

		entityNode["Components"] = componentsNode;
		entitiesNode.push_back(entityNode);
	}

	// ISSUE-053: 資産参照は GUID 形式で保存する (FormatVersion 2)。
	root["FormatVersion"] = assets::kSceneFormatVersion;
	SceneStorageYaml::EncodeIntoRoot(root, m_SceneContext.storageConfig);
	root["Entities"] = entitiesNode;
	assets::EncodeSceneDocument(root);
	if(prefabEntities) *prefabEntities = prefabEntries;
	return root;
}

void Scene::TempSave(){

	// 保存先は SceneManager::TempSaveDirectory() (通常 Asset/Temp/、非対話起動ではプロセス専用の %TEMP% 配下)。
	std::wstring savePath = (SceneManager::TempSaveDirectory() / (L"Temp_" + project::PathFromEngineString(SceneName).wstring() + L".yaml")).wstring();

	const auto& entities = m_entityRegistry->GetAllAlive();
	m_SceneManagerContext->debug->LOG_INFO(("保存対象エンティティ数: " + std::to_string(entities.size())).c_str());

	// 全体を 1 つの YAML::Node に組み立てると、Node をつなぐたびに中身の持ち主をまとめ直すので、Entity が増えるほど遅い。
	// Component ごとに書き出す。できる文字列は同じ。
	YAML::Emitter out;
	out << YAML::BeginMap;
	YAML::Node storage;
	SceneStorageYaml::EncodeIntoRoot(storage, m_SceneContext.storageConfig);
	for(const auto& item : storage) out << YAML::Key << item.first << YAML::Value << item.second;
	out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
	for(Entity e : entities){
		out << YAML::BeginMap << YAML::Key << "Entity" << YAML::Value << static_cast<int>(e);
		out << YAML::Key << "Components" << YAML::Value << YAML::BeginSeq;
		for(ComponentView component : m_componentRegistry->GetAllComponentsOfEntitySorted(e)){
			const std::string componentName = m_componentRegistry->GetComponentName(component);
			if(componentName.empty()) continue;

			out << YAML::BeginMap << YAML::Key << "Component" << YAML::Value << componentName;
			const YAML::Node encoded = m_componentRegistry->EncodeComponent(component);
			if(encoded && encoded.IsMap()){
				for(const auto& item : encoded) out << YAML::Key << item.first << YAML::Value << item.second;
			}
			out << YAML::EndMap;
		}
		out << YAML::EndSeq << YAML::EndMap;
	}
	out << YAML::EndSeq << YAML::EndMap;

	const std::string utf8Path = project::PathToUtf8(savePath);

	std::ofstream fout(std::filesystem::path(savePath), std::ios::binary);
	if(!out.good() || !fout.is_open()){
		m_SceneManagerContext->debug->LOG_ERROR(("ファイルの保存に失敗しました: " + utf8Path + " " + out.GetLastError()).c_str());
		SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す

		return;
	}
	fout.write(out.c_str(), static_cast<std::streamsize>(out.size()));

	SetTaskBarState(TBPF_NOPROGRESS); // タスクバーの状態を通常に戻す
}

void Scene::ResetAll(){
	auto aliveEntities = m_entityRegistry->GetAllAlive();

	for(auto e : aliveEntities){
		m_entityRegistry->Destroy(e);
		m_componentRegistry->OnEntityDestroyed(e);

	}
	m_entityRegistry->ResetAll();
}

// ディスクの Prefab が変わっていてもよいよう、読込のたびに Prefab のキャッシュを捨てる。
std::shared_ptr<SceneDocument> Scene::ReadDocument(const std::string& path){
	PrefabSystem::InvalidateCache();
	return SceneDocument::Read(path, PrefabSystem::Loader(&m_SceneContext));
}

void Scene::LoadSceneFromYAML(std::string path) {
	const std::filesystem::path file = project::PathFromEngineString(path);
	// 読み込めなかった Scene は空なので、元のファイルとの対応を外す (Save で中身を失わないように)。
	ScenePath.clear();
	const std::shared_ptr<SceneDocument> document = m_document ? std::move(m_document) : ReadDocument(path);
	m_document.reset();
	for(const SceneDocument::Message& message : document->messages){
		DebugLogService* log = m_SceneContext.manager->debug;
		if(message.level == SceneDocument::Level::Error) log->LOG_ERROR(message.text.c_str());
		else if(message.level == SceneDocument::Level::Warning) log->LOG_WARNING(message.text.c_str());
		else log->LOG_INFO(message.text.c_str());
	}
	if(!document->valid) return;
	m_resources = std::move(document->resources);
	const YAML::Node& root = document->root;

	// Initialize前に先読みできない再読込経路でも、Entity生成前に設定を反映する。
	SceneStorageYaml::DecodeFromRoot(root, m_SceneContext.storageConfig);
	ApplyStorageConfig();

	ScenePath = project::PathToUtf8(file);
	m_SceneContext.manager->debug->LOG_DEBUG(("Sceneをファイルから読み込みます:FilePath[" + ScenePath + "]").c_str());

	SceneName = project::PathToUtf8(file.stem());

	const YAML::Node entities = root["Entities"];

	// YAMLに保存されたEntity IDは永続参照用のIDであり、
	// 実行時Entity IDとは一致する保証がない。
	std::unordered_map<Entity, Entity> serializedToRuntime;
	std::vector<std::pair<YAML::Node, Entity>> pendingEntities;
	serializedToRuntime.reserve(entities.size());
	pendingEntities.reserve(entities.size());

	// ------------------------------------------------------------
	// Pass 1: 全Entityを先に作成し、旧IDから新IDへの対応表を作る。
	// ------------------------------------------------------------
	for(const auto& entityNode : entities){
		if(!entityNode["Entity"]){
			m_SceneContext.manager->debug->LOG_WARNING("YAML: Entity ID missing. Entry skipped.");
			continue;
		}

		const Entity serializedEntity = static_cast<Entity>(
			entityNode["Entity"].as<uint32_t>()
		);

		if(serializedEntity == 0){
			m_SceneContext.manager->debug->LOG_WARNING("YAML: Entity ID 0 is invalid. Entry skipped.");
			continue;
		}

		if(serializedToRuntime.contains(serializedEntity)){
			m_SceneContext.manager->debug->LOG_ERROR((
			"YAML: Duplicate Entity ID detected: " +
			std::to_string(serializedEntity)
			).c_str());
			continue;
		}

		const Entity runtimeEntity = m_entityRegistry->Create();
		serializedToRuntime.emplace(serializedEntity, runtimeEntity);
		pendingEntities.emplace_back(entityNode, runtimeEntity);
	}

	// ------------------------------------------------------------
	// Pass 2: 作成済みEntityへComponentを復元する。
	// 全Entityが存在するため、ロード順に依存しない。
	// ------------------------------------------------------------
	bool damaged = false;
	for(const auto& [entityNode, runtimeEntity] : pendingEntities){
		if(!entityNode["Components"] || !entityNode["Components"].IsSequence()){
			continue;
		}

		for(const auto& compNode : entityNode["Components"]){
			if(!compNode["Component"]){
				m_SceneContext.manager->debug->LOG_WARNING("YAML: Component type missing. Component skipped.");
				continue;
			}

			const std::string compType = compNode["Component"].as<std::string>();
			try {
				m_componentRegistry->CreateFromYAML(compType, runtimeEntity, compNode);
			}
			catch(const YAML::Exception& exception){
				damaged = true;
				m_SceneContext.manager->debug->LOG_ERROR(("YAML: Entity " + entityNode["Entity"].as<std::string>() + " の " + compType +
					" を読み込めません: " + exception.what()).c_str());
			}
		}
	}
	// 読めなかった値を既定値で上書き保存しないように、元のファイルとの対応を外す。
	if(damaged) ScenePath.clear();

	const auto remapReference = [&](Entity serializedReference,
								  Entity ownerEntity,
								  const char* fieldName) -> Entity {
		if(serializedReference == 0){
			return 0;
		}

		auto it = serializedToRuntime.find(serializedReference);
		if(it != serializedToRuntime.end()){
			return it->second;
		}

		m_SceneContext.manager->debug->LOG_WARNING((
			"YAML: Unresolved Entity reference. Owner=" +
			std::to_string(ownerEntity) +
			", Field=" + fieldName +
			", SerializedID=" + std::to_string(serializedReference)
		).c_str());
		return 0;
	};

	// ------------------------------------------------------------
	// Pass 3: Component内に保存されたEntity参照を実行時IDへ変換する。
	// ------------------------------------------------------------
	for(const auto& [entityNode, runtimeEntity] : pendingEntities){
		if(auto* transform = m_componentRegistry->GetComponent<TransformComponent>(runtimeEntity)){
			transform->parent = remapReference(
				transform->parent,
				runtimeEntity,
				"TransformComponent::parent"
			);
		}

		if(auto* follow = m_componentRegistry->GetComponent<FollowComponent>(runtimeEntity)){
			follow->targetEntity = remapReference(
				follow->targetEntity,
				runtimeEntity,
				"FollowComponent::targetEntity"
			);
		}

		if(auto* lodGroup = m_componentRegistry->GetComponent<LODGroupComponent>(runtimeEntity)){
			LODGroupOperations::RemapReferences(*lodGroup, [&](Entity reference){
				return remapReference(reference, runtimeEntity, "LODGroupComponent::renderers");
			});
		}
	}

	RebuildTransformChildren();
}

void Scene::RebuildTransformChildren() {
	auto entities = m_componentRegistry->FindEntitiesWithComponent<TransformComponent>();
	for (Entity e : entities) {
		auto* tc = m_componentRegistry->GetComponent<TransformComponent>(e);
		if (tc) tc->children.clear();
	}
	for (Entity e : entities) {
		auto* tc = m_componentRegistry->GetComponent<TransformComponent>(e);
		if (!tc || tc->parent == 0) continue;
		auto* parentTc = m_componentRegistry->GetComponent<TransformComponent>(tc->parent);
		if (parentTc) parentTc->children.push_back(e);
	}
}

std::string Scene::LoadSceneFileDialog() {
	if(!project::IsInteractiveLaunch()) return {}; // 非対話起動ではモーダルダイアログを出さない
	WCHAR filename[MAX_PATH] = L"";

	OPENFILENAMEW ofn = {};
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = nullptr; // 親ウィンドウハンドル（必要なら自分のウィンドウ）
	ofn.lpstrFilter = L"Scene Files (*.scene)\0*.scene\0YAML Files (*.yaml)\0*.yaml\0All Files (*.*)\0*.*\0";
	ofn.lpstrFile = filename;
	ofn.nMaxFile = MAX_PATH;
	ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
	ofn.Flags |= OFN_NOCHANGEDIR;
	ofn.lpstrInitialDir = L"Asset\\Scene";
	ofn.lpstrDefExt = L"yaml";


	if (GetOpenFileNameW(&ofn)) {
		return project::PathToUtf8(filename);
	}

	return std::string("");
}

bool Scene::SaveSceneFileDialog(std::wstring& outPath){
	if(!project::IsInteractiveLaunch()) return false; // 非対話起動ではモーダルダイアログを出さない
	WCHAR szFile[MAX_PATH] = L"scene.scene";  // デフォルトファイル名
	OPENFILENAME ofn = {sizeof(ofn)};
	ofn.hwndOwner = nullptr;                 // 親ウィンドウハンドルを渡す場合は指定
	ofn.lpstrFilter = L"Scene Files (*.scene)\0*.scene\0YAML Files (*.yaml)\0*.yaml\0All Files (*.*)\0*.*\0";
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
	ofn.Flags |= OFN_NOCHANGEDIR;
	// 既定の保存先は現在のProject (カレントディレクトリ) のAsset/Scene。
	std::error_code directoryError;
	const std::wstring initialDirectory =
		(std::filesystem::current_path(directoryError) / L"Asset" / L"Scene").wstring();
	if(!directoryError && std::filesystem::is_directory(initialDirectory, directoryError)){
		ofn.lpstrInitialDir = initialDirectory.c_str();
	}

	if(GetSaveFileName(&ofn)){
		outPath = szFile;
		return true;
	}
	return false;
}

RenderLayer Scene::GetRenderLayerFromEntity(Entity entity) {

	ComponentRegistry* registry = m_componentRegistry.get();

	auto* layerComponent = registry->GetComponent<RenderLayerComponent>(entity);
	if (layerComponent) {
		return layerComponent->layer;
	}
	if (registry->HasComponent<SpriteRendererComponent>(entity)) {
		return RenderLayer::OverlayUI;
	}
	if(registry->HasComponent<EffectComponent>(entity)){
		return RenderLayer::SortTransparent3D;
	}
	if (registry->HasComponent<ParticleComponent>(entity)) {
		return RenderLayer::SortTransparent3D;
	}
	auto* material = registry->GetComponent<MaterialComponent>(entity);
	if (material && material->Material.BaseColor.w < 1.0f) {
		return RenderLayer::SortTransparent3D;
	}
	return RenderLayer::Opaque3D;
}
