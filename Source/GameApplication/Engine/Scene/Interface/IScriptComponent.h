// =======================================================================
//
// IScriptComponent.h
//
// =======================================================================
#pragma once

#include <algorithm>
#include <vector>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <functional>
#include <type_traits>
#include <typeinfo>
#include <utility>

#include <backends/yaml-cpp/yaml.h>
#include <Scene/scene.h>
#include <Scene/Reference/EntityRef.h>
#include <System/Script/ScriptExecution.h>
#include <System/Script/ScriptModuleAPI.h>
#include <System/Script/SceneScriptAPI.h>

#include "ScriptReflection.h"
#include "ScriptReflectionYaml.h"
#include "ScriptEditorExtension.h"

// ================================
// Param system
// ================================
// ScriptParam (フィールドの表) と型ごとの変換は ScriptReflection.h (ISSUE-069)。
// ParamValue は従来の SetParam 用に残す。

using ParamValue = std::variant<int, float, bool, std::string>;

// ================================
// IScriptComponent
// ================================

class IScriptComponent {
public:
	virtual ~IScriptComponent() { UISubscriptionTable().erase(this); }

	virtual const char* GetScriptName() const = 0;

	void SetExecutionOrder(
		SystemTaskDomain domain,
		SystemPhase phase,
		int32_t priority
	) {
		executionSettings.SetOrder(domain, phase, priority);
	}

	SystemTaskOrder GetExecutionOrder(SystemTaskDomain domain) const {
		return executionSettings.GetOrder(domain);
	}

	void SetRegistrationOrder(uint64_t order) {
		executionSettings.registrationOrder = order;
	}

	bool HasRegistrationOrder() const {
		return executionSettings.registrationOrder != 0;
	}

	// ----------------------------
	// Deferred structural changes
	// ----------------------------
	// Script DLLはEntityCommandBufferへ直接触れない。
	// すべてEngineが設定したPOD関数ポインタ経由で即時にキュー登録する。

	CommandEntity QueueCreateEntity() {
		const ScriptCommandAPI* commands = GetCommandAPI();
		return commands && commands->createEntity
			? commands->createEntity(commands->owner)
			: CommandEntity{};
	}

	bool QueueDestroyEntity(Entity entity) {
		return QueueDestroyEntity(CommandEntity::Existing(entity));
	}

	bool QueueDestroyEntity(CommandEntity entity) {
		const ScriptCommandAPI* commands = GetCommandAPI();
		if(!commands || !commands->destroyEntity) return false;
		return commands->destroyEntity(commands->owner, entity);
	}

	bool QueueDestroySelf() {
		return QueueDestroyEntity(ref.GetEntityID());
	}

	// DLL境界では任意のC++引数を安全に保持できないため、
	// Script標準APIのComponent追加はデフォルト構築だけを許可する。
	template<typename T, typename... Args>
	bool QueueAddComponent(Entity entity, Args&&...) {
		static_assert(
			sizeof...(Args) == 0,
			"Script QueueAddComponent supports default construction only. "
			"Use an explicit POD Engine bridge for initialization data."
		);
		return QueueAddComponent<T>(CommandEntity::Existing(entity));
	}

	template<typename T, typename... Args>
	bool QueueAddComponent(CommandEntity entity, Args&&...) {
		static_assert(
			sizeof...(Args) == 0,
			"Script QueueAddComponent supports default construction only. "
			"Use an explicit POD Engine bridge for initialization data."
		);

		const ScriptCommandAPI* commands = GetCommandAPI();
		if(!commands || !commands->addDefaultComponent) return false;
		return commands->addDefaultComponent(
			commands->owner,
			entity,
			typeid(T).name()
		);
	}

	template<typename T>
	bool QueueRemoveComponent(Entity entity) {
		return QueueRemoveComponent<T>(CommandEntity::Existing(entity));
	}

