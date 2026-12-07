// =======================================================================
//
// SchemaValidation.h
//
// ComponentSchema (ComponentSchema.h) に照らして Scene / Prefab YAML を検査する (ISSUE-100)。
// 未知のComponent / フィールド、型の不一致、enum外の値、Entity参照の解決を報告する。
//
// yaml-cpp と ComponentSchema.h だけに依存する (Engine無しのスモークテストから使える)。
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

#include "Scene/Schema/ComponentSchema.h"

namespace schema {

enum class Severity {
	Error,
	Warning,
};

struct Diagnostic {
	Severity severity = Severity::Error;
	std::string code;      // unknown-component / unknown-field / type-mismatch / invalid-enum ...
	std::string message;
	std::string path;      // Entities[3].Components[1].colliders[0].type
	std::string component; // Component名 (分かる場合)
	std::string field;     // Component直下のキー (分かる場合)
	int line = 0;          // 1始まり。0 = 不明
	int column = 0;
};

struct ComponentSchemaSet {
	std::vector<ComponentDesc> components;

	const ComponentDesc* Find(const std::string& name) const {
		for(const ComponentDesc& component : components) if(component.name == name) return &component;
		return nullptr;
	}
};

struct SceneValidationResult {
	std::string file;
	std::string kind; // "scene" / "prefab" / "unknown"
	int entityCount = 0;
	int componentCount = 0;
	std::vector<Diagnostic> diagnostics;

	int ErrorCount() const;
	int WarningCount() const;
};

const char* FieldTypeName(FieldType type);
const char* SeverityName(Severity severity);
// "vector3 {x,y,z}" / "array<float>[3]" / "enum(int)" のような人向けの型表記。
std::string DescribeType(const FieldDesc& field);

// 1つの値を検査し、問題を out へ追加する。
void ValidateValue(
	const FieldDesc& field,
	const YAML::Node& value,
	const std::string& path,
	std::vector<Diagnostic>& out);

// `Component:` を含む1要素 (Scene YAMLの Components[i]) のフィールドを検査する。`Component` キーは無視する。
void ValidateComponentFields(
	const ComponentDesc& component,
	const YAML::Node& node,
	const std::string& path,
	std::vector<Diagnostic>& out);

// Scene / Prefab 文書全体を検査する。
SceneValidationResult ValidateSceneDocument(
	const ComponentSchemaSet& schemas,
	const YAML::Node& root,
	const std::string& file);

// ファイルを読んで検査する。読めない / YAMLとして壊れている場合は parse-error を返す。
SceneValidationResult ValidateSceneFile(
	const ComponentSchemaSet& schemas,
	const std::string& utf8Path);

// YAMLのGUID参照 {guid: <32 hex>, path: ...} か。
bool IsGuidReference(const YAML::Node& node);

} // namespace schema
