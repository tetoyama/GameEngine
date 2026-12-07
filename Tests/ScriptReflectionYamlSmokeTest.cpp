// =======================================================================
//
// ScriptReflectionYamlSmokeTest.cpp
//
// ISSUE-069: 拡張したリフレクションを持つ Script の保存・読み込み・ホットリロード (yaml-cpp を使う)。
//   1. 保存 → 読み込み: SCRIPT_REFLECT_FIELD (全型 + 属性) の Script を Encode → YAML テキスト →
//      Load → 新しいインスタンスへ Decode して全フィールドが一致 (Script.dll の Serialize / Deserialize
//      export と同じ手順 = ホットリロードの状態引き継ぎ)
//   2. YAML の形: Vector は {x, y, z}、Color は {r, g, b, a}、enum は名前、Entity は index、Asset はパス
//   3. Scene ファイルの資産参照: AssetReferences が Script の Asset フィールドを {guid, path} にし、
//      読み込み時に (移動後の) 今のパスへ戻す。未解決の {guid, path} も path で読める
//   4. 旧形式 (int / float / bool / string のスカラー) と、壊れた値があっても他のフィールドは読める
//   5. Inspector の表 (GetParams) と C ABI ブリッジ、従来の SetParam
//   6. Custom Inspector (OnInspectorGUI + ScriptEditorGUI) と Editor 拡張の登録 (SCRIPT_MENU_ITEM / SCRIPT_EDITOR_WINDOW)
//
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test ScriptReflectionYamlSmokeTest
//
// smoke: sources Source/GameApplication/Engine/Assets/AssetPack.cpp Source/GameApplication/Engine/Assets/AssetFileSystem.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetDependencies.cpp Source/GameApplication/Engine/Assets/AssetMeta.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetReferences.cpp
//
// =======================================================================
#include "Scene/Interface/IScriptComponent.h"
#include "Assets/AssetReferences.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

enum class PatrolMode { Idle, Patrol, Chase };
SCRIPT_ENUM(PatrolMode, "Idle", "Patrol", "Chase")

namespace {

int g_inspectorCalls = 0;

class ReflectionTestScript : public IScriptComponent {
	const char* GetScriptName() const override { return "ReflectionTestScript"; }