	template<typename T>
	bool QueueRemoveComponent(CommandEntity entity) {
		const ScriptCommandAPI* commands = GetCommandAPI();
		if(!commands || !commands->removeComponent) return false;
		return commands->removeComponent(
			commands->owner,
			entity,
			typeid(T).name()
		);
	}

	// ----------------------------
	// Input Actions (ISSUE-058)
	// ----------------------------
	// 名前は "Map/Action" か "Action"。Asset は Project の Asset/Input/*.inputactions。
	bool WasPressed(const char* action) const {
		const ScriptInputAPI* api = GetInputAPI();
		return api && api->wasPressed(api->owner, action) != 0;
	}

	bool WasReleased(const char* action) const {
		const ScriptInputAPI* api = GetInputAPI();
		return api && api->wasReleased(api->owner, action) != 0;
	}

	bool IsHeld(const char* action) const {
		const ScriptInputAPI* api = GetInputAPI();
		return api && api->isHeld(api->owner, action) != 0;
	}

	// Button / Value: 値、Vector2: 大きさ。
	float ReadValue(const char* action) const {
		const ScriptInputAPI* api = GetInputAPI();
		return api ? api->readValue(api->owner, action) : 0.0f;
	}

	Vector2 ReadVector2(const char* action) const {
		const ScriptInputAPI* api = GetInputAPI();
		Vector2 value(0.0f, 0.0f);
		if(api) api->readVector2(api->owner, action, &value.x, &value.y);
		return value;
	}

	bool EnableActionMap(const char* map, bool enable = true) const {
		const ScriptInputAPI* api = GetInputAPI();
		return api && api->enableMap(api->owner, map, enable ? 1 : 0) != 0;
	}

	// ----------------------------
	// Runtime UI (ISSUE-059)
	// ----------------------------
	// Widget は Entity 名で指す。イベントは UISystem が Frame の先頭 (Script の Update より前) に出す。
	//
	//   SubscribeUI("Play Button", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ ... });
	//
	// 購読は Update の直前に配られる (OnUpdate より先)。widget が空文字なら全 Widget。
	using UIEventCallback = std::function<void(const ScriptUIEvent&)>;

	void SubscribeUI(const char* widget, ScriptUIEventKind kind, UIEventCallback callback) {
		if(!callback) return;
		UISubscriptionTable()[this].subscriptions.push_back(
			UISubscription{ widget ? widget : "", kind, std::move(callback) });
	}

	// widget を省略すると、この Script の購読をすべて外す。
	void UnsubscribeUI(const char* widget = nullptr) {
		auto& table = UISubscriptionTable();
		auto found = table.find(this);
		if(found == table.end()) return;
		if(!widget) { table.erase(found); return; }
		auto& list = found->second.subscriptions;
		list.erase(std::remove_if(list.begin(), list.end(),
			[widget](const UISubscription& s) { return s.widget == widget; }), list.end());
	}

	// この Frame に widget で kind のイベントがあったか (購読しない読み方)。
	bool UIEventHappened(const char* widget, ScriptUIEventKind kind) const {
		const ScriptUIAPI* api = GetUIAPI();
		if(!api || !widget) return false;
		const uint32_t count = api->eventCount(api->owner, nullptr);
		for(uint32_t i = 0; i < count; ++i) {
			ScriptUIEvent event{};
			if(api->getEvent(api->owner, i, &event) && event.kind == kind &&
				std::string_view(event.widget) == widget) return true;
		}
		return false;
	}

	bool UIWasClicked(const char* widget) const { return UIEventHappened(widget, ScriptUIEventKind::Click); }

