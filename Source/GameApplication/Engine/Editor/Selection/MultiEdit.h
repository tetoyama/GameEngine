// =======================================================================
//
// MultiEdit.h
//
// 複数選択の一括編集 (ISSUE-055)。選択中の全 Entity の同じプロパティを 1 つの値にし、
// 1 回の Undo で戻せる 1 つのコマンドとして実行する。
//
// - Transform は TransformChangeCommand (既存の編集経路) でまとめる。
// - それ以外のコンポーネントは encode した YAML の葉を書き換えて decode し直す。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include <yaml-cpp/yaml.h>

class EditorService;

namespace MultiEdit {

enum class TransformField { Position, RotationEuler, Scale };

// axis: 0..2 のその軸だけを value にする。-1 なら 3 軸とも value。
// RotationEuler は度。変更した Entity 数を返す。
std::size_t SetTransformField(EditorService* editor, TransformField field, int axis, float value);

// YAML の位置。Map のキー、または Sequence の添字。
struct PathElement {
	std::string key;
	int index = -1;
};
using YamlPath = std::vector<PathElement>;

std::string PathToString(const YamlPath& path);

// 選択中の全 Entity について、componentName の encode 結果の path の葉を scalarValue にして decode し直す。
// path が無い Entity は飛ばす。変更した Entity 数を返す。
std::size_t SetComponentValue(
	EditorService* editor,
	const std::string& componentName,
	const YamlPath& path,
	const std::string& scalarValue
);

// 選択中の全 Entity に共通するコンポーネント名 (Inspector 表示順)。
std::vector<std::string> CommonComponentNames(EditorService* editor);

// 選択中の各 Entity の path の値 (encode 結果の文字列)。無い Entity は空文字列。
std::vector<std::string> ReadComponentValues(
	EditorService* editor,
	const std::string& componentName,
	const YamlPath& path
);

// path をたどった先 (無ければ Null)。
YAML::Node Navigate(const YAML::Node& root, const YamlPath& path);

} // namespace MultiEdit
