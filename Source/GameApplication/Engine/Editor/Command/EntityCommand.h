// =======================================================================
// 
// EntityCommand.h
// 
// =======================================================================
#pragma once

#include "ICommand.h"
#include "EntitySnapshotHelper.h"
#include "Scene/Component/entityNameComponent.h"
#include <string>
#include <vector>
#include <functional>

// -----------------------------------------------------------------------
// SetParentCommand
// D&D などで親子関係を変更するコマンド（Undo で旧親に戻す）
// -----------------------------------------------------------------------
class SetParentCommand : public ICommand {
public:
	SetParentCommand(SceneContext* context, Entity child, Entity oldParent, Entity newParent)
		: m_context(context)
		, m_child(child)
		, m_oldParent(oldParent)
		, m_newParent(newParent)
	{}

	void Execute() override {
		if (m_context) EntityCommandHelper::SetParent(m_child, m_newParent, m_context);
	}

	void Undo() override {
		if (m_context) EntityCommandHelper::SetParent(m_child, m_oldParent, m_context);
	}

	std::string GetDescription() const override { return "親子関係を変更"; }

private:
	SceneContext* m_context;
	Entity        m_child;
	Entity        m_oldParent;
	Entity        m_newParent;
};

// -----------------------------------------------------------------------
// EntityCreateCommand
// エンティティ作成コマンド（Undo で削除）
// -----------------------------------------------------------------------
class EntityCreateCommand : public ICommand {
public:
	using PostCreateCallback = std::function<void(Entity, SceneContext*)>;
	using PostUndoCallback   = std::function<void()>;

	EntityCreateCommand(SceneContext* context, Entity parentEntity = 0,
		PostCreateCallback onCreated = nullptr,
		PostUndoCallback   onUndone  = nullptr)
		: m_context(context)
		, m_parent(parentEntity)
		, m_created(0)
		, m_onCreated(onCreated)
		, m_onUndone(onUndone)
	{}

	void Execute() override {
		if (!m_context) return;

		// リドゥ時は同じ ID を再利用
		Entity e = (m_created != 0)
			? m_context->entity->CreateID(m_created)
			: m_context->entity->Create();
		m_created = e;

		YAML::Node nameNode;
		nameNode["Name"] = "Entity";
		m_context->component->CreateFromYAML("NameComponent", e, nameNode);
		m_context->component->CreateFromYAML("TransformComponent", e, YAML::Node());

		// 親子関係
		if (m_parent != 0 && m_context->entity->IsAlive(m_parent)) {
			EntityCommandHelper::SetParent(m_created, m_parent, m_context);
		}

		if (m_onCreated) m_onCreated(m_created, m_context);
	}

	void Undo() override {
		if (!m_context || m_created == 0) return;
		if (!m_context->entity->IsAlive(m_created)) return;

		// 親子関係を解除
		EntityCommandHelper::SetParent(m_created, 0, m_context);

		m_context->component->OnEntityDestroyed(m_created);
		m_context->entity->Destroy(m_created);
		if (m_onUndone) m_onUndone();
	}

	// Undo でエンティティを破棄するため、Redo スタックの生ポインタを事前クリアする
	bool ClearsRedoOnUndo() const override { return true; }

	Entity GetCreatedEntity() const { return m_created; }

	std::string GetDescription() const override { return "エンティティを作成"; }

private:
	SceneContext*      m_context;
	Entity             m_parent;
	Entity             m_created;
	PostCreateCallback m_onCreated;
	PostUndoCallback   m_onUndone;
};

// -----------------------------------------------------------------------
// EntityRecreateCommand
// 作成済みの Entity 階層 (スナップショット) を Undo で消し、Redo で作り直す。
// 作る途中で失敗しうる物は、先に作ってから CommandManager::Push で積む。
// -----------------------------------------------------------------------
class EntityRecreateCommand final : public ICommand {
public:
	EntityRecreateCommand(SceneContext* context, Entity entity, std::string description)
		: m_context(context), m_entity(entity), m_description(std::move(description)) {
		EntityCommandHelper::SnapshotRecursive(entity, context, m_snapshots);
	}

	void Execute() override {
		if(!m_context || !m_context->entity || m_context->entity->IsAlive(m_entity)) return;
		const auto restored = EntityCommandHelper::RestoreAll(m_snapshots, m_context);
		if(auto root = restored.find(m_entity.GetIndex()); root != restored.end()) m_entity = root->second;
	}

	void Undo() override {
		if(!m_context || !m_context->entity || !m_context->entity->IsAlive(m_entity)) return;
		EntityCommandHelper::DestroyRecursive(m_entity, m_context);
	}

	bool ClearsRedoOnUndo() const override { return true; }
	std::string GetDescription() const override { return m_description; }

private:
	SceneContext* m_context = nullptr;
	Entity m_entity{};
	std::string m_description;
	std::vector<EntityCommandHelper::EntitySnapshot> m_snapshots;
};