	bool UISelect(const char* widget) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->select(api->owner, widget) != 0;
	}

	bool UIClick(const char* widget) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->click(api->owner, widget) != 0;
	}

	bool UISetInteractable(const char* widget, bool interactable) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->setInteractable(api->owner, widget, interactable ? 1 : 0) != 0;
	}

	bool UISetVisible(const char* widget, bool visible) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->setVisible(api->owner, widget, visible ? 1 : 0) != 0;
	}

	// Slider: 値、Toggle: 0 / 1。
	float UIGetValue(const char* widget, float fallback = 0.0f) const {
		const ScriptUIAPI* api = GetUIAPI();
		float value = fallback;
		if(api && widget && api->getValue(api->owner, widget, &value)) return value;
		return fallback;
	}

	bool UISetValue(const char* widget, float value) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->setValue(api->owner, widget, value) != 0;
	}

	bool UISetText(const char* widget, const char* text) const {
		const ScriptUIAPI* api = GetUIAPI();
		return api && widget && api->setText(api->owner, widget, text ? text : "") != 0;
	}

	// Animator (ISSUE-060)
	// ----------------------------
	// 同じ Entity の AnimatorComponent を操作する。Parameter は .animator Asset で定義したもの。
	bool SetAnimatorFloat(const char* parameter, float value) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->setFloat(api->owner, ref.GetEntityID(), parameter, value) != 0;
	}

	bool SetAnimatorInt(const char* parameter, int32_t value) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->setInt(api->owner, ref.GetEntityID(), parameter, value) != 0;
	}

	bool SetAnimatorBool(const char* parameter, bool value) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->setBool(api->owner, ref.GetEntityID(), parameter, value ? 1 : 0) != 0;
	}

	bool SetAnimatorTrigger(const char* parameter) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->setTrigger(api->owner, ref.GetEntityID(), parameter) != 0;
	}

	bool ResetAnimatorTrigger(const char* parameter) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->resetTrigger(api->owner, ref.GetEntityID(), parameter) != 0;
	}

	// Float / Int / Bool / Trigger の現在値 (Bool / Trigger は 0 / 1)。
	float GetAnimatorParameter(const char* parameter) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		float value = 0.0f;
		if(api) api->getParameter(api->owner, ref.GetEntityID(), parameter, &value);
		return value;
	}

	// layer の主 State 名 (遷移中は遷移先)。Animator が無ければ空。
	std::string GetAnimatorState(int32_t layer = 0) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		char buffer[128]{};
		if(!api || api->getCurrentState(api->owner, ref.GetEntityID(), layer, buffer, sizeof(buffer)) == 0) return {};
		return std::string(buffer);
	}

	bool IsAnimatorInTransition(int32_t layer = 0, float* progress = nullptr, float* normalizedTime = nullptr) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		return api && api->getTransition(api->owner, ref.GetEntityID(), layer, progress, normalizedTime) != 0;
	}

	// Animation Event を古い順に 1 件ずつ受け取る。cursor は Script 側で保持し (初期値 0)、受け取るたびに進む。
	//   uint64_t cursor = 0;  ScriptAnimationEventData e;
	//   while(PollAnimationEvent(cursor, e)) { ... e.name ... }
	bool PollAnimationEvent(uint64_t& cursor, ScriptAnimationEventData& out) const {
		const ScriptAnimatorAPI* api = GetAnimatorAPI();
		if(!api || api->pollEvent(api->owner, ref.GetEntityID(), cursor, &out) == 0) return false;
		cursor = out.sequence;
		return true;
	}

	// ----------------------------
	// Audio (ISSUE-061)
	// ----------------------------
	// Source は AudioComponent を持つ Entity の名前、Group は Mixer Group の名前 (Master / BGM / SE ...)。
	//
	//   AudioPlay("Jump Sound");
	//   AudioSetGroupVolume("BGM", 0.5f);
	bool AudioPlay(const char* source) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && source && api->play(api->owner, source) != 0;
	}

	bool AudioStop(const char* source) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && source && api->stop(api->owner, source) != 0;
	}

	bool AudioIsPlaying(const char* source) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && source && api->isPlaying(api->owner, source) != 0;
	}

	bool AudioSetVolume(const char* source, float volume) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && source && api->setVolume(api->owner, source, volume) != 0;
	}

	bool AudioSetPitch(const char* source, float pitch) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && source && api->setPitch(api->owner, source, pitch) != 0;
	}

	bool AudioSetGroupVolume(const char* group, float volume) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && group && api->setGroupVolume(api->owner, group, volume) != 0;
	}

	float AudioGetGroupVolume(const char* group, float fallback = 1.0f) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		float volume = fallback;
		if(api && group && api->getGroupVolume(api->owner, group, &volume)) return volume;
		return fallback;
	}

	bool AudioSetGroupMute(const char* group, bool mute) const {
		const ScriptAudioAPI* api = GetAudioAPI();
		return api && group && api->setGroupMute(api->owner, group, mute ? 1 : 0) != 0;
	}

	// ----------------------------
	// Profiler (ISSUE-073)
	// ----------------------------
	// Engine の Profiler window の CPU Timeline / Call Tree に Script の区間を出す。
	// 記録していない時は関数ポインタを1回呼んで戻るだけ。
	//
	//   void OnUpdate(float dt) override {
	//       SCRIPT_PROFILE_SCOPE("Enemy AI");
	//       ...
	//   }
	class ProfileScope {
	public:
		ProfileScope(const ScriptProfilerAPI* api, const char* name)
			: m_api(api && name && api->beginScope(api->owner, name) != 0 ? api : nullptr) {
		}
		~ProfileScope() {
			if(m_api) m_api->endScope(m_api->owner);
		}
		ProfileScope(const ProfileScope&) = delete;
		ProfileScope& operator=(const ProfileScope&) = delete;
	private:
		const ScriptProfilerAPI* m_api = nullptr;
	};

	ProfileScope BeginProfileScope(const char* name) const {
		return ProfileScope(GetProfilerAPI(), name);
	}

	bool IsProfilerRecording() const {
		const ScriptProfilerAPI* api = GetProfilerAPI();
		return api && api->isRecording(api->owner) != 0;
	}

	// ----------------------------
	// Life cycle
	// ----------------------------
	void Start() {
		if(!isInitialized) {
			OnStart();
			isInitialized = true;
		}
	}

	void Update(float dt) {
		if(!isInitialized) return;
		OnUpdate(dt);
	}

	void FixedUpdate(float dt) {
		if(isInitialized) OnFixedUpdate(dt);
	}

	void Draw() {
		if(isInitialized) OnDraw();
	}

	void EditorUpdate(float dt) {
		if(isInitialized) OnEditorUpdate(dt);
	}

	void Stop() {
		if(isInitialized) {
			OnStop();
			isInitialized = false;
		}
	}

	// ----------------------------
	// YAML
	// ----------------------------
	virtual YAML::Node Encode() { return {}; }
	virtual void Decode(const YAML::Node&) {}

	// ----------------------------
	// Param access
	// ----------------------------
	// DLL内部のBridge実装だけが使用する。
	std::vector<ScriptParam>& GetParams() { return params; }
	const std::vector<ScriptParam>& GetParams() const { return params; }

	// フィールドを Inspector / C ABI の表に束ねる (SCRIPT_INSPECTOR_FIELDS が呼ぶ)。
	void BindParam(const char* name, void* field, const ScriptFieldDescriptor* descriptor) {
		for(auto& p : params) {
			if(p.name == name) {
				p.ptr = field;
				p.field = descriptor;
				return;
			}
		}
		params.push_back(ScriptParam{ name, field, descriptor });
	}

	// 従来の int / float / bool / string の設定 (型が一致するフィールドだけ)。
	void SetParam(const std::string& name, const ParamValue& value) {
		ScriptValue converted;
		std::visit([&](auto&& v) {
			using T = std::decay_t<decltype(v)>;
			ScriptFieldTraits<T>::Get(v, converted);
		}, value);
		script_bridge::SetLegacy(params, name.c_str(), converted);
	}

	// ScriptEntityRef を同じ Scene の生きている Entity に解決する (無ければ無効な Entity)。
	Entity ResolveEntity(const ScriptEntityRef& entity) const {
		SceneContext* context = ref.GetScene();
		if(!context || !context->entity || !entity.IsSet()) return Entity{};
		return context->entity->Resolve(entity.index);
	}

	// Custom Inspector (ISSUE-069)。Script.dll の DrawScriptInspector export だけが呼ぶ。
	bool DrawInspectorGUI(ScriptEditorGUI& gui) { return OnInspectorGUI(gui); }

	EntityRef ref{};

