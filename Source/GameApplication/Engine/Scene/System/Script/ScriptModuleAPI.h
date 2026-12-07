// =======================================================================
//
// ScriptModuleAPI.h
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "Scene/Entity/Entity.h"

class IScriptComponent;

// =======================================================================
// Script module ownership / state / parameter API
// =======================================================================

enum class ScriptParameterType : uint8_t {
	Integer,
	Float,
	Boolean,
	String
};

// DLLが所有するParameterを一時的に参照するPOD View。
// name / stringValueは次のDLL API呼び出しまでにEngine側へコピーして使用する。
struct ScriptParameterData {
	const char* name = nullptr;
	ScriptParameterType type = ScriptParameterType::Integer;

	int32_t intValue = 0;
	float floatValue = 0.0f;
	uint8_t boolValue = 0;

	const char* stringValue = nullptr;
	size_t stringSize = 0;
};

using ScriptDestroyFunction = void(*)(IScriptComponent*);
using ScriptSerializeFunction = bool(*)(IScriptComponent*, char**, size_t*);
using ScriptFreeBufferFunction = void(*)(char*);
using ScriptDeserializeFunction = bool(*)(IScriptComponent*, const char*, size_t);

using ScriptGetParameterCountFunction = size_t(*)(IScriptComponent*);
using ScriptGetParameterFunction = bool(*)(
	IScriptComponent*,
	size_t,
	ScriptParameterData*
);
using ScriptSetIntegerParameterFunction = bool(*)(
	IScriptComponent*,
	const char*,
	int32_t
);
using ScriptSetFloatParameterFunction = bool(*)(
	IScriptComponent*,
	const char*,
	float
);
using ScriptSetBooleanParameterFunction = bool(*)(
	IScriptComponent*,
	const char*,
	uint8_t
);
using ScriptSetStringParameterFunction = bool(*)(
	IScriptComponent*,
	const char*,
	const char*,
	size_t
);

struct ScriptModuleAPI {
	ScriptDestroyFunction destroy = nullptr;
	ScriptSerializeFunction serialize = nullptr;
	ScriptFreeBufferFunction freeBuffer = nullptr;
	ScriptDeserializeFunction deserialize = nullptr;

	ScriptGetParameterCountFunction getParameterCount = nullptr;
	ScriptGetParameterFunction getParameter = nullptr;
	ScriptSetIntegerParameterFunction setIntegerParameter = nullptr;
	ScriptSetFloatParameterFunction setFloatParameter = nullptr;
	ScriptSetBooleanParameterFunction setBooleanParameter = nullptr;
	ScriptSetStringParameterFunction setStringParameter = nullptr;

	bool IsValid() const {
		return destroy &&
			serialize &&
			freeBuffer &&
			deserialize &&
			getParameterCount &&
			getParameter &&
			setIntegerParameter &&
			setFloatParameter &&
			setBooleanParameter &&
			setStringParameter;
	}
};

// =======================================================================
// Script -> Engine deferred structural command API
// =======================================================================

// Commit済みEntityと、Command Buffer内で生成予定のEntityを共通に表す。
// STL所有権を持たないため、Engine / Script DLL間を値で渡せる。
struct CommandEntity {
	Entity entity{};
	uint32_t pendingID = 0;

	static constexpr CommandEntity Existing(Entity value) noexcept {
		return {value, 0};
	}

	static constexpr CommandEntity Pending(uint32_t value) noexcept {
		return {{}, value};
	}

	constexpr bool IsPending() const noexcept { return pendingID != 0; }
	constexpr bool IsExisting() const noexcept {
		return !IsPending() && static_cast<bool>(entity);
	}
	constexpr Entity GetExisting() const noexcept { return entity; }
	constexpr uint32_t GetPendingID() const noexcept { return pendingID; }
};

using ScriptQueueCreateEntityFunction = CommandEntity(*)(void*);
using ScriptQueueDestroyEntityFunction = bool(*)(void*, CommandEntity);
using ScriptQueueAddDefaultComponentFunction = bool(*)(
	void*,
	CommandEntity,
	const char*
);
using ScriptQueueRemoveComponentFunction = bool(*)(
	void*,
	CommandEntity,
	const char*
);

