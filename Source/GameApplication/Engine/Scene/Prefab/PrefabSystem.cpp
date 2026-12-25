// =======================================================================
//
// PrefabSystem.cpp
//
// =======================================================================
#include "PrefabSystem.h"
#include "scene.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <backends/yaml-cpp/yaml.h>

#include "Resources/Data/prefabData.h"
#include "Resources/resourceService.h"
#include "sceneManager.h"
#include "Registry/componentRegistry.h"
#include "Registry/entityRegistry.h"
#include "Interface/IComponent.h"
#include "Component/transformComponent.h"
#include "Component/PrefabComponent.h"
#include "Assets/AssetDatabase.h"
#include "Project/ProjectAssetPaths.h"
#include "DebugTools/debugSystem.h"
#include "Editor/editorService.h"

namespace {

// ---- 文書 / 展開キャッシュ (プロセス共通。Prefab を書き込んだら全部捨てる) ----

struct DocumentCacheEntry {
	bool ok = false;
	YAML::Node document;
};

std::mutex g_cacheMutex;
std::unordered_map<std::string, DocumentCacheEntry> g_documents;                       // NormalizePath → 文書
std::unordered_map<std::string, std::shared_ptr<const prefab::Expanded>> g_expanded;   // NormalizePath → 展開結果 (失敗は nullptr)
std::unordered_map<std::string, std::string> g_expandErrors;

std::string CacheKey(const std::string& path){
	return prefab::NormalizePath(PrefabSystem::CanonicalPath(path));
}

std::optional<YAML::Node> LoadDocumentUncached(const std::string& path){
	try {
		std::ifstream fin(project::ResolveAssetFsPath(path), std::ios::binary);
		if(!fin.is_open()) return std::nullopt;
		YAML::Node root = YAML::Load(fin);
		if(!root["Entities"] || !root["Entities"].IsSequence()) return std::nullopt;
		// ISSUE-053: GUID 参照を今のパスへ戻す (旧形式のパスはそのまま)。
		assets::ResolveSceneDocument(root);
		return root;
	} catch(const std::exception&){
		return std::nullopt;
	}
}

std::optional<YAML::Node> LoadDocument(const std::string& path){
	const std::string key = CacheKey(path);
	{
		std::lock_guard<std::mutex> lock(g_cacheMutex);
		if(auto it = g_documents.find(key); it != g_documents.end()){
			if(!it->second.ok) return std::nullopt;
			return it->second.document;
		}
	}
	std::optional<YAML::Node> loaded = LoadDocumentUncached(path);
	std::lock_guard<std::mutex> lock(g_cacheMutex);
	DocumentCacheEntry& entry = g_documents[key];
	entry.ok = loaded.has_value();
	if(loaded) entry.document = *loaded;
	if(!entry.ok) return std::nullopt;
	return entry.document;
}

void LogInfo(SceneContext* context, const std::string& message){
	if(context && context->manager && context->manager->debug) context->manager->debug->LOG_INFO(message.c_str());
}
void LogWarning(SceneContext* context, const std::string& message){
	if(context && context->manager && context->manager->debug) context->manager->debug->LOG_WARNING(message.c_str());
}

// ---- Entity / Transform の補助 ----

TransformComponent* TransformOf(SceneContext* context, Entity e){
	return context->component->GetComponent<TransformComponent>(e);
}

PrefabComponent* InstanceOf(SceneContext* context, Entity e){
	return context->component->GetComponent<PrefabComponent>(e);
}

std::string LinkOf(SceneContext* context, Entity e){
	const PrefabLinkComponent* link = context->component->GetComponent<PrefabLinkComponent>(e);
	return link ? link->id : std::string{};
}

void SetLink(SceneContext* context, Entity e, const std::string& id){
	PrefabLinkComponent* link = context->component->GetComponent<PrefabLinkComponent>(e);
	if(!link){
		context->component->AddComponent<PrefabLinkComponent>(e);
		link = context->component->GetComponent<PrefabLinkComponent>(e);
	}
	if(link) link->id = id;
}

void RemoveLink(SceneContext* context, Entity e){
	if(context->component->HasComponent<PrefabLinkComponent>(e)) context->component->RemoveComponent<PrefabLinkComponent>(e);
}

void RemoveInstance(SceneContext* context, Entity e){
	if(context->component->HasComponent<PrefabComponent>(e)) context->component->RemoveComponent<PrefabComponent>(e);
}

void SetInstance(SceneContext* context, Entity e, const std::string& path){
	PrefabComponent* instance = InstanceOf(context, e);
	if(!instance){
		context->component->AddComponent<PrefabComponent>(e);
		instance = InstanceOf(context, e);
	}
	if(instance){
		instance->filePath = path;
		instance->unresolved = YAML::Node();
	}
}

// TransformComponent の children リストを parent 参照から再構築する
void RebuildTransformChildren(ComponentRegistry* registry){
	auto entities = registry->FindAllEntitiesWithComponent<TransformComponent>();
	for (Entity e : entities) {
		auto* tc = registry->GetComponent<TransformComponent>(e);
		if (tc) tc->children.clear();
	}
	for (Entity e : entities) {
		auto* tc = registry->GetComponent<TransformComponent>(e);
		if (!tc || tc->parent == 0) continue;
		auto* parentTc = registry->GetComponent<TransformComponent>(tc->parent);
		if (parentTc) parentTc->children.push_back(e);
	}
}

std::vector<Entity> ChildrenOf(SceneContext* context, Entity e){
	const TransformComponent* transform = TransformOf(context, e);
	return transform ? transform->children : std::vector<Entity>{};
}

void SetParent(SceneContext* context, Entity child, Entity parent){
	TransformComponent* childTransform = TransformOf(context, child);
	if(!childTransform) return;
	if(childTransform->parent){
		if(TransformComponent* old = TransformOf(context, childTransform->parent)){
			std::erase(old->children, child);
		}
	}
	childTransform->parent = parent;
	if(parent){
		if(TransformComponent* parentTransform = TransformOf(context, parent)){
			if(std::find(parentTransform->children.begin(), parentTransform->children.end(), child) == parentTransform->children.end()){
				parentTransform->children.push_back(child);
			}
		}
	}
}

void DestroyRecursive(SceneContext* context, Entity e){
	if(!context->entity->IsAlive(e)) return;
	for(Entity child : ChildrenOf(context, e)) DestroyRecursive(context, child);
	SetParent(context, e, Entity{});
	context->component->OnEntityDestroyed(e);
	context->entity->Destroy(e);
}

// インスタンス root のメンバー (ID → Entity)。PrefabComponent を持つ子孫 (別のインスタンス) の中には入らない。
// 同じ ID を持つ Entity が複数あれば最初のものだけ (複製した子は「追加した Entity」になる)。
std::vector<std::pair<std::string, Entity>> CollectMembers(SceneContext* context, Entity root, const std::string& rootId,
	const prefab::Expanded* baseline){
	std::vector<std::pair<std::string, Entity>> members;
	std::unordered_set<std::string> seen{ rootId };
	members.emplace_back(rootId, root);
	std::vector<Entity> queue = ChildrenOf(context, root);
	for(size_t head = 0; head < queue.size(); ++head){
		const Entity e = queue[head];
		if(!context->entity->IsAlive(e) || InstanceOf(context, e)) continue;
		const std::string link = LinkOf(context, e);
		if(!link.empty() && !seen.count(link) && (!baseline || baseline->Find(link))){
			seen.insert(link);
			members.emplace_back(link, e);
		}
		for(Entity child : ChildrenOf(context, e)) queue.push_back(child);
	}
	return members;
}

YAML::Node CloneWithoutParent(const YAML::Node& component){
	YAML::Node node = YAML::Clone(component);
	if(node.IsMap() && node["Parent"]) node.remove("Parent");
	return node;
}

bool ComponentDiffers(const YAML::Node& target, const YAML::Node& current, const std::string& name){
	for(const auto& pair : target){
		if(!pair.first.IsScalar()) continue;
		const std::string key = pair.first.Scalar();
		if(key == "Component" || prefab::IsIgnoredProperty(name, key)) continue;
		const YAML::Node now = current[key];
		if(!now || !prefab::ValuesEqual(pair.second, now)) return true;
	}
	return false;
}

std::unordered_map<std::string, Entity> InstantiateExpandedMap(SceneContext* context, const prefab::Expanded& expanded,
	const std::string& sourcePath){
	std::unordered_map<std::string, Entity> entities;
	for(const prefab::ExpandedEntity& entity : expanded.entities){
		entities[entity.id] = context->entity->Create();
	}
	for(const prefab::ExpandedEntity& entity : expanded.entities){
		const Entity e = entities[entity.id];
		for(const YAML::Node& component : entity.components){
			const std::string name = component["Component"].as<std::string>();
			YAML::Node node = YAML::Clone(component);
			if(name == "TransformComponent") node["Parent"] = 0;
			context->component->CreateFromYAML(name, e, node);
		}
	}
	for(const prefab::ExpandedEntity& entity : expanded.entities){
		if(entity.parent.empty()) continue;
		if(TransformComponent* transform = TransformOf(context, entities[entity.id])){
			transform->parent = entities[entity.parent];
		}
	}
	for(const prefab::ExpandedEntity& entity : expanded.entities){
		const Entity e = entities[entity.id];
		if(entity.id == expanded.rootId) SetInstance(context, e, sourcePath);
		else SetLink(context, e, entity.id);
	}
	RebuildTransformChildren(context->component);
	return entities;
}

std::vector<SceneContext*> AllSceneContexts(SceneContext* context){
	if(context && context->manager && context->manager->sceneManager){
		std::vector<SceneContext*> contexts = context->manager->sceneManager->GetAllSceneContexts();
		if(std::find(contexts.begin(), contexts.end(), context) == contexts.end()) contexts.push_back(context);
		return contexts;
	}
	return { context };
}

bool WriteDocument(const std::string& path, YAML::Node document, std::string* error){
	// ISSUE-053: 資産参照は GUID 形式で保存する (FormatVersion 2)。
	assets::EncodeSceneDocument(document);
	if(!document["FormatVersion"]) document["FormatVersion"] = assets::kSceneFormatVersion;
	const std::filesystem::path file = project::PathFromEngineString(path);
	std::error_code ec;
	if(file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream fout(file, std::ios::binary | std::ios::trunc);
	if(!fout.is_open()){
		if(error) *error = "cannot write " + path;
		return false;
	}
	YAML::Emitter out;
	out << document;
	fout << out.c_str();
	return fout.good();
}

// ---- Prefab 文書の書き出し (Save as Prefab / 編集モードの保存 / Apply で追加した Entity) ----

class DocumentWriter {
public:
	DocumentWriter(SceneContext* context, bool preserveIds) : m_context(context), m_preserve(preserveIds) {}

	void Reserve(const std::string& id){ m_reserved.insert(id); }
	void Use(const std::string& id){ m_used.insert(id); }

	// e の部分木を書く。parentId はこの文書での親の ID (空 = ルート)。
	void Write(Entity e, const std::string& parentId){ Visit(e, parentId, Entity{}, {}, nullptr); }

	YAML::Node entries{ YAML::NodeType::Sequence };
	std::vector<std::pair<Entity, std::string>> entryIds;  // 文書の Entry になった Entity と ID
	std::vector<std::pair<Entity, std::string>> expandedIds; // 全 Entity の展開後 ID (インスタンスへ変換する時の Link)
	std::vector<Entity> nestedRoots;                       // 入れ子 Entry として書いたインスタンスのルート
	std::string error;
	bool ok = true;

private:
	std::string Allocate(const std::string& link){
		if(m_preserve && !link.empty() && link.find('/') == std::string::npos && !m_used.count(link)){
			m_used.insert(link);
			return link;
		}
		while(m_used.count(std::to_string(m_next)) || m_reserved.count(std::to_string(m_next))) ++m_next;
		const std::string id = std::to_string(m_next++);
		m_used.insert(id);
		return id;
	}

	void Visit(Entity e, const std::string& parentId, Entity nested, const std::string& nestedId,
		const prefab::Expanded* nestedBaseline){
		if(!ok || !m_context->entity->IsAlive(e)) return;
		PrefabComponent* instance = InstanceOf(m_context, e);
		const std::string link = LinkOf(m_context, e);

		// 入れ子インスタンスのメンバー: Entry にせず、入れ子 Entry の Override に含める。
		if(!instance && nested && !link.empty() && nestedBaseline && nestedBaseline->Find(link) && link != nestedBaseline->rootId &&
			m_nestedSeen[nested].insert(link).second){
			const std::string id = nestedId + "/" + link;
			expandedIds.emplace_back(e, id);
			for(Entity child : ChildrenOf(m_context, e)) Visit(child, id, nested, nestedId, nestedBaseline);
			return;
		}

		const std::string id = Allocate(link);
		YAML::Node entry;
		entry["LocalID"] = id;
		if(!parentId.empty()) entry["PrefabParent"] = parentId;
		entryIds.emplace_back(e, id);
		expandedIds.emplace_back(e, id);

		if(instance){
			YAML::Node block;
			std::shared_ptr<const prefab::Expanded> baseline;
			if(instance->unresolved && instance->unresolved.IsMap()){
				block = YAML::Clone(instance->unresolved);
				if(block["Parent"]) block.remove("Parent");
			} else {
				std::string expandError;
				baseline = PrefabSystem::GetExpanded(m_context, instance->filePath, &expandError);
				if(!baseline){
					ok = false;
					error = "nested prefab " + instance->filePath + ": " + expandError;
					return;
				}
				block["Source"] = PrefabSystem::CanonicalPath(instance->filePath);
				const prefab::Overrides overrides =
					prefab::Diff(*baseline, PrefabSystem::CaptureInstance(m_context, e, *baseline));
				prefab::WriteOverrides(overrides, block);
			}
			entry[prefab::kInstanceKey] = block;
			entries.push_back(entry);
			nestedRoots.push_back(e);
			for(Entity child : ChildrenOf(m_context, e)) Visit(child, id, baseline ? e : Entity{}, id, baseline.get());
			return;
		}

		YAML::Node components(YAML::NodeType::Sequence);
		for(YAML::Node component : PrefabSystem::EncodeEntity(m_context, e)){
			if(component["Component"].as<std::string>() == "TransformComponent") component["Parent"] = 0;
			components.push_back(component);
		}
		entry["Components"] = components;
		entries.push_back(entry);
		for(Entity child : ChildrenOf(m_context, e)) Visit(child, id, Entity{}, {}, nullptr);
	}

	SceneContext* m_context = nullptr;
	bool m_preserve = false;
	int m_next = 0;
	std::set<std::string> m_used;
	std::set<std::string> m_reserved;
	std::map<Entity, std::set<std::string>> m_nestedSeen;
};

// 書き出す階層の入れ子インスタンスが path に依存していないか (循環になる)。
bool CheckNoCycle(SceneContext* context, const std::vector<Entity>& nestedRoots, const std::string& path, std::string* error){
	const std::string target = CacheKey(path);
	for(Entity root : nestedRoots){
		const PrefabComponent* instance = InstanceOf(context, root);
		if(!instance) continue;
		const std::string source = CacheKey(instance->filePath);
		auto expanded = PrefabSystem::GetExpanded(context, instance->filePath);
		if(source == target || (expanded && expanded->DependsOn(target))){
			if(error) *error = "Prefab を自分自身の中に入れることはできません: " + instance->filePath;
			return false;
		}
	}
	return true;
}

// GetExpanded のキャッシュを書き換え用に複製する。YAML::Node の代入は同じ実体を指すだけなので、
// Component を YAML::Clone しないと ApplyOverrides などの変更がキャッシュ (他のインスタンスの baseline) に漏れる。
prefab::Expanded CloneExpanded(const prefab::Expanded& source){
	prefab::Expanded copy;
	copy.rootId = source.rootId;
	copy.dependencies = source.dependencies;
	copy.warnings = source.warnings;
	copy.entities.reserve(source.entities.size());
	for(const prefab::ExpandedEntity& entity : source.entities){
		prefab::ExpandedEntity& cloned = copy.entities.emplace_back();
		cloned.id = entity.id;
		cloned.parent = entity.parent;
		// 既存の Node へ代入すると共有先を書き換えるので、新しい Node を push_back する。
		cloned.components.reserve(entity.components.size());
		for(const YAML::Node& component : entity.components) cloned.components.push_back(YAML::Clone(component));
	}
	return copy;
}

void ClearUndoHistory(SceneContext* context){
	if(context && context->manager && context->manager->editor){
		context->manager->editor->commandManager.Clear();
	}
}

} // namespace

// ---- ソース ----------------------------------------------------------------

std::string PrefabSystem::CanonicalPath(const std::string& path){
	if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		if(auto logical = database->ToLogicalPath(path)) return *logical;
	}
	std::string result = path;
	std::replace(result.begin(), result.end(), '\\', '/');
	return result;
}