protected:
	virtual void OnStart() {}
	virtual void OnStop() {}
	virtual void OnUpdate(float) {}
	virtual void OnFixedUpdate(float) {}
	virtual void OnEditorUpdate(float) {}
	virtual void OnDraw() {}
	// ISSUE-069: Custom Inspector。描いたら true (Engine は既定の Inspector を描かない)。
	// vtable の末尾に追加した仮想関数。呼ぶのは同じビルドの Script.dll の export だけなので、
	// 旧 Script.dll (この枠を持たない) を Engine が呼ぶことは無い。仮想関数は必ずこの後ろに足す。
	virtual bool OnInspectorGUI(ScriptEditorGUI&) { return false; }

	const ScriptCommandAPI* GetCommandAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptCommands.IsValid()
			? &context->scriptCommands
			: nullptr;
	}

	const ScriptInputAPI* GetInputAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptInput.IsValid()
			? &context->scriptInput
			: nullptr;
	}

	const ScriptUIAPI* GetUIAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptUI.IsValid()
			? &context->scriptUI
			: nullptr;
	}


	const ScriptAnimatorAPI* GetAnimatorAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptAnimator.IsValid()
			? &context->scriptAnimator
			: nullptr;
	}

	const ScriptAudioAPI* GetAudioAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptAudio.IsValid()
			? &context->scriptAudio
			: nullptr;
	}

	const ScriptProfilerAPI* GetProfilerAPI() const {
		SceneContext* context = ref.GetScene();
		return context && context->scriptProfiler.IsValid()
			? &context->scriptProfiler
			: nullptr;
	}

	// オプトイン Module の API Table (ISSUE-104)。Module が無効 / 未登録 / 古い version なら nullptr。
	// 戻り値は保持せず、使う度に引き直す (Module 終了後は nullptr になる)。
	// 例: if(const HelloScriptAPI* hello = GetModuleTable<HelloScriptAPI>()) hello->add(1, 2);
	template<typename Table>
	const Table* GetModuleTable() const {
		SceneContext* context = ref.GetScene();
		return context ? FindScriptModuleTable<Table>(context->scriptModules) : nullptr;
	}

	// 名前で Entity を探す。無ければ 0 (GetComponent に渡すと nullptr になる)。毎 Frame ではなく OnStart で。
	Entity FindEntity(const char* name) const {
		Entity entity{};
		const ScriptSceneAPI* api = GetModuleTable<ScriptSceneAPI>();
		if(api) api->findEntity(ref.GetScene(), name, &entity);
		return entity;
	}

	// Component への一時ポインタ。Entity や Component の追加・削除で無効になるので、使う度に取り直す。
	template<typename T>
	T* GetComponent(Entity entity) const {
		const ScriptSceneAPI* api = GetModuleTable<ScriptSceneAPI>();
		return api ? static_cast<T*>(api->getComponent(ref.GetScene(), entity, &typeid(T))) : nullptr;
	}

	template<typename T>
	T* GetComponent() const { return GetComponent<T>(ref.GetEntityID()); }

	// 今の Scene を閉じて別の Scene へ移る ("Asset/Scene/Stage2.scene")。切り替えはこの Frame の終わりで、
	// 新しい Scene の Script は OnStart から始まる。この Script は破棄されるので、引き継ぐ値はセーブか static に置く。
	bool LoadScene(const char* path) const {
		const ScriptSceneAPI* api = GetModuleTable<ScriptSceneAPI>();
		return api && api->loadScene(ref.GetScene(), path) != 0;
	}

	// LoadScene と同じ切り替えを、次の Scene を裏で読み終えてから行う。それまでこの Scene は動き続けるので、
	// ロード画面を出し、BackgroundLoadProgress() で進み具合を見せられる。読めなければ切り替えず、進み具合が -1 に戻る。
	bool LoadSceneInBackground(const char* path) const {
		const ScriptSceneAPI* api = GetModuleTable<ScriptSceneAPI>();
		return api && api->loadSceneInBackground(ref.GetScene(), path) != 0;
	}

	// 0..1。裏で読んでいる Scene が無ければ -1。
	float BackgroundLoadProgress() const {
		const ScriptSceneAPI* api = GetModuleTable<ScriptSceneAPI>();
		return api ? api->backgroundLoadProgress(ref.GetScene()) : -1.0f;
	}

