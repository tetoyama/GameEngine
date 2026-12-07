// =======================================================================
//
// CustomScriptComponent.h
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include "DebugTools/ImGuiSystem.h"
#include "../System/Script/ScriptExecution.h"
#include "../Command/EntityCommandBuffer.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "Scene.h"
#include "SceneManager.h"
#include "Entity/Entity.h"
#include "../Reference/EntityRef.h"
#include "../Reference/ComponentRef.h"
#include "Registry/ComponentRegistry.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Platform/InputSystem/InputActionsYaml.h"
#include "../System/Physic/HitInfo.h"
#include "../System/Physic/JointBreakInfo.h"
#include "../System/Animation/AnimationEventInfo.h"

class ComponentRegistry;

// ユーザー定義スクリプトの基底コンポーネント
class CustomScriptComponent: public IComponent {
public:
	CustomScriptComponent(){
		executionSettings.registrationOrder =
			s_nextRegistrationOrder.fetch_add(1, std::memory_order_relaxed);
	}

	CustomScriptComponent(std::string name): CustomScriptComponent(){
		scriptName = std::move(name);
	}

	virtual ~CustomScriptComponent() = default;

	void Initialize(){
		OnInitialize();
	}

	void Start(){
		if(!isInitialized){
			OnStart();
			isInitialized = true;
		}
	}

	void Update(float dt){
		if(isInitialized && ShouldRunFrameUpdate()){
			OnUpdate(dt);
		}
	}

	void FixedUpdate(float dt){
		if(isInitialized && ShouldRunFixedUpdate()){
			OnFixedUpdate(dt);
		}
	}

	void Draw(){
		if(isInitialized){
			OnDraw();
		}
	}

	void EditorUpdate(float dt){
		if(isInitialized){
			OnEditorUpdate(dt);
		}
	}

	void Stop(){
		if(isInitialized){
			OnStop();
			isInitialized = false;
		}
	}

	void CollisionEnter(const HitInfo& hit){
		if(isInitialized) OnCollisionEnter(hit);
	}

	void CollisionStay(const HitInfo& hit){
		if(isInitialized) OnCollisionStay(hit);
	}

	void CollisionExit(const HitInfo& hit){
		if(isInitialized) OnCollisionExit(hit);
	}

	void TriggerEnter(const HitInfo& hit){
		if(isInitialized) OnTriggerEnter(hit);
	}

	void TriggerExit(const HitInfo& hit){
		if(isInitialized) OnTriggerExit(hit);
	}

	void JointBreak(const JointBreakInfo& info){
		if(isInitialized) OnJointBreak(info);
	}

	// AnimatorComponent (ISSUE-060) が Fixed Step 内で、同じ Entity の Script へ発火順に配る。
	void AnimationEvent(const AnimationEventInfo& event){
		if(isInitialized) OnAnimationEvent(event);
	}

	virtual void OnInitialize() {}
	virtual void OnStart() {}
	virtual void OnUpdate(float dt){}
	virtual void OnFixedUpdate(float dt){}
	virtual void OnDraw(){}
	virtual void OnEditorUpdate(float dt){}
	virtual void OnStop(){}

	// Scene内の補助Runtimeが本体の時間進行だけを停止できる共通hook。
	// DrawとEditorUpdateは継続するため、pause中も説明UIを描画できる。
	virtual bool ShouldRunFrameUpdate() const {
		return m_ignoreSceneUpdateSuspension ||
			!IsSceneUpdateSuspended(m_ref.GetScene());
	}
	virtual bool ShouldRunFixedUpdate() const {
		return m_ignoreSceneUpdateSuspension ||
			!IsSceneUpdateSuspended(m_ref.GetScene());
	}

	virtual void OnCollisionEnter(const HitInfo& hit) {}
	virtual void OnCollisionStay(const HitInfo& hit)  {}
	virtual void OnCollisionExit(const HitInfo& hit)  {}
	virtual void OnTriggerEnter(const HitInfo& hit)   {}
	virtual void OnTriggerExit(const HitInfo& hit)    {}
	// A PhysicsJointComponent on this entity, or one connected to it, broke (ISSUE-062).
	virtual void OnJointBreak(const JointBreakInfo& info) {}
	virtual void OnAnimationEvent(const AnimationEventInfo& event) {}

