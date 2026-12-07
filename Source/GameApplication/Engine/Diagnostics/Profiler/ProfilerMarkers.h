// =======================================================================
//
// ProfilerMarkers.h
//
// 階層付きの CPU Scope Marker (ISSUE-073)。
//
//   void Foo(){
//       PROFILE_SCOPE("Foo");            // 文字列リテラル (静的寿命) をそのまま使う
//       PROFILE_SCOPE_DYNAMIC(task.name); // 寿命の短い文字列は Intern して使う
//   }
//
// - 記録していない時のコストは atomic<bool> の relaxed load 1回だけ (Marker は何も積まない)。
// - 記録中は Thread ごとの thread_local Stack で入れ子を管理し、Scope 終了時に
//   完了 Event {名前, 開始, 終了, 深さ} を Thread 専用 Buffer へ追加する (Buffer の Mutex は
//   通常この Thread しか取らないので競合しない)。
// - FrameProfiler が Frame 終端で Drain() し、全 Thread の完了 Event をまとめて取り出す。
// - Header only (std のみ)。Smoke Test / Portable Player からも include できる。
//   inline 変数は Module (exe / DLL) ごとに別実体になるので、Script DLL からは
//   ScriptProfilerAPI (ScriptModuleAPI.h) 経由で Engine 側の Collector へ記録する。
//
// =======================================================================
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace profiler {

// Profiler 共通の時刻 (steady_clock の ns)。
inline std::int64_t NowNanoseconds() noexcept {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()
	).count();
}

// 完了した Scope 1つ。name は静的寿命 (リテラル or Intern 済み) の文字列。
struct RawMarkerEvent {
	const char* name = nullptr;
	std::int64_t beginNs = 0;
	std::int64_t endNs = 0;
	std::uint32_t depth = 0;
};

struct RawThreadEvents {
	std::uint32_t threadId = 0;   // Collector 内の登録順 (0 = 最初に記録した Thread)
	std::string name;
	std::vector<RawMarkerEvent> events;
};

class MarkerCollector {
public:
	static MarkerCollector& Instance() {
		static MarkerCollector instance;
		return instance;
	}

	bool IsCapturing() const noexcept {
		return m_capturing.load(std::memory_order_relaxed);
	}

	void SetCapturing(bool capturing) noexcept {
		m_capturing.store(capturing, std::memory_order_relaxed);
	}

	// 寿命の短い文字列を Collector の寿命まで保持する。同じ文字列には同じポインタを返す。
	const char* Intern(std::string_view text) {
		std::scoped_lock lock(m_internMutex);
		auto it = m_interned.find(std::string(text));
		if(it == m_interned.end()) it = m_interned.emplace(text).first;
		return it->c_str();
	}

	// この Thread の表示名 (Timeline の Lane 名)。記録前に呼んでもよい。
	void SetCurrentThreadName(std::string_view name) {
		ThreadBuffer& buffer = CurrentBuffer();
		std::scoped_lock lock(buffer.mutex);
		buffer.name.assign(name.data(), name.size());
	}

	// 記録中でなければ false を返し、何も積まない (対になる End は呼ばないこと)。
	bool Begin(const char* name) {
		if(!IsCapturing()) return false;
		ThreadState& state = CurrentState();
		state.stack.push_back({ name ? name : "(null)", NowNanoseconds() });
		return true;
	}

	bool BeginDynamic(std::string_view name) {
		if(!IsCapturing()) return false;
		return Begin(Intern(name));
	}

	// Begin が true を返した Scope に対してだけ呼ぶ。
	void End() {
		const std::int64_t endNs = NowNanoseconds();
		ThreadState& state = CurrentState();
		if(state.stack.empty()) return;
		const OpenScope open = state.stack.back();
		state.stack.pop_back();
		ThreadBuffer& buffer = *state.buffer;
		std::scoped_lock lock(buffer.mutex);
		buffer.events.push_back({
			open.name,
			open.beginNs,
			endNs,
			static_cast<std::uint32_t>(state.stack.size())
		});
	}

