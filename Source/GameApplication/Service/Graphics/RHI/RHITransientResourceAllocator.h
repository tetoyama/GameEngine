// =======================================================================
// RHITransientResourceAllocator.h
//
// Frame Graph用のTransient資源Allocator（Backend非依存）。
// D3D11はPlaced Resource / Heap Aliasingを持たないため、
// 「同一Descの物理資源を、寿命（Execution Index区間）が重ならない論理資源間で使い回す」
// ことでAliasing相当を実現する。物理資源はGraph実行を跨いでPoolに残り、
// 別View（Editor → Player）のGraphでも再利用される。一定Frame未使用で解放する。
//
// Desc   : operator== を持つ値型（Format / Size / Bind等）
// Physical: Backend資源（unique_ptr等で保持できるMove可能型）
// =======================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace RHI {

template<typename Desc, typename Physical>
class TransientResourceAllocator {
public:
	using Factory = std::function<std::unique_ptr<Physical>(const Desc&)>;

	struct Request {
		Desc desc{};
		uint32_t firstExecutionIndex = 0;
		uint32_t lastExecutionIndex = 0;
	};

	static constexpr uint32_t InvalidSlot = (std::numeric_limits<uint32_t>::max)();

	struct Stats {
		size_t physicalCount = 0;      // Pool内の物理資源数
		size_t requestCount = 0;       // 直近Assignの論理資源数
		size_t aliasedCount = 0;       // 直近Assignで他論理資源と物理を共有した数
		size_t createdThisFrame = 0;
		size_t releasedThisFrame = 0;
	};

	// 1 Graph分の要求に物理Slotを割り当てる。戻り値はrequestsと同順のSlot（失敗時InvalidSlot）。
	// 物理資源はGraph間で共有される。同一Frame内の別Graphで同じ物理資源を使ってよいのは、
	// Graphが逐次実行され、Graph外へ持ち出さない（Transient契約）ため。
	std::vector<uint32_t> Assign(const std::vector<Request>& requests, const Factory& factory){
		std::vector<uint32_t> slots(requests.size(), InvalidSlot);
		std::vector<uint32_t> busyUntil(m_entries.size(), kFree);
		m_stats.requestCount = requests.size();
		m_stats.aliasedCount = 0;

		// 開始順に割り当てる（区間スケジューリング）。
		std::vector<size_t> order(requests.size());
		for(size_t index = 0; index < order.size(); ++index) order[index] = index;
		std::stable_sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs){
			return requests[lhs].firstExecutionIndex < requests[rhs].firstExecutionIndex;
		});

		std::vector<uint8_t> shared(m_entries.size(), 0);
		for(size_t requestIndex : order){
			const Request& request = requests[requestIndex];
			uint32_t chosen = InvalidSlot;
			for(uint32_t slot = 0; slot < m_entries.size(); ++slot){
				Entry& entry = m_entries[slot];
				if(!entry.physical || !(entry.desc == request.desc)) continue;
				if(busyUntil[slot] != kFree && busyUntil[slot] >= request.firstExecutionIndex) continue;
				chosen = slot;
				break;
			}
			if(chosen == InvalidSlot){
				std::unique_ptr<Physical> physical = factory ? factory(request.desc) : nullptr;
				if(!physical) continue;
				chosen = AllocateEntry();
				m_entries[chosen].desc = request.desc;
				m_entries[chosen].physical = std::move(physical);
				if(busyUntil.size() < m_entries.size()) busyUntil.resize(m_entries.size(), kFree);
				if(shared.size() < m_entries.size()) shared.resize(m_entries.size(), 0);
				++m_stats.createdThisFrame;
			}
			else if(busyUntil[chosen] != kFree){
				++m_stats.aliasedCount;
				shared[chosen] = 1;
			}
			busyUntil[chosen] = request.lastExecutionIndex;
			m_entries[chosen].lastUsedFrame = m_frame;
			slots[requestIndex] = chosen;
		}
		m_stats.physicalCount = LiveCount();
		return slots;
	}

	Physical* Get(uint32_t slot) noexcept {
		return slot < m_entries.size() ? m_entries[slot].physical.get() : nullptr;
	}

	const Desc* DescOf(uint32_t slot) const noexcept {
		return slot < m_entries.size() && m_entries[slot].physical ? &m_entries[slot].desc : nullptr;
	}

	// Frame終端で呼ぶ。retainFrames以上使われていない物理資源を解放する。
	void EndFrame(uint64_t retainFrames = 120){
		m_stats.releasedThisFrame = 0;
		for(Entry& entry : m_entries){
			if(!entry.physical) continue;
			if(m_frame - entry.lastUsedFrame >= retainFrames){
				entry.physical.reset();
				++m_stats.releasedThisFrame;
			}
		}
		++m_frame;
		m_stats.createdThisFrame = 0;
		m_stats.physicalCount = LiveCount();
	}

	void Clear(){
		m_entries.clear();
		m_stats = {};
	}

	const Stats& GetStats() const noexcept { return m_stats; }
	uint64_t FrameIndex() const noexcept { return m_frame; }

private:
	static constexpr uint32_t kFree = (std::numeric_limits<uint32_t>::max)();

	struct Entry {
		Desc desc{};
		std::unique_ptr<Physical> physical;
		uint64_t lastUsedFrame = 0;
	};

	uint32_t AllocateEntry(){
		for(uint32_t slot = 0; slot < m_entries.size(); ++slot){
			if(!m_entries[slot].physical) return slot;
		}
		m_entries.emplace_back();
		return static_cast<uint32_t>(m_entries.size() - 1);
	}

	size_t LiveCount() const noexcept {
		size_t count = 0;
		for(const Entry& entry : m_entries) if(entry.physical) ++count;
		return count;
	}

	std::vector<Entry> m_entries;
	uint64_t m_frame = 1;
	Stats m_stats;
};

} // namespace RHI
