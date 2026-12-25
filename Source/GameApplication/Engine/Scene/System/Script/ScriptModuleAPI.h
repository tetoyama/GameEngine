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
	String,
	// ---- ISSUE-069 (末尾に追加。既存の値は変えない) ----
	Vector2,    // vectorValue[0..1]
	Vector3,    // vectorValue[0..2]
	Vector4,    // vectorValue[0..3]
	Color,      // vectorValue = r, g, b, a (0..1)
	Enum,       // intValue = 値。enumNames に名前の一覧
	Entity,     // entityValue = Scene の Entity index (0 = 無し。Transform Parent と同じ保存形式)
	Asset,      // stringValue = 資産の論理パス ("Asset/Texture/a.png")。Scene 保存時に GUID 参照になる
	Array,      // elementType / arrayCount。要素は GetScriptArrayElement で 1 件ずつ読む
	Count
};

// ScriptParameterData::flags (ISSUE-069)。
enum ScriptParameterFlagBits : uint32_t {
	ScriptParameterFlag_None = 0,
	ScriptParameterFlag_HideInInspector = 1u << 0,
	ScriptParameterFlag_HasRange = 1u << 1,     // rangeMin / rangeMax が有効 (Slider で描く)
};

// DLLが所有するParameterを一時的に参照するPOD View。
// name / stringValueは次のDLL API呼び出しまでにEngine側へコピーして使用する。
//
// ISSUE-069: 拡張は末尾にだけ追加する。stringSize までの配置 (x64 で 40 byte) は従来どおりで、
// 旧 export GetScriptParameter はそこまでしか書かない。拡張部分は GetScriptParameterEx が
// 呼び出し側の渡した大きさ (outSize) までだけ書く。
struct ScriptParameterData {
	const char* name = nullptr;
	ScriptParameterType type = ScriptParameterType::Integer;

	int32_t intValue = 0;
	float floatValue = 0.0f;
	uint8_t boolValue = 0;

	const char* stringValue = nullptr;
	size_t stringSize = 0;

	// ---- ISSUE-069 (ここから後ろが拡張) ----
	float vectorValue[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	uint32_t entityValue = 0;
	ScriptParameterType elementType = ScriptParameterType::Integer;   // Array の要素型
	uint32_t arrayCount = 0;
	uint32_t flags = ScriptParameterFlag_None;
	float rangeMin = 0.0f;
	float rangeMax = 0.0f;
	const char* tooltip = nullptr;      // NUL 終端。無ければ nullptr
	const char* header = nullptr;       // このフィールドの前に出す見出し
	// Enum の名前一覧。"A\0B\0C\0" の形 (enumNamesSize は最後の NUL を含む全体の byte 数)。
	const char* enumNames = nullptr;
	size_t enumNamesSize = 0;
	const char* assetType = nullptr;    // Asset の Importer ("Texture" 等)。nullptr なら全種
};

// 旧 ScriptParameterData の大きさ (stringSize まで)。
inline constexpr size_t kScriptParameterDataLegacySize =
	offsetof(ScriptParameterData, stringSize) + sizeof(size_t);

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

// ---- ISSUE-069: 拡張 Parameter / Editor 拡張 (どれも任意の export。旧 DLL には無い) ----
// outSize までだけ書く (呼び出し側は sizeof(ScriptParameterData) を渡す)。
using ScriptGetParameterExFunction = bool(*)(
	IScriptComponent*,
	size_t,
	ScriptParameterData*,
	size_t
);
using ScriptGetArrayElementFunction = bool(*)(
	IScriptComponent*,
	size_t,          // parameter index
	size_t,          // element index
	ScriptParameterData*,
	size_t
);
// element < 0 ならフィールドそのもの、0 以上なら配列の要素に value を設定する。
// value->type は設定先の型 (配列なら要素型) と一致していること。
using ScriptSetParameterValueFunction = bool(*)(
	IScriptComponent*,
	const char*,
	int32_t,
	const ScriptParameterData*,
	size_t
);
using ScriptResizeArrayParameterFunction = bool(*)(
	IScriptComponent*,
	const char*,
	size_t
);

struct ScriptEditorGUIAPI;
struct SceneContext;

// Script の Custom Inspector を描く。描いたら 1 (Engine は既定の Inspector を描かない)、無ければ 0。
// この Frame の UI イベントを SubscribeUI の購読へ配る。購読の表は DLL の中にあるので、DLL の関数で配る。
using ScriptDispatchUIEventsFunction = void(*)(IScriptComponent*);
using ScriptDrawInspectorFunction = uint8_t(*)(IScriptComponent*, const ScriptEditorGUIAPI*);

enum class ScriptEditorItemKind : uint8_t {
	MenuItem = 0,   // "Scripts" メニューの項目。選ぶと 1 回呼ばれる
	Window = 1,     // Editor ウィンドウ。開いている間、毎フレーム描画で呼ばれる
};

struct ScriptEditorItemData {
	const char* path = nullptr;    // "Tools/Reset Score" ('/' で入れ子のメニュー)。Window はタイトル
	ScriptEditorItemKind kind = ScriptEditorItemKind::MenuItem;
};

using ScriptEditorItemCountFunction = size_t(*)();
using ScriptGetEditorItemFunction = bool(*)(size_t, ScriptEditorItemData*);
// scene は Editor で選択中の Scene (無ければ最初の Scene。nullptr もあり得る)。
using ScriptInvokeEditorItemFunction = bool(*)(size_t, const ScriptEditorGUIAPI*, SceneContext*);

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