// ownerと関数ポインタはEngineが設定する。
// Script DLLは関数を呼ぶだけで、ECBやstd::functionを直接操作しない。
struct ScriptCommandAPI {
	void* owner = nullptr;
	ScriptQueueCreateEntityFunction createEntity = nullptr;
	ScriptQueueDestroyEntityFunction destroyEntity = nullptr;
	ScriptQueueAddDefaultComponentFunction addDefaultComponent = nullptr;
	ScriptQueueRemoveComponentFunction removeComponent = nullptr;

	bool IsValid() const {
		return owner &&
			createEntity &&
			destroyEntity &&
			addDefaultComponent &&
			removeComponent;
	}
};

// =======================================================================
// Script -> Engine input action API (ISSUE-058)
// =======================================================================

// Action 名は "Map/Action" か "Action" (有効な Map から最初に見つかったもの)。
// 戻り値の uint8_t は 0 / 1。Engine 側 (InputService の InputActionSystem) を owner 越しに呼ぶ。
using ScriptInputQueryFunction = uint8_t(*)(void*, const char*);
using ScriptInputValueFunction = float(*)(void*, const char*);
using ScriptInputVector2Function = uint8_t(*)(void*, const char*, float*, float*);
using ScriptInputMapFunction = uint8_t(*)(void*, const char*, uint8_t);

struct ScriptInputAPI {
	void* owner = nullptr;
	ScriptInputQueryFunction wasPressed = nullptr;
	ScriptInputQueryFunction wasReleased = nullptr;
	ScriptInputQueryFunction isHeld = nullptr;
	ScriptInputValueFunction readValue = nullptr;
	ScriptInputVector2Function readVector2 = nullptr;
	// Map を有効 / 無効にする (enable = 0 / 1)。
	ScriptInputMapFunction enableMap = nullptr;

	bool IsValid() const {
		return owner &&
			wasPressed &&
			wasReleased &&
			isHeld &&
			readValue &&
			readVector2 &&
			enableMap;
	}
};

// =======================================================================
// Script -> Engine runtime UI API (ISSUE-059)
// =======================================================================

// UISystem がこの Frame に出した Widget のイベント。Widget は Entity 名で指す。
enum class ScriptUIEventKind : uint8_t {
	PointerEnter = 0,
	PointerExit,
	PointerDown,
	PointerUp,
	Click,          // Button / Toggle (Pointer の Click、Submit Action、ui.click)
	ValueChanged,   // Toggle (value = 0 / 1)、Slider (value = 新しい値)
	Select,
	Deselect,
	Submit,         // 選択中の Widget で Submit Action
	Cancel,         // 選択中の Widget で Cancel Action
	Scroll,         // ScrollView (value = 縦のスクロール量)
	Count
};

inline constexpr size_t kScriptUIWidgetNameSize = 64;

struct ScriptUIEvent {
	ScriptUIEventKind kind = ScriptUIEventKind::Click;
	Entity entity{};
	float value = 0.0f;
	float pointerX = 0.0f;   // Player View の物理ピクセル
	float pointerY = 0.0f;
	char widget[kScriptUIWidgetNameSize] = {};   // Entity 名 (NUL 終端。長い名前は切り詰め)
};

// owner は Script の SceneContext。イベントはその Scene のものだけが見える。
using ScriptUIEventCountFunction = uint32_t(*)(void*, uint64_t* frame);
using ScriptUIGetEventFunction = uint8_t(*)(void*, uint32_t, ScriptUIEvent*);
using ScriptUIWidgetFunction = uint8_t(*)(void*, const char*);
using ScriptUIWidgetFlagFunction = uint8_t(*)(void*, const char*, uint8_t);
using ScriptUIGetValueFunction = uint8_t(*)(void*, const char*, float*);
using ScriptUISetValueFunction = uint8_t(*)(void*, const char*, float);
using ScriptUISetTextFunction = uint8_t(*)(void*, const char*, const char*);

