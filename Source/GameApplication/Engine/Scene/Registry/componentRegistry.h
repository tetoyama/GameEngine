// =======================================================================
//
// componentRegistry.h
//
// =======================================================================
#pragma once

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <yaml-cpp/yaml.h>

#include "entityRegistry.h"
#include "Scene.h"
#include "Interface/IComponent.h"
#include "Interface/IComponentStorage.h"
#include "Query/ComponentQueryView.h"
#include "Registry/StructuralChangeGuard.h"
#include "Storage/ComponentStorageFactory.h"
#include "Storage/ComponentStorageStrategy.h"

// 世代検証付きComponent参照。定義はReference/ComponentRef.h(本ヘッダ末尾でinclude)。
template<typename T>
struct ComponentRef;

struct ComponentOperations {
	std::string name;
	std::function<YAML::Node(void*)> encode;
	std::function<bool(void*, SceneContext*, const YAML::Node&)> decode;
	std::function<void(void*, SceneContext*)> inspector;
	std::function<void(void*, SceneContext*)> beforeRemove;
};

struct ComponentStorageTelemetryEntry {
	std::string name;
	ECSStorage::ComponentStorageStrategy strategy =
		ECSStorage::ComponentStorageStrategy::SparseStable;
	ComponentStorageTelemetry telemetry;
	// 確保済みメモリの概算 (IComponentStorage::ApproximateMemoryBytes、ISSUE-073)。
	size_t approximateBytes = 0;
};

class ComponentType {
public:
	template<typename T>
	static ComponentTypeID Get(){
		static const ComponentTypeID id = s_nextID++;
		return id;
	}

private:
	static std::atomic<ComponentTypeID> s_nextID;
};

class ComponentRegistry {
public:
	using YAMLCreator =
		std::function<ComponentView(Entity, const YAML::Node&)>;

	explicit ComponentRegistry(
		EntityRegistry* entityManager,
		SceneContext* context
	)
		: m_context(context),
		  m_entityManager(entityManager){}

	template<typename T>
	void RegisterYAMLComponent(
		const std::string& name,
		ECSStorage::ComponentStorageStrategy strategy =
			ECSStorage::ComponentStorageStrategy::SparseStable
	){
		if(m_yamlFactory.contains(name)) return;

		const ComponentTypeID typeID = ComponentType::Get<T>();
		assert(IsComponentMaskIndexValid(typeID) &&
			"RegisterYAMLComponent: Component type ID exceeds ComponentMask capacity");
		if(!IsComponentMaskIndexValid(typeID)) return;

		RegisterComponent<T>(strategy);

		m_componentOperations[typeID] = {
			name,
			[](void* raw) -> YAML::Node {
				return static_cast<T*>(raw)->encode();
			},
			[](void* raw, SceneContext* context, const YAML::Node& node) -> bool {
				return static_cast<T*>(raw)->decode(context, node);
			},
			[](void* raw, SceneContext* context){
				static_cast<T*>(raw)->inspector(context);
			},
			[](void* raw, SceneContext* context){
				if constexpr(std::is_base_of_v<IComponent, T>){
					static_cast<T*>(raw)->OnBeforeRemove(context);
				}
			}
		};

		m_yamlFactory[name] = [this, typeID](
			Entity entity,
			const YAML::Node& node
		) -> ComponentView {
			T* component = AddComponentRaw<T>(entity);
			if(!component) return {};
			DecodeComponent(typeID, component, node);
			return {typeID, component};
		};

		if constexpr(!ECSStorage::IsEntityHeaderComponentV<T>){
			m_addComponentFuncs[name] = [this](Entity entity){
				AddComponentRaw<T>(entity);
			};
		} else {
			const bool maskUpdated =
				TrySetComponentMaskBit(m_entityHeaderComponentMask, typeID);
			assert(maskUpdated &&
				"RegisterYAMLComponent: Entity header component mask update failed");
			(void)maskUpdated;
		}

		m_componentRegistrationOrder.push_back(name);

		const std::string runtimeTypeName = typeid(T).name();
		m_addDefaultComponentByRuntimeTypeName[runtimeTypeName] =
			[this](Entity entity){ return AddComponentRaw<T>(entity) != nullptr; };
		m_removeComponentByRuntimeTypeName[runtimeTypeName] =
			[this](Entity entity){ RemoveComponent<T>(entity); };

		m_nameToComponentID[name] = typeID;
		m_componentIDToName[typeID] = name;
		m_typeToID[typeid(T)] = typeID;
		m_idToTypeIndex.emplace(typeID, typeid(T));

		if constexpr(ECSStorage::ExcludeFromDefaultQueriesV<T>){
			const bool maskUpdated =
				TrySetComponentMaskBit(m_defaultQueryExcludedMask, typeID);
			assert(maskUpdated &&
				"RegisterYAMLComponent: Default query exclusion mask update failed");
			(void)maskUpdated;
		}

		if constexpr(std::is_base_of_v<IComponent, T>){
			m_polymorphicAdapters[typeid(T)] = [](void* raw) -> IComponent* {
				return static_cast<T*>(raw);
			};
		}
	}