prefab::DocumentLoader PrefabSystem::Loader(SceneContext* /*context*/){
	return [](const std::string& path) -> std::optional<YAML::Node> { return LoadDocument(path); };
}

prefab::DocumentLoader PrefabSystem::PrivateLoader(){
	auto documents = std::make_shared<std::unordered_map<std::string, std::optional<YAML::Node>>>();
	return [documents](const std::string& path) -> std::optional<YAML::Node> {
		const auto [entry, added] = documents->try_emplace(CacheKey(path));
		if(added) entry->second = LoadDocumentUncached(path);
		return entry->second;
	};
}

std::shared_ptr<const prefab::Expanded> PrefabSystem::GetExpanded(SceneContext* context, const std::string& path, std::string* error){
	const std::string key = CacheKey(path);
	{
		std::lock_guard<std::mutex> lock(g_cacheMutex);
		if(auto it = g_expanded.find(key); it != g_expanded.end()){
			if(!it->second && error) *error = g_expandErrors[key];
			return it->second;
		}
	}
	std::string expandError;
	std::optional<prefab::Expanded> expanded = prefab::ExpandPrefab(path, Loader(context), &expandError);
	std::shared_ptr<const prefab::Expanded> result;
	if(expanded){
		for(const std::string& warning : expanded->warnings) LogWarning(context, "Prefab " + path + ": " + warning);
		result = std::make_shared<const prefab::Expanded>(std::move(*expanded));
	} else if(error){
		*error = expandError;
	}
	std::lock_guard<std::mutex> lock(g_cacheMutex);
	g_expanded[key] = result;
	if(!result) g_expandErrors[key] = expandError;
	return result;
}