private:
	struct UISubscription {
		std::string widget;
		ScriptUIEventKind kind = ScriptUIEventKind::Click;
		UIEventCallback callback;
	};
	struct UISubscriptionList {
		std::vector<UISubscription> subscriptions;
		uint64_t lastFrame = ~0ull;
	};

	// 購読は Script 側 (DLL / EXE それぞれ) の表に置き、IScriptComponent のメモリ配置を変えない
	// (既にビルドされた Script.dll と互換)。表は ~IScriptComponent で消す。
	static std::unordered_map<const IScriptComponent*, UISubscriptionList>& UISubscriptionTable() {
		static std::unordered_map<const IScriptComponent*, UISubscriptionList> table;
		return table;
	}

public:
	// Script.dll の export DispatchScriptUIEvents だけが呼ぶ。この関数は inline なので、Engine から直接呼ぶと
	// Engine 側の空の購読表を見てしまう。
	void DispatchUIEvents() {
		if(!isInitialized) return;
		auto& table = UISubscriptionTable();
		auto found = table.find(this);
		if(found == table.end() || found->second.subscriptions.empty()) return;
		const ScriptUIAPI* api = GetUIAPI();
		if(!api) return;
		uint64_t frame = 0;
		const uint32_t count = api->eventCount(api->owner, &frame);
		if(found->second.lastFrame == frame) return;   // 1 UI Frame に 1 回だけ配る
		found->second.lastFrame = frame;
		// Callback の中で購読が変わってもよいように写してから配る。
		const std::vector<UISubscription> subscriptions = found->second.subscriptions;
		for(uint32_t i = 0; i < count; ++i) {
			ScriptUIEvent event{};
			if(!api->getEvent(api->owner, i, &event)) continue;
			for(const UISubscription& subscription : subscriptions) {
				if(subscription.kind != event.kind) continue;
				if(!subscription.widget.empty() && subscription.widget != event.widget) continue;
				subscription.callback(event);
			}
		}
	}

