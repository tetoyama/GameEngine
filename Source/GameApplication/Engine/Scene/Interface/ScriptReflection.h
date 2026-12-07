// =======================================================================
//
// ScriptReflection.h
//
// Script フィールドのリフレクション (ISSUE-069)。yaml-cpp / ImGui / Engine 本体に依存しない。
//
//   型:   int / float / bool / std::string (従来) と
//         Vector2 / Vector3 / Vector4 / ScriptColor / enum (SCRIPT_ENUM) /
//         ScriptEntityRef (Scene の Entity) / ScriptAssetRef (資産の論理パス。Scene 保存時は GUID) /
//         std::vector<上のどれか>
//   属性: ScriptRange(min, max) / ScriptTooltip("...") / ScriptHeader("...") /
//         ScriptHideInInspector() / ScriptAssetType("Texture")
//
// フィールドの値は ScriptValue (型付きの中間表現) を経由して
//   - Engine との C ABI (ScriptParameterData。script_bridge::*)
//   - YAML (ScriptReflectionYaml.h)
// に変換する。どちらも型ごとの ScriptFieldTraits<T> だけを使う。
//
// ScriptParam は Script.dll の中だけで使う (Engine は C ABI の export 経由でしか触らない)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "Backends/myVector2.h"
#include "Backends/myVector3.h"
#include "Scene/System/Script/ScriptModuleAPI.h"

// =======================================================================
// Script から使う値の型
// =======================================================================

struct Vector4 {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float w = 0.0f;

	constexpr Vector4() = default;
	constexpr Vector4(float nx, float ny, float nz, float nw) : x(nx), y(ny), z(nz), w(nw) {}

	constexpr bool operator==(const Vector4& other) const {
		return x == other.x && y == other.y && z == other.z && w == other.w;
	}
	constexpr bool operator!=(const Vector4& other) const { return !(*this == other); }
};

// 0..1 の RGBA。
struct ScriptColor {
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
	float a = 1.0f;

	constexpr ScriptColor() = default;
	constexpr ScriptColor(float nr, float ng, float nb, float na = 1.0f) : r(nr), g(ng), b(nb), a(na) {}

	constexpr bool operator==(const ScriptColor& other) const {
		return r == other.r && g == other.g && b == other.b && a == other.a;
	}
	constexpr bool operator!=(const ScriptColor& other) const { return !(*this == other); }
};

// 同じ Scene の Entity への参照。保存形式は Transform の Parent と同じ Entity index (0 = 無し)。
// 実行時の Entity は IScriptComponent::ResolveEntity で引く (破棄済みなら無効な Entity)。
struct ScriptEntityRef {
	uint32_t index = 0;

	constexpr ScriptEntityRef() = default;
	constexpr ScriptEntityRef(uint32_t entityIndex) : index(entityIndex) {}

	constexpr bool IsSet() const { return index != 0; }
	constexpr bool operator==(const ScriptEntityRef& other) const { return index == other.index; }
	constexpr bool operator!=(const ScriptEntityRef& other) const { return index != other.index; }
};

// 資産への参照。メモリ上は論理パス ("Asset/Texture/a.png")。
// Scene / Prefab の保存時に AssetDatabase (ISSUE-053) が {guid, path} に置き換え、
// 読み込み時に「今その GUID がある」パスへ戻すので、資産を移動・リネームしても参照は切れない。
struct ScriptAssetRef {
	std::string path;

	ScriptAssetRef() = default;
	ScriptAssetRef(const char* logicalPath) : path(logicalPath ? logicalPath : "") {}
	ScriptAssetRef(std::string logicalPath) : path(std::move(logicalPath)) {}

	bool IsSet() const { return !path.empty(); }
	bool operator==(const ScriptAssetRef& other) const { return path == other.path; }
	bool operator!=(const ScriptAssetRef& other) const { return path != other.path; }
};

// =======================================================================
// 属性
// =======================================================================

struct ScriptRange {
	float minimum = 0.0f;
	float maximum = 0.0f;
	constexpr ScriptRange(float low, float high) : minimum(low), maximum(high) {}
};