struct ScriptUIAPI {
	void* owner = nullptr;
	ScriptUIEventCountFunction eventCount = nullptr;     // この Frame のイベント数 (frame に UI Frame 番号)
	ScriptUIGetEventFunction getEvent = nullptr;
	ScriptUIWidgetFunction select = nullptr;            // フォーカスを移す
	ScriptUIWidgetFunction click = nullptr;             // 次の UI 更新で Click させる
	ScriptUIWidgetFlagFunction setInteractable = nullptr;
	ScriptUIWidgetFlagFunction setVisible = nullptr;
	ScriptUIGetValueFunction getValue = nullptr;        // Slider: 値、Toggle: 0 / 1
	ScriptUISetValueFunction setValue = nullptr;
	ScriptUISetTextFunction setText = nullptr;          // UITextComponent (自分か最初の子孫)

	bool IsValid() const {
		return owner &&
			eventCount &&
			getEvent &&
			select &&
			click &&
			setInteractable &&
			setVisible &&
			getValue &&
			setValue &&
			setText;
	}
};

static_assert(std::is_standard_layout_v<ScriptUIEvent>);
static_assert(std::is_trivially_copyable_v<ScriptUIEvent>);
static_assert(std::is_trivially_copyable_v<ScriptUIAPI>);

// =======================================================================
// Script -> Engine animator API (ISSUE-060)
// =======================================================================

// Animation Event 1 件の POD View。文字列は Engine 側 (AnimatorComponent の Event 履歴) が所有し、
// その Animator の次の Fixed Step まで有効。必要なら Script 側でコピーする。
struct ScriptAnimationEventData {
	uint64_t sequence = 0;
	int32_t layer = 0;
	const char* name = nullptr;
	const char* state = nullptr;
	float floatValue = 0.0f;
	int32_t intValue = 0;
	const char* stringValue = nullptr;
	float normalizedTime = 0.0f;
};

// 対象は entity の AnimatorComponent。戻り値の uint8_t は 0 / 1 (Animator が無い・Parameter が無い・型違いは 0)。
using ScriptAnimatorSetFloatFunction = uint8_t(*)(void*, Entity, const char*, float);
using ScriptAnimatorSetIntFunction = uint8_t(*)(void*, Entity, const char*, int32_t);
using ScriptAnimatorSetBoolFunction = uint8_t(*)(void*, Entity, const char*, uint8_t);
using ScriptAnimatorNameFunction = uint8_t(*)(void*, Entity, const char*);
using ScriptAnimatorGetFloatFunction = uint8_t(*)(void*, Entity, const char*, float*);
// layer の主 State 名 (遷移中は遷移先) を buffer に NUL 終端で書く。戻り値は書いた文字数 (無ければ 0)。
using ScriptAnimatorStateNameFunction = size_t(*)(void*, Entity, int32_t, char*, size_t);
// 遷移中なら 1。progress (0..1) と主 State の正規化時間を返す (nullptr 可)。
using ScriptAnimatorTransitionFunction = uint8_t(*)(void*, Entity, int32_t, float*, float*);
// sequence > after の最も古い Event を 1 件返す (無ければ 0)。Event 履歴は Animator ごとに直近 64 件。
using ScriptAnimatorPollEventFunction = uint8_t(*)(void*, Entity, uint64_t, ScriptAnimationEventData*);

struct ScriptAnimatorAPI {
	void* owner = nullptr;
	ScriptAnimatorSetFloatFunction setFloat = nullptr;
	ScriptAnimatorSetIntFunction setInt = nullptr;
	ScriptAnimatorSetBoolFunction setBool = nullptr;
	ScriptAnimatorNameFunction setTrigger = nullptr;
	ScriptAnimatorNameFunction resetTrigger = nullptr;
	ScriptAnimatorGetFloatFunction getParameter = nullptr;
	ScriptAnimatorStateNameFunction getCurrentState = nullptr;
	ScriptAnimatorTransitionFunction getTransition = nullptr;
	ScriptAnimatorPollEventFunction pollEvent = nullptr;

	bool IsValid() const {
		return owner &&
			setFloat &&
			setInt &&
			setBool &&
			setTrigger &&
			resetTrigger &&
			getParameter &&
			getCurrentState &&
			getTransition &&
			pollEvent;
	}
};