void PrefabSystem::InvalidateCache(){
	std::lock_guard<std::mutex> lock(g_cacheMutex);
	g_documents.clear();
	g_expanded.clear();
	g_expandErrors.clear();
}

// ---- インスタンス --------------------------------------------------------

EntityRef PrefabSystem::InstantiatePrefab(SceneContext* context, const std::string& filePath) {
	if (!context || !context->entity || !context->component) return EntityRef{};
	std::string error;
	auto expanded = GetExpanded(context, filePath, &error);
	if(!expanded){
		LogWarning(context, "Prefab を読み込めません: " + filePath + " (" + error + ")");
		return EntityRef{};
	}
	const Entity root = InstantiateExpanded(context, *expanded, CanonicalPath(filePath));
	return root ? EntityRef(root, context) : EntityRef{};
}

EntityRef PrefabSystem::Instantiate(SceneContext* context, const std::shared_ptr<PrefabData>& data) {
	if (!context || !context->entity || !context->component) return EntityRef{};
	if (!data || !data->root["Entities"] || !data->root["Entities"].IsSequence()) return EntityRef{};
	std::string error;
	auto expanded = prefab::ExpandDocument(data->root, Loader(context), &error, data->filePath);
	if(!expanded) return EntityRef{};
	const Entity root = InstantiateExpanded(context, *expanded, data->filePath);
	if(data->filePath.empty()) RemoveInstance(context, root);
	return EntityRef(root, context);
}