struct ScriptTooltip {
	const char* text = nullptr;
	constexpr explicit ScriptTooltip(const char* value) : text(value) {}
};

struct ScriptHeader {
	const char* text = nullptr;
	constexpr explicit ScriptHeader(const char* value) : text(value) {}
};

struct ScriptHideInInspector {};

// ScriptAssetRef の候補を Importer ("Texture" / "Model" / "Audio" / "Prefab" / "Scene" / "Material" ...) で絞る。
struct ScriptAssetType {
	const char* importer = nullptr;
	constexpr explicit ScriptAssetType(const char* value) : importer(value) {}
};

// 文字列はすべて文字列リテラル (静的寿命) を指す。
struct ScriptFieldAttributes {
	uint32_t flags = ScriptParameterFlag_None;
	float rangeMin = 0.0f;
	float rangeMax = 0.0f;
	const char* tooltip = nullptr;
	const char* header = nullptr;
	const char* assetType = nullptr;
};

inline void ScriptApplyAttribute(ScriptFieldAttributes& attributes, const ScriptRange& value){
	attributes.flags |= ScriptParameterFlag_HasRange;
	attributes.rangeMin = (std::min)(value.minimum, value.maximum);
	attributes.rangeMax = (std::max)(value.minimum, value.maximum);
}
inline void ScriptApplyAttribute(ScriptFieldAttributes& attributes, const ScriptTooltip& value){
	attributes.tooltip = value.text;
}
inline void ScriptApplyAttribute(ScriptFieldAttributes& attributes, const ScriptHeader& value){
	attributes.header = value.text;
}
inline void ScriptApplyAttribute(ScriptFieldAttributes& attributes, const ScriptHideInInspector&){
	attributes.flags |= ScriptParameterFlag_HideInInspector;
}
inline void ScriptApplyAttribute(ScriptFieldAttributes& attributes, const ScriptAssetType& value){
	attributes.assetType = value.importer;
}

template<typename... Attributes>
inline ScriptFieldAttributes ScriptMakeAttributes(const Attributes&... attributes){
	ScriptFieldAttributes result;
	(ScriptApplyAttribute(result, attributes), ...);
	return result;
}

// =======================================================================
// enum
// =======================================================================
//
//   enum class MoveMode { Walk, Run, Fly };
//   SCRIPT_ENUM(MoveMode, "Walk", "Run", "Fly")      // グローバル名前空間に置く。値は 0 からの連番
//
// 保存は名前 (Run)。読み込みは名前か整数を受け付ける。

template<typename E>
struct ScriptEnumTraits {
	static constexpr bool kDefined = false;
};

// 名前の配列を "A\0B\0C\0" へ詰める。
inline std::string ScriptPackEnumNames(const char* const* names, size_t count){
	std::string packed;
	for(size_t index = 0; index < count; ++index){
		packed += names[index] ? names[index] : "";
		packed.push_back('\0');
	}
	return packed;
}

#define SCRIPT_ENUM(EnumType, ...) \
	template<> \
	struct ScriptEnumTraits<EnumType> { \
		static constexpr bool kDefined = true; \
		static std::string_view PackedNames() { \
			static const char* const names[] = { __VA_ARGS__ }; \
			static const std::string packed = \
				ScriptPackEnumNames(names, sizeof(names) / sizeof(names[0])); \
			return std::string_view(packed.data(), packed.size()); \
		} \
	};

// 詰めた名前の一覧を扱う小さな関数。
namespace script_enum {

inline size_t Count(std::string_view packed){
	return static_cast<size_t>(std::count(packed.begin(), packed.end(), '\0'));
}

inline std::string_view NameAt(std::string_view packed, size_t index){
	size_t start = 0;
	for(size_t current = 0; start < packed.size(); ++current){
		const size_t end = packed.find('\0', start);
		const size_t stop = end == std::string_view::npos ? packed.size() : end;
		if(current == index) return packed.substr(start, stop - start);
		start = stop + 1;
	}
	return {};
}

// 名前から値。見つからなければ -1。
inline int32_t Find(std::string_view packed, std::string_view name){
	const size_t count = Count(packed);
	for(size_t index = 0; index < count; ++index){
		if(NameAt(packed, index) == name) return static_cast<int32_t>(index);
	}
	return -1;
}

} // namespace script_enum

