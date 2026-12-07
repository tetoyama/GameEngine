// =======================================================================
//
// TransformWorldCache.h
//
// ISSUE-052: Transformの変更検知とWorld行列のCache (ComponentRegistry単位)。
//
// 変更検知の方式:
//   TransformComponentの position / scale / parent は public field で、Engine・Game・
//   Script.dll の数百箇所から直接書かれる (Inspector, Gizmo, Undo, Physics同期,
//   Animation, Script, Scene Load ...)。書き込み経路ごとに dirty を立てる方式では
//   1箇所の取りこぼしが「描画が古いまま」のバグになるため、Sync() のたびに
//   全Transformの local 値 (48 byte) を前回値と比較して dirty を決める。
//   DirectPaged Storage を直接走査するので Entity ごとの hash 検索は無い。
//
//   dirty な Entity と、祖先が dirty な Entity (親が変わったら子孫も) だけ
//   TransformMath::CalculateWorldMatrix で World 行列を作り直す。計算式は従来と
//   同じ関数なので、結果は従来の毎Frame計算とビット単位で一致する。
//   World 行列のビットが変わった時だけ worldRevision を進める。
//
// 利用側 (Bounds.Update, Packet.Build) は Sync() が返す lock を保持している間に
// Find() で worldRevision / localRevision と World 行列を読み、前回使った revision と比べる。
// localDirty / worldChanged は「直前のSyncから」の変化なので、Syncが1Frameに複数回
// 呼ばれる利用側は revision の方を使うこと。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include <DirectXMath.h>

#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"

struct TransformLocalSnapshot {
	float position[3] = {0.0f, 0.0f, 0.0f};
	float rotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
	float scale[3] = {1.0f, 1.0f, 1.0f};
	std::uint64_t parent = 0;

	static TransformLocalSnapshot From(const TransformComponent& transform) noexcept {
		TransformLocalSnapshot snapshot;
		snapshot.position[0] = transform.position.x;
		snapshot.position[1] = transform.position.y;
		snapshot.position[2] = transform.position.z;
		const DirectX::XMFLOAT4& rotation = transform.GetRotation();
		snapshot.rotation[0] = rotation.x;
		snapshot.rotation[1] = rotation.y;
		snapshot.rotation[2] = rotation.z;
		snapshot.rotation[3] = rotation.w;
		snapshot.scale[0] = transform.scale.x;
		snapshot.scale[1] = transform.scale.y;
		snapshot.scale[2] = transform.scale.z;
		snapshot.parent = transform.parent.GetPackedValue();
		return snapshot;
	}

	bool SameBits(const TransformLocalSnapshot& other) const noexcept {
		return std::memcmp(this, &other, sizeof(TransformLocalSnapshot)) == 0;
	}
};
static_assert(sizeof(TransformLocalSnapshot) == 48, "TransformLocalSnapshot must have no padding");

struct TransformWorldSyncStats {
	std::size_t transforms = 0;
	std::size_t localChanged = 0;
	std::size_t worldRecomputed = 0;
	std::size_t worldChanged = 0;
	std::size_t removed = 0;
};

class TransformWorldCache {
public:
	struct Entry {
		TransformLocalSnapshot local{};
		DirectX::XMFLOAT4X4 world{};
		// 0 = 未計算。World行列のビットが変わるたびにCache内で単調増加する。
		std::uint64_t worldRevision = 0;
		// local値 (position / rotation / scale / parent) が変わるたびに進む。
		std::uint64_t localRevision = 0;
		std::uint32_t generation = 0;
		std::uint32_t seenStamp = 0;
		std::uint32_t resolvedStamp = 0;
		bool present = false;
		bool localDirty = false;
		bool worldChanged = false;
		bool resolving = false;
	};

	TransformWorldCache() = default;
	TransformWorldCache(const TransformWorldCache&) = delete;
	TransformWorldCache& operator=(const TransformWorldCache&) = delete;

	// 全Transformを前回値と比較し、必要なEntityのWorld行列を作り直す。
	// 戻り値のlockを保持している間、Find()の結果は他のSync()に書き換えられない。
	[[nodiscard]] std::unique_lock<std::mutex> Sync(ComponentRegistry& registry){
		std::unique_lock<std::mutex> lock(m_mutex);
		SyncLocked(registry);
		return lock;
	}

	// 今回のSyncで見つかったTransformのEntry。無い / 世代違いはnullptr。
	const Entry* Find(Entity entity) const noexcept {
		if(!entity) return nullptr;
		const std::uint32_t index = entity.GetIndex();
		if(index >= m_entries.size()) return nullptr;
		const Entry& entry = m_entries[index];
		if(!entry.present ||
			entry.seenStamp != m_stamp ||
			entry.generation != entity.GetGeneration()){
			return nullptr;
		}
		return &entry;
	}

	static DirectX::XMMATRIX LoadWorld(const Entry& entry) noexcept {
		return DirectX::XMLoadFloat4x4(&entry.world);
	}

	const TransformWorldSyncStats& LastStats() const noexcept { return m_stats; }

