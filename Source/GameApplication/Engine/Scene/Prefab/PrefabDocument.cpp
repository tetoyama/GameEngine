// =======================================================================
//
// PrefabDocument.cpp
//
// ISSUE-056: Prefab の文書モデル。YAML と std だけに依存する。
//
// =======================================================================
#include "PrefabDocument.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace prefab {
namespace {

YAML::Node Get(const YAML::Node& map, const char* key){
	if(!map || !map.IsMap()) return YAML::Node(YAML::NodeType::Undefined);
	const YAML::Node& constMap = map;
	return constMap[key];
}

std::string Text(const YAML::Node& node){
	return node && node.IsScalar() ? node.Scalar() : std::string{};
}

std::string ComponentName(const YAML::Node& component){
	return Text(Get(component, "Component"));
}

bool IsLinkComponentName(std::string_view name){
	return name == kInstanceComponent || name == kLinkComponent;
}

std::vector<std::string> MapKeys(const YAML::Node& node){
	std::vector<std::string> keys;
	if(!node || !node.IsMap()) return keys;
	for(const auto& pair : node){
		if(pair.first.IsScalar()) keys.push_back(pair.first.Scalar());
	}
	return keys;
}

bool ParseNumber(const std::string& text, double& out){
	if(text.empty()) return false;
	const char* begin = text.c_str();
	char* end = nullptr;
	out = std::strtod(begin, &end);
	return end && end != begin && *end == '\0' && std::isfinite(out);
}

void AddUnique(std::vector<std::string>& list, const std::string& value){
	if(std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
}

// 文書の Entry の ID (LocalID が無ければ添字)。
std::string EntryId(const YAML::Node& entry, size_t index){
	const std::string id = Text(Get(entry, "LocalID"));
	return id.empty() ? std::to_string(index) : id;
}

bool ExpandImpl(const YAML::Node& document, const DocumentLoader& loader, std::vector<std::string>& stack,
	Expanded& out, std::string* error);

// ルートを決め、親が見つからない Entity をルートへ付け替える。
bool FinishExpanded(Expanded& expanded, std::string* error){
	expanded.rootId.clear();
	for(const ExpandedEntity& entity : expanded.entities){
		if(entity.parent.empty()){ expanded.rootId = entity.id; break; }
	}
	if(expanded.rootId.empty()){
		if(error) *error = expanded.entities.empty() ? "prefab has no entities" : "prefab has no root entity";
		return false;
	}
	std::unordered_set<std::string> ids;
	for(const ExpandedEntity& entity : expanded.entities) ids.insert(entity.id);
	for(ExpandedEntity& entity : expanded.entities){
		if(entity.id == expanded.rootId) continue;
		if(entity.parent.empty() || !ids.count(entity.parent)){
			expanded.warnings.push_back("entity '" + entity.id + "' has no valid parent; attached to the root");
			entity.parent = expanded.rootId;
		}
	}
	return true;
}

bool ExpandImpl(const YAML::Node& document, const DocumentLoader& loader, std::vector<std::string>& stack,
	Expanded& out, std::string* error){
	const YAML::Node entities = Get(document, "Entities");
	if(!entities || !entities.IsSequence()){
		if(error) *error = "prefab has no Entities list";
		return false;
	}
	std::unordered_set<std::string> seen;
	for(size_t index = 0; index < entities.size(); ++index){
		const YAML::Node entry = entities[index];
		if(!entry.IsMap()) continue;
		const std::string id = EntryId(entry, index);
		const std::string parent = Text(Get(entry, "PrefabParent"));
		if(seen.count(id)){
			out.warnings.push_back("duplicate LocalID '" + id + "' ignored");
			continue;
		}

		const YAML::Node block = Get(entry, kInstanceKey);
		if(block && block.IsMap()){
			const std::string source = SourcePath(Get(block, "Source"));
			const std::string normalized = NormalizePath(source);
			if(source.empty()){
				out.warnings.push_back("nested prefab '" + id + "' has no Source");
				continue;
			}
			if(std::find(stack.begin(), stack.end(), normalized) != stack.end()){
				out.warnings.push_back("prefab cycle: " + source + " (entry '" + id + "' skipped)");
				continue;
			}
			std::optional<YAML::Node> nested = loader ? loader(source) : std::nullopt;
			if(!nested){
				out.warnings.push_back("nested prefab not found: " + source + " (entry '" + id + "' skipped)");
				continue;
			}
			Expanded inner;
			std::string innerError;
			stack.push_back(normalized);
			const bool ok = ExpandImpl(*nested, loader, stack, inner, &innerError) && FinishExpanded(inner, &innerError);
			stack.pop_back();
			if(!ok){
				out.warnings.push_back("nested prefab " + source + ": " + innerError + " (entry '" + id + "' skipped)");
				continue;
			}
			ApplyOverrides(inner, ReadOverrides(block), &inner.warnings);
			for(const std::string& warning : inner.warnings) out.warnings.push_back(source + ": " + warning);
			AddUnique(out.dependencies, normalized);
			for(const std::string& dependency : inner.dependencies) AddUnique(out.dependencies, dependency);
			for(ExpandedEntity& entity : inner.entities){
				ExpandedEntity mapped;
				mapped.id = JoinId(id, entity.id, inner.rootId);
				mapped.parent = entity.parent.empty() ? parent : JoinId(id, entity.parent, inner.rootId);
				mapped.components = std::move(entity.components);
				seen.insert(mapped.id);
				out.entities.push_back(std::move(mapped));
			}
			continue;
		}

		ExpandedEntity entity;
		entity.id = id;
		entity.parent = parent;
		const YAML::Node components = Get(entry, "Components");
		if(components && components.IsSequence()){
			for(const YAML::Node& component : components){
				const std::string name = ComponentName(component);
				if(name.empty() || IsLinkComponentName(name)) continue;
				entity.components.push_back(YAML::Clone(component));
			}
		}
		seen.insert(id);
		out.entities.push_back(std::move(entity));
	}
	return true;
}

// ExpandedEntity の components の中で name の位置。
int FindComponentIndex(const std::vector<YAML::Node>& components, std::string_view name){
	for(size_t i = 0; i < components.size(); ++i){
		if(ComponentName(components[i]) == name) return static_cast<int>(i);
	}
	return -1;
}

uint32_t EntityNumber(const YAML::Node& entry){
	const std::string text = Text(Get(entry, "Entity"));
	double value = 0.0;
	return ParseNumber(text, value) && value > 0.0 ? static_cast<uint32_t>(value) : 0u;
}

// ApplyOverridesToDocument: Override の Target がどの Entry に入るか。
struct ApplyRoute {
	size_t index = 0;
	bool nested = false;
	std::string innerTarget;
};

YAML::Node NodeFromId(const std::string& id){
	return YAML::Node(id);
}

} // namespace

// ---- 共通 --------------------------------------------------------------------

std::string NormalizePath(std::string_view path){
	std::string result;
	result.reserve(path.size());
	for(char c : path){
		if(c == '\\') c = '/';
		if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		result.push_back(c);
	}
	while(result.rfind("./", 0) == 0) result.erase(0, 2);
	return result;
}

std::string JoinId(const std::string& entryId, const std::string& innerId, const std::string& innerRootId){
	if(innerId == innerRootId) return entryId;
	return entryId + "/" + innerId;
}

std::string SourcePath(const YAML::Node& node){
	if(!node) return {};
	if(node.IsScalar()) return node.Scalar();
	if(node.IsMap()) return Text(Get(node, "path"));
	return {};
}

// ---- Override ----------------------------------------------------------------

Overrides Overrides::ForTarget(const std::string& target) const {
	Overrides result;
	for(const Modification& m : modifications) if(m.target == target) result.modifications.push_back(m);
	for(const ComponentRef& r : removedComponents) if(r.target == target) result.removedComponents.push_back(r);
	for(const AddedComponent& a : addedComponents) if(a.target == target) result.addedComponents.push_back(a);
	for(const std::string& e : removedEntities) if(e == target) result.removedEntities.push_back(e);
	return result;
}

Overrides ReadOverrides(const YAML::Node& block){
	Overrides overrides;
	const YAML::Node modifications = Get(block, "Modifications");
	if(modifications && modifications.IsSequence()){
		for(const YAML::Node& node : modifications){
			Modification m;
			m.target = Text(Get(node, "Target"));
			m.component = Text(Get(node, "Component"));
			m.property = Text(Get(node, "Property"));
			const YAML::Node value = Get(node, "Value");
			if(m.target.empty() || m.component.empty() || m.property.empty() || !value) continue;
			m.value = YAML::Clone(value);
			overrides.modifications.push_back(std::move(m));
		}
	}
	const YAML::Node removed = Get(block, "RemovedComponents");
	if(removed && removed.IsSequence()){
		for(const YAML::Node& node : removed){
			ComponentRef r{ Text(Get(node, "Target")), Text(Get(node, "Component")) };
			if(!r.target.empty() && !r.component.empty()) overrides.removedComponents.push_back(std::move(r));
		}
	}
	const YAML::Node added = Get(block, "AddedComponents");
	if(added && added.IsSequence()){
		for(const YAML::Node& node : added){
			AddedComponent a;
			a.target = Text(Get(node, "Target"));
			const YAML::Node data = Get(node, "Data");
			if(a.target.empty() || !data || !data.IsMap() || ComponentName(data).empty()) continue;
			a.data = YAML::Clone(data);
			overrides.addedComponents.push_back(std::move(a));
		}
	}
	const YAML::Node removedEntities = Get(block, "RemovedEntities");
	if(removedEntities && removedEntities.IsSequence()){
		for(const YAML::Node& node : removedEntities){
			const std::string id = Text(node);
			if(!id.empty()) overrides.removedEntities.push_back(id);
		}
	}
	return overrides;
}

void WriteOverrides(const Overrides& overrides, YAML::Node& block){
	for(const char* key : { "Modifications", "RemovedComponents", "AddedComponents", "RemovedEntities" }){
		if(block.IsMap() && Get(block, key)) block.remove(key);
	}
	if(!overrides.modifications.empty()){
		YAML::Node list(YAML::NodeType::Sequence);
		for(const Modification& m : overrides.modifications){
			YAML::Node node;
			node["Target"] = NodeFromId(m.target);
			node["Component"] = m.component;
			node["Property"] = m.property;
			node["Value"] = YAML::Clone(m.value);
			list.push_back(node);
		}
		block["Modifications"] = list;
	}
	if(!overrides.removedComponents.empty()){
		YAML::Node list(YAML::NodeType::Sequence);
		for(const ComponentRef& r : overrides.removedComponents){
			YAML::Node node;
			node["Target"] = NodeFromId(r.target);
			node["Component"] = r.component;
			list.push_back(node);
		}
		block["RemovedComponents"] = list;
	}
	if(!overrides.addedComponents.empty()){
		YAML::Node list(YAML::NodeType::Sequence);
		for(const AddedComponent& a : overrides.addedComponents){
			YAML::Node node;
			node["Target"] = NodeFromId(a.target);
			node["Data"] = YAML::Clone(a.data);
			list.push_back(node);
		}
		block["AddedComponents"] = list;
	}
	if(!overrides.removedEntities.empty()){
		YAML::Node list(YAML::NodeType::Sequence);
		for(const std::string& id : overrides.removedEntities) list.push_back(NodeFromId(id));
		block["RemovedEntities"] = list;
	}
}

bool IsIgnoredProperty(std::string_view component, std::string_view property){
	return component == "TransformComponent" && property == "Parent";
}

bool ValuesEqual(const YAML::Node& a, const YAML::Node& b){
	const bool aDefined = a && a.IsDefined() && !a.IsNull();
	const bool bDefined = b && b.IsDefined() && !b.IsNull();
	if(!aDefined || !bDefined) return aDefined == bDefined;
	if(a.Type() != b.Type()) return false;
	if(a.IsScalar()){
		const std::string& x = a.Scalar();
		const std::string& y = b.Scalar();
		if(x == y) return true;
		double dx = 0.0, dy = 0.0;
		if(ParseNumber(x, dx) && ParseNumber(y, dy)){
			const double scale = (std::max)({ 1.0, std::fabs(dx), std::fabs(dy) });
			return std::fabs(dx - dy) <= 1.0e-5 * scale;
		}
		return false;
	}
	if(a.IsSequence()){
		if(a.size() != b.size()) return false;
		for(size_t i = 0; i < a.size(); ++i){
			if(!ValuesEqual(a[i], b[i])) return false;
		}
		return true;
	}
	if(a.IsMap()){
		if(a.size() != b.size()) return false;
		for(const auto& pair : a){
			if(!pair.first.IsScalar()) return false;
			const YAML::Node other = Get(b, pair.first.Scalar().c_str());
			if(!other || !ValuesEqual(pair.second, other)) return false;
		}
		return true;
	}
	return true;
}

// ---- 展開 ------------------------------------------------------------------

YAML::Node* ExpandedEntity::FindComponent(std::string_view name){
	const int index = FindComponentIndex(components, name);
	return index < 0 ? nullptr : &components[static_cast<size_t>(index)];
}

const YAML::Node* ExpandedEntity::FindComponent(std::string_view name) const {
	const int index = FindComponentIndex(components, name);
	return index < 0 ? nullptr : &components[static_cast<size_t>(index)];
}

ExpandedEntity* Expanded::Find(std::string_view id){
	for(ExpandedEntity& entity : entities) if(entity.id == id) return &entity;
	return nullptr;
}

const ExpandedEntity* Expanded::Find(std::string_view id) const {
	for(const ExpandedEntity& entity : entities) if(entity.id == id) return &entity;
	return nullptr;
}

bool Expanded::DependsOn(std::string_view normalizedPath) const {
	return std::find(dependencies.begin(), dependencies.end(), normalizedPath) != dependencies.end();
}

std::optional<Expanded> ExpandDocument(const YAML::Node& document, const DocumentLoader& loader,
	std::string* error, const std::string& selfPath){
	Expanded expanded;
	std::vector<std::string> stack;
	if(!selfPath.empty()) stack.push_back(NormalizePath(selfPath));
	if(!ExpandImpl(document, loader, stack, expanded, error)) return std::nullopt;
	if(!FinishExpanded(expanded, error)) return std::nullopt;
	return expanded;
}

std::optional<Expanded> ExpandPrefab(const std::string& path, const DocumentLoader& loader, std::string* error){
	std::optional<YAML::Node> document = loader ? loader(path) : std::nullopt;
	if(!document){
		if(error) *error = "prefab not found: " + path;
		return std::nullopt;
	}
	return ExpandDocument(*document, loader, error, path);
}

size_t ApplyOverrides(Expanded& expanded, const Overrides& overrides, std::vector<std::string>* warnings){
	auto warn = [&](const std::string& message){ if(warnings) warnings->push_back(message); };
	size_t applied = 0;

	// 1. 削除した Entity (子孫ごと)。ルートは消さない。
	if(!overrides.removedEntities.empty()){
		std::unordered_set<std::string> removed;
		for(const std::string& id : overrides.removedEntities){
			if(id == expanded.rootId){ warn("cannot remove the root entity '" + id + "'"); continue; }
			if(!expanded.Find(id)){ warn("removed entity '" + id + "' not found"); continue; }
			removed.insert(id);
			++applied;
		}
		bool grew = true;
		while(grew){
			grew = false;
			for(const ExpandedEntity& entity : expanded.entities){
				if(!removed.count(entity.id) && removed.count(entity.parent)){ removed.insert(entity.id); grew = true; }
			}
		}
		std::erase_if(expanded.entities, [&](const ExpandedEntity& entity){ return removed.count(entity.id) != 0; });
	}

	// 2. 削除した Component
	for(const ComponentRef& ref : overrides.removedComponents){
		ExpandedEntity* entity = expanded.Find(ref.target);
		const int index = entity ? FindComponentIndex(entity->components, ref.component) : -1;
		if(index < 0){ warn("removed component " + ref.component + " on '" + ref.target + "' not found"); continue; }
		entity->components.erase(entity->components.begin() + index);
		++applied;
	}

	// 3. 追加した Component (同じ型があれば置き換える)
	for(const AddedComponent& added : overrides.addedComponents){
		ExpandedEntity* entity = expanded.Find(added.target);
		if(!entity){ warn("added component target '" + added.target + "' not found"); continue; }
		const std::string name = ComponentName(added.data);
		const int index = FindComponentIndex(entity->components, name);
		if(index >= 0) entity->components[static_cast<size_t>(index)] = YAML::Clone(added.data);
		else entity->components.push_back(YAML::Clone(added.data));
		++applied;
	}

	// 4. プロパティの変更
	for(const Modification& m : overrides.modifications){
		ExpandedEntity* entity = expanded.Find(m.target);
		YAML::Node* component = entity ? entity->FindComponent(m.component) : nullptr;
		if(!component){ warn("modification " + m.component + "." + m.property + " on '" + m.target + "' has no target"); continue; }
		(*component)[m.property] = YAML::Clone(m.value);
		++applied;
	}
	return applied;
}

Overrides Diff(const Expanded& baseline, const Expanded& current){
	Overrides overrides;
	std::unordered_set<std::string> missing;
	for(const ExpandedEntity& base : baseline.entities){
		const ExpandedEntity* now = current.Find(base.id);
		if(!now){
			missing.insert(base.id);
			// 親も無いなら親の削除に含まれる (一番上だけを書く)。
			if(base.id != baseline.rootId && !missing.count(base.parent)) overrides.removedEntities.push_back(base.id);
			continue;
		}
		for(const YAML::Node& baseComponent : base.components){
			const std::string name = ComponentName(baseComponent);
			const YAML::Node* nowComponent = now->FindComponent(name);
			if(!nowComponent){
				overrides.removedComponents.push_back({ base.id, name });
				continue;
			}
			for(const std::string& key : MapKeys(*nowComponent)){
				if(key == "Component" || IsIgnoredProperty(name, key)) continue;
				const YAML::Node nowValue = Get(*nowComponent, key.c_str());
				const YAML::Node baseValue = Get(baseComponent, key.c_str());
				if(baseValue && ValuesEqual(baseValue, nowValue)) continue;
				overrides.modifications.push_back({ base.id, name, key, YAML::Clone(nowValue) });
			}
		}
		for(const YAML::Node& nowComponent : now->components){
			const std::string name = ComponentName(nowComponent);
			if(name.empty() || IsLinkComponentName(name)) continue;
			if(base.FindComponent(name)) continue;
			YAML::Node data = YAML::Clone(nowComponent);
			if(name == "TransformComponent" && data.IsMap() && Get(data, "Parent")) data.remove("Parent");
			overrides.addedComponents.push_back({ base.id, data });
		}
	}
	return overrides;
}

// ---- ソース Prefab への Apply ------------------------------------------------

std::vector<std::string> DirectSources(const YAML::Node& document){
	std::vector<std::string> sources;
	const YAML::Node entities = Get(document, "Entities");
	if(!entities || !entities.IsSequence()) return sources;
	for(const YAML::Node& entry : entities){
		const YAML::Node block = Get(entry, kInstanceKey);
		if(block && block.IsMap()){
			const std::string source = SourcePath(Get(block, "Source"));
			if(!source.empty()) sources.push_back(source);
		}
	}
	return sources;
}

ApplyResult ApplyOverridesToDocument(YAML::Node& document, const Overrides& overrides, const DocumentLoader& loader){
	ApplyResult result;
	YAML::Node entities = document["Entities"];
	if(!entities || !entities.IsSequence()){
		result.skipped = overrides.Count();
		result.warnings.push_back("prefab has no Entities list");
		return result;
	}

	// Entry の索引と、入れ子 Entry の中のルート ID (中の展開が必要)。
	std::map<std::string, size_t> indexById;
	for(size_t i = 0; i < entities.size(); ++i) indexById[EntryId(entities[i], i)] = i;
	std::map<std::string, std::string> innerRootById;
	auto innerRoot = [&](const std::string& entryId, const YAML::Node& block) -> std::optional<std::string> {
		if(auto it = innerRootById.find(entryId); it != innerRootById.end()) return it->second;
		std::string error;
		auto inner = ExpandPrefab(SourcePath(Get(block, "Source")), loader, &error);
		if(!inner) return std::nullopt;
		innerRootById[entryId] = inner->rootId;
		return inner->rootId;
	};

	auto route = [&](const std::string& target) -> std::optional<ApplyRoute> {
		const size_t slash = target.find('/');
		const std::string head = target.substr(0, slash);
		auto it = indexById.find(head);
		if(it == indexById.end()) return std::nullopt;
		const YAML::Node entry = entities[it->second];
		const YAML::Node block = Get(entry, kInstanceKey);
		ApplyRoute r;
		r.index = it->second;
		if(!block || !block.IsMap()){
			if(slash != std::string::npos) return std::nullopt;
			return r;
		}
		r.nested = true;
		if(slash != std::string::npos){
			r.innerTarget = target.substr(slash + 1);
		} else {
			auto root = innerRoot(head, block);
			if(!root) return std::nullopt;
			r.innerTarget = *root;
		}
		return r;
	};

	// 入れ子 Entry ごとの Override を集めてから書く。
	std::map<size_t, Overrides> nested;
	auto nestedOverrides = [&](size_t index) -> Overrides& {
		auto it = nested.find(index);
		if(it == nested.end()){
			it = nested.emplace(index, ReadOverrides(Get(entities[index], kInstanceKey))).first;
		}
		return it->second;
	};
	auto componentsOf = [&](size_t index) -> YAML::Node {
		YAML::Node entry = entities[index];
		if(!Get(entry, "Components") || !Get(entry, "Components").IsSequence()) entry["Components"] = YAML::Node(YAML::NodeType::Sequence);
		return entry["Components"];
	};
	auto fail = [&](const std::string& message){ ++result.skipped; result.warnings.push_back(message); };

	std::set<size_t> removedEntries;
	for(const std::string& target : overrides.removedEntities){
		auto r = route(target);
		if(!r){ fail("removed entity '" + target + "' not found in the prefab"); continue; }
		const bool wholeEntry = !r->nested || target.find('/') == std::string::npos;
		if(wholeEntry){
			removedEntries.insert(r->index);
		} else {
			Overrides& o = nestedOverrides(r->index);
			AddUnique(o.removedEntities, r->innerTarget);
			std::erase_if(o.modifications, [&](const Modification& m){ return m.target == r->innerTarget; });
		}
		++result.applied;
	}

	for(const ComponentRef& ref : overrides.removedComponents){
		auto r = route(ref.target);
		if(!r){ fail("removed component target '" + ref.target + "' not found in the prefab"); continue; }
		if(!r->nested){
			YAML::Node components = componentsOf(r->index);
			YAML::Node rebuilt(YAML::NodeType::Sequence);
			bool found = false;
			for(const YAML::Node& component : components){
				if(ComponentName(component) == ref.component){ found = true; continue; }
				rebuilt.push_back(component);
			}
			if(!found){ fail("component " + ref.component + " not found on '" + ref.target + "'"); continue; }
			entities[r->index]["Components"] = rebuilt;
		} else {
			Overrides& o = nestedOverrides(r->index);
			const auto added = std::find_if(o.addedComponents.begin(), o.addedComponents.end(), [&](const AddedComponent& a){
				return a.target == r->innerTarget && ComponentName(a.data) == ref.component;
			});
			if(added != o.addedComponents.end()) o.addedComponents.erase(added);
			else o.removedComponents.push_back({ r->innerTarget, ref.component });
			std::erase_if(o.modifications, [&](const Modification& m){ return m.target == r->innerTarget && m.component == ref.component; });
		}
		++result.applied;
	}

	for(const AddedComponent& added : overrides.addedComponents){
		auto r = route(added.target);
		if(!r){ fail("added component target '" + added.target + "' not found in the prefab"); continue; }
		const std::string name = ComponentName(added.data);
		if(!r->nested){
			YAML::Node components = componentsOf(r->index);
			bool replaced = false;
			for(size_t i = 0; i < components.size(); ++i){
				if(ComponentName(components[i]) == name){ components[i] = YAML::Clone(added.data); replaced = true; break; }
			}
			if(!replaced) components.push_back(YAML::Clone(added.data));
		} else {
			Overrides& o = nestedOverrides(r->index);
			std::erase_if(o.removedComponents, [&](const ComponentRef& c){ return c.target == r->innerTarget && c.component == name; });
			std::erase_if(o.modifications, [&](const Modification& m){ return m.target == r->innerTarget && m.component == name; });
			std::erase_if(o.addedComponents, [&](const AddedComponent& a){ return a.target == r->innerTarget && ComponentName(a.data) == name; });
			o.addedComponents.push_back({ r->innerTarget, YAML::Clone(added.data) });
		}
		++result.applied;
	}

	for(const Modification& m : overrides.modifications){
		auto r = route(m.target);
		if(!r){ fail("modification target '" + m.target + "' not found in the prefab"); continue; }
		if(!r->nested){
			YAML::Node components = componentsOf(r->index);
			bool found = false;
			for(size_t i = 0; i < components.size(); ++i){
				if(ComponentName(components[i]) == m.component){
					components[i][m.property] = YAML::Clone(m.value);
					found = true;
					break;
				}
			}
			if(!found){ fail("component " + m.component + " not found on '" + m.target + "'"); continue; }
		} else {
			Overrides& o = nestedOverrides(r->index);
			// 入れ子側で追加した Component なら、その Data を直接書き換える。
			auto added = std::find_if(o.addedComponents.begin(), o.addedComponents.end(), [&](const AddedComponent& a){
				return a.target == r->innerTarget && ComponentName(a.data) == m.component;
			});
			if(added != o.addedComponents.end()){
				added->data[m.property] = YAML::Clone(m.value);
			} else {
				auto existing = std::find_if(o.modifications.begin(), o.modifications.end(), [&](const Modification& x){
					return x.target == r->innerTarget && x.component == m.component && x.property == m.property;
				});
				if(existing != o.modifications.end()) existing->value = YAML::Clone(m.value);
				else o.modifications.push_back({ r->innerTarget, m.component, m.property, YAML::Clone(m.value) });
			}
		}
		++result.applied;
	}

	for(auto& entry : nested){
		if(removedEntries.count(entry.first)) continue;
		YAML::Node block = entities[entry.first][kInstanceKey];
		WriteOverrides(entry.second, block);
	}

	if(!removedEntries.empty()){
		// 消した Entry の子孫 (PrefabParent の先頭が消した Entry) も消す。
		std::set<std::string> removedIds;
		for(size_t index : removedEntries) removedIds.insert(EntryId(entities[index], index));
		bool grew = true;
		while(grew){
			grew = false;
			for(size_t i = 0; i < entities.size(); ++i){
				const std::string id = EntryId(entities[i], i);
				if(removedIds.count(id)) continue;
				const std::string parent = Text(Get(entities[i], "PrefabParent"));
				if(parent.empty()) continue;
				if(removedIds.count(parent.substr(0, parent.find('/')))){ removedIds.insert(id); grew = true; }
			}
		}
		YAML::Node rebuilt(YAML::NodeType::Sequence);
		for(size_t i = 0; i < entities.size(); ++i){
			if(!removedIds.count(EntryId(entities[i], i))) rebuilt.push_back(entities[i]);
		}
		document["Entities"] = rebuilt;
	}
	return result;
}

// ---- Scene 文書 ----------------------------------------------------------------

bool HasPrefabInstances(const YAML::Node& sceneRoot){
	const YAML::Node entities = Get(sceneRoot, "Entities");
	if(!entities || !entities.IsSequence()) return false;
	for(size_t i = 0; i < entities.size(); ++i){
		const YAML::Node entry = entities[i];
		if(Get(entry, kInstanceKey).IsDefined()) return true;
		if(Get(entry, kMemberKey).IsDefined()) return true;
	}
	return false;
}

FlattenStats FlattenSceneDocument(YAML::Node& sceneRoot, const DocumentLoader& loader){
	FlattenStats stats;
	if(!HasPrefabInstances(sceneRoot)) return stats;
	const YAML::Node entities = Get(sceneRoot, "Entities");

	uint32_t nextNumber = 0;
	std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>> members;
	for(const YAML::Node& entry : entities){
		nextNumber = (std::max)(nextNumber, EntityNumber(entry));
		const YAML::Node member = Get(entry, kMemberKey);
		if(member && member.IsMap()){
			const std::string instanceText = Text(Get(member, "Instance"));
			double instance = 0.0;
			const std::string id = Text(Get(member, "Id"));
			if(ParseNumber(instanceText, instance) && !id.empty() && EntityNumber(entry) != 0){
				members[static_cast<uint32_t>(instance)][id] = EntityNumber(entry);
			}
		}
	}

	YAML::Node rebuilt(YAML::NodeType::Sequence);
	for(const YAML::Node& entry : entities){
		if(Get(entry, kMemberKey)) continue; // インスタンス側で作り直す
		const YAML::Node block = Get(entry, kInstanceKey);
		if(!block || !block.IsMap()){
			rebuilt.push_back(entry);
			continue;
		}

		const uint32_t number = EntityNumber(entry);
		const std::string source = SourcePath(Get(block, "Source"));
		uint32_t parentNumber = 0;
		{
			double parent = 0.0;
			if(ParseNumber(Text(Get(block, "Parent")), parent) && parent > 0.0) parentNumber = static_cast<uint32_t>(parent);
		}
		std::string error;
		std::optional<Expanded> expanded = ExpandPrefab(source, loader, &error);
		if(!expanded){
			// ソースが読めない: Override を失わないよう、ブロックを PrefabComponent に預けたプレースホルダーにする。
			++stats.unresolved;
			stats.warnings.push_back("prefab instance " + std::to_string(number) + ": " + error);
			YAML::Node placeholder;
			placeholder["Entity"] = number;
			YAML::Node components(YAML::NodeType::Sequence);
			YAML::Node name;
			name["Component"] = "NameComponent";
			const size_t slash = source.find_last_of("/\\");
			name["Name"] = "Missing Prefab (" + (slash == std::string::npos ? source : source.substr(slash + 1)) + ")";
			components.push_back(name);
			YAML::Node transform;
			transform["Component"] = "TransformComponent";
			transform["Parent"] = parentNumber;
			components.push_back(transform);
			YAML::Node link;
			link["Component"] = kInstanceComponent;
			link["FilePath"] = source;
			link["Unresolved"] = YAML::Clone(block);
			components.push_back(link);
			placeholder["Components"] = components;
			rebuilt.push_back(placeholder);
			continue;
		}
		ApplyOverrides(*expanded, ReadOverrides(block), &expanded->warnings);
		for(const std::string& warning : expanded->warnings) stats.warnings.push_back(source + ": " + warning);

		const auto memberIt = members.find(number);
		std::unordered_map<std::string, uint32_t> numbers;
		std::unordered_set<std::string> used;
		for(const ExpandedEntity& entity : expanded->entities){
			uint32_t assigned = 0;
			if(entity.id == expanded->rootId) assigned = number;
			else if(memberIt != members.end()){
				if(auto it = memberIt->second.find(entity.id); it != memberIt->second.end()) assigned = it->second;
			}
			if(assigned == 0) assigned = ++nextNumber;
			numbers[entity.id] = assigned;
			used.insert(entity.id);
		}
		if(memberIt != members.end()){
			for(const auto& member : memberIt->second){
				if(!used.count(member.first)) ++stats.droppedMembers;
			}
		}

		for(const ExpandedEntity& entity : expanded->entities){
			YAML::Node node;
			node["Entity"] = numbers[entity.id];
			YAML::Node components(YAML::NodeType::Sequence);
			for(const YAML::Node& component : entity.components){
				YAML::Node copy = YAML::Clone(component);
				if(ComponentName(copy) == "TransformComponent"){
					copy["Parent"] = entity.parent.empty() ? parentNumber : numbers[entity.parent];
				}
				components.push_back(copy);
			}
			YAML::Node link;
			if(entity.id == expanded->rootId){
				link["Component"] = kInstanceComponent;
				link["FilePath"] = source;
			} else {
				link["Component"] = kLinkComponent;
				link["Id"] = NodeFromId(entity.id);
			}
			components.push_back(link);
			node["Components"] = components;
			rebuilt.push_back(node);
			++stats.entities;
		}
		++stats.instances;
	}
	sceneRoot["Entities"] = rebuilt;
	return stats;
}

size_t RelinkLegacyInstances(YAML::Node& sceneRoot, const DocumentLoader& loader){
	YAML::Node entities = sceneRoot["Entities"];
	if(!entities || !entities.IsSequence()) return 0;

	struct Info {
		size_t index = 0;
		std::string name;
		bool instanceRoot = false;
		bool linked = false;
		std::string source;
		std::vector<uint32_t> children;
	};
	std::map<uint32_t, Info> infos;
	std::vector<std::pair<uint32_t, uint32_t>> parentLinks;
	for(size_t i = 0; i < entities.size(); ++i){
		const YAML::Node entry = entities[i];
		double numberValue = 0.0;
		if(!ParseNumber(Text(Get(entry, "Entity")), numberValue) || numberValue <= 0.0) continue;
		const uint32_t number = static_cast<uint32_t>(numberValue);
		Info info;
		info.index = i;
		const YAML::Node components = Get(entry, "Components");
		if(components && components.IsSequence()){
			for(const YAML::Node& component : components){
				const std::string type = ComponentName(component);
				if(type == "NameComponent") info.name = Text(Get(component, "Name"));
				else if(type == kInstanceComponent){
					info.instanceRoot = true;
					info.source = SourcePath(Get(component, "FilePath"));
				} else if(type == kLinkComponent) info.linked = true;
				else if(type == "TransformComponent"){
					double parent = 0.0;
					if(ParseNumber(Text(Get(component, "Parent")), parent) && parent > 0.0){
						parentLinks.emplace_back(number, static_cast<uint32_t>(parent));
					}
				}
			}
		}
		infos[number] = std::move(info);
	}
	for(const auto& link : parentLinks){
		if(auto it = infos.find(link.second); it != infos.end()) it->second.children.push_back(link.first);
	}

	auto subtreeLinked = [&](uint32_t root){
		std::vector<uint32_t> stack{ root };
		while(!stack.empty()){
			const uint32_t current = stack.back();
			stack.pop_back();
			const Info& info = infos[current];
			if(info.linked) return true;
			for(uint32_t child : info.children){
				if(!infos[child].instanceRoot) stack.push_back(child);
			}
		}
		return false;
	};

	size_t linked = 0;
	for(auto& infoPair : infos){
		const uint32_t number = infoPair.first;
		const Info& info = infoPair.second;
		if(!info.instanceRoot || info.source.empty() || subtreeLinked(number)) continue;
		std::string error;
		std::optional<Expanded> expanded = ExpandPrefab(info.source, loader, &error);
		if(!expanded) continue;

		std::unordered_map<std::string, std::vector<std::string>> expandedChildren;
		for(const ExpandedEntity& entity : expanded->entities){
			if(!entity.parent.empty()) expandedChildren[entity.parent].push_back(entity.id);
		}
		auto expandedName = [&](const std::string& id){
			const ExpandedEntity* entity = expanded->Find(id);
			const YAML::Node* name = entity ? entity->FindComponent("NameComponent") : nullptr;
			return name ? Text(Get(*name, "Name")) : std::string{};
		};

		// (Scene の Entity, 展開後の ID) を名前優先・順序で対応付ける。
		std::vector<std::pair<uint32_t, std::string>> stack{ { number, expanded->rootId } };
		while(!stack.empty()){
			const uint32_t sceneEntity = stack.back().first;
			const std::string id = stack.back().second;
			stack.pop_back();
			std::vector<uint32_t> sceneChildren;
			for(uint32_t child : infos[sceneEntity].children){
				if(!infos[child].instanceRoot) sceneChildren.push_back(child);
			}
			std::vector<std::string> candidates = expandedChildren[id];
			std::vector<bool> taken(candidates.size(), false);
			std::vector<std::pair<uint32_t, std::string>> matches;
			std::vector<uint32_t> unmatched;
			for(uint32_t child : sceneChildren){
				bool found = false;
				for(size_t c = 0; c < candidates.size(); ++c){
					if(!taken[c] && expandedName(candidates[c]) == infos[child].name){
						taken[c] = true;
						matches.emplace_back(child, candidates[c]);
						found = true;
						break;
					}
				}
				if(!found) unmatched.push_back(child);
			}
			size_t cursor = 0;
			for(uint32_t child : unmatched){
				while(cursor < candidates.size() && taken[cursor]) ++cursor;
				if(cursor >= candidates.size()) break;
				taken[cursor] = true;
				matches.emplace_back(child, candidates[cursor]);
			}
			for(const auto& match : matches){
				const uint32_t child = match.first;
				const std::string& childId = match.second;
				YAML::Node components = entities[infos[child].index]["Components"];
				if(!components || !components.IsSequence()) continue;
				YAML::Node link;
				link["Component"] = kLinkComponent;
				link["Id"] = NodeFromId(childId);
				components.push_back(link);
				++linked;
				stack.emplace_back(child, childId);
			}
		}
	}
	return linked;
}

} // namespace prefab