// =======================================================================
// ScriptValue: 型付きの中間表現
// =======================================================================

struct ScriptValue {
	ScriptParameterType type = ScriptParameterType::Integer;
	int32_t intValue = 0;          // Integer / Enum
	float floatValue = 0.0f;       // Float
	bool boolValue = false;        // Boolean
	float vector[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // Vector2/3/4 / Color
	uint32_t entity = 0;           // Entity
	std::string text;              // String / Asset
	ScriptParameterType elementType = ScriptParameterType::Integer;   // Array
	std::vector<ScriptValue> elements;                                 // Array

	static ScriptValue Default(ScriptParameterType type){
		ScriptValue value;
		value.type = type;
		if(type == ScriptParameterType::Color){
			value.vector[0] = value.vector[1] = value.vector[2] = value.vector[3] = 1.0f;
		}
		return value;
	}
};

inline bool IsScriptVectorType(ScriptParameterType type){
	return type == ScriptParameterType::Vector2 || type == ScriptParameterType::Vector3 ||
		type == ScriptParameterType::Vector4 || type == ScriptParameterType::Color;
}

inline int ScriptVectorComponents(ScriptParameterType type){
	switch(type){
	case ScriptParameterType::Vector2: return 2;
	case ScriptParameterType::Vector3: return 3;
	case ScriptParameterType::Vector4: return 4;
	case ScriptParameterType::Color: return 4;
	default: return 0;
	}
}

inline bool IsScriptLegacyType(ScriptParameterType type){
	return type == ScriptParameterType::Integer || type == ScriptParameterType::Float ||
		type == ScriptParameterType::Boolean || type == ScriptParameterType::String;
}

inline const char* ScriptParameterTypeName(ScriptParameterType type){
	switch(type){
	case ScriptParameterType::Integer: return "Integer";
	case ScriptParameterType::Float: return "Float";
	case ScriptParameterType::Boolean: return "Boolean";
	case ScriptParameterType::String: return "String";
	case ScriptParameterType::Vector2: return "Vector2";
	case ScriptParameterType::Vector3: return "Vector3";
	case ScriptParameterType::Vector4: return "Vector4";
	case ScriptParameterType::Color: return "Color";
	case ScriptParameterType::Enum: return "Enum";
	case ScriptParameterType::Entity: return "Entity";
	case ScriptParameterType::Asset: return "Asset";
	case ScriptParameterType::Array: return "Array";
	default: return "Unknown";
	}
}

// =======================================================================
// ScriptFieldTraits<T>: C++ の型 ⇔ ScriptValue
// =======================================================================

template<typename T, typename Enable = void>
struct ScriptFieldTraits;   // 未対応の型はここでコンパイルエラーになる

template<>
struct ScriptFieldTraits<int> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Integer;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const int& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.intValue = field; }
	static bool Set(const ScriptValue& in, int& field){
		if(in.type != kType) return false;
		field = in.intValue;
		return true;
	}
};

template<>
struct ScriptFieldTraits<float> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Float;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const float& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.floatValue = field; }
	static bool Set(const ScriptValue& in, float& field){
		if(in.type != kType) return false;
		field = in.floatValue;
		return true;
	}
};

template<>
struct ScriptFieldTraits<bool> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Boolean;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const bool& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.boolValue = field; }
	static bool Set(const ScriptValue& in, bool& field){
		if(in.type != kType) return false;
		field = in.boolValue;
		return true;
	}
};

template<>
struct ScriptFieldTraits<std::string> {
	static constexpr ScriptParameterType kType = ScriptParameterType::String;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const std::string& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.text = field; }
	static bool Set(const ScriptValue& in, std::string& field){
		if(in.type != kType) return false;
		field = in.text;
		return true;
	}
};

