// =======================================================================
//
// ComponentYamlChangeCommand.h
//
// 既存のコンポーネントへ YAML (encode 結果) を decode し直して値を変えるコマンド (ISSUE-055)。
// Inspector の複数オブジェクト一括編集で使う。Undo は変更前の YAML を decode し直す。
// Component は毎回 Entity と型 ID から引くので、ポインタを持ち越さない。
//
// =======================================================================
#pragma once

#include "ICommand.h"
#include "Entity/Entity.h"
#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"

#include <yaml-cpp/yaml.h>

#include <string>

class ComponentYamlChangeCommand : public ICommand {
public:
	ComponentYamlChangeCommand(
		SceneContext* context,
		Entity entity,
		ComponentTypeID typeID,
		const YAML::Node& before,
		const YAML::Node& after
	)
		: m_context(context)
		, m_entity(entity)
		, m_typeID(typeID)
		// YAML::Node は写しても中身を共有し、代入すると共有先まで書き換わる。履歴は自分の複製を持つ。
		, m_before(YAML::Clone(before))
		, m_after(YAML::Clone(after))
	{}

	void Execute() override { Apply(m_after); }
	void Undo() override { Apply(m_before); }

	std::string GetDescription() const override {
		return m_context && m_context->component
			? "プロパティを変更: " + m_context->component->GetComponentName(m_typeID)
			: "プロパティを変更";
	}

private:
	void Apply(const YAML::Node& node){
		if(!m_context || !m_context->entity || !m_context->component) return;
		if(!m_context->entity->IsAlive(m_entity)) return;
		const ComponentView component = m_context->component->GetComponentByID(m_entity, m_typeID);
		if(!component) return;
		m_context->component->DecodeComponent(m_typeID, component.data, node);
	}

	SceneContext* m_context = nullptr;
	Entity m_entity{};
	ComponentTypeID m_typeID = INVALID_COMPONENT_TYPE_ID;
	YAML::Node m_before;
	YAML::Node m_after;
};
