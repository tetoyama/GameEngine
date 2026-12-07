// =======================================================================
//
// RenderWorld.h
//
// Step 18-A: ECS Worldから抽出されたFrame-local描画データの所有境界。
// Dynamic Packet、Static Batch派生データ、View Cullingを同じ世代で管理する。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>

#include "Scene/System/Render/Culling/RenderPacketViewCulling.h"
#include "Scene/System/Render/RenderSystem/RenderPacket/RenderPacketBuffer.h"

class RenderWorld final {
public:
	RenderWorld() = default;
	RenderWorld(const RenderWorld&) = delete;
	RenderWorld& operator=(const RenderWorld&) = delete;
	RenderWorld(RenderWorld&&) = delete;
	RenderWorld& operator=(RenderWorld&&) = delete;

	void BeginFrame(std::uint64_t generation){
		m_packets.BeginFrame(generation);
		m_visibility.BeginFrame(generation);
	}

	void Publish(std::span<const RenderPacketWorkerBuffer> workerBuffers){
		m_packets.Merge(workerBuffers);
	}

	// ISSUE-052: 前Frameに公開したPacket列を今Frameの結果として使う
	// (RenderWorldExtractionの差分更新)。公開済みPacketが無ければfalse。
	bool BeginReusedFrame(std::uint64_t generation){
		if(!m_packets.BeginReusedFrame(generation)) return false;
		m_visibility.BeginFrame(generation);
		return true;
	}

	// RenderWorldExtractionの差分更新状態 (型はExtraction側だけが知る)。
	std::shared_ptr<void>& ExtractionStateSlot() noexcept {
		return m_extractionState;
	}

	void Reset() noexcept {
		m_cullingCandidates.Clear();
		m_packets.BeginFrame(0);
		m_packets.Reset();
		m_visibility.BeginFrame(0);
		m_lastSubmittedGeneration = 0;
		m_previousTransforms.clear();
		m_extractionState.reset();
	}

	bool MarkSubmitted() noexcept {
		if(!m_packets.IsReady()) return false;
		m_lastSubmittedGeneration = m_packets.Generation();
		return true;
	}

	bool IsReady() const noexcept {
		return m_packets.IsReady();
	}

	bool IsCurrentFrameSubmitted() const noexcept {
		return m_packets.IsReady() &&
			m_lastSubmittedGeneration == m_packets.Generation();
	}

	std::uint64_t Generation() const noexcept {
		return m_packets.Generation();
	}

	std::uint64_t LastSubmittedGeneration() const noexcept {
		return m_lastSubmittedGeneration;
	}

	// Step 18-A移行中だけ使用する互換入口。
	// RenderSystem.cppがMarkSubmitted()へ直接移行した段階で削除する。
	void RecordSubmittedGeneration(std::uint64_t generation) noexcept {
		m_lastSubmittedGeneration = generation;
	}

	RenderPacketFrameBuffer& Packets() noexcept {
		return m_packets;
	}

	const RenderPacketFrameBuffer& Packets() const noexcept {
		return m_packets;
	}

	CullingVisibilitySet& Visibility() noexcept {
		return m_visibility;
	}

	const CullingVisibilitySet& Visibility() const noexcept {
		return m_visibility;
	}

	const StaticBatchCandidateStorage& StaticBatchCandidates() const noexcept {
		return m_packets.StaticBatchCandidates();
	}

	const StaticBatchPacketCache& StaticBatchCache() const noexcept {
		return m_packets.StaticBatchCache();
	}

	const StaticBatchInstanceDataBuffer& StaticBatchInstances() const noexcept {
		return m_packets.StaticBatchInstances();
	}

	void PrepareView(const RenderPacketCullingView& view){
		RenderPacketViewCulling::Prepare(m_visibility, m_packets, view, &m_cullingCandidates);
	}

	bool ShouldRender(
		const RenderPacketCullingView& view,
		const RenderPacket& packet
	) const {
		return RenderPacketViewCulling::ShouldRender(
			m_visibility,
			view,
			packet
		);
	}