	virtual YAML::Node encode() override{
		YAML::Node node;
		node["ScriptName"] = scriptName;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override{
		if(node["ScriptName"]){
			scriptName = node["ScriptName"].as<std::string>();
		}
		return true;
	}

	virtual void inspector(SceneContext* context) override{
		ImGui::Text(scriptName.c_str());
	}

	void SetScriptName(const std::string& name){
		scriptName = name;
	}

	const std::string& GetScriptName() const{
		return scriptName;
	}

	void SetExecutionOrder(
		SystemTaskDomain domain,
		SystemPhase phase,
		int32_t priority
	){
		executionSettings.SetOrder(domain, phase, priority);
	}

	SystemTaskOrder GetExecutionOrder(SystemTaskDomain domain) const{
		return executionSettings.GetOrder(domain);
	}

	bool IsInitialized() const{
		return isInitialized;
	}

	void SetIgnoreSceneUpdateSuspension(bool ignore) noexcept {
		m_ignoreSceneUpdateSuspension = ignore;
	}

	static void SuspendSceneUpdates(SceneContext* context){
		if(!context) return;
		std::scoped_lock lock(SceneSuspensionMutex());
		++SceneSuspensionCounts()[context];
	}

	static void ResumeSceneUpdates(SceneContext* context){
		if(!context) return;
		std::scoped_lock lock(SceneSuspensionMutex());
		auto found = SceneSuspensionCounts().find(context);
		if(found == SceneSuspensionCounts().end()) return;
		if(found->second <= 1){
			SceneSuspensionCounts().erase(found);
		}else{
			--found->second;
		}
	}

	static void ClearSceneUpdateSuspension(SceneContext* context){
		if(!context) return;
		std::scoped_lock lock(SceneSuspensionMutex());
		SceneSuspensionCounts().erase(context);
	}

	static bool IsSceneUpdateSuspended(SceneContext* context){
		if(!context) return false;
		std::scoped_lock lock(SceneSuspensionMutex());
		const auto found = SceneSuspensionCounts().find(context);
		return found != SceneSuspensionCounts().end() && found->second > 0;
	}

	// 既存互換の即時取得・追加API。
	template<typename T>
	T* GetComponent(){
		if(!m_ref.IsValid()) return nullptr;
		return m_ref.GetScene()->component->GetComponent<T>(m_ref.GetEntityID());
	}

	// 即時追加API。戻り値は世代検証付きComponentRef<T>（Review M-4）。
	// Schedule実行中はDebug assertで検出されるため、
	// Update / Fixed / Draw中はQueueAddComponentを使用する（Review H-4）。
	template<typename T, typename... Args>
	ComponentRef<T> AddComponent(Args&&... args){
		if(!m_ref.IsValid()) return {};
		return m_ref.GetScene()->component->AddComponent<T>(
			m_ref.GetEntityID(),
			std::forward<Args>(args)...
		);
	}

	// Schedule実行中に使用する遅延構造変更API。
	CommandEntity QueueCreateEntity(){
		EntityCommandBuffer* commands = GetCommandBuffer();
		return commands ? commands->CreateEntity() : CommandEntity{};
	}

	bool QueueDestroyEntity(Entity entity){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands || !entity) return false;
		commands->DestroyEntity(entity);
		return true;
	}

	bool QueueDestroySelf(){
		return QueueDestroyEntity(m_ref.GetEntityID());
	}

