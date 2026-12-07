// =======================================================================
//
// AssetDatabase.cpp
//
// =======================================================================
#include "Assets/AssetDatabase.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <yaml-cpp/yaml.h>

namespace assets {
namespace {

std::atomic<AssetDatabase*> g_activeDatabase{ nullptr };

std::filesystem::path FromUtf8(std::string_view text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string Utf8(const std::filesystem::path& path){
	const std::u8string text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}

std::string Lower(std::string text){
	for(char& c : text) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return text;
}

std::optional<std::string> ReadText(const std::filesystem::path& file){
	std::ifstream stream(file, std::ios::binary);
	if(!stream) return std::nullopt;
	return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

bool WriteText(const std::filesystem::path& file, std::string_view text, std::string* error){
	std::ofstream stream(file, std::ios::binary | std::ios::trunc);
	if(!stream){
		if(error) *error = "cannot write " + Utf8(file);
		return false;
	}
	stream.write(text.data(), static_cast<std::streamsize>(text.size()));
	if(!stream){
		if(error) *error = "write failed " + Utf8(file);
		return false;
	}
	return true;
}

// key が prefix と同じか、prefix + "/" で始まるか。
bool IsSameOrInside(std::string_view key, std::string_view prefix){
	if(key == prefix) return true;
	return key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0 && key[prefix.size()] == '/';
}

std::string ParentOf(std::string_view logical){
	const size_t slash = logical.find_last_of('/');
	return slash == std::string_view::npos ? std::string{} : std::string(logical.substr(0, slash));
}

} // namespace

AssetDatabase* ActiveAssetDatabase(){ return g_activeDatabase.load(); }
void SetActiveAssetDatabase(AssetDatabase* database){ g_activeDatabase.store(database); }

void AssetDatabase::AddRoot(std::filesystem::path directory, bool writable, std::string label){
	std::unique_lock lock(m_mutex);
	const std::string key = Lower(Utf8(directory.lexically_normal()));
	for(const Root& root : m_roots){
		if(Lower(Utf8(root.directory.lexically_normal())) == key) return;
	}
	m_roots.push_back({ std::move(directory), writable, std::move(label) });
}

std::vector<AssetDatabase::Root> AssetDatabase::Roots() const {
	std::shared_lock lock(m_mutex);
	return m_roots;
}

// ---- 背景の Refresh (ISSUE-096) ---------------------------------------------

namespace {

// count 個の仕事を最大 8 スレッドで分ける (fn は例外を投げないこと)。Web (pthread なし) は順に実行する。
template<typename Fn>
void ParallelFor(size_t count, Fn&& fn){
#if !defined(__EMSCRIPTEN__)
	const size_t hardware = (std::max)(1u, std::thread::hardware_concurrency());
	const size_t workers = (std::min)({ count / 8, hardware, size_t{ 8 } });
	if(workers >= 2){
		std::atomic<size_t> next{ 0 };
		auto run = [&](){
			for(size_t index = next.fetch_add(1); index < count; index = next.fetch_add(1)) fn(index);
		};
		std::vector<std::thread> threads;
		threads.reserve(workers - 1);
		try {
			for(size_t t = 1; t < workers; ++t) threads.emplace_back(run);
		} catch(...){
			// スレッドを作れなければ残りを呼び出し元で処理する。
		}
		run();
		for(std::thread& thread : threads) thread.join();
		return;
	}
#endif
	for(size_t index = 0; index < count; ++index) fn(index);
}

} // namespace

void AssetDatabase::AwaitBackground() const {
	if(m_backgroundPending.load(std::memory_order_acquire)) m_background.wait();
}

std::shared_lock<std::shared_mutex> AssetDatabase::ReadLock() const {
	AwaitBackground();
	return std::shared_lock<std::shared_mutex>(m_mutex);
}

std::unique_lock<std::shared_mutex> AssetDatabase::WriteLock() const {
	AwaitBackground();
	return std::unique_lock<std::shared_mutex>(m_mutex);
}

void AssetDatabase::RefreshInBackground(bool createMissingMeta, std::function<void(const AssetRefreshReport&)> onComplete){
	AwaitBackground();
	auto work = [this, createMissingMeta, onComplete = std::move(onComplete)]() -> AssetRefreshReport {
		AssetRefreshReport report = RefreshNow(createMissingMeta);
		if(onComplete) onComplete(report);
		return report;
	};
#if defined(__EMSCRIPTEN__)
	std::promise<AssetRefreshReport> done;
	done.set_value(work());
	m_background = done.get_future().share();
#else
	try {
		m_background = std::async(std::launch::async, work).share();
	} catch(const std::exception&){
		// スレッドを作れなければ同期で行う。
		std::promise<AssetRefreshReport> done;
		done.set_value(work());
		m_background = done.get_future().share();
	}
#endif
	m_backgroundPending.store(true, std::memory_order_release);
}

std::optional<AssetRefreshReport> AssetDatabase::WaitBackgroundRefresh(){
	if(!m_backgroundPending.load(std::memory_order_acquire)) return std::nullopt;
	try {
		return m_background.get();
	} catch(const std::exception& exception){
		AssetRefreshReport report;
		report.messages.push_back(std::string("asset refresh failed: ") + exception.what());
		return report;
	}
}

// ---- 走査 -----------------------------------------------------------------

AssetRefreshReport AssetDatabase::Refresh(bool createMissingMeta){
	AwaitBackground();
	return RefreshNow(createMissingMeta);
}

AssetRefreshReport AssetDatabase::RefreshNow(bool createMissingMeta){
	std::unique_lock lock(m_mutex);
	AssetRefreshReport report;

	struct Candidate {
		std::string logical;
		size_t root = 0;
		std::optional<AssetMeta> meta;
	};
	std::vector<Candidate> candidates;
	std::set<std::string> seen;

	for(size_t rootIndex = 0; rootIndex < m_roots.size(); ++rootIndex){
		const std::filesystem::path& rootDirectory = m_roots[rootIndex].directory;
		const std::filesystem::path assetDirectory = rootDirectory / "Asset";
		std::error_code ec;
		if(!std::filesystem::is_directory(assetDirectory, ec)) continue;

		// 走査で見つけたパス (小文字) を覚え、.meta の有無や孤立 .meta の判定でファイルを 1 つずつ問い合わせない。
		// 一覧に無いときだけ (大文字小文字の違いなど) 従来どおりファイルシステムに聞く。
		std::vector<std::string> files, metas;
		std::unordered_set<std::string> existing;
		for(std::filesystem::recursive_directory_iterator it(assetDirectory, std::filesystem::directory_options::skip_permission_denied, ec), end;
			!ec && it != end; it.increment(ec)){
			const std::string logical = Utf8(it->path().lexically_relative(rootDirectory));
			if(it->is_directory(ec)){
				existing.insert(Lower(logical));
				// Asset/Temp (Play 用一時 Scene) は資産ではない。
				if(Lower(logical) == "asset/temp") it.disable_recursion_pending();
				continue;
			}
			if(!it->is_regular_file(ec)) continue;
			existing.insert(Lower(logical));
			if(IsMetaPath(logical)) metas.push_back(logical);
			else if(IsImportableAsset(logical)) files.push_back(logical);
		}
		std::sort(files.begin(), files.end());

		const size_t firstCandidate = candidates.size();
		for(const std::string& logical : files){
			if(!seen.insert(AssetLookupKey(logical)).second){
				++report.shadowed;
				continue;
			}
			candidates.push_back(Candidate{ logical, rootIndex, std::nullopt });
		}

		// .meta の読み込みと解析は並列に (Cold の OS ファイル Cache で 1 ファイルずつ待たないように)。結果は元の順で集める。
		const size_t count = candidates.size() - firstCandidate;
		std::vector<std::string> errors(count);
		ParallelFor(count, [&](size_t index){
			Candidate& candidate = candidates[firstCandidate + index];
			const std::string metaLogical = MetaPathFor(candidate.logical);
			const std::filesystem::path metaFile = rootDirectory / FromUtf8(metaLogical);
			std::error_code statError;
			if(!existing.contains(Lower(metaLogical)) && !std::filesystem::is_regular_file(metaFile, statError)) return;
			if(auto text = ReadText(metaFile)){
				std::string error;
				candidate.meta = ParseMeta(*text, &error);
				if(!candidate.meta) errors[index] = "broken meta " + metaLogical + ": " + error;
			}
		});
		for(std::string& error : errors) if(!error.empty()) report.messages.push_back(std::move(error));

		for(const std::string& meta : metas){
			const std::string asset = meta.substr(0, meta.size() - kMetaExtension.size());
			if(!existing.contains(Lower(asset)) && !std::filesystem::exists(rootDirectory / FromUtf8(asset), ec)) ++report.orphanMetas;
		}
	}

	// GUID が重複したら (.meta ごとコピーされた資産)、前回その GUID を持っていたパスが勝つ。
	// 初回はパス順で先のものが勝つ。
	std::unordered_map<AssetGuid, std::string, AssetGuidHash> previous;
	for(const auto& [guid, record] : m_byGuid) previous.emplace(guid, AssetLookupKey(record.path));
	m_byGuid.clear();
	m_byPath.clear();
	std::vector<Candidate*> needGuid;
	auto claim = [&](Candidate& candidate){
		if(candidate.meta && candidate.meta->guid.IsValid() && !m_byGuid.contains(candidate.meta->guid)){
			InsertUnlocked({ candidate.meta->guid, candidate.logical, candidate.root, *candidate.meta });
			return true;
		}
		return false;
	};
	std::vector<Candidate*> rest;
	for(Candidate& candidate : candidates){
		const auto owner = candidate.meta ? previous.find(candidate.meta->guid) : previous.end();
		if(owner != previous.end() && owner->second == AssetLookupKey(candidate.logical) && claim(candidate)) continue;
		rest.push_back(&candidate);
	}
	for(Candidate* candidate : rest){
		if(!claim(*candidate)) needGuid.push_back(candidate);
	}
	for(Candidate* candidate : needGuid){
		const bool conflict = candidate->meta.has_value();
		AssetMeta meta = conflict ? *candidate->meta : DefaultMeta(candidate->logical, {});
		if(meta.importer.empty()) meta.importer = DefaultMeta(candidate->logical, {}).importer;
		meta.guid = UniqueGuidUnlocked(candidate->logical);
		if(conflict){
			report.messages.push_back("duplicate GUID in " + MetaPathFor(candidate->logical) + " (copied asset?): assigned " + meta.guid.ToString());
		}
		if(createMissingMeta && m_roots[candidate->root].writable){
			std::string error;
			const std::filesystem::path metaFile = m_roots[candidate->root].directory / FromUtf8(MetaPathFor(candidate->logical));
			if(WriteText(metaFile, SerializeMeta(meta), &error)){
				if(conflict) ++report.guidConflictsFixed; else ++report.metasCreated;
			} else {
				report.messages.push_back(error);
			}
		}
		InsertUnlocked({ meta.guid, candidate->logical, candidate->root, meta });
	}
	report.assets = m_byGuid.size();
	++m_revision;
	return report;
}

AssetGuid AssetDatabase::UniqueGuidUnlocked(std::string_view logicalPath) const {
	const std::string seed = AssetLookupKey(logicalPath);
	AssetGuid guid = AssetGuid::FromSeed(seed);
	for(int salt = 1; m_byGuid.contains(guid); ++salt)
		guid = AssetGuid::FromSeed(seed + "#" + std::to_string(salt));
	return guid;
}

void AssetDatabase::InsertUnlocked(AssetRecord record){
	const std::string key = AssetLookupKey(record.path);
	m_aliases.erase(key);
	m_byPath[key] = record.guid;
	m_byGuid[record.guid] = std::move(record);
}

void AssetDatabase::EraseUnlocked(const AssetGuid& guid){
	auto found = m_byGuid.find(guid);
	if(found == m_byGuid.end()) return;
	m_byPath.erase(AssetLookupKey(found->second.path));
	m_byGuid.erase(found);
}

// ---- 検索 -----------------------------------------------------------------

std::optional<std::string> AssetDatabase::ToLogicalPathUnlocked(std::string_view anyPath) const {
	if(anyPath.empty() || anyPath.size() > 4096) return std::nullopt;
	// Scene の文字列は UTF-8 とは限らない (古いシーンの Shift-JIS 名など)。変換できないものはパスではない。
	std::filesystem::path path;
	try { path = FromUtf8(anyPath); }
	catch(const std::exception&){ return std::nullopt; }
	if(path.is_absolute()){
		const std::string full = Utf8(path.lexically_normal());
		const std::string fullKey = Lower(full);
		for(const Root& root : m_roots){
			std::string rootText = Utf8(root.directory.lexically_normal());
			while(!rootText.empty() && rootText.back() == '/') rootText.pop_back();
			const std::string rootKey = Lower(rootText);
			if(fullKey.size() > rootKey.size() + 1 && fullKey.compare(0, rootKey.size(), rootKey) == 0 && fullKey[rootKey.size()] == '/')
				return NormalizeAssetPath(std::string_view(full).substr(rootKey.size() + 1));
		}
		return std::nullopt;
	}
	std::string normalized = NormalizeAssetPath(anyPath);
	if(normalized.empty() || normalized.find("..") != std::string::npos) return std::nullopt;
	return normalized;
}

std::optional<std::string> AssetDatabase::ToLogicalPath(std::string_view anyPath) const {
	auto lock = ReadLock();
	return ToLogicalPathUnlocked(anyPath);
}

std::optional<AssetRecord> AssetDatabase::FindByGuid(const AssetGuid& guid) const {
	auto lock = ReadLock();
	auto found = m_byGuid.find(guid);
	if(found == m_byGuid.end()) return std::nullopt;
	return found->second;
}

namespace {
template<class Map>
const AssetGuid* FindGuid(const Map& byPath, const Map& aliases, const std::string& key){
	if(auto found = byPath.find(key); found != byPath.end()) return &found->second;
	if(auto alias = aliases.find(key); alias != aliases.end()) return &alias->second;
	return nullptr;
}
} // namespace

std::optional<AssetRecord> AssetDatabase::FindByPath(std::string_view path) const {
	auto lock = ReadLock();
	const auto logical = ToLogicalPathUnlocked(path);
	if(!logical) return std::nullopt;
	const AssetGuid* guid = FindGuid(m_byPath, m_aliases, AssetLookupKey(*logical));
	if(!guid) return std::nullopt;
	auto found = m_byGuid.find(*guid);
	if(found == m_byGuid.end()) return std::nullopt;
	return found->second;
}

std::optional<AssetGuid> AssetDatabase::GuidForPath(std::string_view path) const {
	auto lock = ReadLock();
	const auto logical = ToLogicalPathUnlocked(path);
	if(!logical) return std::nullopt;
	const AssetGuid* guid = FindGuid(m_byPath, m_aliases, AssetLookupKey(*logical));
	if(!guid || !m_byGuid.contains(*guid)) return std::nullopt;
	return *guid;
}

std::optional<std::string> AssetDatabase::PathForGuid(const AssetGuid& guid) const {
	auto lock = ReadLock();
	auto found = m_byGuid.find(guid);
	if(found == m_byGuid.end()) return std::nullopt;
	return found->second.path;
}

std::filesystem::path AssetDatabase::ToFileSystemPath(std::string_view logicalPath, size_t root) const {
	auto lock = ReadLock();
	if(root >= m_roots.size()) return {};
	return m_roots[root].directory / FromUtf8(logicalPath);
}

std::filesystem::path AssetDatabase::ToFileSystemPath(const AssetRecord& record) const {
	return ToFileSystemPath(record.path, record.root);
}

std::vector<AssetRecord> AssetDatabase::Search(const AssetSearchQuery& query) const {
	auto lock = ReadLock();
	const std::string text = Lower(query.text);
	const std::string folder = AssetLookupKey(query.folder);
	std::vector<AssetRecord> result;
	for(const auto& [guid, record] : m_byGuid){
		const std::string key = AssetLookupKey(record.path);
		if(!folder.empty() && !IsSameOrInside(key, folder)) continue;
		if(!query.importer.empty() && record.meta.importer != query.importer) continue;
		if(!text.empty() && key.find(text) == std::string::npos && record.guid.ToString() != text) continue;
		result.push_back(record);
	}
	std::sort(result.begin(), result.end(), [](const AssetRecord& a, const AssetRecord& b){ return a.path < b.path; });
	return result;
}

std::vector<AssetRecord> AssetDatabase::All() const { return Search({}); }

size_t AssetDatabase::Count() const {
	auto lock = ReadLock();
	return m_byGuid.size();
}

uint64_t AssetDatabase::Revision() const {
	auto lock = ReadLock();
	return m_revision;
}

// ---- Editor 操作 ----------------------------------------------------------

std::optional<AssetDatabase::Located> AssetDatabase::LocateUnlocked(std::string_view anyPath) const {
	const auto logical = ToLogicalPathUnlocked(anyPath);
	if(!logical) return std::nullopt;
	std::error_code ec;
	for(size_t i = 0; i < m_roots.size(); ++i){
		std::filesystem::path file = m_roots[i].directory / FromUtf8(*logical);
		if(std::filesystem::exists(file, ec)) return Located{ i, *logical, std::move(file) };
	}
	return std::nullopt;
}

size_t AssetDatabase::MigrateLegacyDocumentsUnlocked(std::optional<size_t> root, std::vector<std::string>* changedFiles){
	const PathToGuid lookup = [this](std::string_view path) -> std::optional<AssetGuid> {
		const auto logical = ToLogicalPathUnlocked(path);
		if(!logical) return std::nullopt;
		const AssetGuid* guid = FindGuid(m_byPath, m_aliases, AssetLookupKey(*logical));
		if(!guid || !m_byGuid.contains(*guid)) return std::nullopt;
		return *guid;
	};
	size_t changed = 0;
	for(const auto& [guid, record] : m_byGuid){
		if(root ? record.root != *root : !m_roots[record.root].writable) continue;
		if(record.meta.importer != "Scene" && record.meta.importer != "Prefab" && record.meta.importer != "Data") continue;
		const std::filesystem::path file = m_roots[record.root].directory / FromUtf8(record.path);
		const auto text = ReadText(file);
		if(!text || text->find("Entities") == std::string::npos) continue;
		ReferenceStats stats;
		const auto migrated = MigrateSceneText(*text, lookup, &stats);
		if(!migrated || stats.converted == 0) continue;
		if(WriteText(file, *migrated, nullptr)){
			++changed;
			if(changedFiles) changedFiles->push_back(record.path);
		}
	}
	return changed;
}

size_t AssetDatabase::MigrateLegacyDocuments(std::optional<size_t> root, std::vector<std::string>* changedFiles){
	auto lock = WriteLock();
	return MigrateLegacyDocumentsUnlocked(root, changedFiles);
}

bool AssetDatabase::Move(std::string_view from, std::string_view to, std::string* error){
	auto lock = WriteLock();
	auto fail = [&](std::string message){ if(error) *error = std::move(message); return false; };
	const auto source = LocateUnlocked(from);
	if(!source) return fail("not found: " + std::string(from));
	if(!m_roots[source->root].writable) return fail("read-only root: " + source->logical);
	const auto target = ToLogicalPathUnlocked(to);
	if(!target) return fail("invalid destination: " + std::string(to));
	const std::string fromKey = AssetLookupKey(source->logical);
	const std::string toKey = AssetLookupKey(*target);
	if(toKey.rfind("asset/", 0) != 0) return fail("destination must be under Asset/: " + *target);
	if(fromKey == toKey && source->logical == *target) return true;
	if(IsSameOrInside(toKey, fromKey) && fromKey != toKey) return fail("cannot move a folder into itself");
	const std::filesystem::path destination = m_roots[source->root].directory / FromUtf8(*target);
	std::error_code ec;
	// 大文字小文字だけのリネームは同じファイルを指すので許す。
	if(fromKey != toKey && std::filesystem::exists(destination, ec)) return fail("already exists: " + *target);
	const bool isDirectory = std::filesystem::is_directory(source->file, ec);

	std::vector<AssetGuid> affected;
	for(const auto& [guid, record] : m_byGuid){
		if(record.root == source->root && IsSameOrInside(AssetLookupKey(record.path), fromKey)) affected.push_back(guid);
	}
	// ディスク上の旧形式 Scene / Prefab がこの資産をパスで参照していても切れないよう、先に GUID 形式へ移す。
	if(!affected.empty()) MigrateLegacyDocumentsUnlocked(source->root, nullptr);

	std::filesystem::create_directories(destination.parent_path(), ec);
	std::filesystem::rename(source->file, destination, ec);
	if(ec) return fail("move failed: " + ec.message());
	if(!isDirectory){
		const std::filesystem::path metaFrom = m_roots[source->root].directory / FromUtf8(MetaPathFor(source->logical));
		if(std::filesystem::exists(metaFrom, ec)){
			std::filesystem::rename(metaFrom, m_roots[source->root].directory / FromUtf8(MetaPathFor(*target)), ec);
			if(ec) return fail("asset moved but its .meta did not: " + ec.message());
		}
	}

	for(const AssetGuid& guid : affected){
		AssetRecord record = m_byGuid[guid];
		const std::string oldKey = AssetLookupKey(record.path);
		record.path = *target + record.path.substr(source->logical.size());
		EraseUnlocked(guid);
		InsertUnlocked(record);
		if(oldKey != AssetLookupKey(record.path)) m_aliases[oldKey] = guid;
	}
	++m_revision;
	return true;
}

bool AssetDatabase::Rename(std::string_view path, std::string_view newName, std::string* error){
	if(newName.empty() || newName.find_first_of("/\\:*?\"<>|") != std::string_view::npos){
		if(error) *error = "invalid name: " + std::string(newName);
		return false;
	}
	std::string logical;
	{
		auto lock = ReadLock();
		const auto resolved = ToLogicalPathUnlocked(path);
		if(!resolved){ if(error) *error = "invalid path"; return false; }
		logical = *resolved;
	}
	const std::string parent = ParentOf(logical);
	return Move(logical, parent.empty() ? std::string(newName) : parent + "/" + std::string(newName), error);
}

bool AssetDatabase::Delete(std::string_view path, std::string* error){
	auto lock = WriteLock();
	const auto source = LocateUnlocked(path);
	if(!source){ if(error) *error = "not found: " + std::string(path); return false; }
	if(!m_roots[source->root].writable){ if(error) *error = "read-only root"; return false; }
	std::error_code ec;
	const std::string key = AssetLookupKey(source->logical);
	if(std::filesystem::is_directory(source->file, ec)){
		std::filesystem::remove_all(source->file, ec);
	} else {
		std::filesystem::remove(source->file, ec);
		std::error_code metaError;
		std::filesystem::remove(m_roots[source->root].directory / FromUtf8(MetaPathFor(source->logical)), metaError);
	}
	if(ec){ if(error) *error = "delete failed: " + ec.message(); return false; }
	std::vector<AssetGuid> removed;
	for(const auto& [guid, record] : m_byGuid){
		if(record.root == source->root && IsSameOrInside(AssetLookupKey(record.path), key)) removed.push_back(guid);
	}
	for(const AssetGuid& guid : removed) EraseUnlocked(guid);
	++m_revision;
	return true;
}

std::optional<std::string> AssetDatabase::Duplicate(std::string_view path, std::string* error){
	auto lock = WriteLock();
	const auto source = LocateUnlocked(path);
	if(!source){ if(error) *error = "not found: " + std::string(path); return std::nullopt; }
	if(!m_roots[source->root].writable){ if(error) *error = "read-only root"; return std::nullopt; }
	std::error_code ec;
	if(!std::filesystem::is_regular_file(source->file, ec)){ if(error) *error = "only files can be duplicated"; return std::nullopt; }

	const std::string parent = ParentOf(source->logical);
	const std::string fileName = source->logical.substr(parent.empty() ? 0 : parent.size() + 1);
	const size_t dot = fileName.find_last_of('.');
	const std::string stem = dot == std::string::npos ? fileName : fileName.substr(0, dot);
	const std::string extension = dot == std::string::npos ? std::string{} : fileName.substr(dot);
	std::string target;
	for(int index = 1; index < 10000; ++index){
		target = (parent.empty() ? std::string{} : parent + "/") + stem + " " + std::to_string(index) + extension;
		if(!std::filesystem::exists(m_roots[source->root].directory / FromUtf8(target), ec) && !m_byPath.contains(AssetLookupKey(target))) break;
	}
	const std::filesystem::path destination = m_roots[source->root].directory / FromUtf8(target);
	std::filesystem::copy_file(source->file, destination, ec);
	if(ec){ if(error) *error = "copy failed: " + ec.message(); return std::nullopt; }

	AssetMeta meta = DefaultMeta(target, {});
	if(const AssetGuid* original = FindGuid(m_byPath, m_aliases, AssetLookupKey(source->logical))){
		if(auto found = m_byGuid.find(*original); found != m_byGuid.end()) meta = found->second.meta;
	}
	meta.guid = UniqueGuidUnlocked(target);
	if(IsImportableAsset(target)){
		std::string writeError;
		if(!WriteText(m_roots[source->root].directory / FromUtf8(MetaPathFor(target)), SerializeMeta(meta), &writeError)){
			if(error) *error = writeError;
		}
		InsertUnlocked({ meta.guid, target, source->root, meta });
	}
	++m_revision;
	return target;
}

bool AssetDatabase::SaveImportSettings(const AssetGuid& guid, const ImportSettings& settings, std::string* error){
	auto lock = WriteLock();
	auto found = m_byGuid.find(guid);
	if(found == m_byGuid.end()){ if(error) *error = "unknown GUID"; return false; }
	AssetRecord& record = found->second;
	if(!m_roots[record.root].writable){ if(error) *error = "read-only root"; return false; }
	AssetMeta meta = record.meta;
	meta.settings = settings;
	if(!WriteText(m_roots[record.root].directory / FromUtf8(MetaPathFor(record.path)), SerializeMeta(meta), error)) return false;
	record.meta = std::move(meta);
	++m_revision;
	return true;
}

// ---- Scene 文書 -----------------------------------------------------------

ReferenceStats EncodeSceneDocument(YAML::Node& root){
	if(!IsSceneDocument(root)) return {};
	root["FormatVersion"] = kSceneFormatVersion;
	AssetDatabase* database = ActiveAssetDatabase();
	if(!database) return {};
	return EncodeAssetReferences(root["Entities"], database->PathLookup());
}

ReferenceStats ResolveSceneDocument(YAML::Node& root){
	if(!IsSceneDocument(root)) return {};
	AssetDatabase* database = ActiveAssetDatabase();
	return ResolveAssetReferences(root["Entities"], database ? database->GuidLookup() : GuidToPath{});
}

} // namespace assets