Entity PrefabSystem::InstantiateExpanded(SceneContext* context, const prefab::Expanded& expanded, const std::string& sourcePath){
	if(!context || !context->entity || !context->component || expanded.entities.empty()) return Entity{};
	auto entities = InstantiateExpandedMap(context, expanded, sourcePath);
	return entities[expanded.rootId];
}

Entity PrefabSystem::FindInstanceRoot(SceneContext* context, Entity e){
	if(!context || !context->component) return Entity{};
	Entity current = e;
	for(int depth = 0; depth < 4096 && current; ++depth){
		if(InstanceOf(context, current)) return current;
		const TransformComponent* transform = TransformOf(context, current);
		if(!transform || !transform->parent) return Entity{};
		current = context->entity->Resolve(transform->parent.GetIndex());
	}
	return Entity{};
}

bool PrefabSystem::IsMemberOf(SceneContext* context, Entity root, Entity e){
	if(!context || !root || e == root || InstanceOf(context, e)) return false;
	if(LinkOf(context, e).empty()) return false;
	const TransformComponent* transform = TransformOf(context, e);
	if(!transform || !transform->parent) return false;
	return FindInstanceRoot(context, context->entity->Resolve(transform->parent.GetIndex())) == root;
}

std::string PrefabSystem::InstanceId(SceneContext* context, Entity root, Entity e, const prefab::Expanded& baseline){
	if(e == root) return baseline.rootId;
	for(const auto& [id, member] : CollectMembers(context, root, baseline.rootId, &baseline)){
		if(member == e) return id;
	}
	return {};
}

std::vector<YAML::Node> PrefabSystem::EncodeEntity(SceneContext* context, Entity e){
	std::vector<YAML::Node> components;
	for(ComponentView component : context->component->GetAllComponentsOfEntitySorted(e)){
		const std::string name = context->component->GetComponentName(component);
		if(name.empty() || name == prefab::kInstanceComponent || name == prefab::kLinkComponent) continue;
		YAML::Node node;
		node["Component"] = name;
		const YAML::Node encoded = context->component->EncodeComponent(component);
		if(encoded && encoded.IsMap()){
			for(auto iterator = encoded.begin(); iterator != encoded.end(); ++iterator){
				node[iterator->first.as<std::string>()] = iterator->second;
			}
		}
		components.push_back(node);
	}
	return components;
}

prefab::Expanded PrefabSystem::CaptureInstance(SceneContext* context, Entity root, const prefab::Expanded& baseline){
	prefab::Expanded current;
	current.rootId = baseline.rootId;
	const auto members = CollectMembers(context, root, baseline.rootId, &baseline);
	std::unordered_map<Entity, std::string> idOf;
	for(const auto& [id, e] : members) idOf[e] = id;
	for(const auto& [id, e] : members){
		prefab::ExpandedEntity entity;
		entity.id = id;
		if(e != root){
			const TransformComponent* transform = TransformOf(context, e);
			const Entity parent = transform && transform->parent ? context->entity->Resolve(transform->parent.GetIndex()) : Entity{};
			auto it = idOf.find(parent);
			entity.parent = it != idOf.end() ? it->second : baseline.rootId;
		}
		entity.components = EncodeEntity(context, e);
		current.entities.push_back(std::move(entity));
	}
	return current;
}

std::optional<prefab::Overrides> PrefabSystem::ComputeOverrides(SceneContext* context, Entity root, std::string* error){
	if(!context || !context->component) return std::nullopt;
	const PrefabComponent* instance = InstanceOf(context, root);
	if(!instance){
		if(error) *error = "not a prefab instance";
		return std::nullopt;
	}
	auto baseline = GetExpanded(context, instance->filePath, error);
	if(!baseline) return std::nullopt;
	return prefab::Diff(*baseline, CaptureInstance(context, root, *baseline));
}