	template<typename T, typename... Args>
	bool QueueAddComponent(Entity entity, Args&&... args){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands || !entity) return false;
		commands->AddComponent<T>(entity, std::forward<Args>(args)...);
		return true;
	}

	template<typename T, typename... Args>
	bool QueueAddComponent(CommandEntity entity, Args&&... args){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands) return false;
		commands->AddComponent<T>(entity, std::forward<Args>(args)...);
		return true;
	}

	template<typename T>
	bool QueueRemoveComponent(Entity entity){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands || !entity) return false;
		commands->RemoveComponent<T>(entity);
		return true;
	}

	template<typename T>
	bool QueueRemoveComponent(CommandEntity entity){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands) return false;
		commands->RemoveComponent<T>(entity);
		return true;
	}

	bool QueueEntitySetup(
		CommandEntity entity,
		std::function<void(Entity, SceneContext&)> callback
	){
		EntityCommandBuffer* commands = GetCommandBuffer();
		if(!commands || !callback) return false;
		commands->Execute(entity, std::move(callback));
		return true;
	}

	EntityRef GetEntityRef() const {
		return m_ref;
	}

	template<typename T>
	ComponentRef<T> GetComponentRef() const {
		return ComponentRef<T>(m_ref.GetEntityID(), m_ref.GetScene());
	}

	EntityRef GetEntityRefFor(Entity e) const {
		return EntityRef(e, m_ref.GetScene());
	}

	template<typename T>
	ComponentRef<T> GetComponentRefFor(Entity e) const {
		return ComponentRef<T>(e, m_ref.GetScene());
	}

	void LoadScene(const std::string& scenePath){
		auto* ctx = m_ref.GetScene();
		if(!ctx || !ctx->manager || !ctx->manager->sceneManager || scenePath.empty()) return;

		// Script callbacks execute inside the ECS schedule. LoadFromFilePath()
		// initializes a new Scene immediately, which registers component storage and
		// therefore violates the structural-change guard. Queue an uninitialized
		// Scene carrying only its source path; SceneManager applies and initializes
		// it after the current schedule has completed.
		auto pendingScene = std::make_shared<Scene>();
		pendingScene->ScenePath = scenePath;
		ctx->manager->sceneManager->DeferredLoadScene(std::move(pendingScene));
	}

	bool GetKeyUp(int keyCode) const{
		auto* ctx = m_ref.GetScene();
		if(!ctx || !ctx->manager || !ctx->manager->input) return false;
		return ctx->manager->input->IsKeyUp(ctx->manager->hwnd, keyCode);
	}

	bool GetKeyDown(int keyCode) const {
		auto* ctx = m_ref.GetScene();
		if(!ctx || !ctx->manager || !ctx->manager->input) return false;
		return ctx->manager->input->IsKeyDown(ctx->manager->hwnd, keyCode);
	}

	bool GetKey(int keyCode) const{
		auto* ctx = m_ref.GetScene();
		if(!ctx || !ctx->manager || !ctx->manager->input) return false;
		return ctx->manager->input->IsKey(ctx->manager->hwnd, keyCode);
	}

	// ---- Input Actions (ISSUE-058) ------------------------------------------
	// 名前は "Map/Action" か "Action"。Asset は Project の Asset/Input/*.inputactions
	// (Inspector で編集、Rebind は User Settings に保存)。キーコード直読み (GetKey 系) より優先して使う。
	input::InputActionSystem* Actions() const {
		auto* ctx = m_ref.GetScene();
		if(!ctx || !ctx->manager || !ctx->manager->input) return nullptr;
		return &ctx->manager->input->Actions();
	}

	bool WasPressed(std::string_view action) const {
		const input::InputActionSystem* actions = Actions();
		return actions && actions->WasPressed(action);
	}

	bool WasReleased(std::string_view action) const {
		const input::InputActionSystem* actions = Actions();
		return actions && actions->WasReleased(action);
	}

	bool IsHeld(std::string_view action) const {
		const input::InputActionSystem* actions = Actions();
		return actions && actions->IsHeld(action);
	}

	// Button / Value: 値、Vector2: 大きさ。
	float ReadValue(std::string_view action) const {
		const input::InputActionSystem* actions = Actions();
		return actions ? actions->ReadValue(action) : 0.0f;
	}

	Vector2 ReadVector2(std::string_view action) const {
		const input::InputActionSystem* actions = Actions();
		if(!actions) return Vector2(0.0f, 0.0f);
		const input::Value2 value = actions->ReadVector2(action);
		return Vector2(value.x, value.y);
	}

	// Map が無ければ YAML (既定の .inputactions) から足す。Project の Asset が先に読まれていればそちらを使う。
	bool EnsureActionMaps(std::initializer_list<std::string_view> maps, const char* defaultAssetYaml) const {
		input::InputActionSystem* actions = Actions();
		if(!actions) return false;
		bool missing = false;
		for(std::string_view map : maps) missing = missing || !actions->HasMap(map);
		if(!missing) return true;
		input::InputActionAsset asset;
		if(!defaultAssetYaml || !input::ParseInputActionsYaml(defaultAssetYaml, asset)) return false;
		actions->AddAsset(asset, false);
		return true;
	}

	void SetContext(SceneContext* context, Entity entity){
		m_ref = EntityRef(entity, context);
	}

protected:
	EntityCommandBuffer* GetCommandBuffer() const {
		SceneContext* context = m_ref.GetScene();
		return context ? context->commands : nullptr;
	}

	std::string scriptName = "CustomScript";
	ScriptExecutionSettings executionSettings;
	bool isInitialized = false;
	EntityRef m_ref;

private:
	static std::mutex& SceneSuspensionMutex(){
		static std::mutex mutex;
		return mutex;
	}

	static std::unordered_map<SceneContext*, std::size_t>& SceneSuspensionCounts(){
		static std::unordered_map<SceneContext*, std::size_t> counts;
		return counts;
	}

	inline static std::atomic<uint64_t> s_nextRegistrationOrder{1};
	bool m_ignoreSceneUpdateSuspension = false;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<CustomScriptComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Scripting";
	desc.description = "Base of the engine-side C++ scripts. Registered on its own only for compatibility.";
}