	// 旧登録マクロとの互換Adapter。
	// 明示Strategy Traitがある型はbool分類よりもTraitを優先する。
	template<typename T>
	void RegisterYAMLComponent(
		const std::string& name,
		bool useDensePool
	){
		auto strategy = useDensePool
			? ECSStorage::ComponentStorageStrategy::Archetype
			: ECSStorage::ComponentStorageStrategy::SparseStable;
		if constexpr(
			ECSStorage::ComponentStoragePreference<T>::HasExplicitStrategy
		){
			strategy = ECSStorage::ComponentStoragePreference<T>::Strategy;
		}
		RegisterYAMLComponent<T>(name, strategy);
	}

	ComponentView CreateFromYAML(
		const std::string& name,
		Entity entity,
		const YAML::Node& node
	){
		auto iterator = m_yamlFactory.find(name);
		return iterator != m_yamlFactory.end()
			? iterator->second(entity, node)
			: ComponentView{};
	}

	// 即時Component追加。戻り値は世代検証付きComponentRef<T>に限定する（Review M-4）。
	// 生ポインタが必要な一時アクセスは戻り値の`TryGet()`を使用し、
	// 寿命をまたぐ保持はComponentRef<T>のまま行う。
	// Schedule実行中の呼出はDebug assertで検出される（Review H-4）。
	// SystemからはEntityCommandBuffer経由の遅延変更を使用する。
	template<typename T, typename... Args>
	ComponentRef<T> AddComponent(Entity entity, Args&&... args){
		T* raw = AddComponentRaw<T>(entity, std::forward<Args>(args)...);
		return raw ? ComponentRef<T>(entity, m_context) : ComponentRef<T>{};
	}

	template<typename T, typename... Args>
	ComponentRef<T> ReplaceComponent(Entity entity, Args&&... args){
		assert(m_entityManager &&
			m_entityManager->IsAlive(entity) &&
			"ReplaceComponent: Entity is not alive");
		if(!m_entityManager || !m_entityManager->IsAlive(entity)){
			return ComponentRef<T>{};
		}
		RemoveComponent<T>(entity);
		return AddComponent<T>(entity, std::forward<Args>(args)...);
	}

	template<typename T, typename... Args>
	ComponentRef<T> SetComponent(Entity entity, Args&&... args){
		return ReplaceComponent<T>(entity, std::forward<Args>(args)...);
	}

	template<typename T>
	T* GetComponent(Entity entity){
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return nullptr;
		IComponentStorage* storage = FindStorageByType<T>();
		return storage
			? static_cast<T*>(storage->GetRaw(entity))
			: nullptr;
	}

	template<typename T>
	const T* GetComponent(Entity entity) const {
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return nullptr;
		const IComponentStorage* storage = FindStorageByType<T>();
		return storage
			? static_cast<const T*>(storage->GetRaw(entity))
			: nullptr;
	}

	ComponentView GetComponentByID(Entity entity, ComponentTypeID typeID){
		auto typeIterator = m_idToTypeIndex.find(typeID);
		if(typeIterator == m_idToTypeIndex.end()) return {};
		auto storageIterator = m_storages.find(typeIterator->second);
		if(storageIterator == m_storages.end()) return {};
		void* data = storageIterator->second->GetRaw(entity);
		return data ? ComponentView{typeID, data} : ComponentView{};
	}

	ConstComponentView GetComponentByID(
		Entity entity,
		ComponentTypeID typeID
	) const {
		auto typeIterator = m_idToTypeIndex.find(typeID);
		if(typeIterator == m_idToTypeIndex.end()) return {};
		auto storageIterator = m_storages.find(typeIterator->second);
		if(storageIterator == m_storages.end()) return {};
		const void* data = storageIterator->second->GetRaw(entity);
		return data ? ConstComponentView{typeID, data} : ConstComponentView{};
	}

	template<typename TBase>
	std::vector<std::pair<Entity, TBase*>> GetAllBaseComponents(){
		std::vector<std::pair<Entity, TBase*>> result;
		for(const auto& [typeIndex, storage] : m_storages){
			auto adapterIterator = m_polymorphicAdapters.find(typeIndex);
			if(adapterIterator == m_polymorphicAdapters.end()) continue;
			for(Entity entity : storage->GetEntityList()){
				void* raw = storage->GetRaw(entity);
				IComponent* polymorphic = raw
					? adapterIterator->second(raw)
					: nullptr;
				if(auto* component = dynamic_cast<TBase*>(polymorphic)){
					result.emplace_back(entity, component);
				}
			}
		}
		return result;
	}

