// =======================================================================
//
// ComponentSchemaCatalog.h
//
// COMPONENT_LIST の全Componentについて ComponentDesc を組み立てる (ISSUE-100)。
//
//   1. REFLECT_FIELD があれば FieldInfo から自動導出する。
//   2. DescribeComponentSchema(schema::Tag<T>, desc) があれば呼ぶ (宣言 / 補足)。
//   3. 既定値のComponentを encode し、出力されたキーがすべて記述済みで型が合うかを検査する。
//      記述漏れは Inferred のフィールドとして推定で補い、問題 (Problems) に記録する。
//      宣言済みで既定値のencodeに出ないフィールドは Conditional() / Legacy() が無ければ問題とする。
//      問題が1つでもあれば --export-schema は失敗の終了コードを返す。
//
// =======================================================================
#pragma once

#include <vector>

#include "Scene/Schema/SchemaValidation.h"

namespace schema {

struct ComponentSchemaCatalog {
	ComponentSchemaSet set;
	// 往復検査の問題 (code: undescribed-field / default-type-mismatch / missing-default-field / unknown-annotation)。
	std::vector<Diagnostic> problems;

	bool IsComplete(const std::string& componentName) const {
		for(const Diagnostic& problem : problems) if(problem.component == componentName) return false;
		return true;
	}
};

// 初回呼び出しで組み立て、以後は同じものを返す (Main Thread から呼ぶ)。
const ComponentSchemaCatalog& GetComponentSchemaCatalog();

} // namespace schema