// =======================================================================
// Script -> Engine audio API (ISSUE-061)
// =======================================================================

// Audio Source は Entity 名 (AudioComponent を持つもの) で、Mixer Group は名前で指す。
// owner は Script の SceneContext。Source はその Scene の中から探す。Group は Engine 共通。
using ScriptAudioSourceFunction = uint8_t(*)(void*, const char*);
using ScriptAudioSetSourceFloatFunction = uint8_t(*)(void*, const char*, float);
using ScriptAudioSetGroupFloatFunction = uint8_t(*)(void*, const char*, float);
using ScriptAudioGetGroupFloatFunction = uint8_t(*)(void*, const char*, float*);
using ScriptAudioSetGroupFlagFunction = uint8_t(*)(void*, const char*, uint8_t);

struct ScriptAudioAPI {
	void* owner = nullptr;
	ScriptAudioSourceFunction play = nullptr;                 // 先頭から再生 (Clip は必要なら読む)
	ScriptAudioSourceFunction stop = nullptr;
	ScriptAudioSourceFunction isPlaying = nullptr;
	ScriptAudioSetSourceFloatFunction setVolume = nullptr;    // Source の Volume (0..)
	ScriptAudioSetSourceFloatFunction setPitch = nullptr;     // Source の Pitch (0.5..2)
	ScriptAudioSetGroupFloatFunction setGroupVolume = nullptr;   // Mixer Group の音量 (0..2)
	ScriptAudioGetGroupFloatFunction getGroupVolume = nullptr;
	ScriptAudioSetGroupFlagFunction setGroupMute = nullptr;

	bool IsValid() const {
		return owner &&
			play &&
			stop &&
			isPlaying &&
			setVolume &&
			setPitch &&
			setGroupVolume &&
			getGroupVolume &&
			setGroupMute;
	}
};

static_assert(std::is_trivially_copyable_v<ScriptAudioAPI>);

// =======================================================================
// Opt-in module API tables (ISSUE-104)
// =======================================================================
// scriptInput / scriptAnimator / scriptUI / scriptAudio のように SceneContext の末尾へ
// Table を 1 つずつ足していく方式を、id で引く 1 つの窓口にまとめたもの。
// Module (Builtin / External DLL) は Engine 側の module::ScriptModuleTableRegistry に Table を登録し、
// Script は IScriptComponent::GetModuleTable<T>() で引く。Module が無効なら nullptr。
//
// Table 型 T の約束:
//   static constexpr const char* kTableId;       例: "sample.hello"
//   static constexpr uint32_t kTableVersion;     要求する最小 version
//   先頭メンバーは uint32_t structSize (以後は末尾への追加だけで拡張)
// owner は SceneContext*。Scene 依存の処理が必要な Table 関数は引数で Scene を受け取る。
using ScriptFindModuleTableFunction = const void*(*)(void* owner, const char* tableId, uint32_t minVersion);

struct ScriptModuleTablesAPI {
	void* owner = nullptr;
	ScriptFindModuleTableFunction find = nullptr;

	bool IsValid() const { return find != nullptr; }
};

static_assert(std::is_trivially_copyable_v<ScriptModuleTablesAPI>);

template<typename Table>
const Table* FindScriptModuleTable(const ScriptModuleTablesAPI& api) {
	if(!api.IsValid()) return nullptr;
	return static_cast<const Table*>(api.find(api.owner, Table::kTableId, Table::kTableVersion));
}

static_assert(std::is_standard_layout_v<ScriptParameterData>);
static_assert(std::is_trivially_copyable_v<ScriptParameterData>);
static_assert(std::is_trivially_copyable_v<ScriptModuleAPI>);
static_assert(std::is_standard_layout_v<CommandEntity>);
static_assert(std::is_trivially_copyable_v<CommandEntity>);
static_assert(std::is_trivially_copyable_v<ScriptCommandAPI>);
static_assert(std::is_trivially_copyable_v<ScriptInputAPI>);
static_assert(std::is_standard_layout_v<ScriptAnimationEventData>);
static_assert(std::is_trivially_copyable_v<ScriptAnimationEventData>);
static_assert(std::is_trivially_copyable_v<ScriptAnimatorAPI>);
