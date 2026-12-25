// =======================================================================
//
// SaveStore.h
//
// セーブデータの保存先 1 フォルダ。中身はゲームが決めるバイト列 (YAML / JSON / 独自形式)。
//
//   <directory>/<slot>.sav   [Header 24 byte][payload]
//   <directory>/<slot>.bak   1 つ前のセーブ
//
//   - 書き込み: .tmp に書いて Disk へ Flush → 今の .sav を .bak へ → .tmp を .sav へ rename。
//     途中で電源が落ちても .sav か .bak のどちらかは必ず読める。
//   - 読み込み: .sav の CRC が合わない / 無いときは .bak を読む (recovered = true)。
//   - slot 名は [A-Za-z0-9_-] 1〜64 文字 (パスを外へ出られないように)。Windows の予約名は不可。
//
// 単体テスト (Tests/GameRuntimeSmokeTest.cpp) のため標準ライブラリだけで完結させる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace game {

struct SaveHeader {
	char magic[8] = { 'G', 'E', 'S', 'A', 'V', 'E', '0', '1' };
	uint32_t crc32 = 0;
	uint32_t flags = 0;
	uint64_t size = 0;
};
static_assert(sizeof(SaveHeader) == 24);

struct SaveBlob {
	std::vector<uint8_t> data;
	bool recovered = false; // .sav が壊れていて .bak から読んだ
};

struct SaveSlotInfo {
	std::string slot;
	uint64_t size = 0;
	int64_t modifiedUnixSeconds = 0;
};

class SaveStore {
public:
	static constexpr uint64_t kMaxSize = 256ull * 1024 * 1024;

	explicit SaveStore(std::filesystem::path directory = {}) : m_directory(std::move(directory)) {}

	const std::filesystem::path& Directory() const { return m_directory; }

