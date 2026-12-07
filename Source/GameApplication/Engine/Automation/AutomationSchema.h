// =======================================================================
//
// AutomationSchema.h
//
// Automation メソッドの params / result を記述する JSON Schema の小さな実装 (ISSUE-098)。
// Engine 側の params 検証と rpc.discover の記述子生成に使う。nlohmann::json 以外に依存しない
// (Tests/AutomationSchemaSmokeTest.cpp が単体でコンパイルする)。
//
// 対応するキーワード (draft 2020-12 の部分集合):
//   type (文字列 or 配列: object / array / string / number / integer / boolean / null),
//   properties, required, additionalProperties (bool or schema), items, minItems, maxItems,
//   enum, const, minimum, maximum, exclusiveMinimum, exclusiveMaximum, minLength, anyOf, oneOf
// description / title / default / examples は注釈として無視する。
// 未対応のキーワードは検証では無視する (記述子にはそのまま出る)。
//
// "$ref": "#/$defs/<name>" は ExpandRefs で共有定義へ展開する。$ref と並べたキー (description など) は
// 展開結果へ上書きし、properties / required だけは足し合わせる。MCP クライアントには展開済みの Schema だけを渡す。
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

#include "Backends/llama/vendor/nlohmann/json.hpp"

namespace automation::schema {

using Json = nlohmann::json;

// value が schema に合うか調べる。合えば空、合わなければ最初の違反を "params.id: expected integer" の形で返す。
// path はエラー文の先頭 (通常 "params")。
std::string Validate(const Json& schema, const Json& value, const std::string& path = "params");

// "$ref": "#/$defs/<name>" を defs の中身へ置き換えた Schema を返す (再帰)。
// 解決できない参照・循環は problems に追加し、その位置は {} (何でも可) にする。
Json ExpandRefs(const Json& schema, const Json& defs, std::vector<std::string>* problems);

// params 用の正規化: type が無ければ object、object で additionalProperties が無ければ false、
// properties が無ければ {}。未知のパラメータ (綴り間違い) を -32602 で弾くため。
Json NormalizeParamsSchema(Json schema);

} // namespace automation::schema
