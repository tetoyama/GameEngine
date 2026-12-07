// =======================================================================
//
// ScriptReflectionSmokeTest.cpp
//
// ISSUE-069: Script フィールドのリフレクション拡張 (yaml-cpp を使わない部分。CI の core smoke に入る)。
//   1. C ABI の互換: ScriptParameterData の旧配置 (stringSize まで) が変わらない / 旧 export は
//      拡張型と HideInInspector を返さず、旧配置の大きさより後ろに書かない
//   2. GetScriptParameterEx: 全型の値と属性 (Range / Tooltip / Header / HideInInspector / AssetType / enum 名)。
//      outSize までしか書かない
//   3. SetScriptParameterValue: 全型の書き込み、型違い・範囲外 enum の拒否
//   4. 配列: 要素の読み書き、Resize (増やすと最後の要素の複製、空からは既定値)、std::vector<bool>
//   5. 状態の引き継ぎ: 別インスタンスへ ScriptValue 経由で全フィールドを写して一致 (ホットリロードと同じ順序)
//
// YAML での保存・読み込み・ホットリロード・Scene ファイルの GUID 参照は ScriptReflectionYamlSmokeTest。
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test ScriptReflectionSmokeTest
//
// =======================================================================
#include "Scene/Interface/ScriptReflection.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

enum class TestMode { Idle, Walk, Run };
SCRIPT_ENUM(TestMode, "Idle", "Walk", "Run")

