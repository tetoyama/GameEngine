// =======================================================================
//
// AssetPack.cpp
//
// =======================================================================
#include "Assets/AssetPack.h"

#include <array>
#include <cstring>
#include <fstream>

namespace assets {
namespace {

constexpr size_t kHeaderSize = 32;
constexpr uint64_t kAlignment = 16;

template<typename T>
void Put(std::vector<std::byte>& out, T value){
	std::array<std::byte, sizeof(T)> raw{};
	std::memcpy(raw.data(), &value, sizeof(T));   // 対象は little endian (x64 / ARM64 / wasm32)
	out.insert(out.end(), raw.begin(), raw.end());
}

template<typename T>
bool Get(std::span<const std::byte> in, size_t& cursor, T& value){
	if(in.size() < sizeof(T) || cursor > in.size() - sizeof(T)) return false;
	std::memcpy(&value, in.data() + cursor, sizeof(T));
	cursor += sizeof(T);
	return true;
}

bool Fail(std::string* error, std::string message){
	if(error) *error = std::move(message);
	return false;
}

} // namespace

std::string NormalizeAssetPath(std::string_view path){
	std::string result;
	result.reserve(path.size());
	for(char c : path) result.push_back(c == '\\' ? '/' : c);
	// "./" と重複 '/' を除く。".." は解決しない (Pack 内の外へ出られないよう Packer 側で拒否する)。
	std::string cleaned;
	cleaned.reserve(result.size());
	size_t i = 0;
	while(i < result.size()){
		if(result[i] == '/'){ ++i; continue; }
		size_t end = result.find('/', i);
		if(end == std::string::npos) end = result.size();
		const std::string_view part(result.data() + i, end - i);
		if(part != "."){
			if(!cleaned.empty()) cleaned.push_back('/');
			cleaned.append(part);
		}
		i = end;
	}
	return cleaned;
}

std::string AssetLookupKey(std::string_view path){
	std::string key = NormalizeAssetPath(path);
	for(char& c : key) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return key;
}

uint32_t Crc32(std::span<const std::byte> bytes){
	static const auto table = []{
		std::array<uint32_t, 256> t{};
		for(uint32_t i = 0; i < 256; ++i){
			uint32_t c = i;
			for(int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			t[i] = c;
		}
		return t;
	}();
	uint32_t crc = 0xFFFFFFFFu;
	for(std::byte b : bytes) crc = table[(crc ^ static_cast<uint32_t>(b)) & 0xFFu] ^ (crc >> 8);
	return crc ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------- Reader

bool AssetPackReader::Open(const std::filesystem::path& file, std::string* error){
	std::ifstream stream(file, std::ios::binary | std::ios::ate);
	if(!stream) return Fail(error, "cannot open pack: " + file.string());
	const std::streamoff size = stream.tellg();
	if(size < 0) return Fail(error, "cannot size pack: " + file.string());
	std::vector<std::byte> bytes(static_cast<size_t>(size));
	stream.seekg(0);
	if(size > 0 && !stream.read(reinterpret_cast<char*>(bytes.data()), size)) return Fail(error, "cannot read pack: " + file.string());
	return OpenMemory(std::move(bytes), error);
}

bool AssetPackReader::OpenMemory(std::vector<std::byte> bytes, std::string* error){
	m_bytes = std::move(bytes);
	m_entries.clear();
	m_lookup.clear();
	const std::span<const std::byte> in(m_bytes);
	if(in.size() < kHeaderSize || std::memcmp(in.data(), kPackMagic, sizeof(kPackMagic)) != 0)
		return Fail(error, "not a .gepak file");
	size_t cursor = sizeof(kPackMagic);
	uint32_t version = 0, count = 0;
	uint64_t tocOffset = 0, tocSize = 0;
	Get(in, cursor, version); Get(in, cursor, count); Get(in, cursor, tocOffset); Get(in, cursor, tocSize);
	if(version != kPackVersion) return Fail(error, "unsupported .gepak version " + std::to_string(version));
	if(tocOffset > in.size() || tocSize > in.size() - tocOffset) return Fail(error, "corrupt .gepak TOC range");
	cursor = static_cast<size_t>(tocOffset);
	const size_t tocEnd = static_cast<size_t>(tocOffset + tocSize);
	m_entries.reserve(count);
	for(uint32_t i = 0; i < count; ++i){
		uint16_t length = 0;
		if(!Get(in, cursor, length) || length > tocEnd - cursor) return Fail(error, "corrupt .gepak entry path");
		PackEntry entry;
		entry.path.assign(reinterpret_cast<const char*>(in.data() + cursor), length);
		cursor += length;
		if(!Get(in, cursor, entry.offset) || !Get(in, cursor, entry.size) ||
			!Get(in, cursor, entry.crc32) || !Get(in, cursor, entry.flags) || cursor > tocEnd)
			return Fail(error, "corrupt .gepak entry");
		if(entry.flags != 0) return Fail(error, "unsupported .gepak entry flags: " + entry.path);
		if(entry.offset > in.size() || entry.size > in.size() - entry.offset) return Fail(error, "corrupt .gepak entry range: " + entry.path);
		m_lookup.emplace(AssetLookupKey(entry.path), m_entries.size());
		m_entries.push_back(std::move(entry));
	}
	return true;
}

const PackEntry* AssetPackReader::Find(std::string_view path) const {
	auto found = m_lookup.find(AssetLookupKey(path));
	return found == m_lookup.end() ? nullptr : &m_entries[found->second];
}

std::optional<std::span<const std::byte>> AssetPackReader::View(std::string_view path) const {
	const PackEntry* entry = Find(path);
	if(!entry) return std::nullopt;
	return std::span<const std::byte>(m_bytes).subspan(static_cast<size_t>(entry->offset), static_cast<size_t>(entry->size));
}

bool AssetPackReader::Verify(std::string* error) const {
	for(const PackEntry& entry : m_entries){
		const auto view = std::span<const std::byte>(m_bytes).subspan(static_cast<size_t>(entry.offset), static_cast<size_t>(entry.size));
		if(Crc32(view) != entry.crc32) return Fail(error, "CRC mismatch: " + entry.path);
	}
	return true;
}

// ---------------------------------------------------------------- Writer

bool AssetPackWriter::Add(std::string_view path, std::vector<std::byte> bytes){
	std::string normalized = NormalizeAssetPath(path);
	if(normalized.empty() || normalized.size() > 0xFFFF) return false;
	if(!m_lookup.emplace(AssetLookupKey(normalized), m_items.size()).second) return false;
	m_items.push_back({ std::move(normalized), std::move(bytes) });
	return true;
}

uint64_t AssetPackWriter::PayloadBytes() const {
	uint64_t total = 0;
	for(const Item& item : m_items) total += item.bytes.size();
	return total;
}

bool AssetPackWriter::Write(const std::filesystem::path& file, std::string* error) const {
	std::vector<std::byte> out;
	out.resize(kHeaderSize);
	std::vector<PackEntry> entries;
	entries.reserve(m_items.size());
	for(const Item& item : m_items){
		while(out.size() % kAlignment) out.push_back(std::byte{0});
		PackEntry entry;
		entry.path = item.path;
		entry.offset = out.size();
		entry.size = item.bytes.size();
		entry.crc32 = Crc32(item.bytes);
		out.insert(out.end(), item.bytes.begin(), item.bytes.end());
		entries.push_back(std::move(entry));
	}
	while(out.size() % kAlignment) out.push_back(std::byte{0});
	const uint64_t tocOffset = out.size();
	for(const PackEntry& entry : entries){
		Put(out, static_cast<uint16_t>(entry.path.size()));
		const auto* chars = reinterpret_cast<const std::byte*>(entry.path.data());
		out.insert(out.end(), chars, chars + entry.path.size());
		Put(out, entry.offset); Put(out, entry.size); Put(out, entry.crc32); Put(out, entry.flags);
	}
	const uint64_t tocSize = out.size() - tocOffset;
	std::vector<std::byte> header;
	header.insert(header.end(), reinterpret_cast<const std::byte*>(kPackMagic), reinterpret_cast<const std::byte*>(kPackMagic) + sizeof(kPackMagic));
	Put(header, kPackVersion);
	Put(header, static_cast<uint32_t>(entries.size()));
	Put(header, tocOffset);
	Put(header, tocSize);
	std::memcpy(out.data(), header.data(), kHeaderSize);

	std::error_code ec;
	if(file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream stream(file, std::ios::binary | std::ios::trunc);
	if(!stream) return Fail(error, "cannot write pack: " + file.string());
	stream.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
	if(!stream) return Fail(error, "write failed: " + file.string());
	return true;
}

} // namespace assets
