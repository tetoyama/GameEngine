// =======================================================================
//
// ComponentSchema.h
//
// Componentの保存形式 (Scene / Prefab YAML) を宣言的に記述する型 (ISSUE-100)。
//
//   - REFLECT_FIELD を使うComponentは FieldInfo から自動で導出する (ComponentSchemaCatalog.cpp)。
//   - 手書き encode / decode のComponentは、Operations の隣に
//       void DescribeComponentSchema(schema::Tag<T>, schema::ComponentDesc& desc)
//     を定義してフィールドを宣言する (ADLで見つかる。T と同じ名前空間に置く)。
//     REFLECT のComponentも同じ関数で説明・範囲・追加キーを補える。
//   - 宣言はYAML形式を変えない。Catalog が既定値のComponentを encode し、
//     出力された全キーが宣言済みで型が一致することを検査する (往復検査)。
//
// このヘッダーは軽量に保つ (Component / Operations ヘッダーからincludeされる)。
//
// =======================================================================
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <backends/yaml-cpp/yaml.h>

namespace schema {

// YAMLでの値の形。
enum class FieldType {
	Float,      // 数値スカラー
	Int,        // 符号付き整数スカラー
	UInt,       // 非負整数スカラー
	Bool,       // true / false
	String,     // 任意の文字列スカラー
	Vector,     // dimension個のfloat。layout が Map なら {x, y, z, w}、Sequence なら [a, b, ...]
	Quaternion, // [x, y, z, w] の回転 (layout 指定可)
	Color,      // dimension個 (3 = RGB, 4 = RGBA) のfloat。layout 指定可
	Matrix4x4,  // [[4 floats] x 4] の行列
	Enum,       // enumValues のどれか (整数コード、または文字列名)
	EntityRef,  // 保存されたEntity ID (0 = 参照なし)。Prefabでは LocalID
	AssetRef,   // 資産パス文字列、または GUID参照 {guid, path}
	Array,      // items 型の要素列 (dimension > 0 なら固定長)
	Object,     // fields を持つmap
	Map,        // 任意キー -> items 型 の辞書
	Any,        // 形を問わない
};

enum class VectorLayout {
	Map,      // {x: 0, y: 0, z: 0}
	Sequence, // [0, 0, 0]
};

struct EnumValue {
	std::string value; // YAMLに書かれる値 ("0", "Hinge")
	std::string label; // 意味 (Box, Sphere ...)。空なら value と同じ
};

struct FieldDesc {
	std::string key;
	FieldType type = FieldType::Any;
	std::string description;

	int dimension = 0;                         // Vector / Color / Quaternion の成分数、Array の固定長
	VectorLayout layout = VectorLayout::Map;
	std::vector<EnumValue> enumValues;         // Enum
	bool enumIsInteger = true;                 // Enum: 整数コードで保存されるか
	std::optional<double> minimum;
	std::optional<double> maximum;
	std::string units;                         // "m", "s", "deg", "rad" ...
	std::string assetKind;                     // AssetRef: "texture", "model", "audio" ...
	bool editorOnly = false;                   // Editor状態 (実行時の挙動に影響しない)
	bool runtimeState = false;                 // 実行時に上書きされる値 (保存されるが入力としては無意味)
	bool conditional = false;                  // 条件付きで出力される (既定値のencodeでは出ない)
	bool legacy = false;                       // decode だけが受け付ける旧キー (encodeは出さない)
	std::vector<std::string> aliases;          // decode が受け付ける別名

	std::vector<FieldDesc> fields;             // Object: メンバー。Array / Map で items が Object のときはそちらに入れる
	bool additionalFields = false;             // Object: 未宣言キーを許す
	std::shared_ptr<const FieldDesc> items;    // Array / Map の要素型

	YAML::Node defaultValue;                   // 既定値 (Catalog が往復検査で埋める)。未定義なら null

	// ---- 修飾 (チェーンで書く) ----
	FieldDesc& Describe(std::string text){ description = std::move(text); return *this; }
	FieldDesc& Range(double lo, double hi){ minimum = lo; maximum = hi; return *this; }
	FieldDesc& Min(double lo){ minimum = lo; return *this; }
	FieldDesc& Max(double hi){ maximum = hi; return *this; }
	FieldDesc& Units(std::string text){ units = std::move(text); return *this; }
	FieldDesc& EditorOnly(){ editorOnly = true; return *this; }
	FieldDesc& RuntimeState(){ runtimeState = true; return *this; }
	FieldDesc& Conditional(){ conditional = true; return *this; }
	FieldDesc& Legacy(){ legacy = true; conditional = true; return *this; }
	FieldDesc& Alias(std::string name){ aliases.push_back(std::move(name)); return *this; }
	FieldDesc& Seq(){ layout = VectorLayout::Sequence; return *this; }
	FieldDesc& Length(int count){ dimension = count; return *this; }
	FieldDesc& OpenFields(){ additionalFields = true; return *this; }
	FieldDesc& Kind(std::string kind){ assetKind = std::move(kind); return *this; }
	// REFLECT の std::string をアセット参照として記述し直す (FormatVersion 2 では {guid, path} で保存される)。
	FieldDesc& AsAsset(std::string kind){ type = FieldType::AssetRef; assetKind = std::move(kind); return *this; }
};

// ---- フィールド生成ヘルパー ----
inline FieldDesc MakeField(std::string key, FieldType type, std::string description = {}){
	FieldDesc field;
	field.key = std::move(key);
	field.type = type;
	field.description = std::move(description);
	return field;
}

inline FieldDesc Float(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::Float, std::move(description)); }
inline FieldDesc Int(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::Int, std::move(description)); }
inline FieldDesc UInt(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::UInt, std::move(description)); }
inline FieldDesc Bool(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::Bool, std::move(description)); }
inline FieldDesc String(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::String, std::move(description)); }
inline FieldDesc Any(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::Any, std::move(description)); }
inline FieldDesc Matrix4x4(std::string key, std::string description = {}){ return MakeField(std::move(key), FieldType::Matrix4x4, std::move(description)); }