	// Motion Vector用の前Frame World行列キャッシュ。
	// Extractionが (SceneContextID, Entity) ごとに今Frameの行列と交換し、
	// 前Frameの行列を返す。EndPreviousTransformFrameで今Frame触れなかった項目を捨てる。
	bool ExchangePreviousWorld(
		std::uint32_t sceneContextID,
		std::uint64_t entityPackedValue,
		const RenderPacketMatrix4x4& current,
		RenderPacketMatrix4x4& previous
	){
		const std::uint64_t key =
			(entityPackedValue * 0x9e3779b97f4a7c15ull) ^ sceneContextID;
		PreviousTransformEntry& entry = m_previousTransforms[key];
		const bool found = entry.generation != 0 &&
			entry.sceneContextID == sceneContextID &&
			entry.entityPackedValue == entityPackedValue;
		previous = found ? entry.matrix : current;
		// 同一Frameで同じEntityから複数Packet (Model + Billboard等) が出ても
		// 2個目以降が今Frameの値を前Frameとして読まないようにする。
		if(found && entry.generation == m_previousTransformGeneration){
			previous = entry.previous;
			return entry.hadPrevious;
		}
		entry.previous = previous;
		entry.hadPrevious = found;
		entry.matrix = current;
		entry.sceneContextID = sceneContextID;
		entry.entityPackedValue = entityPackedValue;
		entry.generation = m_previousTransformGeneration;
		return found;
	}

	// ISSUE-052 差分更新Frame用 (Begin/EndPreviousTransformFrameの外で呼ぶ)。
	// 動いたEntityの前Frame行列を今の値と入れ替える。Entryは次の全件Frameまで保持する。
	bool AdvancePreviousWorld(
		std::uint32_t sceneContextID,
		std::uint64_t entityPackedValue,
		const RenderPacketMatrix4x4& current,
		RenderPacketMatrix4x4& previous
	){
		const std::uint64_t key =
			(entityPackedValue * 0x9e3779b97f4a7c15ull) ^ sceneContextID;
		PreviousTransformEntry& entry = m_previousTransforms[key];
		const bool found = entry.generation != 0 &&
			entry.sceneContextID == sceneContextID &&
			entry.entityPackedValue == entityPackedValue;
		previous = found ? entry.matrix : current;
		entry.previous = previous;
		entry.hadPrevious = found;
		entry.matrix = current;
		entry.sceneContextID = sceneContextID;
		entry.entityPackedValue = entityPackedValue;
		entry.generation = m_previousTransformGeneration;
		return found;
	}

	void BeginPreviousTransformFrame() noexcept {
		++m_previousTransformGeneration;
		if(m_previousTransformGeneration == 0) m_previousTransformGeneration = 1;
	}

	void EndPreviousTransformFrame(){
		for(auto it = m_previousTransforms.begin(); it != m_previousTransforms.end();){
			if(it->second.generation != m_previousTransformGeneration){
				it = m_previousTransforms.erase(it);
			} else {
				++it;
			}
		}
	}

	void ResetPreviousTransforms() noexcept {
		m_previousTransforms.clear();
	}

private:
	struct PreviousTransformEntry {
		RenderPacketMatrix4x4 matrix;
		RenderPacketMatrix4x4 previous;
		std::uint64_t entityPackedValue = 0;
		std::uint64_t generation = 0;
		std::uint32_t sceneContextID = 0;
		bool hadPrevious = false;
	};

	std::unordered_map<std::uint64_t, PreviousTransformEntry> m_previousTransforms;
	std::uint64_t m_previousTransformGeneration = 1;
	RenderPacketFrameBuffer m_packets;
	CullingVisibilitySet m_visibility;
	// Shadow Light / Cascade等の複数Viewで共有するFrame内Culling候補（PrepareView用）。
	RenderPacketViewCulling::CullingCandidateCache m_cullingCandidates;
	std::uint64_t m_lastSubmittedGeneration = 0;
	std::shared_ptr<void> m_extractionState;
};