	// 全Entityを次回Syncで再計算させる (Debug用)。
	void Invalidate(){
		std::lock_guard<std::mutex> lock(m_mutex);
		for(Entry& entry : m_entries){
			entry.present = false;
			entry.worldRevision = 0;
		}
	}

private:
	void SyncLocked(ComponentRegistry& registry){
		++m_stamp;
		if(m_stamp == 0) m_stamp = 1;
		m_stats = {};
		m_seen.clear();

		auto visit = [this](Entity entity, TransformComponent& transform){
			const std::uint32_t index = entity.GetIndex();
			if(index >= m_entries.size()){
				m_entries.resize(static_cast<std::size_t>(index) + 1);
				m_components.resize(static_cast<std::size_t>(index) + 1, nullptr);
			}
			Entry& entry = m_entries[index];
			const TransformLocalSnapshot snapshot = TransformLocalSnapshot::From(transform);
			if(!entry.present || entry.generation != entity.GetGeneration()){
				entry = Entry{};
				entry.generation = entity.GetGeneration();
				entry.local = snapshot;
				entry.localDirty = true;
			}else if(!entry.local.SameBits(snapshot)){
				entry.local = snapshot;
				entry.localDirty = true;
			}else{
				entry.localDirty = false;
			}
			if(entry.localDirty){
				entry.localRevision = ++m_revisionCounter;
				++m_stats.localChanged;
			}
			entry.present = true;
			entry.seenStamp = m_stamp;
			entry.worldChanged = false;
			m_components[index] = &transform;
			m_seen.push_back(index);
		};

		if(!registry.ForEachDirectPagedComponentUnfiltered<TransformComponent>(visit)){
			// DirectPagedでない構成 (想定外) は一覧 + 個別取得で同じことをする。
			for(Entity entity : registry.FindAllEntitiesWithComponent<TransformComponent>()){
				if(TransformComponent* transform =
					registry.GetComponent<TransformComponent>(entity)){
					visit(entity, *transform);
				}
			}
		}
		m_stats.transforms = m_seen.size();

		// 前回いて今回いないEntry (Transform削除 / Entity破棄) を無効にする。
		for(std::uint32_t index : m_previousSeen){
			Entry& entry = m_entries[index];
			if(entry.present && entry.seenStamp != m_stamp){
				entry.present = false;
				entry.worldRevision = 0;
				m_components[index] = nullptr;
				++m_stats.removed;
			}
		}

		for(std::uint32_t index : m_seen){
			Resolve(index, registry);
		}
		m_previousSeen.swap(m_seen);
	}

	// 戻り値: このSyncでWorld行列が変わったか。祖先を先に解決する。
	bool Resolve(std::uint32_t index, ComponentRegistry& registry){
		Entry& entry = m_entries[index];
		if(entry.resolvedStamp == m_stamp) return entry.worldChanged;
		// 循環参照: CalculateWorldMatrixは循環を打ち切って計算するので、安全側で再計算させる。
		if(entry.resolving) return true;
		entry.resolving = true;

		const TransformComponent* transform = m_components[index];
		bool parentChanged = false;
		if(transform && transform->parent){
			const Entity parent = transform->parent;
			const std::uint32_t parentIndex = parent.GetIndex();
			const bool parentTracked =
				parentIndex < m_entries.size() &&
				m_entries[parentIndex].present &&
				m_entries[parentIndex].seenStamp == m_stamp &&
				m_entries[parentIndex].generation == parent.GetGeneration();
			// 親がTransformを持たない / 破棄済みの参照は追跡できないので毎回計算する (稀)。
			parentChanged = parentTracked
				? Resolve(parentIndex, registry)
				: true;
		}

		Entry& self = m_entries[index];
		if(transform &&
			(self.localDirty || parentChanged || self.worldRevision == 0)){
			++m_stats.worldRecomputed;
			DirectX::XMFLOAT4X4 world{};
			DirectX::XMStoreFloat4x4(
				&world,
				TransformMath::CalculateWorldMatrix(*transform, &registry)
			);
			if(self.worldRevision == 0 ||
				std::memcmp(&world, &self.world, sizeof(world)) != 0){
				self.world = world;
				self.worldRevision = ++m_revisionCounter;
				self.worldChanged = true;
				++m_stats.worldChanged;
			}
		}
		self.resolving = false;
		self.resolvedStamp = m_stamp;
		return self.worldChanged;
	}

	std::mutex m_mutex;
	std::vector<Entry> m_entries;
	std::vector<TransformComponent*> m_components;
	std::vector<std::uint32_t> m_seen;
	std::vector<std::uint32_t> m_previousSeen;
	std::uint32_t m_stamp = 0;
	std::uint64_t m_revisionCounter = 0;
	TransformWorldSyncStats m_stats;
};

// Registry instanceごとに一意なID。Scene再読込で同じアドレス・同じ構造Versionの
// Registryが作られても、前のRegistryへのpointerを持つCacheを使わないための判定に使う。
struct RegistryInstanceId {
	std::uint64_t value = Next();

	static std::uint64_t Next() noexcept {
		static std::atomic<std::uint64_t> counter{0};
		return ++counter;
	}
};

inline std::uint64_t GetRegistryInstanceId(ComponentRegistry& registry){
	return registry.GetOrCreateAttachment<RegistryInstanceId>().value;
}

// Registryにぶら下がるCacheを返す (初回に作る)。
inline TransformWorldCache& GetTransformWorldCache(ComponentRegistry& registry){
	return registry.GetOrCreateAttachment<TransformWorldCache>();
}
