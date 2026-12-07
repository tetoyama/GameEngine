// =======================================================================
// 
// PrefabComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include <string>

// プレファブからインスタンス化されたエンティティのルートに付与されるコンポーネント
// ソースファイルパスとインスタンス化時の YAML スナップショットを保持する
// プレファブ上書き保存や差分検出に利用する
class PrefabComponent : public IComponent {
public:
	std::string filePath;    // ソースプレファブファイルのパス
	// std::string sourceYaml;  // インスタンス化時の YAML スナップショット（差分検出用）

	YAML::Node encode() override {
		YAML::Node node;
		node["FilePath"] = filePath;
		// node["SourceYaml"] = sourceYaml;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		if (node["FilePath"])   filePath   = node["FilePath"].as<std::string>();
		// if (node["SourceYaml"]) sourceYaml = node["SourceYaml"].as<std::string>();
		return true;
	}

	void inspector(SceneContext* context) override {
		ImGui::Text("Prefab:");
		ImGui::SameLine();
		ImGui::TextWrapped("%s", filePath.empty() ? "(none)" : filePath.c_str());
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PrefabComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Core";
	desc.description = "Root of a prefab instance; remembers the source prefab.";
	desc.Add({
		sc::AssetRef("FilePath", "prefab", "Source prefab file."),
	});
}
