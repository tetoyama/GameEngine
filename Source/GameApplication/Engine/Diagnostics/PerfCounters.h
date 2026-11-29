// =======================================================================
// PerfCounters.h
//
// 任意のFrame単位カウンタ（例: "effekseer.drawCalls"、"effekseer.cpuUpdateMs"）。
// 機能側は毎Frame SetPerfCounter で最新値を置くだけ。LaunchDiagnostics が
// perf窓の各Frameで値を読み取り、perf report の "counters" に系列として書く。
// 計測していないときも書き込みは map への代入1回なので、常時呼んでよい。
// =======================================================================
#pragma once

#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace diagnostics {

namespace detail {
struct PerfCounterStore {
	std::mutex mutex;
	std::map<std::string, double, std::less<>> values;
};
inline PerfCounterStore& PerfCounterStorage(){
	static PerfCounterStore store;
	return store;
}
} // namespace detail

// 同じFrameで複数回呼ぶと最後の値が残る。値はFrameを跨いで保持される（ReadPerfCountersが消さない）。
inline void SetPerfCounter(std::string_view name, double value){
	detail::PerfCounterStore& store = detail::PerfCounterStorage();
	std::lock_guard<std::mutex> lock(store.mutex);
	auto it = store.values.find(name);
	if(it == store.values.end()) store.values.emplace(std::string(name), value);
	else it->second = value;
}

// 現在値のスナップショット（名前順）。
inline std::vector<std::pair<std::string, double>> ReadPerfCounters(){
	detail::PerfCounterStore& store = detail::PerfCounterStorage();
	std::lock_guard<std::mutex> lock(store.mutex);
	return {store.values.begin(), store.values.end()};
}

} // namespace diagnostics
