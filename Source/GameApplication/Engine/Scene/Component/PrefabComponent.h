// =======================================================================
//
// PrefabComponent.h
//
// =======================================================================
#pragma once
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include "Storage/ComponentStorageStrategy.h"
#include <string>

// プレファブインスタンスのルートに付与されるコンポーネント (ISSUE-056)。
// ソース Prefab のパスだけを持つ。Override はソースの展開結果との差分として
// 保存時 / Inspector 表示時に求める (Scene ファイルには差分だけが書かれる)。
// Inspector の Component 一覧には出さず、Inspector 上部の Prefab パネルで操作する。
class PrefabComponent : public IComponent {
public:
	std::string filePath;    // ソースプレファブファイルのパス
	// ソースが読めなかったインスタンスの保存内容 (PrefabInstance ブロック)。
	// 次の保存でそのまま書き戻し、Override を失わない。
	YAML::Node unresolved;

	YAML::Node encode() override {
		YAML::Node node;
		node["FilePath"] = filePath;
		if(unresolved && unresolved.IsMap()) node["Unresolved"] = YAML::Clone(unresolved);
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if (node["FilePath"])   filePath   = node["FilePath"].as<std::string>();
		if (node["Unresolved"] && node["Unresolved"].IsMap()) unresolved = YAML::Clone(node["Unresolved"]);
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
		ImGui::Text("Prefab:");
		ImGui::SameLine();
		ImGui::TextWrapped("%s", filePath.empty() ? "(none)" : filePath.c_str());
	}
};

// プレファブインスタンスの子 (と Prefab 編集モードで開いた Prefab の Entity) に付与されるコンポーネント (ISSUE-056)。
// Id はソース Prefab の展開後 ID ("1"、入れ子の中なら "3/1")。
// 対応するインスタンスのルートは、親をたどって最初に見つかる PrefabComponent を持つ Entity。
class PrefabLinkComponent : public IComponent {
public:
	std::string id;

	YAML::Node encode() override {
		YAML::Node node;
		node["Id"] = id;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		(void)context;
		if(node["Id"]) id = node["Id"].as<std::string>();
		return true;
	}

	void inspector(SceneContext* context) override {
		(void)context;
	}
};

namespace ECSStorage {
// Component 一覧 / Add Component には出さない (Inspector の Prefab パネルで扱う)。
template<>
struct IsEntityHeaderComponent<PrefabComponent>: std::true_type {};
template<>
struct IsEntityHeaderComponent<PrefabLinkComponent>: std::true_type {};
} // namespace ECSStorage