PrefabSystem::SyncStats PrefabSystem::SyncInstance(SceneContext* context, Entity root, const prefab::Expanded& target){
	SyncStats stats;
	if(!context || !context->component || !context->entity->IsAlive(root)) return stats;
	ComponentRegistry* registry = context->component;

	std::unordered_map<std::string, Entity> members;
	for(const auto& [id, e] : CollectMembers(context, root, target.rootId, nullptr)) members[id] = e;

	std::unordered_set<std::string> targetIds;
	for(const prefab::ExpandedEntity& entity : target.entities){
		targetIds.insert(entity.id);
		Entity e{};
		if(auto it = members.find(entity.id); it != members.end()){
			e = it->second;
		} else {
			e = context->entity->Create();
			members[entity.id] = e;
			SetLink(context, e, entity.id);
			++stats.created;
		}

		std::unordered_set<std::string> names;
		for(const YAML::Node& component : entity.components){
			const std::string name = component["Component"].as<std::string>();
			names.insert(name);
			const ComponentTypeID typeID = registry->GetComponentIDByName(name);
			if(typeID == INVALID_COMPONENT_TYPE_ID) continue;
			const ComponentView view = registry->GetComponentByID(e, typeID);
			if(!view){
				YAML::Node node = YAML::Clone(component);
				if(name == "TransformComponent") node["Parent"] = 0;
				registry->CreateFromYAML(name, e, node);
				++stats.changed;
				continue;
			}
			const YAML::Node current = registry->EncodeComponent(view);
			if(!ComponentDiffers(component, current, name)) continue;
			YAML::Node node = name == "TransformComponent" ? CloneWithoutParent(component) : YAML::Clone(component);
			node.remove("Component");
			registry->DecodeComponent(typeID, view.data, node);
			++stats.changed;
		}
		std::vector<ComponentTypeID> removeTypes;
		for(ComponentView view : registry->GetAllComponentsOfEntitySorted(e)){
			const std::string name = registry->GetComponentName(view);
			if(name.empty() || name == prefab::kInstanceComponent || name == prefab::kLinkComponent) continue;
			if(!names.count(name)) removeTypes.push_back(view.typeID);
		}
		for(ComponentTypeID typeID : removeTypes){
			registry->RemoveComponentByID(e, typeID);
			++stats.changed;
		}
	}

	// 親子 (ソースの階層に合わせる。ルートの親は Scene 側のまま)。
	for(const prefab::ExpandedEntity& entity : target.entities){
		if(entity.id == target.rootId || entity.parent.empty()) continue;
		const Entity e = members[entity.id];
		const Entity parent = members[entity.parent];
		TransformComponent* transform = TransformOf(context, e);
		if(transform && transform->parent != parent) SetParent(context, e, parent);
	}

	for(const auto& [id, e] : members){
		if(targetIds.count(id) || e == root) continue;
		if(!context->entity->IsAlive(e)) continue;
		DestroyRecursive(context, e);
		++stats.destroyed;
	}
	RebuildTransformChildren(registry);
	return stats;
}

bool PrefabSystem::ModifySource(SceneContext* context, const std::string& path, const std::function<bool(std::string* error)>& write,
	std::string* error){
	return ModifySourceWithHook(context, path, write, {}, error);
}

bool PrefabSystem::ModifySourceWithHook(SceneContext* context, const std::string& path,
	const std::function<bool(std::string* error)>& write, const std::function<void()>& beforeSync, std::string* error){
	if(!context) return false;
	const std::string target = CacheKey(path);

	// 1. 書き込み前に、影響を受ける全インスタンスの Override を求める。
	struct Pending {
		SceneContext* context = nullptr;
		Entity root{};
		prefab::Overrides overrides;
	};
	std::vector<Pending> pending;
	for(SceneContext* sceneContext : AllSceneContexts(context)){
		if(!sceneContext || !sceneContext->component) continue;
		RebuildTransformChildren(sceneContext->component);
		for(Entity root : sceneContext->component->FindAllEntitiesWithComponent<PrefabComponent>()){
			const PrefabComponent* instance = InstanceOf(sceneContext, root);
			if(!instance || (instance->unresolved && instance->unresolved.IsMap())) continue;
			auto baseline = GetExpanded(sceneContext, instance->filePath);
			if(!baseline) continue;
			if(CacheKey(instance->filePath) != target && !baseline->DependsOn(target)) continue;
			pending.push_back({ sceneContext, root, prefab::Diff(*baseline, CaptureInstance(sceneContext, root, *baseline)) });
		}
	}

	// 2. 書き込む。
	if(!write(error)) return false;
	InvalidateCache();
	if(context->manager && context->manager->resource) context->manager->resource->Unload<PrefabData>(path);
	if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		if(!database->FindByPath(path)) database->Refresh(true); // 新しい Prefab に .meta (GUID) を作る
	}
	if(beforeSync) beforeSync();

	// 3. 新しいソース + Override へ同期する。
	SyncStats total;
	for(const Pending& item : pending){
		if(!item.context->entity->IsAlive(item.root)) continue;
		const PrefabComponent* instance = InstanceOf(item.context, item.root);
		if(!instance) continue;
		auto baseline = GetExpanded(item.context, instance->filePath);
		if(!baseline) continue;
		prefab::Expanded desired = CloneExpanded(*baseline);
		prefab::ApplyOverrides(desired, item.overrides);
		const SyncStats stats = SyncInstance(item.context, item.root, desired);
		total.created += stats.created;
		total.destroyed += stats.destroyed;
		total.changed += stats.changed;
	}
	LogInfo(context, "Prefab を更新しました: " + path + " (インスタンス " + std::to_string(pending.size()) + " 件、値の更新 " +
		std::to_string(total.changed) + "、Entity 追加 " + std::to_string(total.created) + " / 削除 " + std::to_string(total.destroyed) + ")");
	// 構造が変わった (Entity を作った / 消した) ら、古い Entity を指す Undo を残さない。
	if(total.created > 0 || total.destroyed > 0) ClearUndoHistory(context);
	return true;
}

