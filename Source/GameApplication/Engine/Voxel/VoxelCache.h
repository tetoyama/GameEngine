// =======================================================================
//
// VoxelCache.h
//
// 作り終えた地形をディスクに取っておき、同じ世界を開き直した時は読むだけにする。
//
//   入れる物: 列の見える高さの範囲、立方体のメッシュ、遠景のタイル。どれも、誰も掘っていない所の分だけ
//   入れない物: プレイヤーの変更 (VoxelSave.h のセーブ)。このフォルダーは、いつ消しても作り直せる
//
// 1 つの世界 = 1 つのフォルダー。名前 (KeyOf) は、決まりの中身・シード値・生成の版から決まるので、
// どれかが変われば別のフォルダーになり、古い物は使われない。Prune が、古い世界から捨てる。
//
// 中身は区画ごとの .pack。{ Record, 中身 } を後ろへ足していくだけなので、途中で落ちても、それまでの分は読める。
// 書くのは最初に開いたプロセスだけで、後から開いた方は読むだけになる。
//
// =======================================================================
#pragma once

#include <share.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "VoxelWorld.h"

namespace voxel {

class TerrainCache {
public:
	enum class Kind : std::uint32_t { Column = 1, Mesh = 2, Far = 3 };
	static constexpr std::uint64_t kWorldLimit = 512ull << 20, kTotalLimit = 1024ull << 20;

	explicit TerrainCache(std::filesystem::path directory, std::uint64_t limit = kWorldLimit) : m_directory(std::move(directory)), m_limit(limit){
		std::error_code error;
		std::filesystem::create_directories(m_directory, error);
		m_bytes = SizeOf(m_directory);
		// 使った日を残す (Prune が古い世界から捨てる)。
		if(std::FILE* file = _wfsopen((m_directory / L"used").c_str(), L"wb", _SH_DENYNO)) std::fclose(file);
	}

	// 無い時と、壊れている時は false。
	bool Read(Kind kind, const CubeKey& key, std::string& data){
		const std::shared_ptr<Pack> pack = Open(kind, key);
		std::scoped_lock lock(pack->mutex);
		const auto found = pack->places.find(key);
		if(found == pack->places.end()) return false;
		Record record;
		data.resize(found->second.size);
		if(_fseeki64(pack->file, found->second.offset, SEEK_SET) == 0 && std::fread(&record, sizeof(record), 1, pack->file) == 1 && std::fread(data.data(), 1, data.size(), pack->file) == data.size() &&
			record.magic == kMagic && record.sum == Sum(data)){
			++m_hits;
			return true;
		}
		pack->places.erase(found);
		return false;
	}

	void Write(Kind kind, const CubeKey& key, std::string_view data){
		if(m_bytes + data.size() > m_limit) return;
		const std::shared_ptr<Pack> pack = Open(kind, key);
		std::scoped_lock lock(pack->mutex);
		if(!pack->writable || pack->places.contains(key)) return;
		const Record record{kMagic, static_cast<std::uint32_t>(data.size()), key.x, key.y, key.z, 0, Sum(data)};
		if(_fseeki64(pack->file, pack->end, SEEK_SET) != 0 || std::fwrite(&record, sizeof(record), 1, pack->file) != 1 || std::fwrite(data.data(), 1, data.size(), pack->file) != data.size()){
			pack->writable = false;      // 空きが無いなど。もう書かない
			return;
		}
		pack->places[key] = {pack->end, record.size};
		pack->end += static_cast<std::int64_t>(sizeof(record) + data.size());
		m_bytes += sizeof(record) + data.size();
	}

	std::uint64_t Bytes() const noexcept { return m_bytes; }
	std::uint64_t Hits() const noexcept { return m_hits; }

