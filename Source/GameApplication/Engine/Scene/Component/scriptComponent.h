// =======================================================================
//
// scriptComponent.h
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include "Interface/IComponent.h"
#include "Interface/IScriptComponent.h"
#include "System/Script/ScriptModuleAPI.h"
#include <backends/yaml-cpp/yaml.h>

#include <string>
#include <unordered_map>
#include <utility>

// Script DLLが生成したIScriptComponentの所有権を保持するコンポーネント。
// 生成・破棄・状態変換は必ず同じDLL内で完結させる。
class ScriptComponent: public IComponent {
public:
	ScriptComponent() = default;
	~ScriptComponent() override;

	ScriptComponent(const ScriptComponent&) = delete;
	ScriptComponent& operator=(const ScriptComponent&) = delete;

	ScriptComponent(ScriptComponent&& other) noexcept;
	ScriptComponent& operator=(ScriptComponent&& other) noexcept;

	YAML::Node encode() override;
	bool decode(SceneContext* context, const YAML::Node& node) override;
	void inspector(SceneContext* context) override;

	bool AddScript(const char* scriptName, SceneContext* context);

	void SetModuleAPI(const ScriptModuleAPI& moduleAPI) {
		m_moduleAPI = moduleAPI;
	}

	const ScriptModuleAPI& GetModuleAPI() const {
		return m_moduleAPI;
	}

	void DestroyAllScripts();

	std::unordered_map<std::string, IScriptComponent*> scripts;

private:
	ScriptModuleAPI m_moduleAPI{};
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<ScriptComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Scripting";
	desc.description = "Hosts Script.dll scripts. Each key is a script name; its value is that script's serialized state.";
	desc.dynamicField = sc::Any({}, "Script state written by the script's Encode (map of its reflected fields).");
	desc.dynamicKeyDescription = "script name";
}