bool PrefabSystem::ApplyOverrides(SceneContext* context, Entity root, const prefab::Overrides& overrides, std::string* error){
	const PrefabComponent* instance = context ? InstanceOf(context, root) : nullptr;
	if(!instance){
		if(error) *error = "not a prefab instance";
		return false;
	}
	if(overrides.Empty()) return true;
	const std::string path = instance->filePath;
	return ModifySource(context, path, [&](std::string* writeError){
		std::optional<YAML::Node> loaded = LoadDocument(path);
		if(!loaded){
			if(writeError) *writeError = "cannot read " + path;
			return false;
		}
		YAML::Node document = YAML::Clone(*loaded);
		const prefab::ApplyResult result = prefab::ApplyOverridesToDocument(document, overrides, Loader(context));
		for(const std::string& warning : result.warnings) LogWarning(context, "Apply: " + warning);
		if(result.applied == 0){
			if(writeError) *writeError = "nothing to apply";
			return false;
		}
		return WriteDocument(path, document, writeError);
	}, error);
}

bool PrefabSystem::ApplyAll(SceneContext* context, Entity root, std::string* error){
	const PrefabComponent* instance = context ? InstanceOf(context, root) : nullptr;
	if(!instance){
		if(error) *error = "not a prefab instance";
		return false;
	}
	const std::string path = instance->filePath;
	RebuildTransformChildren(context->component);
	auto baseline = GetExpanded(context, path, error);
	if(!baseline) return false;
	const prefab::Overrides overrides = prefab::Diff(*baseline, CaptureInstance(context, root, *baseline));

	// 追加した子 Entity (メンバーの直下にあるメンバーでない部分木) も Prefab の Entry にする。
	std::optional<YAML::Node> loaded = LoadDocument(path);
	if(!loaded){
		if(error) *error = "cannot read " + path;
		return false;
	}
	YAML::Node document = YAML::Clone(*loaded);
	DocumentWriter writer(context, false);
	{
		const YAML::Node entries = document["Entities"];
		for(size_t i = 0; i < entries.size(); ++i){
			const YAML::Node id = entries[i]["LocalID"];
			writer.Use(id && id.IsScalar() ? id.Scalar() : std::to_string(i));
		}
	}
	std::unordered_map<Entity, std::string> memberIds;
	for(const auto& [id, e] : CollectMembers(context, root, baseline->rootId, baseline.get())) memberIds[e] = id;
	for(const auto& [e, id] : memberIds){
		for(Entity child : ChildrenOf(context, e)){
			if(!memberIds.count(child)) writer.Write(child, id);
		}
	}
	if(!writer.ok){
		if(error) *error = writer.error;
		return false;
	}
	if(!CheckNoCycle(context, writer.nestedRoots, path, error)) return false;
	if(overrides.Empty() && writer.entries.size() == 0) return true;

	return ModifySourceWithHook(context, path, [&](std::string* writeError){
		if(!overrides.Empty()){
			const prefab::ApplyResult result = prefab::ApplyOverridesToDocument(document, overrides, Loader(context));
			for(const std::string& warning : result.warnings) LogWarning(context, "Apply: " + warning);
		}
		for(size_t i = 0; i < writer.entries.size(); ++i) document["Entities"].push_back(writer.entries[i]);
		return WriteDocument(path, document, writeError);
	}, [&](){
		// 追加した Entity をこのインスタンスのメンバーにする (同期で作り直されないように)。
		for(Entity nestedRoot : writer.nestedRoots) RemoveInstance(context, nestedRoot);
		for(const auto& [e, id] : writer.expandedIds) SetLink(context, e, id);
	}, error);
}

bool PrefabSystem::RevertAll(SceneContext* context, Entity root, std::string* error){
	const PrefabComponent* instance = context ? InstanceOf(context, root) : nullptr;
	if(!instance){
		if(error) *error = "not a prefab instance";
		return false;
	}
	auto baseline = GetExpanded(context, instance->filePath, error);
	if(!baseline) return false;
	RebuildTransformChildren(context->component);
	// ルートの Transform (位置など) は Scene 上の配置なので残す。
	prefab::Expanded target = CloneExpanded(*baseline);
	const prefab::Expanded current = CaptureInstance(context, root, *baseline);
	if(prefab::ExpandedEntity* targetRoot = target.Find(target.rootId)){
		const prefab::ExpandedEntity* currentRoot = current.Find(current.rootId);
		YAML::Node* targetTransform = targetRoot->FindComponent("TransformComponent");
		const YAML::Node* currentTransform = currentRoot ? currentRoot->FindComponent("TransformComponent") : nullptr;
		if(targetTransform && currentTransform) *targetTransform = YAML::Clone(*currentTransform);
	}
	const SyncStats stats = SyncInstance(context, root, target);
	if(stats.created > 0 || stats.destroyed > 0) ClearUndoHistory(context);
	return true;
}

