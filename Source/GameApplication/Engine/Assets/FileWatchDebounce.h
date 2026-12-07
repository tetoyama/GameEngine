// =======================================================================
//
// FileWatchDebounce.h
//
// ISSUE-054。ファイル監視 (ReadDirectoryChangesW) の生イベントを、まとめて 1 回の変更一覧にする。
// OS / Engine Service に依存しない (Tests/FileWatchDebounceSmokeTest.cpp が単体で使う)。
//
//   - 同じファイルへの連続したイベントは 1 つにまとめる。
//     最初のイベントで「前から有ったか」、最後のイベントで「今有るか」を決め、
//       有った → 有る : Modified / 無かった → 有る : Added / 有った → 無い : Removed / 無かった → 無い : 捨てる
//   - 一時ファイル + rename で保存するエディタ (Photoshop, VS Code, vim など) も Modified 1 つになる。
//       例: "a.png.tmp" 作成 → "a.png" 削除 → "a.png.tmp" を "a.png" へ rename
//           → "a.png" Modified (renamedFrom = "a.png.tmp")、"a.png.tmp" は作って消えたので捨てる
//   - rename (RenamedOld の直後の RenamedNew) は新しい側に renamedFrom を残す (移動の表示用)。
//   - 最後のイベントから quiet 期間 (既定 200 ms) 何も来なければ Ready。
//     書き込みが続いても、最初のイベントから maxDelay (既定 2 s) で Ready にする。
//   - 監視バッファがあふれた Root (どのファイルが変わったか分からない) は overflowRoots に入れる。
//
// スレッド: 1 つのスレッド (Main Thread) からだけ使う。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace assets::filewatch {

using Clock = std::chrono::steady_clock;

enum class RawAction : std::uint8_t {
	Added,
	Removed,
	Modified,
	RenamedOld,  // rename 前の名前
	RenamedNew,  // rename 後の名前
};

struct RawEvent {
	std::string root;              // 監視 Root の ID ("project.asset" など)
	std::filesystem::path path;    // 絶対パス
	RawAction action = RawAction::Modified;
};

enum class ChangeKind : std::uint8_t {
	Added,
	Removed,
	Modified,
};

inline const char* ToString(ChangeKind kind){
	switch(kind){
	case ChangeKind::Added: return "added";
	case ChangeKind::Removed: return "removed";
	case ChangeKind::Modified: return "modified";
	}
	return "unknown";
}

struct FileChange {
	std::string root;
	std::filesystem::path path;
	ChangeKind kind = ChangeKind::Modified;
	// rename / 一時ファイル置き換えの元の名前 (無ければ空)。
	std::filesystem::path renamedFrom;
};

struct FileChangeBatch {
	std::vector<FileChange> changes;
	// 監視バッファがあふれた Root。中身は全部変わったものとして扱う (Refresh)。
	std::vector<std::string> overflowRoots;

	bool Empty() const { return changes.empty() && overflowRoots.empty(); }
};

// 大文字小文字と区切り文字を無視した比較用の key。
inline std::wstring PathKey(const std::filesystem::path& path){
	std::wstring key = path.lexically_normal().generic_wstring();
	for(wchar_t& c : key){
		if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
	}
	while(key.size() > 1 && key.back() == L'/') key.pop_back();
	return key;
}

// path が directory の中 (同じパスを含む) か。大文字小文字無視。
inline bool IsUnder(const std::filesystem::path& path, const std::filesystem::path& directory){
	const std::wstring p = PathKey(path);
	const std::wstring d = PathKey(directory);
	if(d.empty() || p.size() < d.size() || p.compare(0, d.size(), d) != 0) return false;
	return p.size() == d.size() || p[d.size()] == L'/' || d.back() == L'/';
}

// エディタ / OS が保存の途中で作る一時ファイルか (資産として扱わない)。
//   "~$a.psd" "a.png~" "a.png.tmp" ".a.swp" "4913" (vim の書き込み確認) "a.png.bak" "~a.tmp" "a.TMP" など
inline bool IsTemporaryFileName(const std::filesystem::path& path){
	const std::wstring name = path.filename().wstring();
	if(name.empty()) return true;
	if(name == L"4913") return true;
	if(name.front() == L'~' || name.back() == L'~') return true;
	if(name.size() >= 2 && name[0] == L'.' && name[1] == L'#') return true;   // emacs lock
	if(name.size() >= 1 && name[0] == L'#' && name.back() == L'#') return true; // emacs autosave
	std::wstring extension = path.extension().wstring();
	for(wchar_t& c : extension){
		if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
	}
	return extension == L".tmp" || extension == L".temp" || extension == L".swp" || extension == L".swx" ||
		extension == L".bak" || extension == L".crdownload" || extension == L".part";
}