template<>
struct ScriptFieldTraits<Vector2> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Vector2;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const Vector2& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.vector[0] = field.x; out.vector[1] = field.y;
	}
	static bool Set(const ScriptValue& in, Vector2& field){
		if(in.type != kType) return false;
		field.x = in.vector[0]; field.y = in.vector[1];
		return true;
	}
};

template<>
struct ScriptFieldTraits<Vector3> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Vector3;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const Vector3& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.vector[0] = field.x; out.vector[1] = field.y; out.vector[2] = field.z;
	}
	static bool Set(const ScriptValue& in, Vector3& field){
		if(in.type != kType) return false;
		field.x = in.vector[0]; field.y = in.vector[1]; field.z = in.vector[2];
		return true;
	}
};

template<>
struct ScriptFieldTraits<Vector4> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Vector4;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const Vector4& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.vector[0] = field.x; out.vector[1] = field.y; out.vector[2] = field.z; out.vector[3] = field.w;
	}
	static bool Set(const ScriptValue& in, Vector4& field){
		if(in.type != kType) return false;
		field = Vector4(in.vector[0], in.vector[1], in.vector[2], in.vector[3]);
		return true;
	}
};

template<>
struct ScriptFieldTraits<ScriptColor> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Color;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const ScriptColor& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.vector[0] = field.r; out.vector[1] = field.g; out.vector[2] = field.b; out.vector[3] = field.a;
	}
	static bool Set(const ScriptValue& in, ScriptColor& field){
		if(in.type != kType) return false;
		field = ScriptColor(in.vector[0], in.vector[1], in.vector[2], in.vector[3]);
		return true;
	}
};

template<>
struct ScriptFieldTraits<ScriptEntityRef> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Entity;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const ScriptEntityRef& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.entity = field.index; }
	static bool Set(const ScriptValue& in, ScriptEntityRef& field){
		if(in.type != kType) return false;
		field.index = in.entity;
		return true;
	}
};

template<>
struct ScriptFieldTraits<ScriptAssetRef> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Asset;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return {}; }
	static void Get(const ScriptAssetRef& field, ScriptValue& out){ out = ScriptValue::Default(kType); out.text = field.path; }
	static bool Set(const ScriptValue& in, ScriptAssetRef& field){
		if(in.type != kType) return false;
		field.path = in.text;
		return true;
	}
};

template<typename E>
struct ScriptFieldTraits<E, std::enable_if_t<std::is_enum_v<E>>> {
	static_assert(ScriptEnumTraits<E>::kDefined,
		"Script enum fields need SCRIPT_ENUM(EnumType, \"Name0\", \"Name1\", ...) at global scope.");
	static constexpr ScriptParameterType kType = ScriptParameterType::Enum;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Integer;
	static std::string_view EnumNames() { return ScriptEnumTraits<E>::PackedNames(); }
	static void Get(const E& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.intValue = static_cast<int32_t>(field);
	}
	static bool Set(const ScriptValue& in, E& field){
		if(in.type != kType) return false;
		const int32_t count = static_cast<int32_t>(script_enum::Count(EnumNames()));
		if(in.intValue < 0 || in.intValue >= count) return false;
		field = static_cast<E>(in.intValue);
		return true;
	}
};

template<typename T>
struct ScriptFieldTraits<std::vector<T>> {
	using Element = ScriptFieldTraits<T>;
	static_assert(Element::kType != ScriptParameterType::Array, "Nested arrays are not supported in script fields.");
	static constexpr ScriptParameterType kType = ScriptParameterType::Array;
	static constexpr ScriptParameterType kElementType = Element::kType;
	static std::string_view EnumNames() { return Element::EnumNames(); }
	static void Get(const std::vector<T>& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.elementType = kElementType;
		out.elements.reserve(field.size());
		for(const T& item : field){
			ScriptValue element;
			Element::Get(item, element);
			out.elements.push_back(std::move(element));
		}
	}
	static bool Set(const ScriptValue& in, std::vector<T>& field){
		if(in.type != kType || in.elementType != kElementType) return false;
		std::vector<T> result;
		result.reserve(in.elements.size());
		for(const ScriptValue& element : in.elements){
			T item{};
			if(!Element::Set(element, item)) return false;
			result.push_back(std::move(item));
		}
		field = std::move(result);
		return true;
	}
};