	static bool IsValidSlot(std::string_view slot) {
		if(slot.empty() || slot.size() > 64) return false;
		for(const char c : slot){
			const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
			if(!ok) return false;
		}
		std::string upper(slot);
		for(char& c : upper) if(c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
		for(const char* reserved : { "CON", "PRN", "AUX", "NUL" }) if(upper == reserved) return false;
		if(upper.size() == 4 && (upper.starts_with("COM") || upper.starts_with("LPT")) && upper[3] >= '0' && upper[3] <= '9') return false;
		return true;
	}

	bool Write(std::string_view slot, const void* data, uint64_t size, std::string* error = nullptr) const {
		if(!Check(slot, error)) return false;
		if(size > kMaxSize || (size > 0 && !data)) return Fail(error, "invalid save size");
		std::error_code ec;
		std::filesystem::create_directories(m_directory, ec);

		const std::filesystem::path target = File(slot, ".sav");
		const std::filesystem::path temporary = File(slot, ".tmp");
		SaveHeader header;
		header.size = size;
		header.crc32 = Crc32(static_cast<const uint8_t*>(data), static_cast<size_t>(size));
		if(!WriteAndFlush(temporary, header, data, static_cast<size_t>(size))){
			std::filesystem::remove(temporary, ec);
			return Fail(error, "cannot write the save file (disk full or no permission)");
		}
		// 壊れた .sav で正常な .bak を上書きしない。
		if(ReadFile(target)){
			std::filesystem::rename(target, File(slot, ".bak"), ec);
			if(ec) return Fail(error, "cannot back up the previous save: " + ec.message());
		}
		std::filesystem::rename(temporary, target, ec);
		if(ec) return Fail(error, "cannot replace the save file: " + ec.message());
		return true;
	}

	bool Write(std::string_view slot, std::string_view text, std::string* error = nullptr) const {
		return Write(slot, text.data(), text.size(), error);
	}

	std::optional<SaveBlob> Read(std::string_view slot, std::string* error = nullptr) const {
		if(!Check(slot, error)) return std::nullopt;
		if(auto data = ReadFile(File(slot, ".sav"))) return SaveBlob{ std::move(*data), false };
		if(auto data = ReadFile(File(slot, ".bak"))) return SaveBlob{ std::move(*data), true };
		std::error_code ec;
		const bool exists = std::filesystem::exists(File(slot, ".sav"), ec) || std::filesystem::exists(File(slot, ".bak"), ec);
		Fail(error, exists ? "the save data is corrupted" : "no save data");
		return std::nullopt;
	}

	bool Exists(std::string_view slot) const {
		if(!IsValidSlot(slot) || m_directory.empty()) return false;
		std::error_code ec;
		return std::filesystem::exists(File(slot, ".sav"), ec) || std::filesystem::exists(File(slot, ".bak"), ec);
	}

	bool Remove(std::string_view slot) const {
		if(!Exists(slot)) return false;
		std::error_code ec;
		for(const char* extension : { ".sav", ".bak", ".tmp" }) std::filesystem::remove(File(slot, extension), ec);
		return !Exists(slot);
	}

	// 新しい順。
	std::vector<SaveSlotInfo> List() const {
		std::vector<SaveSlotInfo> result;
		std::error_code ec;
		for(std::filesystem::directory_iterator it(m_directory, ec), end; !ec && it != end; it.increment(ec)){
			const std::filesystem::path& path = it->path();
			const bool backup = path.extension() == ".bak";
			if(path.extension() != ".sav" && !backup) continue;
			const std::u8string stem = path.stem().u8string();
			SaveSlotInfo info;
			info.slot.assign(stem.begin(), stem.end());
			if(!IsValidSlot(info.slot)) continue;
			std::error_code fileError;
			// .sav があればそちらで数える。
			if(backup && std::filesystem::exists(File(info.slot, ".sav"), fileError)) continue;
			const uint64_t bytes = std::filesystem::file_size(path, fileError);
			info.size = !fileError && bytes > sizeof(SaveHeader) ? bytes - sizeof(SaveHeader) : 0;
			const auto written = std::filesystem::last_write_time(path, fileError);
			if(!fileError){
				const auto system = std::chrono::clock_cast<std::chrono::system_clock>(written);
				info.modifiedUnixSeconds = std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
			}
			result.push_back(std::move(info));
		}
		std::sort(result.begin(), result.end(), [](const SaveSlotInfo& a, const SaveSlotInfo& b){
			return a.modifiedUnixSeconds != b.modifiedUnixSeconds ? a.modifiedUnixSeconds > b.modifiedUnixSeconds : a.slot < b.slot;
		});
		return result;
	}

	static uint32_t Crc32(const uint8_t* data, size_t size) {
		static const std::array<uint32_t, 256> table = []{
			std::array<uint32_t, 256> values{};
			for(uint32_t i = 0; i < 256; ++i){
				uint32_t c = i;
				for(int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
				values[i] = c;
			}
			return values;
		}();
		uint32_t crc = 0xFFFFFFFFu;
		for(size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
		return crc ^ 0xFFFFFFFFu;
	}

private:
	static bool Fail(std::string* error, std::string message) {
		if(error) *error = std::move(message);
		return false;
	}

	bool Check(std::string_view slot, std::string* error) const {
		if(m_directory.empty()) return Fail(error, "the save directory is not available");
		if(!IsValidSlot(slot)) return Fail(error, "invalid save slot name (use A-Z a-z 0-9 _ -, up to 64 characters)");
		return true;
	}

	std::filesystem::path File(std::string_view slot, const char* extension) const {
		return m_directory / (std::string(slot) + extension);
	}

	static bool WriteAndFlush(const std::filesystem::path& path, const SaveHeader& header, const void* data, size_t size) {
		std::FILE* file = nullptr;
#if defined(_WIN32)
		if(_wfopen_s(&file, path.c_str(), L"wb") != 0) file = nullptr;
#else
		file = std::fopen(path.c_str(), "wb");
#endif
		if(!file) return false;
		bool ok = std::fwrite(&header, sizeof(header), 1, file) == 1;
		ok = ok && (size == 0 || std::fwrite(data, 1, size, file) == size);
		ok = ok && std::fflush(file) == 0;
#if defined(_WIN32)
		ok = ok && _commit(_fileno(file)) == 0;
#else
		ok = ok && fsync(fileno(file)) == 0;
#endif
		return std::fclose(file) == 0 && ok;
	}

	static std::optional<std::vector<uint8_t>> ReadFile(const std::filesystem::path& path) {
		std::ifstream stream(path, std::ios::binary);
		if(!stream) return std::nullopt;
		SaveHeader header;
		const SaveHeader expected;
		if(!stream.read(reinterpret_cast<char*>(&header), sizeof(header))) return std::nullopt;
		if(std::memcmp(header.magic, expected.magic, sizeof(header.magic)) != 0 || header.size > kMaxSize) return std::nullopt;
		std::error_code ec;
		if(std::filesystem::file_size(path, ec) != sizeof(SaveHeader) + header.size || ec) return std::nullopt;
		std::vector<uint8_t> data(static_cast<size_t>(header.size));
		if(!data.empty() && !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) return std::nullopt;
		if(Crc32(data.data(), data.size()) != header.crc32) return std::nullopt;
		return data;
	}

	std::filesystem::path m_directory;
};

} // namespace game
