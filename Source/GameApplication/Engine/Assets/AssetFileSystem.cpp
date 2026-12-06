// =======================================================================
//
// AssetFileSystem.cpp
//
// =======================================================================
#include "Assets/AssetFileSystem.h"

#include <fstream>
#include <system_error>

namespace assets {
namespace {

std::filesystem::path FromUtf8(std::string_view text){
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b){
	if(a.size() != b.size()) return false;
	for(size_t i = 0; i < a.size(); ++i){
		char x = a[i], y = b[i];
		if(x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
		if(y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
		if(x != y) return false;
	}
	return true;
}

std::optional<std::vector<std::byte>> ReadWholeFile(const std::filesystem::path& path){
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if(!file) return std::nullopt;
	const std::streamoff size = file.tellg();
	if(size < 0) return std::nullopt;
	std::vector<std::byte> bytes(static_cast<size_t>(size));
	file.seekg(0);
	if(size > 0 && !file.read(reinterpret_cast<char*>(bytes.data()), size)) return std::nullopt;
	return bytes;
}

} // namespace

std::string AssetExtension(std::string_view path){
	const size_t slash = path.find_last_of("/\\");
	const size_t dot = path.find_last_of('.');
	if(dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
	std::string ext(path.substr(dot));
	for(char& c : ext) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return ext;
}

// ---------------------------------------------------------------- Directory

std::string DirectoryAssetSource::Describe() const {
	const std::u8string text = m_root.u8string();
	return "dir:" + std::string(text.begin(), text.end());
}

std::optional<std::filesystem::path> DirectoryAssetSource::Locate(std::string_view path) const {
	const std::string normalized = NormalizeAssetPath(path);
	if(normalized.empty() || normalized.find("..") != std::string::npos) return std::nullopt;
	std::error_code ec;
	std::filesystem::path direct = m_root / FromUtf8(normalized);
	if(std::filesystem::is_regular_file(direct, ec)) return direct;
	// case-sensitive な FS (Linux / Web) 向け: 1 階層ずつ大文字小文字を無視して探す。
	std::filesystem::path current = m_root;
	size_t start = 0;
	while(start <= normalized.size()){
		size_t end = normalized.find('/', start);
		if(end == std::string::npos) end = normalized.size();
		const std::string_view part(normalized.data() + start, end - start);
		std::filesystem::path next;
		for(const auto& item : std::filesystem::directory_iterator(current, ec)){
			const std::u8string name = item.path().filename().u8string();
			if(EqualsIgnoreCase(std::string_view(reinterpret_cast<const char*>(name.data()), name.size()), part)){
				next = item.path();
				break;
			}
		}
		if(next.empty()) return std::nullopt;
		current = next;
		if(end == normalized.size()) break;
		start = end + 1;
	}
	return std::filesystem::is_regular_file(current, ec) ? std::optional(current) : std::nullopt;
}

bool DirectoryAssetSource::Exists(std::string_view path) const {
	return Locate(path).has_value();
}

std::optional<AssetBlob> DirectoryAssetSource::Read(std::string_view path) const {
	auto located = Locate(path);
	if(!located) return std::nullopt;
	auto bytes = ReadWholeFile(*located);
	if(!bytes) return std::nullopt;
	return AssetBlob(std::move(*bytes));
}

std::vector<std::string> DirectoryAssetSource::ListMetaFiles() const {
	std::vector<std::string> result;
	std::error_code ec;
	const std::filesystem::path assetRoot = m_root / "Asset";
	if(!std::filesystem::is_directory(assetRoot, ec)) return result;
	for(std::filesystem::recursive_directory_iterator it(assetRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
		!ec && it != end; it.increment(ec)){
		if(!it->is_regular_file(ec)) continue;
		const std::u8string relative = it->path().lexically_relative(m_root).generic_u8string();
		std::string path(relative.begin(), relative.end());
		if(AssetExtension(path) == ".meta") result.push_back(std::move(path));
	}
	return result;
}

// ---------------------------------------------------------------- Pack

std::unique_ptr<PackAssetSource> PackAssetSource::Open(const std::filesystem::path& file, std::string* error){
	auto source = std::unique_ptr<PackAssetSource>(new PackAssetSource());
	if(!source->m_reader.Open(file, error)) return nullptr;
	const std::u8string name = file.filename().u8string();
	source->m_name.assign(name.begin(), name.end());
	return source;
}

std::unique_ptr<PackAssetSource> PackAssetSource::FromMemory(std::vector<std::byte> bytes, std::string name, std::string* error){
	auto source = std::unique_ptr<PackAssetSource>(new PackAssetSource());
	if(!source->m_reader.OpenMemory(std::move(bytes), error)) return nullptr;
	source->m_name = std::move(name);
	return source;
}

std::optional<AssetBlob> PackAssetSource::Read(std::string_view path) const {
	auto view = m_reader.View(path);
	if(!view) return std::nullopt;
	return AssetBlob(*view);
}

std::vector<std::string> PackAssetSource::ListMetaFiles() const {
	std::vector<std::string> result;
	for(const auto& entry : m_reader.Entries()){
		if(AssetExtension(entry.path) == ".meta") result.push_back(entry.path);
	}
	return result;
}

// ---------------------------------------------------------------- FileSystem

bool AssetFileSystem::Exists(std::string_view path) const {
	for(const auto& source : m_sources) if(source->Exists(path)) return true;
	return false;
}

std::optional<AssetBlob> AssetFileSystem::Read(std::string_view path) const {
	for(const auto& source : m_sources){
		if(auto blob = source->Read(path)) return blob;
	}
	return std::nullopt;
}

std::string AssetFileSystem::Where(std::string_view path) const {
	for(const auto& source : m_sources) if(source->Exists(path)) return source->Describe();
	return {};
}

} // namespace assets