// -----------------------------------------------------------------------
// EntityDeleteCommand
// エンティティ削除コマンド（Undo で完全復元）
// 削除前に全コンポーネントを YAML でスナップショット
// -----------------------------------------------------------------------
class EntityDeleteCommand : public ICommand {
public:
	using PostDeleteCallback  = std::function<void()>;
	using PostRestoreCallback = std::function<void(Entity, SceneContext*)>;

	EntityDeleteCommand(SceneContext* context, Entity entity,
		PostDeleteCallback  onDeleted  = nullptr,
		PostRestoreCallback onRestored = nullptr)
		: m_context(context)
		, m_entity(entity)
		, m_onDeleted(onDeleted)
		, m_onRestored(onRestored)
	{
		// 削除前にエンティティ名を記録（UI ヒント用）
		auto* nameComp = context->component->GetComponent<NameComponent>(entity);
		m_entityName = nameComp ? nameComp->name : std::to_string(static_cast<uint32_t>(entity));
		// 構築時にスナップショット取得
		EntityCommandHelper::SnapshotRecursive(m_entity, m_context, m_snapshots);
	}

	void Execute() override {
		if (!m_context || !m_context->entity->IsAlive(m_entity)) return;
		EntityCommandHelper::DestroyRecursive(m_entity, m_context);
		if (m_onDeleted) m_onDeleted();
	}

	void Undo() override {
		if (!m_context || m_context->entity->IsAlive(m_entity)) return;

		auto restored = EntityCommandHelper::RestoreAll(m_snapshots, m_context);
		auto rootIt = restored.find(m_entity.GetIndex());
		if(rootIt == restored.end()) return;

		m_entity = rootIt->second;
		if (m_onRestored) m_onRestored(m_entity, m_context);
	}

	// エンティティを破棄することで、それ以前のコマンドのコンポーネントポインタを無効化する。
	// Undo スタックを事前クリアしてダングリングポインタ使用を防ぐ。
	bool ClearsUndoHistory() const override { return true; }

	std::string GetDescription() const override { return "エンティティを削除: " + m_entityName; }

private:
	SceneContext*                                    m_context;
	Entity                                           m_entity;
	std::string                                      m_entityName;
	std::vector<EntityCommandHelper::EntitySnapshot> m_snapshots;
	PostDeleteCallback                               m_onDeleted;
	PostRestoreCallback                              m_onRestored;
};

// -----------------------------------------------------------------------
// RenameCommand
// エンティティ名変更コマンド（Undo で元の名前に戻す）
// -----------------------------------------------------------------------
class RenameCommand : public ICommand {
public:
	RenameCommand(SceneContext* context, Entity entity, std::string oldName, std::string newName)
		: m_context(context)
		, m_entity(entity)
		, m_oldName(std::move(oldName))
		, m_newName(std::move(newName))
	{}

	void Execute() override {
		auto* name = _GetName();
		if (name) name->name = m_newName;
	}

	void Undo() override {
		auto* name = _GetName();
		if (name) name->name = m_oldName;
	}

	std::string GetDescription() const override { return "名前変更: " + m_oldName + " → " + m_newName; }

private:
	NameComponent* _GetName() {
		if (!m_context || !m_context->entity->IsAlive(m_entity)) return nullptr;
		return m_context->component->GetComponent<NameComponent>(m_entity);
	}

	SceneContext* m_context;
	Entity        m_entity;
	std::string   m_oldName;
	std::string   m_newName;
};

// -----------------------------------------------------------------------
// EntityDuplicateCommand
// エンティティ複製コマンド（Undo で複製エンティティを削除）
// -----------------------------------------------------------------------
class EntityDuplicateCommand : public ICommand {
public:
	using PostCallback     = std::function<void(Entity, SceneContext*)>;
	using PostUndoCallback = std::function<void()>;

	EntityDuplicateCommand(SceneContext* ctx, Entity src,
		PostCallback     onDuplicated = nullptr,
		PostUndoCallback onUndone     = nullptr)
		: m_context(ctx)
		, m_src(src)
		, m_duplicated(0)
		, m_onDuplicated(onDuplicated)
		, m_onUndone(onUndone)
	{}

	// 貼り付け: 写しておいた内容 (先頭が根) から作る。keepOutside = 同じ Scene から写したもの。
	EntityDuplicateCommand(SceneContext* ctx, std::vector<EntityCommandHelper::EntitySnapshot> source,
		bool keepOutside, PostCallback onDuplicated)
		: m_context(ctx)
		, m_source(std::move(source))
		, m_keepOutside(keepOutside)
		, m_onDuplicated(onDuplicated)
	{}