bool PrefabSystem::RevertOverrides(SceneContext* context, Entity root, const prefab::Overrides& toRevert, std::string* error){
	const PrefabComponent* instance = context ? InstanceOf(context, root) : nullptr;
	if(!instance){
		if(error) *error = "not a prefab instance";
		return false;
	}
	if(toRevert.Empty()) return true;
	RebuildTransformChildren(context->component);
	auto baseline = GetExpanded(context, instance->filePath, error);
	if(!baseline) return false;
	const prefab::Overrides current = prefab::Diff(*baseline, CaptureInstance(context, root, *baseline));

	// toRevert に含まれないものだけを残す。
	prefab::Overrides keep;
	for(const prefab::Modification& m : current.modifications){
		const bool hit = std::any_of(toRevert.modifications.begin(), toRevert.modifications.end(), [&](const prefab::Modification& r){
			return r.target == m.target && r.component == m.component && r.property == m.property;
		});
		if(!hit) keep.modifications.push_back(m);
	}
	for(const prefab::ComponentRef& c : current.removedComponents){
		const bool hit = std::any_of(toRevert.removedComponents.begin(), toRevert.removedComponents.end(), [&](const prefab::ComponentRef& r){
			return r.target == c.target && r.component == c.component;
		});
		if(!hit) keep.removedComponents.push_back(c);
	}
	for(const prefab::AddedComponent& a : current.addedComponents){
		const std::string name = a.data["Component"] ? a.data["Component"].as<std::string>() : std::string();
		const bool hit = std::any_of(toRevert.addedComponents.begin(), toRevert.addedComponents.end(), [&](const prefab::AddedComponent& r){
			return r.target == a.target && r.data["Component"] && r.data["Component"].as<std::string>() == name;
		});
		if(!hit) keep.addedComponents.push_back(a);
	}
	for(const std::string& id : current.removedEntities){
		if(std::find(toRevert.removedEntities.begin(), toRevert.removedEntities.end(), id) == toRevert.removedEntities.end()){
			keep.removedEntities.push_back(id);
		}
	}

	prefab::Expanded desired = CloneExpanded(*baseline);
	prefab::ApplyOverrides(desired, keep);
	const SyncStats stats = SyncInstance(context, root, desired);
	if(stats.created > 0 || stats.destroyed > 0) ClearUndoHistory(context);
	return true;
}

bool PrefabSystem::CreateVariant(SceneContext* context, const std::string& basePath, const std::string& variantPath, std::string* error){
	if(CacheKey(basePath) == CacheKey(variantPath)){
		if(error) *error = "variant path must differ from the base prefab";
		return false;
	}
	// ベースが展開できることを確かめてから書く。
	if(!GetExpanded(context, basePath, error)) return false;

	YAML::Node document;
	document["FormatVersion"] = assets::kSceneFormatVersion;
	YAML::Node entry;
	entry["LocalID"] = 0;
	entry[prefab::kInstanceKey]["Source"] = CanonicalPath(basePath);
	document["Entities"].push_back(entry);
	if(!WriteDocument(variantPath, document, error)) return false;

	InvalidateCache();
	if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		if(!database->FindByPath(variantPath)) database->Refresh(true);
	}
	LogInfo(context, "Prefab Variant を作成しました: " + variantPath + " (ベース: " + basePath + ")");
	return true;
}

void PrefabSystem::Unpack(SceneContext* context, Entity root){
	if(!context || !InstanceOf(context, root)) return;
	for(const auto& [id, e] : CollectMembers(context, root, "", nullptr)){
		(void)id;
		RemoveLink(context, e);
	}
	RemoveInstance(context, root);
	RemoveLink(context, root);
}

bool PrefabSystem::SavePrefab(EntityRef ref, const std::string& filePath, std::string* error) {
	SceneContext* context = ref.GetScene();
	const Entity root = ref.GetEntityID();
	if (!context || !context->entity || !context->component) return false;
	if (!context->entity->IsAlive(root)) return false;

	// children リストが古い可能性があるため、収集前に必ず再構築する
	RebuildTransformChildren(context->component);
	DocumentWriter writer(context, false);
	writer.Write(root, {});
	if(!writer.ok){
		if(error) *error = writer.error;
		LogWarning(context, "Prefab を保存できません: " + writer.error);
		return false;
	}
	if(!CheckNoCycle(context, writer.nestedRoots, filePath, error)){
		LogWarning(context, "Prefab を保存できません: " + (error ? *error : filePath));
		return false;
	}

	YAML::Node document;
	document["FormatVersion"] = assets::kSceneFormatVersion;
	document["Entities"] = writer.entries;
	const std::string canonical = CanonicalPath(filePath);
	return ModifySourceWithHook(context, filePath, [&](std::string* writeError){
		return WriteDocument(filePath, document, writeError);
	}, [&](){
		// 保存した階層を新しい Prefab のインスタンスにする (入れ子のインスタンスは展開後 ID のメンバーになる)。
		for(Entity nestedRoot : writer.nestedRoots){
			if(nestedRoot != root) RemoveInstance(context, nestedRoot);
		}
		for(const auto& [e, id] : writer.expandedIds){
			if(e == root) continue;
			SetLink(context, e, id);
		}
		RemoveLink(context, root);
		SetInstance(context, root, canonical);
	}, error);
}

// ---- Scene の保存 ----------------------------------------------------------

struct PrefabSceneWriter::Impl {
	SceneContext* context = nullptr;
	struct RootInfo {
		bool valid = false;
		std::unordered_map<Entity, std::string> members;
	};
	std::unordered_map<Entity, RootInfo> roots;

	RootInfo& Info(Entity root){
		auto it = roots.find(root);
		if(it != roots.end()) return it->second;
		RootInfo info;
		if(const PrefabComponent* instance = InstanceOf(context, root)){
			if(!(instance->unresolved && instance->unresolved.IsMap())){
				if(auto baseline = PrefabSystem::GetExpanded(context, instance->filePath)){
					info.valid = true;
					for(const auto& [id, e] : CollectMembers(context, root, baseline->rootId, baseline.get())){
						if(e != root) info.members[e] = id;
					}
				}
			}
		}
		return roots.emplace(root, std::move(info)).first->second;
	}
};

PrefabSceneWriter::PrefabSceneWriter(SceneContext* context) : m(std::make_unique<Impl>()) {
	m->context = context;
	if(context && context->component) RebuildTransformChildren(context->component);
}

PrefabSceneWriter::~PrefabSceneWriter() = default;

