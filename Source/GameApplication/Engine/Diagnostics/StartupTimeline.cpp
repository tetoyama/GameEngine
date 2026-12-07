// =======================================================================
//
// StartupTimeline.cpp
//
// =======================================================================
#include "Diagnostics/StartupTimeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace diagnostics::startup {

namespace {

using Clock = std::chrono::steady_clock;

struct Event {
	std::string name;
	double startMs = 0.0;
	double endMs = -1.0; // 未終了は負
	int depth = 0;
	int thread = 0;
};

struct State {
	std::mutex mutex;
	Clock::time_point zero;
	std::string zeroSource;
	std::vector<Event> events;
	std::vector<std::pair<std::string, double>> milestones; // 記録順
	std::map<std::string, double, std::less<>> values;
	std::map<std::string, std::string, std::less<>> notes;
	std::map<std::thread::id, int> threads;
	bool frozen = false;

	State() {
		const Clock::time_point now = Clock::now();
		zero = now;
		zeroSource = "firstUse";
#if defined(_WIN32)
		// 生成時刻 (UTC FILETIME) と現在時刻の差を steady_clock 上へ写す。
		FILETIME creation{}, exitTime{}, kernel{}, user{};
		if(GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user)){
			FILETIME current{};
			GetSystemTimePreciseAsFileTime(&current);
			const auto toTicks = [](const FILETIME& t){
				return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
			};
			const unsigned long long created = toTicks(creation);
			const unsigned long long nowTicks = toTicks(current);
			if(nowTicks >= created){
				zero = now - std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds((nowTicks - created) * 100ull));
				zeroSource = "processCreation";
			}
		}
#endif
	}

	double Ms(Clock::time_point t) const {
		return std::chrono::duration<double, std::milli>(t - zero).count();
	}

	int ThreadIndex() {
		const auto [it, inserted] = threads.emplace(std::this_thread::get_id(), static_cast<int>(threads.size()));
		return it->second;
	}
};

State& GetState() {
	static State state;
	return state;
}

thread_local int t_depth = 0;

std::string JsonEscape(std::string_view text) {
	std::string out;
	for(char c : text){
		switch(c){
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		default:
			if(static_cast<unsigned char>(c) < 0x20){
				char buffer[8];
				std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
				out += buffer;
			} else{
				out += c;
			}
		}
	}
	return out;
}

std::string Number(double value, int decimals = 2) {
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, std::isfinite(value) ? value : 0.0);
	return buffer;
}

// 自分の時間 = 区間 - 直下 (同じスレッドで depth+1、区間内に始まる) の子の区間。
std::vector<double> SelfTimes(const std::vector<Event>& events) {
	std::vector<double> self(events.size(), 0.0);
	for(size_t i = 0; i < events.size(); ++i){
		const Event& parent = events[i];
		if(parent.endMs < 0.0) continue;
		double children = 0.0;
		for(size_t j = 0; j < events.size(); ++j){
			const Event& child = events[j];
			if(j == i || child.thread != parent.thread || child.depth != parent.depth + 1 || child.endMs < 0.0) continue;
			if(child.startMs >= parent.startMs && child.startMs <= parent.endMs) children += child.endMs - child.startMs;
		}
		self[i] = (std::max)(0.0, (parent.endMs - parent.startMs) - children);
	}
	return self;
}

// 同名区間 (複数回呼ばれる Scope) の合計。
double StageTotal(const std::vector<Event>& events, std::string_view name) {
	double total = -1.0;
	for(const Event& event : events){
		if(event.name != name || event.endMs < 0.0) continue;
		total = (total < 0.0 ? 0.0 : total) + (event.endMs - event.startMs);
	}
	return total;
}

double FindMilestone(const State& s, std::string_view name) {
	for(const auto& [key, ms] : s.milestones){
		if(key == name) return ms;
	}
	return -1.0;
}

} // namespace

double NowMs() {
	State& s = GetState();
	return s.Ms(Clock::now());
}

Scope::Scope(std::string_view name) {
	State& s = GetState();
	const double now = s.Ms(Clock::now());
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen) return;
	Event event;
	event.name = std::string(name);
	event.startMs = now;
	event.depth = t_depth++;
	event.thread = s.ThreadIndex();
	m_index = static_cast<int>(s.events.size());
	s.events.push_back(std::move(event));
}

Scope::~Scope() {
	if(m_index < 0) return;
	State& s = GetState();
	const double now = s.Ms(Clock::now());
	--t_depth;
	std::lock_guard<std::mutex> lock(s.mutex);
	// Freeze 後に閉じた区間も、始まりが Freeze 前なら閉じておく (未終了のまま残さない)。
	if(static_cast<size_t>(m_index) < s.events.size()) s.events[static_cast<size_t>(m_index)].endMs = now;
}

void Mark(std::string_view name) {
	State& s = GetState();
	const double now = s.Ms(Clock::now());
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen || FindMilestone(s, name) >= 0.0) return;
	s.milestones.emplace_back(std::string(name), now);
}

void Record(std::string_view name, double startMs, double endMs, int depth) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen) return;
	Event event;
	event.name = std::string(name);
	event.startMs = startMs;
	event.endMs = endMs;
	event.depth = depth;
	event.thread = s.ThreadIndex();
	s.events.push_back(std::move(event));
}

void SetValue(std::string_view key, double value) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen) return;
	auto it = s.values.find(key);
	if(it == s.values.end()) s.values.emplace(std::string(key), value);
	else it->second = value;
}

void AddValue(std::string_view key, double value) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen) return;
	auto it = s.values.find(key);
	if(it == s.values.end()) s.values.emplace(std::string(key), value);
	else it->second += value;
}