	void Execute() override {
		if (!m_context) return;

		if (m_duplicated != 0) {
			// Redo: スナップショットから新しいgenerationで復元
			auto restored = EntityCommandHelper::RestoreAll(m_snapshots, m_context);
			auto rootIt = restored.find(m_duplicated.GetIndex());
			if(rootIt == restored.end()) return;

			m_duplicated = rootIt->second;
			if (m_onDuplicated) m_onDuplicated(m_duplicated, m_context);
			return;
		}

		// 初回: 複製
		if(m_source.empty()) EntityCommandHelper::SnapshotRecursive(m_src, m_context, m_source);
		if(m_source.empty()) return;
		// 中の Entity を指す参照 (親子 / LOD / 追従) は、複製した側へ付け替わる。
		const auto created = EntityCommandHelper::RestoreAll(m_source, m_context, true, m_keepOutside);
		const auto root = created.find(m_source.front().entity.GetIndex());
		if(root == created.end()) return;
		m_duplicated = root->second;
		m_source.clear();

		// Undo/Redo 用スナップショット
		m_snapshots.clear();
		EntityCommandHelper::SnapshotRecursive(m_duplicated, m_context, m_snapshots);

		if (m_onDuplicated) m_onDuplicated(m_duplicated, m_context);
	}

	void Undo() override {
		if (!m_context || m_duplicated == 0) return;
		if (!m_context->entity->IsAlive(m_duplicated)) return;
		EntityCommandHelper::DestroyRecursive(m_duplicated, m_context);
		if (m_onUndone) m_onUndone();
	}

	// Undo でエンティティを破棄するため、Redo スタックの生ポインタを事前クリアする
	bool ClearsRedoOnUndo() const override { return true; }

	std::string GetDescription() const override { return "エンティティを複製"; }

private:
	SceneContext*                                    m_context;
	Entity                                           m_src;
	Entity                                           m_duplicated;
	std::vector<EntityCommandHelper::EntitySnapshot> m_source;
	bool                                             m_keepOutside = true;
	std::vector<EntityCommandHelper::EntitySnapshot> m_snapshots;
	PostCallback                                     m_onDuplicated;
	PostUndoCallback                                 m_onUndone;
};

// -----------------------------------------------------------------------
// EmptyParentCommand
// 選択エンティティの上に空の親エンティティを挿入するコマンド
// -----------------------------------------------------------------------
class EmptyParentCommand : public ICommand {
public:
	using PostCallback     = std::function<void(Entity, SceneContext*)>;
	using PostUndoCallback = std::function<void()>;

	EmptyParentCommand(SceneContext* ctx, Entity entity,
		PostCallback     onCreated = nullptr,
		PostUndoCallback onUndone  = nullptr)
		: m_context(ctx)
		, m_entity(entity)
		, m_entityOldParent(0)
		, m_newParent(0)
		, m_onCreated(onCreated)
		, m_onUndone(onUndone)
	{
		auto* t = ctx->component->GetComponent<TransformComponent>(entity);
		m_entityOldParent = t ? t->parent : Entity(0, 0);
	}

	void Execute() override {
		if (!m_context) return;

		if (m_newParent != 0) {
			// Redo: 同じindexを新しいgenerationで復元
			if (!m_context->entity->IsAlive(m_newParent))
				m_newParent = m_context->entity->CreateID(m_newParent);
			for (auto& [compName, node] : m_snapshot)
				m_context->component->CreateFromYAML(compName, m_newParent, node);
			EntityCommandHelper::SetParent(m_entity, m_newParent, m_context);
			if (m_onCreated) m_onCreated(m_newParent, m_context);
			return;
		}

		// 初回: 新しい空エンティティを作成
		m_newParent = m_context->entity->Create();
		YAML::Node nameNode; nameNode["Name"] = "Entity";
		m_context->component->CreateFromYAML("NameComponent", m_newParent, nameNode);
		m_context->component->CreateFromYAML("TransformComponent", m_newParent, YAML::Node());

		// 元エンティティを新親の子にする
		EntityCommandHelper::SetParent(m_entity, m_newParent, m_context);

		// Redo 用スナップショット
		const auto& idToName = m_context->component->GetComponentIDToNameMap();
		for(ComponentView component : m_context->component->GetAllComponentsOfEntitySorted(m_newParent)){
			const std::string componentName = m_context->component->GetComponentName(component);
			if(componentName.empty()) continue;
			m_snapshot.emplace_back(
				componentName,
				m_context->component->EncodeComponent(component)
			);
		}

		if (m_onCreated) m_onCreated(m_newParent, m_context);
	}

	void Undo() override {
		if (!m_context || m_newParent == 0) return;
		if (!m_context->entity->IsAlive(m_newParent)) return;

		// 元エンティティの親を元に戻す
		EntityCommandHelper::SetParent(m_entity, m_entityOldParent, m_context);

		// 新親エンティティを削除
		m_context->component->OnEntityDestroyed(m_newParent);
		m_context->entity->Destroy(m_newParent);
		if (m_onUndone) m_onUndone();
	}

	// Undo でエンティティを破棄するため、Redo スタックの生ポインタを事前クリアする
	bool ClearsRedoOnUndo() const override { return true; }

	std::string GetDescription() const override { return "空の親エンティティを作成"; }

private:
	SceneContext* m_context;
	Entity        m_entity;
	Entity        m_entityOldParent;
	Entity        m_newParent;
	std::vector<std::pair<std::string, YAML::Node>> m_snapshot;
	PostCallback  m_onCreated;
	PostUndoCallback m_onUndone;
};
