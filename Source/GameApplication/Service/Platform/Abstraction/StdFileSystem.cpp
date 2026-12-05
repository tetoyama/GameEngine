// =======================================================================
//
// StdFileSystem.cpp
//
// platform::IFileSystem の std::filesystem 実装。Win32 / SDL3 共通。
//
// =======================================================================
#include "Platform/Abstraction/PlatformInterfaces.h"

#include <fstream>
#include <system_error>

namespace platform {
namespace {

class StdFileSystem final : public IFileSystem {
public:
	StdFileSystem(std::filesystem::path userData, std::filesystem::path base) : m_userData(std::move(userData)), m_base(std::move(base)) {}

	bool Exists(const std::filesystem::path& path) const override {
		std::error_code ec;
		return std::filesystem::is_regular_file(path, ec);
	}

	std::optional<std::vector<std::byte>> ReadFile(const std::filesystem::path& path) const override {
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if(!file) return std::nullopt;
		const std::streamoff size = file.tellg();
		if(size < 0) return std::nullopt;
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		file.seekg(0);
		if(size > 0 && !file.read(reinterpret_cast<char*>(bytes.data()), size)) return std::nullopt;
		return bytes;
	}

	bool WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes) override {
		std::error_code ec;
		if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if(!file) return false;
		file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		return static_cast<bool>(file);
	}

	std::filesystem::path UserDataDirectory() const override { return m_userData; }
	std::filesystem::path BaseDirectory() const override { return m_base; }

private:
	std::filesystem::path m_userData;
	std::filesystem::path m_base;
};

} // namespace

std::unique_ptr<IFileSystem> CreateStdFileSystem(std::filesystem::path userDataDirectory, std::filesystem::path baseDirectory){
	return std::make_unique<StdFileSystem>(std::move(userDataDirectory), std::move(baseDirectory));
}

} // namespace platform