class FileChangeDebouncer {
public:
	explicit FileChangeDebouncer(
		Clock::duration quiet = std::chrono::milliseconds(200),
		Clock::duration maxDelay = std::chrono::milliseconds(2000))
		: m_quiet(quiet), m_maxDelay(maxDelay){}

	void SetTiming(Clock::duration quiet, Clock::duration maxDelay){
		m_quiet = quiet;
		m_maxDelay = maxDelay;
	}

	void Add(const RawEvent& event, Clock::time_point now){
		Touch(now);
		const std::wstring key = PathKey(event.path);
		auto [it, inserted] = m_entries.try_emplace(key);
		Entry& entry = it->second;
		if(inserted){
			entry.order = m_nextOrder++;
			entry.root = event.root;
			entry.path = event.path;
			entry.existedBefore = !(event.action == RawAction::Added || event.action == RawAction::RenamedNew);
		}
		entry.existsAfter = event.action == RawAction::Added || event.action == RawAction::Modified ||
			event.action == RawAction::RenamedNew;

		if(event.action == RawAction::RenamedOld){
			m_pendingRenameOld = event.path;
			m_hasPendingRename = true;
			return;
		}
		if(event.action == RawAction::RenamedNew && m_hasPendingRename){
			// 一時ファイル置き換え: 元のファイルが無くなった → 新しい名前で戻った。表示用に元の名前を残す。
			if(PathKey(m_pendingRenameOld) != key) entry.renamedFrom = m_pendingRenameOld;
		}
		m_hasPendingRename = false;
	}

	void AddOverflow(const std::string& root, Clock::time_point now){
		Touch(now);
		if(std::find(m_overflowRoots.begin(), m_overflowRoots.end(), root) == m_overflowRoots.end()){
			m_overflowRoots.push_back(root);
		}
	}

	bool Empty() const { return m_entries.empty() && m_overflowRoots.empty(); }

	bool Ready(Clock::time_point now) const {
		if(Empty()) return false;
		return now - m_lastEvent >= m_quiet || now - m_firstEvent >= m_maxDelay;
	}

	// 溜まった変更を取り出して空にする。順番は最初にイベントが来た順。
	FileChangeBatch Take(){
		FileChangeBatch batch;
		batch.overflowRoots = std::move(m_overflowRoots);
		std::vector<const Entry*> ordered;
		ordered.reserve(m_entries.size());
		for(const auto& [key, entry] : m_entries) ordered.push_back(&entry);
		std::sort(ordered.begin(), ordered.end(), [](const Entry* a, const Entry* b){ return a->order < b->order; });
		for(const Entry* entry : ordered){
			FileChange change;
			change.root = entry->root;
			change.path = entry->path;
			change.renamedFrom = entry->renamedFrom;
			if(entry->existedBefore && entry->existsAfter) change.kind = ChangeKind::Modified;
			else if(!entry->existedBefore && entry->existsAfter) change.kind = ChangeKind::Added;
			else if(entry->existedBefore && !entry->existsAfter) change.kind = ChangeKind::Removed;
			else continue; // 作って消えた一時ファイル
			// 一時ファイルからの置き換えは「元の名前が前から有った」ので Modified になる。
			// 置き換え元の一時ファイル自体は作って消えたので出ない。
			batch.changes.push_back(std::move(change));
		}
		m_entries.clear();
		m_overflowRoots.clear();
		m_hasPendingRename = false;
		m_nextOrder = 0;
		return batch;
	}

private:
	struct Entry {
		std::uint64_t order = 0;
		std::string root;
		std::filesystem::path path;
		std::filesystem::path renamedFrom;
		bool existedBefore = true;
		bool existsAfter = true;
	};

	void Touch(Clock::time_point now){
		if(Empty()) m_firstEvent = now;
		m_lastEvent = now;
	}

	Clock::duration m_quiet;
	Clock::duration m_maxDelay;
	std::unordered_map<std::wstring, Entry> m_entries;
	std::vector<std::string> m_overflowRoots;
	std::filesystem::path m_pendingRenameOld;
	bool m_hasPendingRename = false;
	std::uint64_t m_nextOrder = 0;
	Clock::time_point m_firstEvent{};
	Clock::time_point m_lastEvent{};
};

} // namespace assets::filewatch
