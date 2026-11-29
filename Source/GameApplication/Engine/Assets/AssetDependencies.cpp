// =======================================================================
//
// AssetDependencies.cpp
//
// =======================================================================
#include "Assets/AssetDependencies.h"
#include "Assets/AssetFileSystem.h"

#include <algorithm>
#include <array>
#include <sstream>
#include <yaml-cpp/yaml.h>

namespace assets {
namespace {

constexpr std::array<std::string_view, 27> kAssetExtensions{
	".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp", ".hdr", ".exr",
	".fbx", ".obj", ".mtl", ".gltf", ".glb", ".dae", ".pmx", ".vrm",
	".wav", ".ogg", ".mp3",
	".scene", ".prefab", ".yaml", ".mat",
	".efk", ".efkefc", ".ttf", ".otf",
};

void Walk(const YAML::Node& node, std::vector<std::string>& out){
	switch(node.Type()){
	case YAML::NodeType::Scalar: {
		const std::string& value = node.Scalar();
		if(value.size() < 5 || value.size() > 1024) return;
		if(value.find('\n') != std::string::npos) return;
		if(IsAssetExtension(AssetExtension(value))) out.push_back(value);
		return;
	}
	case YAML::NodeType::Sequence:
		for(const auto& child : node) Walk(child, out);
		return;
	case YAML::NodeType::Map:
		for(const auto& pair : node){ Walk(pair.first, out); Walk(pair.second, out); }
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

std::vector<std::string> CollectYamlReferences(std::string_view yamlText, std::string* error){
	std::vector<std::string> result;
	try{
		std::vector<YAML::Node> documents = YAML::LoadAll(std::string(yamlText));
		for(const auto& document : documents) Walk(document, result);
	} catch(const std::exception& exception){
		if(error) *error = exception.what();
		return {};
	}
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

} // namespace assets