	// 世界のフォルダーの名前。rules = 決まりのファイルの中身を全部つないだ物、build = 生成のコードが変われば変わる値。
	static std::string KeyOf(std::string_view rules, std::uint64_t seed, std::uint64_t build){
		char name[17];
		std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(Mix(Sum(rules) ^ Mix(seed + 1) ^ Mix(build + kVersion * 0x10001ull))));
		return name;
	}

	// 合計が limit を超えていたら、長く使っていない世界から消す。keep は残す。
	static void Prune(const std::filesystem::path& root, const std::string& keep, std::uint64_t limit = kTotalLimit){
		struct Item { std::filesystem::path path; std::filesystem::file_time_type used; std::uint64_t size; };
		std::vector<Item> items;
		std::uint64_t total = 0;
		std::error_code error;
		for(std::filesystem::directory_iterator at(root, error), end; !error && at != end; at.increment(error)){
			const std::string name = at->path().filename().string();
			// 自分で作ったフォルダーだけを相手にする。
			if(name.size() != 16 || name.find_first_not_of("0123456789abcdef") != std::string::npos || !std::filesystem::exists(at->path() / L"used", error)) continue;
			const std::uint64_t size = SizeOf(at->path());
			total += size;
			if(name != keep) items.push_back({at->path(), std::filesystem::last_write_time(at->path() / L"used", error), size});
		}
		std::sort(items.begin(), items.end(), [](const Item& a, const Item& b){ return a.used < b.used; });
		for(const Item& item : items){
			if(total <= limit) return;
			std::filesystem::remove_all(item.path, error);
			total -= item.size;
		}
	}

	// ---- 中身の並べ方 ----
	struct Writer {
		std::string data;
		template<typename T> void Put(const T& value){
			static_assert(std::is_trivially_copyable_v<T>);
			data.append(reinterpret_cast<const char*>(&value), sizeof(T));
		}
		template<typename T> void Put(const std::vector<T>& list){
			static_assert(std::is_trivially_copyable_v<T>);
			Put(static_cast<std::uint32_t>(list.size()));
			if(!list.empty()) data.append(reinterpret_cast<const char*>(list.data()), list.size() * sizeof(T));
		}
	};
	struct Reader {
		std::string_view data;
		bool ok = true;
		template<typename T> void Get(T& value){
			static_assert(std::is_trivially_copyable_v<T>);
			if(!Has(sizeof(T))) return;
			std::memcpy(&value, data.data(), sizeof(T));
			data.remove_prefix(sizeof(T));
		}
		template<typename T> void Get(std::vector<T>& list){
			std::uint32_t count = 0;
			Get(count);
			if(!Has(count * sizeof(T))) return;
			list.resize(count);
			if(count) std::memcpy(list.data(), data.data(), count * sizeof(T));
			data.remove_prefix(count * sizeof(T));
		}
		bool Done() const { return ok && data.empty(); }
	private:
		bool Has(std::size_t size){ return ok = ok && data.size() >= size; }
	};

private:
	static constexpr std::uint32_t kMagic = 0x31435856, kVersion = 3;       // "VXC1"。中身の並べ方を変えたら kVersion を上げる
	static constexpr std::size_t kOpen = 48;                                // 同時に開いておくファイルの数
	struct Record { std::uint32_t magic = 0, size = 0; std::int32_t x = 0, y = 0, z = 0; std::uint32_t reserved = 0; std::uint64_t sum = 0; };
	struct Place { std::int64_t offset = 0; std::uint32_t size = 0; };
	struct Pack {
		std::mutex mutex;
		std::once_flag once;
		std::FILE* file = nullptr;
		bool writable = false;
		std::int64_t end = 0;
		std::unordered_map<CubeKey, Place, CubeHash> places;
		std::uint64_t used = 0;
		~Pack(){ if(file) std::fclose(file); }
	};

