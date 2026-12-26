// =======================================================================
//
// AssetDependencies.cpp
//
// =======================================================================
#include "Assets/AssetDependencies.h"
#include "Assets/AssetFileSystem.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <sstream>
#include <yaml-cpp/yaml.h>

namespace assets {
namespace {

constexpr std::array<std::string_view, 29> kAssetExtensions{
	".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp", ".hdr", ".exr",
	".fbx", ".obj", ".mtl", ".gltf", ".glb", ".dae", ".pmx", ".vrm",
	".wav", ".ogg", ".mp3",
	".scene", ".prefab", ".yaml", ".mat",
	".efk", ".efkefc", ".ttf", ".otf",
	".audiomixer", ".clip",
};

void Walk(const YAML::Node& node, std::vector<std::string>& out, const GuidToPath& resolver, ReferenceStats& stats){
	if(IsAssetReference(node)){
		const auto guid = ReferenceGuid(node);
		std::optional<std::string> path = guid && resolver ? resolver(*guid) : std::nullopt;
		if(path){
			++stats.resolved;
		} else {
			++stats.unresolved;
			if(guid) stats.unresolvedGuids.push_back(guid->ToString());
			path = ReferencePathHint(node);
		}
		if(!path->empty()) out.push_back(*path);
		return;
	}
	switch(node.Type()){
	case YAML::NodeType::Scalar: {
		const std::string& value = node.Scalar();
		if(value.size() < 5 || value.size() > 1024) return;
		if(value.find('\n') != std::string::npos) return;
		if(IsAssetExtension(AssetExtension(value))) out.push_back(value);
		return;
	}
	case YAML::NodeType::Sequence:
		for(const auto& child : node) Walk(child, out, resolver, stats);
		return;
	case YAML::NodeType::Map:
		for(const auto& pair : node){ Walk(pair.first, out, resolver, stats); Walk(pair.second, out, resolver, stats); }
		return;
	default:
		return;
	}
}

std::string Trim(std::string_view text){
	size_t begin = 0, end = text.size();
	while(begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
	while(end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) --end;
	return std::string(text.substr(begin, end - begin));
}

} // namespace

bool IsAssetExtension(std::string_view extension){
	return std::find(kAssetExtensions.begin(), kAssetExtensions.end(), extension) != kAssetExtensions.end();
}

bool IsYamlAssetExtension(std::string_view extension){
	return extension == ".scene" || extension == ".prefab" || extension == ".yaml" || extension == ".mat";
}

std::vector<std::string> CollectYamlReferences(std::string_view yamlText, std::string* error, const GuidToPath& resolver, ReferenceStats* stats){
	std::vector<std::string> result;
	ReferenceStats local;
	try{
		std::vector<YAML::Node> documents = YAML::LoadAll(std::string(yamlText));
		for(const auto& document : documents) Walk(document, result, resolver, local);
	} catch(const std::exception& exception){
		if(error) *error = exception.what();
		return {};
	}
	if(stats) *stats = std::move(local);
	std::sort(result.begin(), result.end());
	result.erase(std::unique(result.begin(), result.end()), result.end());
	return result;
}

std::vector<std::string> CollectObjReferences(std::string_view text, std::string_view ownerPath){
	const std::string owner = NormalizeAssetPath(ownerPath);
	const size_t slash = owner.find_last_of('/');
	const std::string directory = slash == std::string::npos ? std::string{} : owner.substr(0, slash + 1);
	std::vector<std::string> result;
	std::istringstream lines{ std::string(text) };
	std::string line;
	while(std::getline(lines, line)){
		const std::string trimmed = Trim(line);
		for(std::string_view keyword : { "mtllib ", "map_Kd ", "map_Ka ", "map_Ks ", "map_Bump ", "map_bump ", "bump ", "map_d " }){
			if(trimmed.rfind(keyword, 0) == 0){
				const std::string file = Trim(std::string_view(trimmed).substr(keyword.size()));
				if(!file.empty()) result.push_back(directory + NormalizeAssetPath(file));
			}
		}
	}
	return result;
}

namespace {

// Little Endian の境界チェック付き Reader (.efkefc 用)。
struct EfkReader {
	const std::byte* data;
	size_t size;
	size_t offset = 0;
	bool failed = false;
	int32_t Int(){
		if(offset + 4 > size){ failed = true; return 0; }
		const auto* p = reinterpret_cast<const unsigned char*>(data + offset);
		offset += 4;
		return static_cast<int32_t>(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24));
	}
	// int32 長さ (NUL 込みの UTF-16 文字数) + UTF-16LE。UTF-8 で返す。
	std::string String(){
		const int32_t length = Int();
		if(failed || length <= 0 || length > 32768 || offset + size_t(length) * 2 > size){ failed = true; return {}; }
		std::string result;
		for(int32_t i = 0; i + 1 < length; ++i){
			const auto* p = reinterpret_cast<const unsigned char*>(data + offset + size_t(i) * 2);
			uint32_t code = uint32_t(p[0]) | (uint32_t(p[1]) << 8);
			if(code >= 0xD800 && code <= 0xDBFF && i + 2 < length){
				const uint32_t low = uint32_t(p[2]) | (uint32_t(p[3]) << 8);
				code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
				++i;
			}
			if(code < 0x80) result += char(code);
			else if(code < 0x800){ result += char(0xC0 | (code >> 6)); result += char(0x80 | (code & 0x3F)); }
			else if(code < 0x10000){ result += char(0xE0 | (code >> 12)); result += char(0x80 | ((code >> 6) & 0x3F)); result += char(0x80 | (code & 0x3F)); }
			else{ result += char(0xF0 | (code >> 18)); result += char(0x80 | ((code >> 12) & 0x3F)); result += char(0x80 | ((code >> 6) & 0x3F)); result += char(0x80 | (code & 0x3F)); }
		}
		offset += size_t(length) * 2;
		return result;
	}
};

// "a/b/../c" -> "a/c"。Root より上に出るものは空を返す。
std::string CollapseDots(const std::string& path){
	std::vector<std::string> parts;
	size_t begin = 0;
	while(begin <= path.size()){
		const size_t end = path.find('/', begin);
		const std::string part = path.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
		if(part == ".."){
			if(parts.empty()) return {};
			parts.pop_back();
		} else if(!part.empty() && part != "."){
			parts.push_back(part);
		}
		if(end == std::string::npos) break;
		begin = end + 1;
	}
	std::string result;
	for(const auto& part : parts){ if(!result.empty()) result += '/'; result += part; }
	return result;
}

} // namespace

std::vector<std::string> CollectEffekseerReferences(const std::byte* data, size_t size, std::string_view ownerPath){
	std::vector<std::string> result;
	if(size < 8 || std::memcmp(data, "EFKE", 4) != 0) return result;
	const std::string owner = NormalizeAssetPath(ownerPath);
	const size_t slash = owner.find_last_of('/');
	const std::string directory = slash == std::string::npos ? std::string{} : owner.substr(0, slash + 1);
	auto add = [&](const std::string& file){
		if(file.empty()) return;
		const std::string resolved = CollapseDots(directory + NormalizeAssetPath(file));
		if(!resolved.empty()) result.push_back(resolved);
	};

	// Chunk: fourcc + int32 size + data。INFO を探す (Effekseer.EfkEfcFactory.cpp と同じ形式)。
	EfkReader file{ data, size, 8 };
	while(!file.failed && file.offset + 8 <= size){
		char fourcc[4];
		std::memcpy(fourcc, data + file.offset, 4);
		file.offset += 4;
		const int32_t chunkSize = file.Int();
		if(file.failed || chunkSize < 0 || file.offset + size_t(chunkSize) > size) break;
		if(std::memcmp(fourcc, "INFO", 4) != 0){ file.offset += size_t(chunkSize); continue; }

		EfkReader info{ data + file.offset, size_t(chunkSize) };
		int32_t version = info.Int();
		if(version < 1500){ version = 0; info.offset = 0; }
		auto list = [&](bool keep){
			const int32_t count = info.Int();
			if(info.failed || count < 0 || count > 1024){ info.failed = true; return; }
			for(int32_t i = 0; i < count && !info.failed; ++i){
				std::string path = info.String();
				if(keep && !info.failed) add(path);
			}
		};
		if(version < 1700){
			list(true); list(true); list(true);   // color / normal / distortion images
			list(true);                           // models
			list(false);                          // sounds
			if(version >= 1500) list(false);      // materials (.efkmat: ISSUE-040)
			if(version >= 1610) list(true);       // curves
		} else{
			// 1700+: {fileType, flag, path}。1 = Texture, 2 = Sound, 3 = Model, 4 = Material, 5 = Curve。
			const int32_t count = info.Int();
			for(int32_t i = 0; i < count && i < 1024 && !info.failed; ++i){
				const int32_t type = info.Int();
				info.Int();
				std::string path = info.String();
				if(!info.failed && (type == 1 || type == 3 || type == 5)) add(path);
			}
		}
		break;
	}
	std::sort(result.begin(), result.end());
	result.erase(std::unique(result.begin(), result.end()), result.end());
	return result;
}

} // namespace assets