// std::vector<bool> は要素が proxy なので個別に扱う。
template<>
struct ScriptFieldTraits<std::vector<bool>> {
	static constexpr ScriptParameterType kType = ScriptParameterType::Array;
	static constexpr ScriptParameterType kElementType = ScriptParameterType::Boolean;
	static std::string_view EnumNames() { return {}; }
	static void Get(const std::vector<bool>& field, ScriptValue& out){
		out = ScriptValue::Default(kType);
		out.elementType = kElementType;
		for(const bool item : field){
			ScriptValue element = ScriptValue::Default(kElementType);
			element.boolValue = item;
			out.elements.push_back(std::move(element));
		}
	}
	static bool Set(const ScriptValue& in, std::vector<bool>& field){
		if(in.type != kType || in.elementType != kElementType) return false;
		std::vector<bool> result;
		for(const ScriptValue& element : in.elements){
			if(element.type != kElementType) return false;
			result.push_back(element.boolValue);
		}
		field = std::move(result);
		return true;
	}
};

// =======================================================================
// フィールド記述子
// =======================================================================

// フィールド 1 つの型と属性。get / set はフィールドそのもののアドレスを受け取る。
struct ScriptFieldDescriptor {
	const char* name = nullptr;
	ScriptParameterType type = ScriptParameterType::Integer;
	ScriptParameterType elementType = ScriptParameterType::Integer;
	ScriptFieldAttributes attributes{};
	std::string_view enumNames{};
	void (*get)(const void* field, ScriptValue& out) = nullptr;
	bool (*set)(void* field, const ScriptValue& in) = nullptr;
};

template<typename T>
inline ScriptFieldDescriptor MakeScriptFieldDescriptor(const char* name, const ScriptFieldAttributes& attributes){
	using Traits = ScriptFieldTraits<T>;
	ScriptFieldDescriptor descriptor;
	descriptor.name = name;
	descriptor.type = Traits::kType;
	descriptor.elementType = Traits::kElementType;
	descriptor.attributes = attributes;
	descriptor.enumNames = Traits::EnumNames();
	descriptor.get = [](const void* field, ScriptValue& out){
		Traits::Get(*static_cast<const T*>(field), out);
	};
	descriptor.set = [](void* field, const ScriptValue& in) -> bool {
		return Traits::Set(in, *static_cast<T*>(field));
	};
	return descriptor;
}

// Script インスタンスに束ねたフィールド (Script.dll 内部の表)。
// ptr は Script オブジェクトの中のフィールドを指す。field は型ごとの静的な記述子。
struct ScriptParam {
	std::string name;
	void* ptr = nullptr;
	const ScriptFieldDescriptor* field = nullptr;

	bool IsBound() const { return ptr && field && field->get && field->set; }
	void Read(ScriptValue& out) const { field->get(ptr, out); }
	bool Write(const ScriptValue& in) const { return field->set(ptr, in); }
};

// =======================================================================
// C ABI ブリッジ (Script.dll の export 本体。Engine の ScriptParameterData と ScriptValue の変換)
// =======================================================================

