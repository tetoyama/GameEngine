#pragma once

// ISSUE-069 のサンプル: 拡張したリフレクションの型・属性・Custom Inspector・Editor 拡張。
// Inspector で "Add Script" に ReflectionShowcase と入れて追加する。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

enum class ShowcaseMode {
	Idle,
	Patrol,
	Chase
};
SCRIPT_ENUM(ShowcaseMode, "Idle", "Patrol", "Chase")

class ReflectionShowcase : public IScriptComponent {

	const char* GetScriptName() const override {
		return "ReflectionShowcase";
	}

	BEGIN_SCRIPT_REFLECT(ReflectionShowcase)
		SCRIPT_REFLECT_FIELD(float, speed, 3.5f, ScriptHeader("Movement"), ScriptRange(0.0f, 20.0f), ScriptTooltip("Move speed (m/s)"))
		SCRIPT_REFLECT_FIELD(int, lives, 3, ScriptRange(0.0f, 9.0f))
		SCRIPT_REFLECT_FIELD(ShowcaseMode, mode, ShowcaseMode::Patrol, ScriptTooltip("Behaviour state"))
		SCRIPT_REFLECT_FIELD(Vector2, uvScale, Vector2(1.0f, 1.0f), ScriptHeader("Vectors"))
		SCRIPT_REFLECT_FIELD(Vector3, offset, Vector3(0.0f, 1.0f, 0.0f))
		SCRIPT_REFLECT_FIELD(Vector4, weights, Vector4(0.25f, 0.25f, 0.25f, 0.25f), ScriptRange(0.0f, 1.0f))
		SCRIPT_REFLECT_FIELD(ScriptColor, tint, ScriptColor(1.0f, 0.5f, 0.0f, 1.0f))
		SCRIPT_REFLECT_FIELD(ScriptEntityRef, target, {}, ScriptHeader("References"), ScriptTooltip("Drop an entity from the Hierarchy"))
		SCRIPT_REFLECT_FIELD(ScriptAssetRef, icon, {}, ScriptAssetType("Texture"))
		SCRIPT_REFLECT_FIELD(ScriptAssetRef, anyAsset, {})
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, waypoints, {}, ScriptHeader("Arrays"))
		SCRIPT_REFLECT_FIELD(std::vector<std::string>, tags, std::vector<std::string>({ "enemy", "flying" }))
		SCRIPT_REFLECT_FIELD(std::vector<ShowcaseMode>, modeSequence, {})
		SCRIPT_REFLECT_FIELD(int, internalCounter, 0, ScriptHideInInspector())

public:
	ReflectionShowcase() {
		SCRIPT_INSPECTOR_FIELDS();
	}

	YAML::Node Encode() override {
		YAML::Node n;
		SCRIPT_ENCODE_FIELDS(n);
		return n;
	}

	void Decode(const YAML::Node& n) override {
		SCRIPT_DECODE_FIELDS(n);
	}

	// 既定の Inspector の下にボタンと状態を足す Custom Inspector。
	bool OnInspectorGUI(ScriptEditorGUI& gui) override;

	void OnStart() override;
	void OnUpdate(float dt) override;
};
REGISTER_SCRIPT("ReflectionShowcase", ReflectionShowcase)