	BEGIN_SCRIPT_REFLECT(ReflectionTestScript)
		SCRIPT_REFLECT_FIELD(float, speed, 3.5f, ScriptHeader("Movement"), ScriptRange(0.0f, 20.0f), ScriptTooltip("m/s"))
		SCRIPT_REFLECT_FIELD(int, lives, 3)
		SCRIPT_REFLECT_FIELD(bool, alive, true)
		SCRIPT_REFLECT_FIELD(std::string, title, "Hello")
		SCRIPT_REFLECT_FIELD(PatrolMode, mode, PatrolMode::Patrol)
		SCRIPT_REFLECT_FIELD(Vector2, uv, Vector2(1.0f, 1.0f))
		SCRIPT_REFLECT_FIELD(Vector3, offset, Vector3(0.0f, 1.0f, 0.0f))
		SCRIPT_REFLECT_FIELD(Vector4, weights, Vector4(0.25f, 0.25f, 0.25f, 0.25f))
		SCRIPT_REFLECT_FIELD(ScriptColor, tint, ScriptColor(1.0f, 0.5f, 0.0f, 1.0f))
		SCRIPT_REFLECT_FIELD(ScriptEntityRef, target, {})
		SCRIPT_REFLECT_FIELD(ScriptAssetRef, icon, {}, ScriptAssetType("Texture"))
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, waypoints, {})
		SCRIPT_REFLECT_FIELD(std::vector<std::string>, tags, std::vector<std::string>({ "enemy", "flying" }))
		SCRIPT_REFLECT_FIELD(std::vector<PatrolMode>, modes, {})
		SCRIPT_REFLECT_FIELD(std::vector<ScriptAssetRef>, sounds, {})
		SCRIPT_REFLECT_FIELD(int, counter, 0, ScriptHideInInspector())

public:
	ReflectionTestScript() { SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override {
		YAML::Node n;
		SCRIPT_ENCODE_FIELDS(n);
		return n;
	}

	void Decode(const YAML::Node& n) override {
		SCRIPT_DECODE_FIELDS(n);
	}

	bool OnInspectorGUI(ScriptEditorGUI& gui) override {
		++g_inspectorCalls;
		gui.DrawDefaultInspector();
		gui.Separator("Tools");
		if(gui.Button("Add Waypoint")) waypoints.push_back(offset);
		gui.DragFloat3("Offset", offset);
		return true;
	}
};

// Script.dll の SerializeScriptState / DeserializeScriptState と同じ手順。
std::string Serialize(IScriptComponent& script){
	YAML::Emitter emitter;
	emitter << script.Encode();
	CHECK(emitter.good());
	return emitter.c_str();
}

void Deserialize(IScriptComponent& script, const std::string& text){
	const YAML::Node node = text.empty() ? YAML::Node{} : YAML::Load(text);
	script.Decode(node);
}

bool Near(float a, float b){ return std::fabs(a - b) <= 1e-5f; }

void Modify(ReflectionTestScript& script){
	script.speed = 12.25f;
	script.lives = 7;
	script.alive = false;
	script.title = "Changed: with colon";
	script.mode = PatrolMode::Chase;
	script.uv = Vector2(2.0f, 3.0f);
	script.offset = Vector3(-1.0f, 4.5f, 9.0f);
	script.weights = Vector4(0.1f, 0.2f, 0.3f, 0.4f);
	script.tint = ScriptColor(0.2f, 0.4f, 0.6f, 0.8f);
	script.target = ScriptEntityRef(42);
	script.icon = "Asset/Texture/icon.png";
	script.waypoints = { Vector3(1, 2, 3), Vector3(4, 5, 6) };
	script.tags = { "boss" };
	script.modes = { PatrolMode::Idle, PatrolMode::Chase };
	script.sounds = { ScriptAssetRef("Asset/Sound/a.wav"), ScriptAssetRef() };
	script.counter = 99;
}

void CheckEqual(const ReflectionTestScript& a, const ReflectionTestScript& b){
	CHECK(Near(a.speed, b.speed));
	CHECK(a.lives == b.lives);
	CHECK(a.alive == b.alive);
	CHECK(a.title == b.title);
	CHECK(a.mode == b.mode);
	CHECK(a.uv == b.uv);
	CHECK(Near(a.offset.x, b.offset.x) && Near(a.offset.y, b.offset.y) && Near(a.offset.z, b.offset.z));
	CHECK(a.weights == b.weights);
	CHECK(a.tint == b.tint);
	CHECK(a.target == b.target);
	CHECK(a.icon == b.icon);
	CHECK(a.waypoints.size() == b.waypoints.size());
	for(size_t index = 0; index < a.waypoints.size(); ++index){
		CHECK(Near(a.waypoints[index].x, b.waypoints[index].x) && Near(a.waypoints[index].z, b.waypoints[index].z));
	}
	CHECK(a.tags == b.tags);
	CHECK(a.modes == b.modes);
	CHECK(a.sounds == b.sounds);
	CHECK(a.counter == b.counter);
}

// ------------------------------------------------------------------ 1 / 2. 保存 → 読み込み

void TestRoundTrip(){
	ReflectionTestScript original;
	Modify(original);
	const std::string text = Serialize(original);

	// YAML の形。
	const YAML::Node node = YAML::Load(text);
	CHECK(node["speed"].IsScalar() && Near(node["speed"].as<float>(), 12.25f));
	CHECK(node["lives"].as<int>() == 7);
	CHECK(node["alive"].as<bool>() == false);
	CHECK(node["mode"].as<std::string>() == "Chase");
	CHECK(node["offset"].IsMap() && Near(node["offset"]["z"].as<float>(), 9.0f));
	CHECK(node["uv"].IsMap() && node["uv"].size() == 2);
	CHECK(node["weights"]["w"] && Near(node["weights"]["w"].as<float>(), 0.4f));
	CHECK(node["tint"].IsMap() && Near(node["tint"]["a"].as<float>(), 0.8f));
	CHECK(node["target"].as<uint32_t>() == 42);
	CHECK(node["icon"].as<std::string>() == "Asset/Texture/icon.png");
	CHECK(node["waypoints"].IsSequence() && node["waypoints"].size() == 2 && node["waypoints"][1]["y"].as<float>() == 5.0f);
	CHECK(node["modes"][1].as<std::string>() == "Chase");
	CHECK(node["sounds"].size() == 2);
	CHECK(node["counter"].as<int>() == 99);   // HideInInspector も保存する

	// 新しいインスタンス (ホットリロード後の DLL が作るもの) へ読み込む。
	ReflectionTestScript restored;
	CHECK(restored.speed == 3.5f && restored.tags.size() == 2);
	Deserialize(restored, text);
	CheckEqual(original, restored);

	// もう一周しても同じテキスト。
	CHECK(Serialize(restored) == text);
}

// ------------------------------------------------------------------ 3. Scene ファイルの GUID 参照

void TestSceneAssetReferences(){
	const assets::AssetGuid iconGuid = assets::AssetGuid::FromSeed("Asset/Texture/icon.png");
	const assets::AssetGuid soundGuid = assets::AssetGuid::FromSeed("Asset/Sound/a.wav");

	ReflectionTestScript original;
	Modify(original);

	// Scene 文書: Entities > Components > ScriptComponent > ReflectionTestScript > フィールド
	YAML::Node scene;
	YAML::Node entity;
	YAML::Node component;
	component["Component"] = "ScriptComponent";
	component["ReflectionTestScript"] = YAML::Load(Serialize(original));
	entity["Components"].push_back(component);
	scene["Entities"].push_back(entity);

	const assets::ReferenceStats encoded = assets::EncodeAssetReferences(scene["Entities"],
		[&](std::string_view path) -> std::optional<assets::AssetGuid> {
			if(path == "Asset/Texture/icon.png") return iconGuid;
			if(path == "Asset/Sound/a.wav") return soundGuid;
			return std::nullopt;
		});
	CHECK(encoded.converted == 2);

	// ファイルに書いて読み直す。
	YAML::Emitter emitter;
	emitter << scene;
	YAML::Node loaded = YAML::Load(emitter.c_str());
	YAML::Node scriptNode = loaded["Entities"][0]["Components"][0]["ReflectionTestScript"];
	CHECK(assets::IsAssetReference(scriptNode["icon"]));
	CHECK(assets::ReferenceGuid(scriptNode["icon"]) == iconGuid);
	CHECK(assets::IsAssetReference(scriptNode["sounds"][0]));

	// 未解決のまま (AssetDatabase が無い) でも保存時のパスで読める。
	{
		ReflectionTestScript unresolved;
		YAML::Emitter copy;
		copy << scriptNode;
		Deserialize(unresolved, copy.c_str());
		CHECK(unresolved.icon.path == "Asset/Texture/icon.png");
		CHECK(unresolved.sounds.size() == 2 && unresolved.sounds[0].path == "Asset/Sound/a.wav");
	}

	// 資産を移動した後: GUID から今のパスへ戻る。
	const assets::ReferenceStats resolved = assets::ResolveAssetReferences(loaded,
		[&](const assets::AssetGuid& guid) -> std::optional<std::string> {
			if(guid == iconGuid) return std::string("Asset/Texture/UI/icon_moved.png");
			if(guid == soundGuid) return std::string("Asset/Sound/a.wav");
			return std::nullopt;
		});
	CHECK(resolved.resolved == 2 && resolved.moved == 1);

	ReflectionTestScript restored;
	YAML::Emitter resolvedText;
	resolvedText << loaded["Entities"][0]["Components"][0]["ReflectionTestScript"];
	Deserialize(restored, resolvedText.c_str());
	CHECK(restored.icon.path == "Asset/Texture/UI/icon_moved.png");
	CHECK(restored.sounds[0].path == "Asset/Sound/a.wav");
	CHECK(restored.mode == PatrolMode::Chase && restored.target.index == 42);
}

// ------------------------------------------------------------------ 4. 旧形式と壊れた値

void TestLegacyAndBrokenValues(){
	// 旧 Script (int / float / bool / string だけ) が保存した形。
	ReflectionTestScript legacy;
	Deserialize(legacy, "speed: 8\nlives: 2\nalive: false\ntitle: Old\n");
	CHECK(Near(legacy.speed, 8.0f) && legacy.lives == 2 && !legacy.alive && legacy.title == "Old");
	CHECK(legacy.mode == PatrolMode::Patrol);   // 無いフィールドは既定値のまま

	// 壊れた値のフィールドだけ読み飛ばす。enum は整数も読める。配列表記の Vector も読める。
	ReflectionTestScript broken;
	Deserialize(broken,
		"speed: fast\n"
		"lives: 5\n"
		"mode: 2\n"
		"offset: [7, 8, 9]\n"
		"tint: [0.5, 0.5, 0.5, 1]\n"
		"weights: notavector\n"
		"modes: [Idle, Fly]\n"
		"target: 3\n");
	CHECK(Near(broken.speed, 3.5f));
	CHECK(broken.lives == 5);
	CHECK(broken.mode == PatrolMode::Chase);
	CHECK(Near(broken.offset.x, 7.0f) && Near(broken.offset.z, 9.0f));
	CHECK(Near(broken.tint.r, 0.5f) && Near(broken.tint.a, 1.0f));
	CHECK(Near(broken.weights.x, 0.25f));
	CHECK(broken.modes.empty());               // 不明な名前 (Fly) を含む配列は読まない
	CHECK(broken.target.index == 3);

	// 範囲外の enum 整数は読まない。
	ReflectionTestScript outOfRange;
	Deserialize(outOfRange, "mode: 9\n");
	CHECK(outOfRange.mode == PatrolMode::Patrol);
}

// ------------------------------------------------------------------ 5. Inspector の表と C ABI

void TestParams(){
	ReflectionTestScript script;
	auto& params = script.GetParams();
	CHECK(params.size() == 16);
	CHECK(params[0].name == "speed" && params[0].field->attributes.header != nullptr);
	CHECK(params[15].name == "counter" && (params[15].field->attributes.flags & ScriptParameterFlag_HideInInspector));

	// 2 つ目のインスタンスでフィールドの表は増えない (静的な登録は 1 回)。
	ReflectionTestScript second;
	CHECK(ReflectionTestScript::GetMetaStatic().size() == 16);
	CHECK(second.GetParams()[6].ptr == &second.offset);

	ScriptParameterData data{};
	CHECK(script_bridge::GetParameterEx(params, 6, &data, sizeof(data)));
	CHECK(data.type == ScriptParameterType::Vector3 && Near(data.vectorValue[1], 1.0f));
	data.vectorValue[1] = 2.0f;
	CHECK(script_bridge::SetParameterValue(params, "offset", -1, &data, sizeof(data)));
	CHECK(Near(script.offset.y, 2.0f));
	CHECK(Near(second.offset.y, 1.0f));

	CHECK(script_bridge::ResizeArray(params, "waypoints", 2));
	CHECK(script.waypoints.size() == 2);

	// 従来の SetParam (int / float / bool / string)。
	script.SetParam("lives", ParamValue(11));
	script.SetParam("title", ParamValue(std::string("Set")));
	script.SetParam("lives", ParamValue(1.5f));   // 型違いは無視
	CHECK(script.lives == 11 && script.title == "Set");
}

// ------------------------------------------------------------------ 6. Custom Inspector と Editor 拡張

struct FakeGui {
	int defaultInspector = 0;
	int separators = 0;
	int buttons = 0;
	int drags = 0;
	int logs = 0;
	bool pressButton = false;
	std::string lastLog;
};

ScriptEditorGUIAPI MakeFakeGui(FakeGui& fake){
	ScriptEditorGUIAPI api;
	api.owner = &fake;
	api.text = [](void*, const char*){};
	api.textDisabled = [](void*, const char*){};
	api.separator = [](void* owner, const char*){ ++static_cast<FakeGui*>(owner)->separators; };
	api.sameLine = [](void*){};
	api.button = [](void* owner, const char*) -> uint8_t {
		FakeGui* gui = static_cast<FakeGui*>(owner);
		++gui->buttons;
		return gui->pressButton ? 1 : 0;
	};
	api.checkbox = [](void*, const char*, uint8_t*) -> uint8_t { return 0; };
	api.dragFloat = [](void* owner, const char*, float* value, int32_t components, float, float, float) -> uint8_t {
		++static_cast<FakeGui*>(owner)->drags;
		if(components == 3) value[0] = 100.0f;
		return 1;
	};
	api.dragInt = [](void*, const char*, int32_t*, float, int32_t, int32_t) -> uint8_t { return 0; };
	api.colorEdit = [](void*, const char*, float*) -> uint8_t { return 0; };
	api.inputText = [](void*, const char*, char*, size_t) -> uint8_t { return 0; };
	api.treeNode = [](void*, const char*) -> uint8_t { return 0; };
	api.treePop = [](void*){};
	api.drawDefaultInspector = [](void* owner){ ++static_cast<FakeGui*>(owner)->defaultInspector; };
	api.drawField = [](void*, const char*) -> uint8_t { return 0; };
	api.log = [](void* owner, const char* text){
		FakeGui* gui = static_cast<FakeGui*>(owner);
		++gui->logs;
		gui->lastLog = text;
	};
	api.tooltip = [](void*, const char*){};
	return api;
}

void MenuCallback(ScriptEditorContext& context){ context.gui.Log("menu"); }
void WindowCallback(ScriptEditorContext& context){ context.gui.Log(context.scene ? "scene" : "window"); }

} // namespace