bool PrefabSceneWriter::Write(Entity e, YAML::Node& entityNode){
	SceneContext* context = m->context;
	if(!context || !context->component) return false;
	const TransformComponent* transform = TransformOf(context, e);
	const uint32_t parent = transform ? transform->parent.GetIndex() : 0u;

	if(const PrefabComponent* instance = InstanceOf(context, e)){
		YAML::Node block;
		if(instance->unresolved && instance->unresolved.IsMap()){
			block = YAML::Clone(instance->unresolved);
		} else {
			auto baseline = PrefabSystem::GetExpanded(context, instance->filePath);
			if(!baseline) return false; // 旧形式と同じく全 Component で保存する (次の読込で再リンクを試す)
			block["Source"] = instance->filePath;
			prefab::WriteOverrides(prefab::Diff(*baseline, PrefabSystem::CaptureInstance(context, e, *baseline)), block);
		}
		block["Parent"] = parent;
		entityNode[prefab::kInstanceKey] = block;
		return true;
	}

	if(!context->component->HasComponent<PrefabLinkComponent>(e)) return false;
	const Entity root = PrefabSystem::FindInstanceRoot(context, e);
	if(!root) return false;
	Impl::RootInfo& info = m->Info(root);
	if(!info.valid) return false;
	auto it = info.members.find(e);
	if(it == info.members.end()) return false;
	entityNode[prefab::kMemberKey]["Instance"] = root.GetIndex();
	entityNode[prefab::kMemberKey]["Id"] = it->second;
	return true;
}

// ---- Prefab 編集モード -----------------------------------------------------

Entity PrefabSystem::OpenForEditing(SceneContext* context, const std::string& path, std::string* error){
	if(!context || !context->entity || !context->component) return Entity{};
	InvalidateCache();
	std::optional<YAML::Node> loaded = LoadDocument(path);
	if(!loaded){
		if(error) *error = "cannot read " + path;
		return Entity{};
	}
	const YAML::Node entries = (*loaded)["Entities"];
	const auto loader = Loader(context);
	std::unordered_map<std::string, Entity> byId;
	std::vector<std::pair<Entity, std::string>> parents;
	Entity root{};

	for(size_t i = 0; i < entries.size(); ++i){
		const YAML::Node entry = entries[i];
		const std::string id = entry["LocalID"] && entry["LocalID"].IsScalar() ? entry["LocalID"].Scalar() : std::to_string(i);
		const std::string parent = entry["PrefabParent"] && entry["PrefabParent"].IsScalar() ? entry["PrefabParent"].Scalar() : std::string{};
		Entity e{};
		const YAML::Node block = entry[prefab::kInstanceKey];
		if(block && block.IsMap()){
			const std::string source = prefab::SourcePath(block["Source"]);
			std::string nestedError;
			std::optional<prefab::Expanded> inner = prefab::ExpandPrefab(source, loader, &nestedError);
			if(inner && CacheKey(source) != CacheKey(path) && !inner->DependsOn(CacheKey(path))){
				prefab::ApplyOverrides(*inner, prefab::ReadOverrides(block), &inner->warnings);
				auto members = InstantiateExpandedMap(context, *inner, CanonicalPath(source));
				e = members[inner->rootId];
				for(const auto& [innerId, member] : members){
					byId[prefab::JoinId(id, innerId, inner->rootId)] = member;
				}
			} else {
				// ソースが読めない入れ子: ブロックを預けたプレースホルダー (保存で書き戻す)。
				LogWarning(context, "入れ子 Prefab を開けません: " + source + " " + nestedError);
				e = context->entity->Create();
				context->component->CreateFromYAML("NameComponent", e, YAML::Load("{Name: Missing Prefab}"));
				context->component->CreateFromYAML("TransformComponent", e, YAML::Load("{Parent: 0}"));
				SetInstance(context, e, source);
				if(PrefabComponent* instance = InstanceOf(context, e)) instance->unresolved = YAML::Clone(block);
			}
		} else {
			e = context->entity->Create();
			const YAML::Node components = entry["Components"];
			if(components && components.IsSequence()){
				for(const YAML::Node& component : components){
					const std::string name = component["Component"] ? component["Component"].as<std::string>() : std::string{};
					if(name.empty() || name == prefab::kInstanceComponent || name == prefab::kLinkComponent) continue;
					YAML::Node node = YAML::Clone(component);
					if(name == "TransformComponent") node["Parent"] = 0;
					context->component->CreateFromYAML(name, e, node);
				}
			}
		}
		SetLink(context, e, id);
		byId[id] = e;
		if(parent.empty()){
			if(!root) root = e;
		} else {
			parents.emplace_back(e, parent);
		}
	}
	for(const auto& [e, parent] : parents){
		auto it = byId.find(parent);
		TransformComponent* transform = TransformOf(context, e);
		if(transform) transform->parent = it != byId.end() ? it->second : root;
	}
	RebuildTransformChildren(context->component);
	if(!root && error) *error = "prefab has no root entity";
	return root;
}

bool PrefabSystem::SaveEditing(SceneContext* context, Entity root, const std::string& path, std::string* error){
	if(!context || !context->entity->IsAlive(root)) return false;
	RebuildTransformChildren(context->component);
	DocumentWriter writer(context, true);
	{
		// 既存の ID を予約して、新しい Entity に同じ ID を振らない。
		std::vector<Entity> queue{ root };
		for(size_t head = 0; head < queue.size(); ++head){
			const std::string link = LinkOf(context, queue[head]);
			if(!link.empty() && link.find('/') == std::string::npos) writer.Reserve(link);
			for(Entity child : ChildrenOf(context, queue[head])) queue.push_back(child);
		}
	}
	writer.Write(root, {});
	if(!writer.ok){
		if(error) *error = writer.error;
		return false;
	}
	if(!CheckNoCycle(context, writer.nestedRoots, path, error)) return false;
	YAML::Node document;
	document["FormatVersion"] = assets::kSceneFormatVersion;
	document["Entities"] = writer.entries;
	return ModifySourceWithHook(context, path, [&](std::string* writeError){
		return WriteDocument(path, document, writeError);
	}, [&](){
		for(const auto& [e, id] : writer.entryIds) SetLink(context, e, id);
	}, error);
}
