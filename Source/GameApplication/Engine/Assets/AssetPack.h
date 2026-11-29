// =======================================================================
//
// AssetPack.h
//
// .gepak — Project の資産を 1 ファイルにまとめる単純なアーカイブ形式。
// Web (GitHub Pages) 配布で「必要な資産だけ」を 1 回の fetch で取得するために使う。
//
// 形式 (すべて little endian, version 1):
//
//   Header (32 bytes)
//     char     magic[8]     "GEPAK\r\n\x1a"
//     uint32   version      1
//     uint32   entryCount
//     uint64   tocOffset    ファイル先頭からの TOC 位置
//     uint64   tocSize
//   Data      各 entry の本体。16 byte 境界に揃える (Web で ArrayBuffer を直接参照しやすい)。
//   TOC       entryCount 個の Entry:
//     uint16   pathLength
//     char     path[pathLength]   UTF-8, '/' 区切り, 先頭 '/' なし, 例 "Asset/Model/cube.obj"
//     uint64   offset
//     uint64   size
//     uint32   crc32              本体の CRC-32 (IEEE)
//     uint32   flags              0 = 無圧縮 (圧縮は将来の version で追加)
//
// 検索は大文字小文字を区別しない (Scene の "Asset\Model\Cube.obj" を
// case-sensitive な OS / Web でも解決するため)。格納パスは元の表記を保つ。
//
// OS / Engine Service 非依存。Packer (Tools/AssetPacker) と Player が共有する。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace assets {

inline constexpr char kPackMagic[8] = { 'G', 'E', 'P', 'A', 'K', '\r', '\n', '\x1a' };
inline constexpr uint32_t kPackVersion = 1;
inline constexpr const char* kPackExtension = ".gepak";

// "Asset\\Model\\Cube.obj" / "./Asset/Model/Cube.obj" → "Asset/Model/Cube.obj"。
std::string NormalizeAssetPath(std::string_view path);
// 検索キー (NormalizeAssetPath + ASCII 小文字化)。
std::string AssetLookupKey(std::string_view path);

uint32_t Crc32(std::span<const std::byte> bytes);

struct PackEntry {
	std::string path;
	uint64_t offset = 0;
	uint64_t size = 0;
	uint32_t crc32 = 0;
	uint32_t flags = 0;
};

// 読み取り側。ファイル全体をメモリに保持する (Web では fetch した ArrayBuffer そのもの)。
class AssetPackReader {
public:
	bool Open(const std::filesystem::path& file, std::string* error = nullptr);
	bool OpenMemory(std::vector<std::byte> bytes, std::string* error = nullptr);

	const PackEntry* Find(std::string_view path) const;
	// 本体への参照 (Reader が生きている間有効)。
	std::optional<std::span<const std::byte>> View(std::string_view path) const;
	const std::vector<PackEntry>& Entries() const { return m_entries; }
	// 全 entry の CRC を検証する (Packer の自己検証 / --verify-pack 用)。
	bool Verify(std::string* error = nullptr) const;

private:
	std::vector<std::byte> m_bytes;
	std::vector<PackEntry> m_entries;
	std::unordered_map<std::string, size_t> m_lookup;
};

// 書き込み側。Add した順に格納する。同じパス (大文字小文字無視) の二重追加は false。
class AssetPackWriter {
public:
	bool Add(std::string_view path, std::vector<std::byte> bytes);
	bool Write(const std::filesystem::path& file, std::string* error = nullptr) const;
	size_t Count() const { return m_items.size(); }
	uint64_t PayloadBytes() const;

private:
	struct Item { std::string path; std::vector<std::byte> bytes; };
	std::vector<Item> m_items;
	std::unordered_map<std::string, size_t> m_lookup;
};

} // namespace assets