	// 全 Thread の完了 Event を取り出す (Event の無い Thread は返さない)。
	std::vector<RawThreadEvents> Drain() {
		std::vector<std::shared_ptr<ThreadBuffer>> buffers;
		{
			std::scoped_lock lock(m_registryMutex);
			buffers = m_buffers;
		}
		std::vector<RawThreadEvents> result;
		for(const std::shared_ptr<ThreadBuffer>& buffer : buffers){
			std::scoped_lock lock(buffer->mutex);
			if(buffer->events.empty()) continue;
			RawThreadEvents thread;
			thread.threadId = buffer->threadId;
			thread.name = buffer->name.empty()
				? "Thread " + std::to_string(buffer->threadId)
				: buffer->name;
			thread.events.swap(buffer->events);
			buffer->events.reserve(thread.events.size());
			result.push_back(std::move(thread));
		}
		return result;
	}

	// 記録を止めた時の後始末。完了済み Event を捨てる (開いている Scope は各 Thread の Stack に残る)。
	void DiscardPending() {
		std::vector<std::shared_ptr<ThreadBuffer>> buffers;
		{
			std::scoped_lock lock(m_registryMutex);
			buffers = m_buffers;
		}
		for(const std::shared_ptr<ThreadBuffer>& buffer : buffers){
			std::scoped_lock lock(buffer->mutex);
			buffer->events.clear();
		}
	}

private:
	struct ThreadBuffer {
		std::mutex mutex;
		std::uint32_t threadId = 0;
		std::string name;
		std::vector<RawMarkerEvent> events;
	};

	struct OpenScope {
		const char* name = nullptr;
		std::int64_t beginNs = 0;
	};

	struct ThreadState {
		std::shared_ptr<ThreadBuffer> buffer;
		std::vector<OpenScope> stack;
	};

	MarkerCollector() = default;

	ThreadState& CurrentState() {
		thread_local ThreadState state;
		if(!state.buffer){
			state.buffer = std::make_shared<ThreadBuffer>();
			state.stack.reserve(32);
			std::scoped_lock lock(m_registryMutex);
			state.buffer->threadId = static_cast<std::uint32_t>(m_buffers.size());
			m_buffers.push_back(state.buffer);
		}
		return state;
	}

	ThreadBuffer& CurrentBuffer() {
		return *CurrentState().buffer;
	}

	std::atomic<bool> m_capturing{ false };

	std::mutex m_registryMutex;
	std::vector<std::shared_ptr<ThreadBuffer>> m_buffers;

	std::mutex m_internMutex;
	std::unordered_set<std::string> m_interned;
};

// RAII Marker。記録中でない時は Begin が false を返し、デストラクタも何もしない。
class ScopedMarker {
public:
	explicit ScopedMarker(const char* name)
		: m_active(MarkerCollector::Instance().Begin(name)) {
	}
	explicit ScopedMarker(std::string_view dynamicName)
		: m_active(MarkerCollector::Instance().BeginDynamic(dynamicName)) {
	}
	~ScopedMarker() {
		if(m_active) MarkerCollector::Instance().End();
	}
	ScopedMarker(const ScopedMarker&) = delete;
	ScopedMarker& operator=(const ScopedMarker&) = delete;

private:
	bool m_active = false;
};

inline void SetCurrentThreadName(std::string_view name) {
	MarkerCollector::Instance().SetCurrentThreadName(name);
}

} // namespace profiler

#define PROFILE_DETAIL_CONCAT_INNER(a, b) a##b
#define PROFILE_DETAIL_CONCAT(a, b) PROFILE_DETAIL_CONCAT_INNER(a, b)

// 文字列リテラル (静的寿命) 用。
#define PROFILE_SCOPE(name) \
	::profiler::ScopedMarker PROFILE_DETAIL_CONCAT(profileScope_, __LINE__){ static_cast<const char*>(name) }
// std::string など寿命の短い名前用 (記録中だけ Intern する)。
#define PROFILE_SCOPE_DYNAMIC(name) \
	::profiler::ScopedMarker PROFILE_DETAIL_CONCAT(profileScope_, __LINE__){ std::string_view(name) }