// {x, y[, z[, w]]} 形式 (myVector2 / myVector3 / XMFLOAT3 / XMFLOAT4 のYAML変換)。
inline FieldDesc Vector(std::string key, int dimension, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Vector, std::move(description));
	field.dimension = dimension;
	return field;
}
inline FieldDesc Vec2(std::string key, std::string description = {}){ return Vector(std::move(key), 2, std::move(description)); }
inline FieldDesc Vec3(std::string key, std::string description = {}){ return Vector(std::move(key), 3, std::move(description)); }
inline FieldDesc Vec4(std::string key, std::string description = {}){ return Vector(std::move(key), 4, std::move(description)); }

inline FieldDesc Quaternion(std::string key, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Quaternion, std::move(description));
	field.dimension = 4;
	field.layout = VectorLayout::Sequence;
	return field;
}

inline FieldDesc Color(std::string key, int channels, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Color, std::move(description));
	field.dimension = channels;
	return field;
}

inline FieldDesc EntityRef(std::string key, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::EntityRef, std::move(description));
	field.minimum = 0;
	return field;
}

inline FieldDesc AssetRef(std::string key, std::string assetKind, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::AssetRef, std::move(description));
	field.assetKind = std::move(assetKind);
	return field;
}

// 整数コードのenum。values は {"0", "Box"} の組。
inline FieldDesc IntEnum(std::string key, std::vector<EnumValue> values, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Enum, std::move(description));
	field.enumValues = std::move(values);
	field.enumIsInteger = true;
	return field;
}

// 文字列名のenum。
inline FieldDesc NameEnum(std::string key, std::vector<std::string> names, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Enum, std::move(description));
	for(std::string& name : names) field.enumValues.push_back({ std::move(name), {} });
	field.enumIsInteger = false;
	return field;
}

// 要素型 item の列 (keyは空でよい)。
inline FieldDesc Array(std::string key, FieldDesc item, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Array, std::move(description));
	field.items = std::make_shared<const FieldDesc>(std::move(item));
	return field;
}

// 固定長のfloat列 ([a, b, c])。
inline FieldDesc FloatArray(std::string key, int length, std::string description = {}){
	FieldDesc field = Array(std::move(key), Float({}), std::move(description));
	field.dimension = length;
	return field;
}

inline FieldDesc Object(std::string key, std::vector<FieldDesc> members, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Object, std::move(description));
	field.fields = std::move(members);
	return field;
}

// 任意キー -> item の辞書。
inline FieldDesc Map(std::string key, FieldDesc item, std::string description = {}){
	FieldDesc field = MakeField(std::move(key), FieldType::Map, std::move(description));
	field.items = std::make_shared<const FieldDesc>(std::move(item));
	return field;
}

// 名前なしの要素型 (Array / Map の items 用)。
inline FieldDesc Item(FieldType type){ return MakeField({}, type); }
inline FieldDesc ItemObject(std::vector<FieldDesc> members){ return Object({}, std::move(members)); }

// ---- Component単位 ----
enum class FieldSource {
	Declared,  // DescribeComponentSchema で宣言
	Reflected, // REFLECT_FIELD から自動導出
	Inferred,  // どちらにも無く、往復検査の出力から推定 (= 記述漏れ)
};

struct ComponentDesc {
	std::string name;         // Scene YAMLの `Component:` に書く登録名
	std::string description;
	std::string category;
	std::vector<FieldDesc> fields;
	std::vector<FieldSource> fieldSources; // fields と同じ並び
	// 宣言されていないキーを受け付ける場合の値の型 (ScriptComponent のスクリプト名など)。
	std::optional<FieldDesc> dynamicField;
	std::string dynamicKeyDescription;
	bool hasDescriptor = false; // DescribeComponentSchema がある
	bool reflected = false;     // REFLECT_FIELD を持つ

	FieldDesc& Add(FieldDesc field, FieldSource source = FieldSource::Declared){
		fields.push_back(std::move(field));
		fieldSources.push_back(source);
		return fields.back();
	}

	void Add(std::vector<FieldDesc> list){
		for(FieldDesc& field : list) Add(std::move(field));
	}

	FieldDesc* Find(const std::string& key){
		for(FieldDesc& field : fields) if(field.key == key) return &field;
		return nullptr;
	}

	const FieldDesc* Find(const std::string& key) const {
		for(const FieldDesc& field : fields) if(field.key == key) return &field;
		return nullptr;
	}

	// 自動導出済み (REFLECT) のフィールドへ説明などを付ける。
	// キーが無ければ unknownAnnotations に記録し (Catalog がエラーにする)、捨て場を返す。
	FieldDesc& Annotate(const std::string& key, std::string text = {}){
		FieldDesc* field = Find(key);
		if(!field){
			unknownAnnotations.push_back(key);
			discarded = FieldDesc{};
			return discarded;
		}
		if(!text.empty()) field->description = std::move(text);
		return *field;
	}

	std::vector<std::string> unknownAnnotations;

private:
	FieldDesc discarded;
};

// DescribeComponentSchema の第1引数。ADLで T の名前空間から探させるための型。
template<typename T>
struct Tag {};

} // namespace schema