	template<typename T>
	uint32_t GetComponentGeneration(Entity entity) const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		return iterator != m_storages.end()
			? iterator->second->GetComponentGeneration(entity)
			: 0;
	}

	template<typename T>
	uint64_t GetStructureVersion() const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		return iterator != m_storages.end()
			? iterator->second->GetStructureVersion()
			: 0;
	}

	uint64_t GetRegistryStructureVersion() const noexcept {
		return m_structureVersion;
	}

	// Entityの生成・破棄で進むVersion (EntityRegistry側)。
	uint64_t GetEntityStructureVersion() const noexcept {
		return m_entityManager ? m_entityManager->GetStructureVersion() : 0;
	}

	// ISSUE-052: Registryと寿命を共にする派生Cache (TransformWorldCache等) の置き場。
	// Tは既定構築可能であること。初回呼び出しで作る (複数Workerから呼ばれてよい)。
	template<typename T>
	T& GetOrCreateAttachment(){
		std::lock_guard<std::mutex> lock(AttachmentMutex());
		std::shared_ptr<void>& slot = m_attachments[std::type_index(typeid(T))];
		if(!slot) slot = std::make_shared<T>();
		return *static_cast<T*>(slot.get());
	}

	template<typename T>
	ECSStorage::ComponentStorageStrategy GetStorageStrategy() const {
		auto iterator = m_storageStrategies.find(std::type_index(typeid(T)));
		return iterator != m_storageStrategies.end()
			? iterator->second
			: ECSStorage::ComponentStorageStrategy::SparseStable;
	}

	template<typename T>
	bool HasComponent(Entity entity) const {
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return false;
		auto maskIterator = m_entityMasks.find(entity);
		return maskIterator != m_entityMasks.end() &&
			TestComponentMaskBit(maskIterator->second, ComponentType::Get<T>());
	}

	bool IsEntityEnabledForDefaultQueries(Entity entity) const {
		auto iterator = m_entityMasks.find(entity);
		return iterator == m_entityMasks.end() ||
			(iterator->second & m_defaultQueryExcludedMask).none();
	}

	template<typename T>
	void RemoveComponent(Entity entity){
		assert(!ECSStructural::IsImmediateChangeForbidden() &&
			"RemoveComponent: Immediate structural change during schedule execution. "
			"Use EntityCommandBuffer instead");
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return;
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		if(iterator == m_storages.end()) return;
		const bool hadComponent = iterator->second->GetRaw(entity) != nullptr;
		if constexpr(std::is_base_of_v<IComponent, T>){
			if(T* component = static_cast<T*>(iterator->second->GetRaw(entity))){
				component->OnBeforeRemove(m_context);
			}
		}
		iterator->second->Remove(entity);
		auto maskIterator = m_entityMasks.find(entity);
		if(maskIterator != m_entityMasks.end()){
			const bool maskUpdated = TryResetComponentMaskBit(
				maskIterator->second,
				ComponentType::Get<T>()
			);
			assert(maskUpdated && "RemoveComponent: Entity component mask reset failed");
			(void)maskUpdated;
		}
		if(hadComponent){
			++m_structureVersion;
		}
	}

	void RemoveComponentByID(Entity entity, ComponentTypeID typeID){
		assert(!ECSStructural::IsImmediateChangeForbidden() &&
			"RemoveComponentByID: Immediate structural change during schedule execution. "
			"Use EntityCommandBuffer instead");
		auto typeIterator = m_idToTypeIndex.find(typeID);
		if(typeIterator == m_idToTypeIndex.end()) return;
		auto storageIterator = m_storages.find(typeIterator->second);
		if(storageIterator == m_storages.end()) return;
		const bool hadComponent = storageIterator->second->GetRaw(entity) != nullptr;
		if(void* raw = storageIterator->second->GetRaw(entity)){
			auto operations = m_componentOperations.find(typeID);
			if(operations != m_componentOperations.end() && operations->second.beforeRemove){
				operations->second.beforeRemove(raw, m_context);
			}
		}
		storageIterator->second->Remove(entity);
		auto maskIterator = m_entityMasks.find(entity);
		if(maskIterator != m_entityMasks.end()){
			const bool maskUpdated = TryResetComponentMaskBit(
				maskIterator->second,
				typeID
			);
			assert(maskUpdated && "RemoveComponentByID: Entity component mask reset failed");
			(void)maskUpdated;
		}
		if(hadComponent){
			++m_structureVersion;
		}
	}

	void OnEntityDestroyed(Entity entity){
		assert(!ECSStructural::IsImmediateChangeForbidden() &&
			"OnEntityDestroyed: Immediate structural change during schedule execution. "
			"Use EntityCommandBuffer instead");
		const bool hadMask = m_entityMasks.contains(entity);
		for(auto& [typeIndex, storage] : m_storages){
			if(void* raw = storage->GetRaw(entity)){
				auto type = m_typeToID.find(typeIndex);
				if(type != m_typeToID.end()){
					auto operations = m_componentOperations.find(type->second);
					if(operations != m_componentOperations.end() && operations->second.beforeRemove){
						operations->second.beforeRemove(raw, m_context);
					}
				}
			}
			storage->Remove(entity);
		}
		m_entityMasks.erase(entity);
		if(hadMask){
			++m_structureVersion;
		}
	}

	template<typename... Accesses>
	ECSQuery::ComponentQueryView<Accesses...> Query() const {
		ComponentMask required;
		([&required]{
			const ComponentTypeID typeID =
				ComponentType::Get<typename ECSQuery::ComponentType<Accesses>>();
			assert(IsComponentMaskIndexValid(typeID) &&
				"Query: Component type ID exceeds ComponentMask capacity");
			(void)TrySetComponentMaskBit(required, typeID);
		}(), ...);
		const uint64_t entityStructureVersion = m_entityManager
			? m_entityManager->GetStructureVersion()
			: 0;
		return ECSQuery::ComponentQueryView<Accesses...>(
			m_entityManager->GetAllAlive(),
			m_entityMasks,
			required,
			m_defaultQueryExcludedMask,
			m_entityManager ? m_entityManager->GetStructureVersionPointer() : nullptr,
			entityStructureVersion,
			&m_structureVersion,
			m_structureVersion
		);
	}

	template<typename... Components>
	auto ReadQuery() const {
		return Query<ECSQuery::Read<Components>...>();
	}

	template<typename... Components>
	std::vector<Entity> QueryEntities(){
		std::vector<Entity> result;
		const auto& aliveEntities = m_entityManager->GetAllAlive();
		ComponentMask required;
		([&required]{
			const ComponentTypeID typeID = ComponentType::Get<Components>();
			assert(IsComponentMaskIndexValid(typeID) &&
				"QueryEntities: Component type ID exceeds ComponentMask capacity");
			(void)TrySetComponentMaskBit(required, typeID);
		}(), ...);
		result.reserve(aliveEntities.size());
		for(Entity entity : aliveEntities){
			auto iterator = m_entityMasks.find(entity);
			if(iterator != m_entityMasks.end() &&
				(iterator->second & required) == required &&
				(iterator->second & m_defaultQueryExcludedMask).none()){
				result.push_back(entity);
			}
		}
		return result;
	}

	template<typename T>
	std::vector<Entity> FindAllEntitiesWithComponent() const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		return iterator != m_storages.end()
			? iterator->second->GetEntityList()
			: std::vector<Entity>{};
	}

	template<typename T>
	std::vector<Entity> FindEntitiesWithComponent() const {
		std::vector<Entity> entities = FindAllEntitiesWithComponent<T>();
		if constexpr(ECSStorage::ExcludeFromDefaultQueriesV<T>){
			return entities;
		}
		// 既定Queryから除外するComponent (Disabled等) を持つEntityが1つも無ければ、
		// Entityごとのmask検索を省く (ISSUE-030)。結果は同じ。
		if(!HasAnyDefaultQueryExcludedComponent()) return entities;
		std::erase_if(
			entities,
			[this](Entity entity){
				return !IsEntityEnabledForDefaultQueries(entity);
			}
		);
		return entities;
	}

	// 既定Query除外 (Disabled等) を問わず、DirectPaged Storageの全Componentを走査する。
	// DirectPagedでないTはfalseを返し、何もしない。
	template<typename T, typename Fn>
	bool ForEachDirectPagedComponentUnfiltered(Fn&& function){
		if constexpr(ECSStorage::IsTagComponentV<T>){
			return false;
		} else {
			const std::type_index typeIndex(typeid(T));
			auto strategyIterator = m_storageStrategies.find(typeIndex);
			if(strategyIterator == m_storageStrategies.end() ||
				strategyIterator->second !=
					ECSStorage::ComponentStorageStrategy::DirectPaged){
				return false;
			}
			auto storageIterator = m_storages.find(typeIndex);
			if(storageIterator == m_storages.end()) return false;
			auto* storage = static_cast<
				ECSStorage::DirectPagedComponentStorage<T>*
			>(storageIterator->second.get());
			storage->ForEachOccupied(function);
			return true;
		}
	}

	template<typename T>
	std::span<T> GetDenseComponentSpan(){
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		if(iterator == m_storages.end()) return {};
		auto* dense = dynamic_cast<DenseComponentPool<T>*>(iterator->second.get());
		return dense ? dense->Components() : std::span<T>{};
	}

	template<typename T>
	std::span<const Entity> GetDenseEntitySpan() const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		if(iterator == m_storages.end()) return {};
		auto* dense = dynamic_cast<const DenseComponentPool<T>*>(
			iterator->second.get()
		);
		return dense ? dense->Entities() : std::span<const Entity>{};
	}

	template<typename T, typename Fn>
	bool ForEachDirectPagedComponent(Fn&& function){
		const std::type_index typeIndex(typeid(T));
		auto strategyIterator = m_storageStrategies.find(typeIndex);
		if(strategyIterator == m_storageStrategies.end() ||
			strategyIterator->second !=
				ECSStorage::ComponentStorageStrategy::DirectPaged ||
			ECSStorage::IsTagComponentV<T>){
			return false;
		}
		auto storageIterator = m_storages.find(typeIndex);
		if(storageIterator == m_storages.end()) return false;
		auto* storage = static_cast<
			ECSStorage::DirectPagedComponentStorage<T>*
		>(storageIterator->second.get());
		storage->ForEachOccupied(
			[this, &function](Entity entity, T& component){
				if(IsEntityEnabledForDefaultQueries(entity)){
					function(entity, component);
				}
			}
		);
		return true;
	}

	template<typename T>
	bool ReserveComponentStorage(size_t expectedCount){
		const std::type_index typeIndex(typeid(T));
		auto storageIterator = m_storages.find(typeIndex);
		if(storageIterator == m_storages.end()) return false;
		auto strategyIterator = m_storageStrategies.find(typeIndex);
		if(strategyIterator != m_storageStrategies.end() &&
			strategyIterator->second ==
				ECSStorage::ComponentStorageStrategy::DirectPaged){
			if constexpr(ECSStorage::IsTagComponentV<T>){
				static_cast<ECSStorage::DirectPagedTagStorage<T>*>(
					storageIterator->second.get()
				)->ReservePageTable(static_cast<uint32_t>(expectedCount));
			} else {
				static_cast<ECSStorage::DirectPagedComponentStorage<T>*>(
					storageIterator->second.get()
				)->ReservePageTable(static_cast<uint32_t>(expectedCount));
			}
			return true;
		}
		const size_t capacityBefore = storageIterator->second->Capacity();
		storageIterator->second->Reserve(expectedCount);
		// Dense等は再確保でComponentが移動する。Component pointerを保持する
		// 派生Cache (ISSUE-052) が作り直すよう、構造変更として扱う。
		if(storageIterator->second->Capacity() != capacityBefore){
			++m_structureVersion;
		}
		return true;
	}

	template<typename T>
	bool PreallocateComponentPages(size_t pageCount){
		const std::type_index typeIndex(typeid(T));
		auto storageIterator = m_storages.find(typeIndex);
		auto strategyIterator = m_storageStrategies.find(typeIndex);
		if(storageIterator == m_storages.end() ||
			strategyIterator == m_storageStrategies.end() ||
			strategyIterator->second !=
				ECSStorage::ComponentStorageStrategy::DirectPaged){
			return false;
		}
		if constexpr(ECSStorage::IsTagComponentV<T>){
			static_cast<ECSStorage::DirectPagedTagStorage<T>*>(
				storageIterator->second.get()
			)->PreallocatePages(static_cast<uint32_t>(pageCount));
		} else {
			static_cast<ECSStorage::DirectPagedComponentStorage<T>*>(
				storageIterator->second.get()
			)->PreallocatePages(static_cast<uint32_t>(pageCount));
		}
		return true;
	}

	void SetRuntimeGrowthAllowed(bool allowed) noexcept {
		m_allowRuntimeGrowth = allowed;
		for(auto& [typeIndex, storage] : m_storages){
			(void)typeIndex;
			storage->SetRuntimeGrowthAllowed(allowed);
		}
	}

	bool IsRuntimeGrowthAllowed() const noexcept {
		return m_allowRuntimeGrowth;
	}

	template<typename T>
	size_t GetComponentStorageSize() const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		return iterator != m_storages.end() ? iterator->second->Size() : 0;
	}

	template<typename T>
	size_t GetComponentStorageCapacity() const {
		auto iterator = m_storages.find(std::type_index(typeid(T)));
		return iterator != m_storages.end()
			? iterator->second->Capacity()
			: 0;
	}

	std::vector<ComponentStorageTelemetryEntry>
	GetAllComponentStorageTelemetry() const {
		std::vector<ComponentStorageTelemetryEntry> entries;
		entries.reserve(m_storages.size());
		for(const auto& [typeIndex, storage] : m_storages){
			ComponentStorageTelemetryEntry entry;
			entry.name = typeIndex.name();
			auto typeIterator = m_typeToID.find(typeIndex);
			if(typeIterator != m_typeToID.end()){
				auto nameIterator = m_componentIDToName.find(typeIterator->second);
				if(nameIterator != m_componentIDToName.end() &&
					!nameIterator->second.empty()){
					entry.name = nameIterator->second;
				}
			}
			auto strategyIterator = m_storageStrategies.find(typeIndex);
			if(strategyIterator != m_storageStrategies.end()){
				entry.strategy = strategyIterator->second;
			}
			entry.telemetry = storage->Telemetry();
			entry.approximateBytes = storage->ApproximateMemoryBytes();
			entries.push_back(std::move(entry));
		}
		std::sort(
			entries.begin(),
			entries.end(),
			[](const auto& left, const auto& right){
				return left.name < right.name;
			}
		);
		return entries;
	}

	size_t GetTotalComponentStorageGrowthEventCount() const noexcept {
		size_t total = 0;
		for(const auto& [typeIndex, storage] : m_storages){
			(void)typeIndex;
			total += storage->GrowthEventCount();
		}
		return total;
	}

	void ResetAllComponentStoragePeakMetrics() noexcept {
		for(auto& [typeIndex, storage] : m_storages){
			(void)typeIndex;
			storage->ResetPeakMetrics();
		}
	}

	std::vector<ComponentView> GetAllComponentViewsOfEntitySorted(Entity entity){
		std::vector<ComponentView> components;
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return components;
		components.reserve(m_componentRegistrationOrder.size());
		for(const std::string& name : m_componentRegistrationOrder){
			auto idIterator = m_nameToComponentID.find(name);
			if(idIterator == m_nameToComponentID.end()) continue;
			ComponentView view = GetComponentByID(entity, idIterator->second);
			if(view) components.push_back(view);
		}
		return components;
	}

	std::vector<ComponentView> GetInspectorComponentViewsOfEntitySorted(
		Entity entity
	){
		std::vector<ComponentView> components =
			GetAllComponentViewsOfEntitySorted(entity);
		std::erase_if(
			components,
			[this](ComponentView view){
				return TestComponentMaskBit(
					m_entityHeaderComponentMask,
					view.typeID
				);
			}
		);
		return components;
	}

	std::vector<ComponentView> GetAllComponentsOfEntitySorted(Entity entity){
		return GetAllComponentViewsOfEntitySorted(entity);
	}

	std::string GetComponentName(ComponentTypeID typeID) const {
		auto iterator = m_componentOperations.find(typeID);
		return iterator != m_componentOperations.end()
			? iterator->second.name
			: std::string{};
	}

	std::string GetComponentName(ComponentView view) const {
		return GetComponentName(view.typeID);
	}

	YAML::Node EncodeComponent(ComponentView view) const {
		if(!view) return {};
		auto iterator = m_componentOperations.find(view.typeID);
		return iterator != m_componentOperations.end() && iterator->second.encode
			? iterator->second.encode(view.data)
			: YAML::Node{};
	}

	YAML::Node EncodeComponent(ConstComponentView view) const {
		if(!view) return {};
		auto iterator = m_componentOperations.find(view.typeID);
		return iterator != m_componentOperations.end() && iterator->second.encode
			? iterator->second.encode(const_cast<void*>(view.data))
			: YAML::Node{};
	}

	bool DecodeComponent(
		ComponentTypeID typeID,
		void* component,
		const YAML::Node& node
	) const {
		if(!component) return false;
		auto iterator = m_componentOperations.find(typeID);
		return iterator != m_componentOperations.end() && iterator->second.decode
			? iterator->second.decode(component, m_context, node)
			: false;
	}

	bool InspectComponent(ComponentView view, SceneContext* context) const {
		if(!view) return false;
		auto iterator = m_componentOperations.find(view.typeID);
		if(iterator == m_componentOperations.end() || !iterator->second.inspector){
			return false;
		}
		iterator->second.inspector(view.data, context);
		return true;
	}

	template<typename T, typename EncodeFn, typename DecodeFn, typename InspectorFn>
	void SetComponentOperations(
		EncodeFn&& encode,
		DecodeFn&& decode,
		InspectorFn&& inspector
	){
		const ComponentTypeID typeID = ComponentType::Get<T>();
		auto iterator = m_componentOperations.find(typeID);
		if(iterator == m_componentOperations.end()) return;
		iterator->second.encode =
			[function = std::forward<EncodeFn>(encode)](void* raw) mutable {
				return function(*static_cast<const T*>(raw));
			};
		iterator->second.decode =
			[function = std::forward<DecodeFn>(decode)](
				void* raw,
				SceneContext* context,
				const YAML::Node& node
			) mutable {
				return function(*static_cast<T*>(raw), context, node);
			};
		iterator->second.inspector =
			[function = std::forward<InspectorFn>(inspector)](
				void* raw,
				SceneContext* context
			) mutable {
				function(*static_cast<T*>(raw), context);
			};
	}

	bool AddDefaultComponentByRuntimeTypeName(
		Entity entity,
		const std::string& runtimeTypeName
	){
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return false;
		auto iterator = m_addDefaultComponentByRuntimeTypeName.find(runtimeTypeName);
		return iterator != m_addDefaultComponentByRuntimeTypeName.end()
			? iterator->second(entity)
			: false;
	}

	bool RemoveComponentByRuntimeTypeName(
		Entity entity,
		const std::string& runtimeTypeName
	){
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return false;
		auto iterator = m_removeComponentByRuntimeTypeName.find(runtimeTypeName);
		if(iterator == m_removeComponentByRuntimeTypeName.end()) return false;
		iterator->second(entity);
		return true;
	}

	const std::unordered_map<std::string, std::function<void(Entity)>>&
	GetAddableComponentList() const {
		return m_addComponentFuncs;
	}

	const std::unordered_map<Entity, ComponentMask>& GetEntityMasks() const {
		return m_entityMasks;
	}

	ComponentTypeID GetComponentIDByName(const std::string& name) const {
		auto iterator = m_nameToComponentID.find(name);
		return iterator != m_nameToComponentID.end()
			? iterator->second
			: INVALID_COMPONENT_TYPE_ID;
	}

	ComponentTypeID GetComponentIDByTypeIndex(
		const std::type_index& typeIndex
	) const {
		auto iterator = m_typeToID.find(typeIndex);
		return iterator != m_typeToID.end()
			? iterator->second
			: INVALID_COMPONENT_TYPE_ID;
	}

	const std::unordered_map<ComponentTypeID, std::string>&
	GetComponentIDToNameMap() const {
		return m_componentIDToName;
	}