void SetNote(std::string_view key, std::string_view value) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	if(s.frozen) return;
	s.notes[std::string(key)] = std::string(value);
}

void RecordResourceLoad(const char* typeName, double milliseconds) {
	// MSVC の typeid(T).name() は "class TextureData" / "struct Foo"。
	std::string_view type = typeName ? typeName : "unknown";
	for(std::string_view prefix : { std::string_view("class "), std::string_view("struct ") }){
		if(type.substr(0, prefix.size()) == prefix) type.remove_prefix(prefix.size());
	}
	const std::string base = "resource." + std::string(type);
	AddValue(base + ".loads", 1.0);
	AddValue(base + ".ms", milliseconds);
}

void Freeze() {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	s.frozen = true;
}

bool Frozen() {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	return s.frozen;
}

double MilestoneMs(std::string_view name) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	return FindMilestone(s, name);
}

std::string ToJson(int indent) {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	const std::string pad(static_cast<size_t>(indent), ' ');
	const std::string pad2 = pad + "  ";
	const std::vector<double> self = SelfTimes(s.events);

	std::ostringstream o;
	o << "{\n";
	o << pad2 << "\"formatVersion\": 1,\n";
	o << pad2 << "\"clock\": \"ms since " << (s.zeroSource == "processCreation" ? "process creation" : "first use (no process creation time)") << "\",\n";
	o << pad2 << "\"zero\": \"" << s.zeroSource << "\",\n";
	o << pad2 << "\"frozen\": " << (s.frozen ? "true" : "false") << ",\n";
	o << pad2 << "\"milestones\": {";
	for(size_t i = 0; i < s.milestones.size(); ++i){
		o << (i ? ", " : "") << "\"" << JsonEscape(s.milestones[i].first) << "\": " << Number(s.milestones[i].second);
	}
	o << "},\n";
	o << pad2 << "\"stages\": [";
	for(size_t i = 0; i < s.events.size(); ++i){
		const Event& e = s.events[i];
		const bool open = e.endMs < 0.0;
		o << (i ? ",\n" : "\n") << pad2 << "  {\"name\": \"" << JsonEscape(e.name) << "\", \"startMs\": " << Number(e.startMs)
			<< ", \"ms\": " << (open ? std::string("null") : Number(e.endMs - e.startMs))
			<< ", \"selfMs\": " << (open ? std::string("null") : Number(self[i]))
			<< ", \"depth\": " << e.depth << ", \"thread\": " << e.thread << "}";
	}
	o << (s.events.empty() ? "],\n" : "\n" + pad2 + "],\n");
	o << pad2 << "\"values\": {";
	{
		bool first = true;
		for(const auto& [key, value] : s.values){
			o << (first ? "" : ", ") << "\"" << JsonEscape(key) << "\": " << Number(value, 3);
			first = false;
		}
	}
	o << "},\n";
	o << pad2 << "\"notes\": {";
	{
		bool first = true;
		for(const auto& [key, value] : s.notes){
			o << (first ? "" : ", ") << "\"" << JsonEscape(key) << "\": \"" << JsonEscape(value) << "\"";
			first = false;
		}
	}
	o << "}\n";
	o << pad << "}";
	return o.str();
}

std::string SummaryLine() {
	State& s = GetState();
	std::lock_guard<std::mutex> lock(s.mutex);
	const auto ms = [](double value){ return std::to_string(static_cast<long long>(std::llround(value))); };
	const double interactive = FindMilestone(s, "interactive");
	const double firstFrame = FindMilestone(s, "firstFrame");
	const double sceneLoaded = FindMilestone(s, "sceneLoaded");

	std::string line = "startup: interactive " + (interactive >= 0.0 ? ms(interactive) + " ms" : std::string("not reached"));
	std::string parts;
	const auto add = [&](const char* label, double value){
		if(value < 0.0) return;
		parts += (parts.empty() ? "" : ", ") + std::string(label) + " " + ms(value);
	};
	add("pre-main", FindMilestone(s, "main"));
	add("modules", StageTotal(s.events, "modules.register"));
	add("init", StageTotal(s.events, "engine.initialize"));
	add("device", StageTotal(s.events, "player.device"));
	add("scene", StageTotal(s.events, "scene.load"));
	if(firstFrame >= 0.0 && sceneLoaded >= 0.0) add("first frame", firstFrame - sceneLoaded);
	if(interactive >= 0.0 && firstFrame >= 0.0 && interactive > firstFrame) add("to interactive", interactive - firstFrame);
	if(!parts.empty()) line += " (" + parts + ")";

	// 自分の時間が長い区間の上位 5 件。
	const std::vector<double> self = SelfTimes(s.events);
	std::vector<size_t> order;
	for(size_t i = 0; i < s.events.size(); ++i) if(s.events[i].endMs >= 0.0) order.push_back(i);
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b){ return self[a] > self[b]; });
	std::string top;
	for(size_t i = 0; i < order.size() && i < 5; ++i){
		top += (top.empty() ? "" : ", ") + s.events[order[i]].name + " " + ms(self[order[i]]);
	}
	if(!top.empty()) line += "; top self: " + top;
	return line;
}

bool WriteReport(const std::filesystem::path& path, std::string* error) {
	std::error_code ec;
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	stream << "{\n  \"formatVersion\": 1,\n  \"startup\": " << ToJson(2) << "\n}\n";
	if(!stream){
		if(error) *error = "cannot write the startup report";
		return false;
	}
	return true;
}

} // namespace diagnostics::startup