namespace {

struct Fields {
	int count = 3;
	float speed = 2.5f;
	bool enabled = true;
	std::string label = "hello";
	Vector2 uv = Vector2(1.0f, 2.0f);
	Vector3 offset = Vector3(1.0f, 2.0f, 3.0f);
	Vector4 weights = Vector4(0.1f, 0.2f, 0.3f, 0.4f);
	ScriptColor tint = ScriptColor(1.0f, 0.5f, 0.25f, 1.0f);
	TestMode mode = TestMode::Walk;
	ScriptEntityRef target = ScriptEntityRef(7);
	ScriptAssetRef icon = "Asset/Texture/icon.png";
	std::vector<Vector3> points = { Vector3(0, 0, 0), Vector3(1, 0, 0) };
	std::vector<std::string> tags = { "a", "b" };
	std::vector<TestMode> modes = { TestMode::Run };
	std::vector<bool> flags = { true, false };
	int hidden = 9;
};

struct Table {
	std::vector<ScriptFieldDescriptor> descriptors;
	std::vector<ScriptParam> params;
};

template<typename T>
void Add(Table& table, const char* name, const ScriptFieldAttributes& attributes = {}){
	table.descriptors.push_back(MakeScriptFieldDescriptor<T>(name, attributes));
}

// SCRIPT_REFLECT_FIELD と同じ記述子を作り、インスタンスへ束ねる。
Table MakeTable(Fields& fields){
	Table table;
	table.descriptors.reserve(16);
	Add<int>(table, "count", ScriptMakeAttributes(ScriptRange(10.0f, 0.0f), ScriptHeader("Stats")));
	Add<float>(table, "speed", ScriptMakeAttributes(ScriptRange(0.0f, 20.0f), ScriptTooltip("m/s")));
	Add<bool>(table, "enabled");
	Add<std::string>(table, "label");
	Add<Vector2>(table, "uv");
	Add<Vector3>(table, "offset");
	Add<Vector4>(table, "weights");
	Add<ScriptColor>(table, "tint");
	Add<TestMode>(table, "mode");
	Add<ScriptEntityRef>(table, "target");
	Add<ScriptAssetRef>(table, "icon", ScriptMakeAttributes(ScriptAssetType("Texture")));
	Add<std::vector<Vector3>>(table, "points");
	Add<std::vector<std::string>>(table, "tags");
	Add<std::vector<TestMode>>(table, "modes");
	Add<std::vector<bool>>(table, "flags");
	Add<int>(table, "hidden", ScriptMakeAttributes(ScriptHideInInspector()));

	void* addresses[] = {
		&fields.count, &fields.speed, &fields.enabled, &fields.label, &fields.uv, &fields.offset,
		&fields.weights, &fields.tint, &fields.mode, &fields.target, &fields.icon, &fields.points,
		&fields.tags, &fields.modes, &fields.flags, &fields.hidden
	};
	CHECK(sizeof(addresses) / sizeof(addresses[0]) == table.descriptors.size());
	for(size_t index = 0; index < table.descriptors.size(); ++index){
		table.params.push_back(ScriptParam{ table.descriptors[index].name, addresses[index], &table.descriptors[index] });
	}
	return table;
}

size_t IndexOf(const Table& table, const char* name){
	for(size_t index = 0; index < table.params.size(); ++index){
		if(table.params[index].name == name) return index;
	}
	CHECK(false);
	return 0;
}

bool Near(float a, float b){ return std::fabs(a - b) <= 1e-5f; }

ScriptParameterData Get(const Table& table, const char* name){
	ScriptParameterData data{};
	CHECK(script_bridge::GetParameterEx(table.params, IndexOf(table, name), &data, sizeof(data)));
	CHECK(std::strcmp(data.name, name) == 0);
	return data;
}

bool Set(const Table& table, const char* name, const ScriptParameterData& data, int32_t element = -1){
	return script_bridge::SetParameterValue(table.params, name, element, &data, sizeof(data));
}

// ------------------------------------------------------------------ 1. ABI

void TestLegacyLayout(){
	static_assert(sizeof(void*) == 8, "x64 only");
	static_assert(kScriptParameterDataLegacySize == 40);
	static_assert(offsetof(ScriptParameterData, type) == 8);
	static_assert(offsetof(ScriptParameterData, intValue) == 12);
	static_assert(offsetof(ScriptParameterData, floatValue) == 16);
	static_assert(offsetof(ScriptParameterData, boolValue) == 20);
	static_assert(offsetof(ScriptParameterData, stringValue) == 24);
	static_assert(offsetof(ScriptParameterData, stringSize) == 32);
	// 既存の enum 値は変えない。
	static_assert(static_cast<int>(ScriptParameterType::Integer) == 0);
	static_assert(static_cast<int>(ScriptParameterType::Float) == 1);
	static_assert(static_cast<int>(ScriptParameterType::Boolean) == 2);
	static_assert(static_cast<int>(ScriptParameterType::String) == 3);

	Fields fields;
	Table table = MakeTable(fields);

	// 旧 export: 旧配置の大きさだけ書く。拡張部分は呼び出し側の値のまま。
	ScriptParameterData legacy{};
	legacy.entityValue = 0xDEADBEEFu;
	legacy.flags = 0xABCDu;
	CHECK(script_bridge::GetParameterLegacy(table.params, IndexOf(table, "speed"), &legacy));
	CHECK(legacy.type == ScriptParameterType::Float && Near(legacy.floatValue, 2.5f));
	CHECK(legacy.entityValue == 0xDEADBEEFu && legacy.flags == 0xABCDu);

	CHECK(script_bridge::GetParameterLegacy(table.params, IndexOf(table, "label"), &legacy));
	CHECK(legacy.type == ScriptParameterType::String);
	CHECK(std::string(legacy.stringValue, legacy.stringSize) == "hello");

	// 拡張型と HideInInspector は旧 Engine に見せない。
	CHECK(!script_bridge::GetParameterLegacy(table.params, IndexOf(table, "offset"), &legacy));
	CHECK(!script_bridge::GetParameterLegacy(table.params, IndexOf(table, "points"), &legacy));
	CHECK(!script_bridge::GetParameterLegacy(table.params, IndexOf(table, "hidden"), &legacy));
	CHECK(!script_bridge::GetParameterLegacy(table.params, 999, &legacy));

	// 旧配置の大きさしか持たない呼び出し側 (outSize = 40) には後ろを書かない。
	unsigned char buffer[sizeof(ScriptParameterData) + 16];
	std::memset(buffer, 0xCD, sizeof(buffer));
	CHECK(script_bridge::GetParameterEx(table.params, IndexOf(table, "offset"),
		reinterpret_cast<ScriptParameterData*>(buffer), kScriptParameterDataLegacySize));
	for(size_t index = kScriptParameterDataLegacySize; index < sizeof(buffer); ++index) CHECK(buffer[index] == 0xCD);
	CHECK(!script_bridge::GetParameterEx(table.params, 0, reinterpret_cast<ScriptParameterData*>(buffer), 16));

	// 旧 setter: 型が完全に一致するときだけ。
	ScriptValue value = ScriptValue::Default(ScriptParameterType::Integer);
	value.intValue = 42;
	CHECK(script_bridge::SetLegacy(table.params, "count", value));
	CHECK(fields.count == 42);
	CHECK(!script_bridge::SetLegacy(table.params, "speed", value));
	CHECK(!script_bridge::SetLegacy(table.params, "missing", value));
}

// ------------------------------------------------------------------ 2. 読み出しと属性

void TestGetAll(){
	Fields fields;
	Table table = MakeTable(fields);

	ScriptParameterData count = Get(table, "count");
	CHECK(count.type == ScriptParameterType::Integer && count.intValue == 3);
	CHECK(count.flags & ScriptParameterFlag_HasRange);
	CHECK(Near(count.rangeMin, 0.0f) && Near(count.rangeMax, 10.0f));   // 逆順に書いても min <= max
	CHECK(count.header && std::string(count.header) == "Stats");

	ScriptParameterData speed = Get(table, "speed");
	CHECK(speed.type == ScriptParameterType::Float && Near(speed.floatValue, 2.5f));
	CHECK(speed.tooltip && std::string(speed.tooltip) == "m/s");
	CHECK(speed.header == nullptr);

	CHECK(Get(table, "enabled").boolValue == 1);

	ScriptParameterData uv = Get(table, "uv");
	CHECK(uv.type == ScriptParameterType::Vector2 && Near(uv.vectorValue[0], 1.0f) && Near(uv.vectorValue[1], 2.0f));
	ScriptParameterData offset = Get(table, "offset");
	CHECK(offset.type == ScriptParameterType::Vector3 && Near(offset.vectorValue[2], 3.0f));
	ScriptParameterData weights = Get(table, "weights");
	CHECK(weights.type == ScriptParameterType::Vector4 && Near(weights.vectorValue[3], 0.4f));
	ScriptParameterData tint = Get(table, "tint");
	CHECK(tint.type == ScriptParameterType::Color && Near(tint.vectorValue[1], 0.5f) && Near(tint.vectorValue[3], 1.0f));

	ScriptParameterData mode = Get(table, "mode");
	CHECK(mode.type == ScriptParameterType::Enum && mode.intValue == 1);
	CHECK(mode.enumNames && mode.enumNamesSize == std::strlen("Idle") + std::strlen("Walk") + std::strlen("Run") + 3);
	const std::string_view names(mode.enumNames, mode.enumNamesSize);
	CHECK(script_enum::Count(names) == 3);
	CHECK(script_enum::NameAt(names, 2) == "Run");
	CHECK(script_enum::Find(names, "Walk") == 1);
	CHECK(script_enum::Find(names, "Fly") == -1);

	ScriptParameterData target = Get(table, "target");
	CHECK(target.type == ScriptParameterType::Entity && target.entityValue == 7);

	ScriptParameterData icon = Get(table, "icon");
	CHECK(icon.type == ScriptParameterType::Asset);
	CHECK(std::string(icon.stringValue, icon.stringSize) == "Asset/Texture/icon.png");
	CHECK(icon.assetType && std::string(icon.assetType) == "Texture");

	ScriptParameterData points = Get(table, "points");
	CHECK(points.type == ScriptParameterType::Array && points.elementType == ScriptParameterType::Vector3 && points.arrayCount == 2);
	ScriptParameterData modes = Get(table, "modes");
	CHECK(modes.elementType == ScriptParameterType::Enum && modes.enumNamesSize > 0);

	ScriptParameterData hidden = Get(table, "hidden");
	CHECK(hidden.flags & ScriptParameterFlag_HideInInspector);
	CHECK(hidden.intValue == 9);
}

// ------------------------------------------------------------------ 3. 書き込み

void TestSet(){
	Fields fields;
	Table table = MakeTable(fields);

	ScriptParameterData data = Get(table, "offset");
	data.vectorValue[0] = -4.0f;
	CHECK(Set(table, "offset", data));
	CHECK(Near(fields.offset.x, -4.0f) && Near(fields.offset.z, 3.0f));

	data = Get(table, "tint");
	data.vectorValue[3] = 0.5f;
	CHECK(Set(table, "tint", data));
	CHECK(Near(fields.tint.a, 0.5f));

	data = Get(table, "weights");
	data.vectorValue[1] = 0.9f;
	CHECK(Set(table, "weights", data));
	CHECK(Near(fields.weights.y, 0.9f));

	data = Get(table, "uv");
	data.vectorValue[1] = 8.0f;
	CHECK(Set(table, "uv", data));
	CHECK(Near(fields.uv.y, 8.0f));

	data = Get(table, "mode");
	data.intValue = 2;
	CHECK(Set(table, "mode", data));
	CHECK(fields.mode == TestMode::Run);
	data.intValue = 3;   // 範囲外
	CHECK(!Set(table, "mode", data));
	CHECK(fields.mode == TestMode::Run);

	data = Get(table, "target");
	data.entityValue = 12;
	CHECK(Set(table, "target", data));
	CHECK(fields.target.index == 12);

	const std::string newPath = "Asset/Texture/other.png";
	data = Get(table, "icon");
	data.stringValue = newPath.c_str();
	data.stringSize = newPath.size();
	CHECK(Set(table, "icon", data));
	CHECK(fields.icon.path == newPath);

	// 型違いは書かない。
	data = Get(table, "speed");
	data.type = ScriptParameterType::Integer;
	CHECK(!Set(table, "speed", data));
	// 拡張型を旧配置の大きさで渡されたら拒否 (値が読めない)。
	data = Get(table, "offset");
	CHECK(!script_bridge::SetParameterValue(table.params, "offset", -1, &data, kScriptParameterDataLegacySize));
	// 配列そのものは要素単位でしか変えない。
	data = Get(table, "points");
	CHECK(!Set(table, "points", data));
	CHECK(!Set(table, "missing", data));
}

// ------------------------------------------------------------------ 4. 配列

void TestArrays(){
	Fields fields;
	Table table = MakeTable(fields);
	const size_t points = IndexOf(table, "points");

	ScriptParameterData element{};
	CHECK(script_bridge::GetArrayElement(table.params, points, 1, &element, sizeof(element)));
	CHECK(element.type == ScriptParameterType::Vector3 && Near(element.vectorValue[0], 1.0f));
	CHECK(element.arrayCount == 2);
	CHECK(!script_bridge::GetArrayElement(table.params, points, 2, &element, sizeof(element)));
	CHECK(!script_bridge::GetArrayElement(table.params, IndexOf(table, "speed"), 0, &element, sizeof(element)));

	element.vectorValue[1] = 5.0f;
	CHECK(Set(table, "points", element, 1));
	CHECK(Near(fields.points[1].y, 5.0f));
	CHECK(!Set(table, "points", element, 2));

	// 増やすと最後の要素の複製。
	CHECK(script_bridge::ResizeArray(table.params, "points", 4));
	CHECK(fields.points.size() == 4);
	CHECK(Near(fields.points[3].x, 1.0f) && Near(fields.points[3].y, 5.0f));
	CHECK(script_bridge::ResizeArray(table.params, "points", 1));
	CHECK(fields.points.size() == 1);
	CHECK(script_bridge::ResizeArray(table.params, "points", 0));
	CHECK(fields.points.empty());
	CHECK(script_bridge::ResizeArray(table.params, "points", 1));
	CHECK(fields.points.size() == 1 && Near(fields.points[0].x, 0.0f));
	CHECK(!script_bridge::ResizeArray(table.params, "points", 100000));
	CHECK(!script_bridge::ResizeArray(table.params, "speed", 1));

	// 文字列の配列。
	const size_t tags = IndexOf(table, "tags");
	CHECK(script_bridge::GetArrayElement(table.params, tags, 1, &element, sizeof(element)));
	CHECK(element.type == ScriptParameterType::String && std::string(element.stringValue, element.stringSize) == "b");
	const std::string text = "boss";
	element.stringValue = text.c_str();
	element.stringSize = text.size();
	CHECK(Set(table, "tags", element, 0));
	CHECK(fields.tags[0] == "boss" && fields.tags[1] == "b");

	// enum の配列。範囲外は拒否。
	const size_t modes = IndexOf(table, "modes");
	CHECK(script_bridge::GetArrayElement(table.params, modes, 0, &element, sizeof(element)));
	CHECK(element.type == ScriptParameterType::Enum && element.intValue == 2);
	element.intValue = 0;
	CHECK(Set(table, "modes", element, 0));
	CHECK(fields.modes[0] == TestMode::Idle);
	element.intValue = 5;
	CHECK(!Set(table, "modes", element, 0));
	CHECK(fields.modes[0] == TestMode::Idle);

	// std::vector<bool>。
	const size_t flags = IndexOf(table, "flags");
	CHECK(script_bridge::GetArrayElement(table.params, flags, 1, &element, sizeof(element)));
	CHECK(element.type == ScriptParameterType::Boolean && element.boolValue == 0);
	element.boolValue = 1;
	CHECK(Set(table, "flags", element, 1));
	CHECK(fields.flags[1]);
	CHECK(script_bridge::ResizeArray(table.params, "flags", 3));
	CHECK(fields.flags.size() == 3 && fields.flags[2]);
}

// ------------------------------------------------------------------ 5. 状態の引き継ぎ

void TestTransfer(){
	Fields source;
	source.count = 11;
	source.speed = 7.25f;
	source.enabled = false;
	source.label = "moved";
	source.offset = Vector3(9, 8, 7);
	source.tint = ScriptColor(0.1f, 0.2f, 0.3f, 0.4f);
	source.mode = TestMode::Idle;
	source.target = ScriptEntityRef(33);
	source.icon = "Asset/Texture/b.png";
	source.points = { Vector3(1, 1, 1), Vector3(2, 2, 2), Vector3(3, 3, 3) };
	source.tags = {};
	source.flags = { false };
	source.hidden = 1234;
	Table from = MakeTable(source);

	Fields destination;
	Table to = MakeTable(destination);
	for(size_t index = 0; index < from.params.size(); ++index){
		ScriptValue value;
		from.params[index].Read(value);
		CHECK(to.params[index].Write(value));
	}

	CHECK(destination.count == 11 && Near(destination.speed, 7.25f) && !destination.enabled);
	CHECK(destination.label == "moved");
	CHECK(Near(destination.offset.x, 9.0f) && Near(destination.offset.z, 7.0f));
	CHECK(destination.tint == source.tint);
	CHECK(destination.mode == TestMode::Idle);
	CHECK(destination.target == source.target);
	CHECK(destination.icon == source.icon);
	CHECK(destination.points.size() == 3 && Near(destination.points[2].y, 3.0f));
	CHECK(destination.tags.empty());
	CHECK(destination.flags.size() == 1 && !destination.flags[0]);
	CHECK(destination.hidden == 1234);
}

} // namespace

int main(){
	TestLegacyLayout();
	TestGetAll();
	TestSet();
	TestArrays();
	TestTransfer();
	std::printf("ScriptReflectionSmokeTest: OK\n");
	return 0;
}