namespace script_bridge {

// GetScriptParameter / GetScriptParameterEx が返す文字列 (値の文字列) は
// 次の呼び出しまで有効 (Engine はすぐにコピーする)。そのための一時領域。
inline ScriptValue& ScratchValue(){
	thread_local ScriptValue value;
	return value;
}

inline const ScriptParam* FindParam(const std::vector<ScriptParam>& params, const char* name){
	if(!name) return nullptr;
	for(const ScriptParam& param : params){
		if(param.name == name && param.IsBound()) return &param;
	}
	return nullptr;
}

// 値の部分だけを書く (文字列は value.text を指す)。
inline void WriteValue(const ScriptValue& value, ScriptParameterData& out){
	out.type = value.type;
	switch(value.type){
	case ScriptParameterType::Integer:
	case ScriptParameterType::Enum:
		out.intValue = value.intValue;
		break;
	case ScriptParameterType::Float:
		out.floatValue = value.floatValue;
		break;
	case ScriptParameterType::Boolean:
		out.boolValue = value.boolValue ? 1 : 0;
		break;
	case ScriptParameterType::String:
	case ScriptParameterType::Asset:
		out.stringValue = value.text.c_str();
		out.stringSize = value.text.size();
		break;
	case ScriptParameterType::Vector2:
	case ScriptParameterType::Vector3:
	case ScriptParameterType::Vector4:
	case ScriptParameterType::Color:
		for(int index = 0; index < 4; ++index) out.vectorValue[index] = value.vector[index];
		break;
	case ScriptParameterType::Entity:
		out.entityValue = value.entity;
		break;
	case ScriptParameterType::Array:
		out.elementType = value.elementType;
		out.arrayCount = static_cast<uint32_t>(value.elements.size());
		break;
	default:
		break;
	}
}

inline void WriteDescriptor(const ScriptFieldDescriptor& field, ScriptParameterData& out){
	out.flags = field.attributes.flags;
	out.rangeMin = field.attributes.rangeMin;
	out.rangeMax = field.attributes.rangeMax;
	out.tooltip = field.attributes.tooltip;
	out.header = field.attributes.header;
	out.assetType = field.attributes.assetType;
	out.enumNames = field.enumNames.empty() ? nullptr : field.enumNames.data();
	out.enumNamesSize = field.enumNames.size();
	out.elementType = field.elementType;
}

// 呼び出し側の大きさ (outSize) までだけ書き込む。
inline void CopyOut(const ScriptParameterData& data, ScriptParameterData* out, size_t outSize){
	const size_t size = (std::min)(outSize, sizeof(ScriptParameterData));
	std::memcpy(out, &data, size);
}

// ScriptParameterData (Engine の編集結果) から ScriptValue を作る。expected と型が違えば false。
inline bool ReadValue(const ScriptParameterData* in, size_t inSize, ScriptParameterType expected, ScriptValue& out){
	if(!in || inSize < kScriptParameterDataLegacySize) return false;
	ScriptParameterData data{};
	std::memcpy(&data, in, (std::min)(inSize, sizeof(ScriptParameterData)));
	if(data.type != expected) return false;
	if(!IsScriptLegacyType(expected) && inSize < sizeof(ScriptParameterData)) return false;

	out = ScriptValue::Default(expected);
	switch(expected){
	case ScriptParameterType::Integer:
	case ScriptParameterType::Enum:
		out.intValue = data.intValue;
		return true;
	case ScriptParameterType::Float:
		out.floatValue = data.floatValue;
		return true;
	case ScriptParameterType::Boolean:
		out.boolValue = data.boolValue != 0;
		return true;
	case ScriptParameterType::String:
	case ScriptParameterType::Asset:
		if(!data.stringValue && data.stringSize != 0) return false;
		out.text = data.stringValue ? std::string(data.stringValue, data.stringSize) : std::string{};
		return true;
	case ScriptParameterType::Vector2:
	case ScriptParameterType::Vector3:
	case ScriptParameterType::Vector4:
	case ScriptParameterType::Color:
		for(int index = 0; index < 4; ++index) out.vector[index] = data.vectorValue[index];
		return true;
	case ScriptParameterType::Entity:
		out.entity = data.entityValue;
		return true;
	default:
		return false;   // 配列そのものは要素単位 / Resize で変える
	}
}

// ---- export の本体 ----

// 旧 GetScriptParameter: int / float / bool / string だけ。拡張型と HideInInspector は返さない
// (旧 Engine の Inspector に出さない)。stringSize まで (旧配置) しか書かない。
inline bool GetParameterLegacy(const std::vector<ScriptParam>& params, size_t index, ScriptParameterData* out){
	if(!out || index >= params.size() || !params[index].IsBound()) return false;
	const ScriptParam& param = params[index];
	if(!IsScriptLegacyType(param.field->type)) return false;
	if(param.field->attributes.flags & ScriptParameterFlag_HideInInspector) return false;

	ScriptValue& value = ScratchValue();
	param.Read(value);
	ScriptParameterData data{};
	data.name = param.name.c_str();
	WriteValue(value, data);
	CopyOut(data, out, kScriptParameterDataLegacySize);
	return true;
}

inline bool GetParameterEx(const std::vector<ScriptParam>& params, size_t index, ScriptParameterData* out, size_t outSize){
	if(!out || outSize < kScriptParameterDataLegacySize || index >= params.size() || !params[index].IsBound()) return false;
	const ScriptParam& param = params[index];

	ScriptValue& value = ScratchValue();
	param.Read(value);
	ScriptParameterData data{};
	data.name = param.name.c_str();
	WriteDescriptor(*param.field, data);
	WriteValue(value, data);
	CopyOut(data, out, outSize);
	return true;
}

inline bool GetArrayElement(const std::vector<ScriptParam>& params, size_t index, size_t element,
	ScriptParameterData* out, size_t outSize){
	if(!out || outSize < kScriptParameterDataLegacySize || index >= params.size() || !params[index].IsBound()) return false;
	const ScriptParam& param = params[index];
	if(param.field->type != ScriptParameterType::Array) return false;

	ScriptValue& value = ScratchValue();
	param.Read(value);
	if(element >= value.elements.size()) return false;

	ScriptParameterData data{};
	data.name = param.name.c_str();
	WriteDescriptor(*param.field, data);
	// 要素の値 (要素型)。配列の要素数も参考に入れておく。
	const uint32_t count = static_cast<uint32_t>(value.elements.size());
	WriteValue(value.elements[element], data);
	data.elementType = param.field->elementType;
	data.arrayCount = count;
	CopyOut(data, out, outSize);
	return true;
}

inline bool SetParameterValue(const std::vector<ScriptParam>& params, const char* name, int32_t element,
	const ScriptParameterData* in, size_t inSize){
	const ScriptParam* param = FindParam(params, name);
	if(!param) return false;

	if(element < 0){
		ScriptValue value;
		if(!ReadValue(in, inSize, param->field->type, value)) return false;
		return param->Write(value);
	}

	if(param->field->type != ScriptParameterType::Array) return false;
	ScriptValue array;
	param->Read(array);
	if(static_cast<size_t>(element) >= array.elements.size()) return false;
	ScriptValue value;
	if(!ReadValue(in, inSize, param->field->elementType, value)) return false;
	array.elements[static_cast<size_t>(element)] = std::move(value);
	return param->Write(array);
}

// 増えた要素は最後の要素の複製 (空なら既定値)。
inline bool ResizeArray(const std::vector<ScriptParam>& params, const char* name, size_t count){
	const ScriptParam* param = FindParam(params, name);
	if(!param || param->field->type != ScriptParameterType::Array) return false;
	constexpr size_t kMaxElements = 4096;
	if(count > kMaxElements) return false;

	ScriptValue array;
	param->Read(array);
	if(count < array.elements.size()){
		array.elements.resize(count);
	} else {
		while(array.elements.size() < count){
			array.elements.push_back(array.elements.empty()
				? ScriptValue::Default(param->field->elementType)
				: array.elements.back());
		}
	}
	return param->Write(array);
}

// 旧 SetScript*Parameter。型が完全に一致するフィールドにだけ書く。
inline bool SetLegacy(const std::vector<ScriptParam>& params, const char* name, const ScriptValue& value){
	const ScriptParam* param = FindParam(params, name);
	if(!param || param->field->type != value.type) return false;
	return param->Write(value);
}

} // namespace script_bridge
