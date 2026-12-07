// =======================================================================
//
// SchemaExport.h
//
// Component / System の記述を JSON Schema・JSON・Markdown にする (ISSUE-100)。
//
//   --export-schema <dir> が書くファイル (Docs/Reference にコミットする):
//     components.schema.json  Component ごとの JSON Schema ($defs/<Component名>, $defs/component で判別)
//     scene.schema.json       Scene / Prefab 文書の JSON Schema (components.schema.json を参照)
//     systems.json            SystemTask の domain / phase / reads / writes / 依存辺
//     Components.md           Component リファレンス
//     Systems.md              System リファレンス
//
// Automation (schema.components / schema.systems / schema.validateScene) も同じ関数を使う。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "Backends/llama/vendor/nlohmann/json.hpp"
#include "Scene/Schema/ComponentSchemaCatalog.h"

class SceneManager;
struct SceneContext;

namespace schema {

using Json = nlohmann::json;

// 1 Component の記述 (Automation 用の素直な形。JSON Schema ではない)。
Json ComponentDescriptorJson(const ComponentDesc& component, const ComponentSchemaCatalog& catalog);
// 全Componentの記述と往復検査の問題。
Json ComponentDescriptorsJson(const ComponentSchemaCatalog& catalog);

Json ComponentsJsonSchema(const ComponentSchemaCatalog& catalog);
Json SceneJsonSchema();

// SystemIntrospection の出力を決定的な順序に並べ替えたもの。Scene が無ければ {"error": ...}。
Json SystemsJson(SceneContext* context);
// アクティブSceneのうち名前順で最初のもの (無ければ nullptr)。
SceneContext* FirstActiveSceneContext(SceneManager* scenes);

std::string ComponentsMarkdown(const ComponentSchemaCatalog& catalog);
std::string SystemsMarkdown(const Json& systems);

Json DiagnosticJson(const Diagnostic& diagnostic);
Json ValidationResultJson(const SceneValidationResult& result);

// ファイルはそのまま、ディレクトリは再帰的に *.scene / *.prefab と `Entities:` を持つ *.yaml を集める (パス順)。
std::vector<std::filesystem::path> CollectSceneFiles(const std::filesystem::path& fileOrDirectory);
// 各入力を検査して {files: [...], fileCount, errors, warnings} を返す。
Json ValidateSceneFilesJson(const std::vector<std::filesystem::path>& inputs);
// 表示用のパス (カレントディレクトリ配下なら相対、区切りは '/')。
std::string DisplayPath(const std::filesystem::path& path);

// dir へ全ファイルを書く。成功時 written に書いたファイル名。
bool ExportSchemaFiles(
	const std::filesystem::path& directory,
	SceneContext* context,
	std::vector<std::string>* written,
	std::string* error);

} // namespace schema