protected:
	ScriptExecutionSettings executionSettings;
	bool isInitialized = false;
	std::vector<ScriptParam> params;
};

// Script のメンバ関数内で使う Profiler Scope (ISSUE-073)。name は文字列 (呼び出し後に破棄してよい)。
#define SCRIPT_PROFILE_DETAIL_CONCAT_INNER(a, b) a##b
#define SCRIPT_PROFILE_DETAIL_CONCAT(a, b) SCRIPT_PROFILE_DETAIL_CONCAT_INNER(a, b)
#define SCRIPT_PROFILE_SCOPE(name) \
	const auto SCRIPT_PROFILE_DETAIL_CONCAT(scriptProfileScope_, __LINE__) = this->BeginProfileScope(name)

// ================================
// Reflection system
// ================================

enum ScriptReflectFlags {
	SCRIPT_REFLECT_NONE = 0,
	SCRIPT_REFLECT_INSPECTOR = 1 << 0,
	SCRIPT_REFLECT_ENCODE = 1 << 1,
	SCRIPT_REFLECT_DECODE = 1 << 2,
	SCRIPT_REFLECT_ALL =
	SCRIPT_REFLECT_INSPECTOR |
	SCRIPT_REFLECT_ENCODE |
	SCRIPT_REFLECT_DECODE
};