	static std::uint64_t Sum(std::string_view data) noexcept {
		std::uint64_t sum = 0x9e3779b97f4a7c15ull ^ data.size();
		for(; data.size() >= 8; data.remove_prefix(8)){
			std::uint64_t part;
			std::memcpy(&part, data.data(), 8);
			sum = (sum ^ part) * 0xff51afd7ed558ccdull;
			sum ^= sum >> 32;
		}
		std::uint64_t last = 0;
		std::memcpy(&last, data.data(), data.size());
		return Mix(sum ^ last);
	}

	static std::uint64_t SizeOf(const std::filesystem::path& directory){
		std::uint64_t size = 0;
		std::error_code error;
		for(std::filesystem::directory_iterator at(directory, error), end; !error && at != end; at.increment(error)){
			std::error_code unknown;
			if(const std::uintmax_t bytes = at->file_size(unknown); !unknown) size += bytes;
		}
		return size;
	}

	std::shared_ptr<Pack> Open(Kind kind, const CubeKey& key){
		// 遠景は y = 格子の幅。大きさがそろうように、区画の広さを変える。
		const int shift = kind == Kind::Far ? 3 : 5;
		const CubeKey place{key.x >> shift, kind == Kind::Far ? key.y : -static_cast<int>(kind), key.z >> shift};
		std::shared_ptr<Pack> pack;
		std::shared_ptr<Pack> closed;       // 閉じるのは、鍵を放してから
		{
			std::scoped_lock lock(m_mutex);
			if(!m_packs.contains(place) && m_packs.size() >= kOpen){
				const auto oldest = std::min_element(m_packs.begin(), m_packs.end(), [](const auto& a, const auto& b){ return (a.second.use_count() > 1 ? ~0ull : a.second->used) < (b.second.use_count() > 1 ? ~0ull : b.second->used); });
				if(oldest->second.use_count() == 1){ closed = std::move(oldest->second); m_packs.erase(oldest); }
				// 閉じ終わる前に同じ物を開かないように、ここで閉じる。
				closed.reset();
			}
			std::shared_ptr<Pack>& at = m_packs[place];
			if(!at) at = std::make_shared<Pack>();
			at->used = ++m_clock;
			pack = at;
		}
		std::call_once(pack->once, [&]{
			const std::wstring name = (kind == Kind::Far ? L"far" + std::to_wstring(key.y) : kind == Kind::Mesh ? std::wstring(L"mesh") : std::wstring(L"column")) + L"_" + std::to_wstring(place.x) + L"_" + std::to_wstring(place.z) + L".pack";
			Load(*pack, m_directory / name);
		});
		return pack;
	}

	static void Load(Pack& pack, const std::filesystem::path& path){
		std::error_code error;
		const bool exists = std::filesystem::exists(path, error);
		pack.file = _wfsopen(path.c_str(), exists ? L"r+b" : L"w+b", _SH_DENYWR);
		pack.writable = pack.file != nullptr;
		if(!pack.file) pack.file = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
		if(!pack.file || _fseeki64(pack.file, 0, SEEK_END) != 0) return;
		const std::int64_t size = _ftelli64(pack.file);
		// 途中で切れた最後の 1 つは捨てて、そこから書き直す。
		for(Record record; pack.end + static_cast<std::int64_t>(sizeof(record)) <= size;){
			if(_fseeki64(pack.file, pack.end, SEEK_SET) != 0 || std::fread(&record, sizeof(record), 1, pack.file) != 1 || record.magic != kMagic) break;
			const std::int64_t next = pack.end + static_cast<std::int64_t>(sizeof(record)) + record.size;
			if(next > size) break;
			pack.places[{record.x, record.y, record.z}] = {pack.end, record.size};
			pack.end = next;
		}
	}

	std::filesystem::path m_directory;
	std::uint64_t m_limit;
	std::atomic<std::uint64_t> m_bytes = 0, m_hits = 0;
	std::mutex m_mutex;
	std::unordered_map<CubeKey, std::shared_ptr<Pack>, CubeHash> m_packs;
	std::uint64_t m_clock = 0;
};

} // namespace voxel