SCRIPT_MENU_ITEM("Tests/Menu", MenuCallback)
SCRIPT_MENU_ITEM("Tests/Menu", MenuCallback)          // 同じ path は 1 件
SCRIPT_EDITOR_WINDOW("Test Window", WindowCallback)

namespace {

void TestEditorExtension(){
	ReflectionTestScript script;
	FakeGui fake;
	const ScriptEditorGUIAPI api = MakeFakeGui(fake);
	CHECK(api.IsValid());

	ScriptEditorGUI gui(&api);
	CHECK(script.DrawInspectorGUI(gui));
	CHECK(g_inspectorCalls == 1 && fake.defaultInspector == 1 && fake.separators == 1 && fake.buttons == 1);
	CHECK(script.waypoints.empty());
	CHECK(Near(script.offset.x, 100.0f));   // DragFloat3 が Script のフィールドを直接書く

	fake.pressButton = true;
	CHECK(script.DrawInspectorGUI(gui));
	CHECK(script.waypoints.size() == 1);

	// 関数の欠けた表は無効 (何も呼ばない)。
	ScriptEditorGUIAPI incomplete = api;
	incomplete.tooltip = nullptr;
	ScriptEditorGUI invalid(&incomplete);
	CHECK(!invalid.IsValid() && !invalid.Button("x"));

	const auto& items = ScriptEditorRegistry::Instance().Items();
	CHECK(items.size() == 2);
	CHECK(items[0].path == "Tests/Menu" && items[0].kind == ScriptEditorItemKind::MenuItem);
	CHECK(items[1].path == "Test Window" && items[1].kind == ScriptEditorItemKind::Window);
	ScriptEditorContext context{ gui, nullptr };
	items[0].callback(context);
	CHECK(fake.lastLog == "menu");
	items[1].callback(context);
	CHECK(fake.lastLog == "window");
}

} // namespace

int main(){
	TestRoundTrip();
	TestSceneAssetReferences();
	TestLegacyAndBrokenValues();
	TestParams();
	TestEditorExtension();
	std::printf("ScriptReflectionYamlSmokeTest: OK\n");
	return 0;
}