	// ISSUE-069 (任意。旧 DLL では nullptr のまま。IsValid には含めない)
	ScriptGetParameterExFunction getParameterEx = nullptr;
	ScriptGetArrayElementFunction getArrayElement = nullptr;
	ScriptSetParameterValueFunction setParameterValue = nullptr;
	ScriptResizeArrayParameterFunction resizeArrayParameter = nullptr;
	ScriptDrawInspectorFunction drawInspector = nullptr;
	ScriptEditorItemCountFunction editorItemCount = nullptr;
	ScriptGetEditorItemFunction getEditorItem = nullptr;
	ScriptInvokeEditorItemFunction invokeEditorItem = nullptr;
	// 任意 (旧 DLL では nullptr = SubscribeUI が届かない)
	ScriptDispatchUIEventsFunction dispatchUIEvents = nullptr;

	bool HasExtendedParameters() const {
		return getParameterEx && getArrayElement && setParameterValue && resizeArrayParameter;
	}
	bool HasEditorItems() const {
		return editorItemCount && getEditorItem && invokeEditorItem;
	}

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
// Script -> Engine profiler API (ISSUE-073)
// =======================================================================

// Script の処理区間を Engine の Profiler (階層付き CPU Marker) へ記録する。
// beginScope は記録中なら 1 を返す。1 を返した Scope に対してだけ、同じ Thread で endScope を呼ぶ。
// name は beginScope の中で Engine 側へコピー (Intern) されるので、呼び出し後に破棄してよい。
// owner は Engine の Profiler (Scene 共通)。
using ScriptProfilerBeginFunction = uint8_t(*)(void*, const char*);
using ScriptProfilerEndFunction = void(*)(void*);
using ScriptProfilerIsRecordingFunction = uint8_t(*)(void*);

struct ScriptProfilerAPI {
	void* owner = nullptr;
	ScriptProfilerBeginFunction beginScope = nullptr;
	ScriptProfilerEndFunction endScope = nullptr;
	ScriptProfilerIsRecordingFunction isRecording = nullptr;

	bool IsValid() const {
		return owner && beginScope && endScope && isRecording;
	}
};

static_assert(std::is_trivially_copyable_v<ScriptProfilerAPI>);

// =======================================================================
// Engine -> Script editor GUI API (ISSUE-069)
// =======================================================================

// Custom Inspector / Script の Editor ウィンドウが使う小さな即時モード GUI。
// Engine (ImGui) が実装し、描画の呼び出しの間だけ有効なポインタとして Script に渡す
// (SceneContext には置かない)。Script.dll は ImGui をリンクしない。
// 戻り値の uint8_t は 0 / 1 (値が変わった / 押された)。新しい関数は末尾にだけ足す。
struct ScriptEditorGUIAPI {
	void* owner = nullptr;
	void (*text)(void*, const char*) = nullptr;
	void (*textDisabled)(void*, const char*) = nullptr;
	void (*separator)(void*, const char* label) = nullptr;          // label が nullptr なら線だけ
	void (*sameLine)(void*) = nullptr;
	uint8_t (*button)(void*, const char*) = nullptr;
	uint8_t (*checkbox)(void*, const char*, uint8_t* value) = nullptr;
	// components は 1..4。min >= max なら範囲無し。
	uint8_t (*dragFloat)(void*, const char*, float* value, int32_t components, float speed, float min, float max) = nullptr;
	uint8_t (*dragInt)(void*, const char*, int32_t* value, float speed, int32_t min, int32_t max) = nullptr;
	uint8_t (*colorEdit)(void*, const char*, float* rgba) = nullptr;
	uint8_t (*inputText)(void*, const char*, char* buffer, size_t bufferSize) = nullptr;
	uint8_t (*treeNode)(void*, const char*) = nullptr;
	void (*treePop)(void*) = nullptr;
	// Inspector の中だけ有効 (それ以外では何もしない / 0)。
	void (*drawDefaultInspector)(void*) = nullptr;
	uint8_t (*drawField)(void*, const char* name) = nullptr;
	void (*log)(void*, const char*) = nullptr;
	void (*tooltip)(void*, const char*) = nullptr;                  // 直前の項目に hover したとき

	bool IsValid() const {
		return text && textDisabled && separator && sameLine && button && checkbox &&
			dragFloat && dragInt && colorEdit && inputText && treeNode && treePop &&
			drawDefaultInspector && drawField && log && tooltip;
	}
};

static_assert(std::is_trivially_copyable_v<ScriptEditorGUIAPI>);
static_assert(std::is_trivially_copyable_v<ScriptEditorItemData>);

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
// 旧 ScriptParameterData の配置 (stringSize まで) を変えない。拡張は必ずその後ろ。
static_assert(offsetof(ScriptParameterData, name) == 0);
static_assert(offsetof(ScriptParameterData, stringValue) == 3 * sizeof(void*));
static_assert(kScriptParameterDataLegacySize == 5 * sizeof(void*));
static_assert(offsetof(ScriptParameterData, vectorValue) >= kScriptParameterDataLegacySize);
static_assert(std::is_trivially_copyable_v<ScriptModuleAPI>);
static_assert(std::is_standard_layout_v<CommandEntity>);
static_assert(std::is_trivially_copyable_v<CommandEntity>);
static_assert(std::is_trivially_copyable_v<ScriptCommandAPI>);
static_assert(std::is_trivially_copyable_v<ScriptInputAPI>);
static_assert(std::is_standard_layout_v<ScriptAnimationEventData>);
static_assert(std::is_trivially_copyable_v<ScriptAnimationEventData>);
static_assert(std::is_trivially_copyable_v<ScriptAnimatorAPI>);