// フィールド 1 つの静的な情報 (Script.dll の中だけで使う)。
struct ScriptFieldInfo {
	const char* name;
	size_t offset;
	void* (*address)(IScriptComponent*);   // Script オブジェクトの中のフィールド
	ScriptFieldDescriptor descriptor;
	int flags;
};

// ================================
// Macros
// ================================
//
//   BEGIN_SCRIPT_REFLECT(Turret)
//       SCRIPT_REFLECT_FIELD(float, range, 10.0f, ScriptRange(0, 50), ScriptTooltip("m"), ScriptHeader("Combat"))
//       SCRIPT_REFLECT_FIELD(Vector3, offset, Vector3(0, 1, 0))
//       SCRIPT_REFLECT_FIELD(ScriptColor, tint, ScriptColor(1, 0.5f, 0, 1))
//       SCRIPT_REFLECT_FIELD(MoveMode, mode, MoveMode::Run)                 // SCRIPT_ENUM が必要
//       SCRIPT_REFLECT_FIELD(ScriptEntityRef, target, {})
//       SCRIPT_REFLECT_FIELD(ScriptAssetRef, icon, {}, ScriptAssetType("Texture"))
//       SCRIPT_REFLECT_FIELD(std::vector<Vector3>, waypoints, {})
//       SCRIPT_REFLECT_FIELD(int, secret, 3, ScriptHideInInspector())
//
// 属性は 4 番目以降に任意個。既定値にカンマを含めるときは Vector3(0, 1, 0) のように括弧で包む。

#define BEGIN_SCRIPT_REFLECT(ClassName) \
public: \
	using ThisType = ClassName; \
	static std::vector<ScriptFieldInfo>& GetMetaStatic() { \
		static std::vector<ScriptFieldInfo> fields; \
		return fields; \
	}

#define SCRIPT_REFLECT_FIELD(Type, Name, DefaultValue, ...) \
	Type Name = DefaultValue; \
	struct AutoRegister_##Name { \
		AutoRegister_##Name() { \
			static bool registered = false; \
			if(!registered) { \
				ThisType::GetMetaStatic().push_back(ScriptFieldInfo{ \
					#Name, offsetof(ThisType, Name), \
					[](IScriptComponent* c) -> void* { \
						return &static_cast<ThisType*>(c)->Name; \
					}, \
					MakeScriptFieldDescriptor<Type>(#Name, ScriptMakeAttributes(__VA_ARGS__)), \
					SCRIPT_REFLECT_ALL \
				}); \
				registered = true; \
			} \
		} \
	} _autoRegister_##Name;

// コンストラクタで呼ぶ。フィールドを Inspector / C ABI の表 (GetParams) に束ねる。
#define SCRIPT_INSPECTOR_FIELDS() \
	for(auto& f : ThisType::GetMetaStatic()) \
		if(f.flags & SCRIPT_REFLECT_INSPECTOR) \
			this->BindParam(f.name, f.address(this), &f.descriptor)

#define SCRIPT_ENCODE_FIELDS(Node) \
	for(auto& f : ThisType::GetMetaStatic()) \
		if(f.flags & SCRIPT_REFLECT_ENCODE) \
			script_yaml::EncodeField(Node, f.descriptor, f.address(this))

// 読めない値のフィールドは今の値のまま (他のフィールドは読む)。
#define SCRIPT_DECODE_FIELDS(Node) \
	for(auto& f : ThisType::GetMetaStatic()) \
		if(f.flags & SCRIPT_REFLECT_DECODE) \
			script_yaml::DecodeField(Node, f.descriptor, f.address(this))
