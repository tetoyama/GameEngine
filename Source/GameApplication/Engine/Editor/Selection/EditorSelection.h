// =======================================================================
//
// EditorSelection.h
//
// エディタの選択集合 (ISSUE-055)。選択は 1 つの Scene の中だけで持つ。
// 別 Scene の Entity を選ぶと、それまでの選択は解除される。
// `Active` は Inspector やギズモの基準になる Entity (最後に選んだもの)。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <vector>

#include "Entity/Entity.h"

struct SceneContext;

class EditorSelection {
public:
	SceneContext* Context() const { return m_context; }
	Entity Active() const { return m_active; }
	const std::vector<Entity>& Entities() const { return m_entities; }
	std::size_t Count() const { return m_entities.size(); }
	bool Empty() const { return m_entities.empty() || !m_context; }
	bool IsMulti() const { return m_entities.size() > 1; }

	bool Contains(const SceneContext* context, Entity entity) const;

	void Clear();
	// 選択をこの 1 つに置き換える。entity が 0 なら Clear と同じ。
	void Select(SceneContext* context, Entity entity);
	// 追加する (既にあれば Active にするだけ)。
	void Add(SceneContext* context, Entity entity);
	void Remove(SceneContext* context, Entity entity);
	// Ctrl クリック: あれば外し、無ければ足す。
	void Toggle(SceneContext* context, Entity entity);
	// 一覧で置き換える (additive なら足す)。active は一覧に含まれていれば Active になる。
	void SetMany(SceneContext* context, const std::vector<Entity>& entities, bool additive, Entity active = Entity());

	// 破棄された Entity を外す。毎 Frame 呼ぶ。
	void Prune();
	// Scene が終了するとき。その Scene の選択なら全て解除する。
	void OnSceneDestroyed(const SceneContext* context);

	// 祖先も選択されている Entity を除いた一覧 (移動・削除・複製・親子付けの対象)。
	std::vector<Entity> TopLevelEntities() const;

	// 選択が変わるたびに増える。Inspector の編集状態のリセットなどに使う。
	unsigned int Revision() const { return m_revision; }

private:
	void Bump(){ ++m_revision; }

	SceneContext* m_context = nullptr;
	std::vector<Entity> m_entities;
	Entity m_active{};
	unsigned int m_revision = 0;
};
