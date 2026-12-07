// =======================================================================
//
// EditorSelection.cpp
//
// =======================================================================
#include "EditorSelection.h"

#include <algorithm>
#include <unordered_set>

#include "Scene/scene.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/transformComponent.h"

bool EditorSelection::Contains(const SceneContext* context, Entity entity) const {
	if(!context || context != m_context || !entity) return false;
	return std::find(m_entities.begin(), m_entities.end(), entity) != m_entities.end();
}

void EditorSelection::Clear(){
	if(m_entities.empty() && !m_context && !m_active) return;
	m_entities.clear();
	m_active = {};
	m_context = nullptr;
	Bump();
}

void EditorSelection::Select(SceneContext* context, Entity entity){
	if(!context || !entity){
		Clear();
		return;
	}
	if(m_context == context && m_entities.size() == 1 && m_entities.front() == entity && m_active == entity) return;
	m_context = context;
	m_entities.assign(1, entity);
	m_active = entity;
	Bump();
}

void EditorSelection::Add(SceneContext* context, Entity entity){
	if(!context || !entity) return;
	if(m_context != context){
		Select(context, entity);
		return;
	}
	if(std::find(m_entities.begin(), m_entities.end(), entity) == m_entities.end()){
		m_entities.push_back(entity);
	}
	m_active = entity;
	Bump();
}

void EditorSelection::Remove(SceneContext* context, Entity entity){
	if(!Contains(context, entity)) return;
	m_entities.erase(std::remove(m_entities.begin(), m_entities.end(), entity), m_entities.end());
	if(m_active == entity){
		m_active = m_entities.empty() ? Entity() : m_entities.back();
	}
	if(m_entities.empty()) m_context = nullptr;
	Bump();
}

void EditorSelection::Toggle(SceneContext* context, Entity entity){
	if(Contains(context, entity)){
		Remove(context, entity);
	} else{
		Add(context, entity);
	}
}

void EditorSelection::SetMany(
	SceneContext* context,
	const std::vector<Entity>& entities,
	bool additive,
	Entity active
){
	if(!context){
		if(!additive) Clear();
		return;
	}
	if(!additive || m_context != context){
		m_entities.clear();
		m_active = {};
	}
	m_context = context;
	Entity lastGiven{};
	for(Entity entity : entities){
		if(!entity) continue;
		lastGiven = entity;
		if(std::find(m_entities.begin(), m_entities.end(), entity) == m_entities.end()){
			m_entities.push_back(entity);
		}
	}
	if(active && std::find(m_entities.begin(), m_entities.end(), active) != m_entities.end()){
		m_active = active;
	} else if(lastGiven){
		// 足した (または置き換えた) 一覧の最後を Active にする (Ctrl クリックと同じ)。
		m_active = lastGiven;
	} else if(!m_active || std::find(m_entities.begin(), m_entities.end(), m_active) == m_entities.end()){
		m_active = m_entities.empty() ? Entity() : m_entities.back();
	}
	if(m_entities.empty()) m_context = nullptr;
	Bump();
}

void EditorSelection::Prune(){
	if(!m_context){
		if(!m_entities.empty()){
			m_entities.clear();
			m_active = {};
			Bump();
		}
		return;
	}
	if(!m_context->entity){
		Clear();
		return;
	}
	const std::size_t before = m_entities.size();
	EntityRegistry* registry = m_context->entity;
	m_entities.erase(
		std::remove_if(m_entities.begin(), m_entities.end(), [registry](Entity entity){
			return !registry->IsAlive(entity);
		}),
		m_entities.end()
	);
	if(m_entities.size() == before) return;
	if(std::find(m_entities.begin(), m_entities.end(), m_active) == m_entities.end()){
		m_active = m_entities.empty() ? Entity() : m_entities.back();
	}
	if(m_entities.empty()) m_context = nullptr;
	Bump();
}

void EditorSelection::OnSceneDestroyed(const SceneContext* context){
	if(context && context == m_context) Clear();
}

std::vector<Entity> EditorSelection::TopLevelEntities() const {
	std::vector<Entity> result;
	if(!m_context || !m_context->component) return result;
	// 親参照の generation が古い場合でも判定できるよう index で比べる (Scene 内で生存 index は一意)。
	std::unordered_set<uint32_t> selected;
	for(Entity entity : m_entities) selected.insert(entity.GetIndex());
	ComponentRegistry* registry = m_context->component;
	for(Entity entity : m_entities){
		bool ancestorSelected = false;
		const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		Entity parent = transform ? transform->parent : Entity();
		// 親の循環があっても止まるよう、たどる段数に上限を設ける。
		for(int depth = 0; parent && depth < 1024; ++depth){
			if(selected.contains(parent.GetIndex())){
				ancestorSelected = true;
				break;
			}
			const TransformComponent* parentTransform = registry->GetComponent<TransformComponent>(parent);
			parent = parentTransform ? parentTransform->parent : Entity();
		}
		if(!ancestorSelected) result.push_back(entity);
	}
	return result;
}