private:
	using StorageAdder = std::function<bool(Entity, void*)>;

	// 型IDで引くStorageの直接表 (ISSUE-030: 毎Frameの全Entity走査でtype_indexの
	// hash検索を避ける)。StorageはRegisterComponentでだけ作られ削除されないため、
	// 表の更新もそこだけで行う（Schedule実行中は登録禁止なのでWorkerからの読み取りと競合しない）。
	bool HasAnyDefaultQueryExcludedComponent() const {
		if(m_defaultQueryExcludedMask.none()) return false;
		for(std::size_t typeID = 0; typeID < m_storageByTypeID.size(); ++typeID){
			if(typeID >= m_defaultQueryExcludedMask.size()) break;
			if(!m_defaultQueryExcludedMask.test(typeID)) continue;
			const IComponentStorage* storage = m_storageByTypeID[typeID];
			if(storage && storage->Size() > 0) return true;
		}
		// 表に無い型のStorageは存在しない (RegisterComponentでのみ作成)。
		return false;
	}

	template<typename T>
	IComponentStorage* FindStorageByType() const {
		const std::size_t typeID = static_cast<std::size_t>(ComponentType::Get<T>());
		return typeID < m_storageByTypeID.size()
			? m_storageByTypeID[typeID]
			: nullptr;
	}

	// 即時Component追加の内部実装（Review M-4 / H-4で内部専用化）。
	// 戻り生ポインタは同型の後続追加によるStorage再確保 / rehashで無効化しうる。
	// Registry内部（YAML Factory / Playback / Editor用Adder）だけが使用する。
	template<typename T, typename... Args>
	T* AddComponentRaw(Entity entity, Args&&... args){
		assert(!ECSStructural::IsImmediateChangeForbidden() &&
			"AddComponent: Immediate structural change during schedule execution. "
			"Use EntityCommandBuffer instead");
		assert(m_entityManager &&
			m_entityManager->IsAlive(entity) &&
			"AddComponent: Entity is not alive");
		if(!m_entityManager || !m_entityManager->IsAlive(entity)) return nullptr;

		const ComponentTypeID typeID = ComponentType::Get<T>();
		assert(IsComponentMaskIndexValid(typeID) &&
			"AddComponent: Component type ID exceeds ComponentMask capacity");
		if(!IsComponentMaskIndexValid(typeID)) return nullptr;

		const std::type_index typeIndex(typeid(T));
		if(!m_storages.contains(typeIndex)){
			if constexpr(
				ECSStorage::ComponentStoragePreference<T>::HasExplicitStrategy
			){
				RegisterComponent<T>(
					ECSStorage::ComponentStoragePreference<T>::Strategy
				);
			} else {
				RegisterComponent<T>(
					ECSStorage::ComponentStorageStrategy::SparseStable
				);
			}
		}

		auto adderIterator = m_storageAdders.find(typeIndex);
		if(adderIterator == m_storageAdders.end()){
			assert(false && "AddComponent: Storage adder is not registered");
			return nullptr;
		}

		T component(std::forward<Args>(args)...);
		if(!adderIterator->second(entity, &component)){
			return nullptr;
		}

		const bool maskUpdated = TrySetComponentMaskBit(m_entityMasks[entity], typeID);
		assert(maskUpdated && "AddComponent: Entity component mask update failed");
		if(!maskUpdated){
			RemoveComponent<T>(entity);
			return nullptr;
		}
		++m_structureVersion;
		return GetComponent<T>(entity);
	}

	template<typename T>
	void RegisterComponent(ECSStorage::ComponentStorageStrategy strategy){
		const std::type_index typeIndex(typeid(T));
		if(m_storages.contains(typeIndex)) return;
		assert(!ECSStructural::IsImmediateChangeForbidden() &&
			"RegisterComponent: Storage registration during schedule execution. "
			"Register component types before schedule execution");

		auto storage = ECSStorage::CreateComponentStorage<T>(strategy);
		assert(storage && "RegisterComponent: Storage creation failed");
		IComponentStorage* rawStorage = storage.get();
		rawStorage->SetRuntimeGrowthAllowed(m_allowRuntimeGrowth);

		switch(strategy){
		case ECSStorage::ComponentStorageStrategy::Dense:
		case ECSStorage::ComponentStorageStrategy::Archetype: {
			auto* typedStorage = static_cast<DenseComponentPool<T>*>(rawStorage);
			m_storageAdders[typeIndex] =
				[typedStorage](Entity entity, void* rawComponent){
					return typedStorage->Add(
						entity,
						std::move(*static_cast<T*>(rawComponent))
					);
				};
			break;
		}
		case ECSStorage::ComponentStorageStrategy::DirectPaged:
			if constexpr(ECSStorage::IsTagComponentV<T>){
				auto* typedStorage = static_cast<
					ECSStorage::DirectPagedTagStorage<T>*
				>(rawStorage);
				m_storageAdders[typeIndex] =
					[typedStorage](Entity entity, void*){
						return typedStorage->Add(entity);
					};
			} else {
				auto* typedStorage = static_cast<
					ECSStorage::DirectPagedComponentStorage<T>*
				>(rawStorage);
				m_storageAdders[typeIndex] =
					[typedStorage](Entity entity, void* rawComponent){
						return typedStorage->Add(
							entity,
							std::move(*static_cast<T*>(rawComponent))
						);
					};
			}
			break;
		case ECSStorage::ComponentStorageStrategy::SparseStable: {
			auto* typedStorage = static_cast<SparseStorage<T>*>(rawStorage);
			m_storageAdders[typeIndex] =
				[typedStorage](Entity entity, void* rawComponent){
					return typedStorage->Add(
						entity,
						std::move(*static_cast<T*>(rawComponent))
					);
				};
			break;
		}
		}

		m_storageStrategies[typeIndex] = strategy;
		m_storages[typeIndex] = std::move(storage);
		const std::size_t typeID = static_cast<std::size_t>(ComponentType::Get<T>());
		if(typeID >= m_storageByTypeID.size()){
			m_storageByTypeID.resize(typeID + 1, nullptr);
		}
		m_storageByTypeID[typeID] = rawStorage;
	}

	SceneContext* m_context = nullptr;
	EntityRegistry* m_entityManager = nullptr;
	std::unordered_map<std::type_index, std::unique_ptr<IComponentStorage>> m_storages;
	std::vector<IComponentStorage*> m_storageByTypeID;
	std::unordered_map<std::type_index, StorageAdder> m_storageAdders;
	std::unordered_map<std::type_index, ECSStorage::ComponentStorageStrategy>
		m_storageStrategies;
	std::unordered_map<std::type_index, ComponentTypeID> m_typeToID;
	std::unordered_map<ComponentTypeID, std::type_index> m_idToTypeIndex;
	std::unordered_map<Entity, ComponentMask> m_entityMasks;
	ComponentMask m_defaultQueryExcludedMask;
	ComponentMask m_entityHeaderComponentMask;
	std::unordered_map<ComponentTypeID, ComponentOperations> m_componentOperations;
	std::unordered_map<std::string, YAMLCreator> m_yamlFactory;
	std::unordered_map<std::string, std::function<void(Entity)>> m_addComponentFuncs;
	std::unordered_map<std::string, std::function<bool(Entity)>>
		m_addDefaultComponentByRuntimeTypeName;
	std::unordered_map<std::string, std::function<void(Entity)>>
		m_removeComponentByRuntimeTypeName;
	std::unordered_map<std::string, ComponentTypeID> m_nameToComponentID;
	std::unordered_map<ComponentTypeID, std::string> m_componentIDToName;
	std::unordered_map<std::type_index, std::function<IComponent*(void*)>>
		m_polymorphicAdapters;
	std::vector<std::string> m_componentRegistrationOrder;
	uint64_t m_structureVersion = 0;
	bool m_allowRuntimeGrowth = true;
	// GetOrCreateAttachment<T>の置き場 (ISSUE-052)。
	std::unordered_map<std::type_index, std::shared_ptr<void>> m_attachments;

	static std::mutex& AttachmentMutex(){
		static std::mutex mutex;
		return mutex;
	}
};

// AddComponent / ReplaceComponent / SetComponentの戻り型定義。
// 本ヘッダ利用側でComponentRef<T>が常に完全型になるよう末尾でincludeする。
#include "Reference/ComponentRef.h"
