#include "SceneDocument.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <tuple>

#include "Assets/AssetDatabase.h"
#include "Project/ProjectAssetPaths.h"

std::shared_ptr<SceneDocument> SceneDocument::Read(const std::string& path, const prefab::DocumentLoader& prefabs){
	auto document = std::make_shared<SceneDocument>();
	document->path = path;
	const auto say = [&](Level level, std::string text){ document->messages.push_back({ level, std::move(text) }); };

	const std::filesystem::path file = project::PathFromEngineString(path);
	std::ifstream stream(file);
	if(!stream.is_open()){
		say(Level::Error, "Failed to open file: " + project::PathToUtf8(file));
		return document;
	}

	YAML::Node& root = document->root;
	try {
		root = YAML::Load(stream);
	}
	catch(const YAML::Exception& exception){
		// 例外の文章には行と桁が入る。
		say(Level::Error, "Scene の書式が壊れています: " + project::PathToUtf8(file) + " " + exception.what());
		return document;
	}
	if(!root.IsMap() || !root["Entities"] || !root["Entities"].IsSequence()){
		say(Level::Error, "YAML: 'Entities' node missing or invalid");
		return document;
	}

	// ISSUE-053: GUID 参照を「今その資産があるパス」へ戻してから Component に渡す。旧形式 (パス) はそのまま。
	const assets::ReferenceStats references = assets::ResolveSceneDocument(root);
	if(references.moved > 0) say(Level::Info, "移動・リネームされた資産を GUID で解決: " + std::to_string(references.moved) + " 件");
	for(const std::string& guid : references.unresolvedGuids){
		say(Level::Warning, "GUID が見つからない資産参照 (保存時のパスで代用): " + guid);
	}

	// ISSUE-056: Prefab インスタンス (Source + Override) を全 Component を持つ Entity 列へ展開する。
	const prefab::FlattenStats instances = prefab::FlattenSceneDocument(root, prefabs);
	if(instances.instances > 0 || instances.unresolved > 0){
		say(Level::Info, "Prefab インスタンスを展開: " + std::to_string(instances.instances) + " 件 (" + std::to_string(instances.entities) + " Entity)");
	}
	for(const std::string& warning : instances.warnings) say(Level::Warning, "Prefab: " + warning);
	// ISSUE-056 以前の Scene: インスタンスの子をソースと対応付ける (内容は変えない)。
	if(const size_t relinked = prefab::RelinkLegacyInstances(root, prefabs)){
		say(Level::Info, "旧形式の Prefab インスタンスを再リンク: " + std::to_string(relinked) + " Entity");
	}

	document->valid = true;
	return document;
}

std::vector<SceneDocument::Asset> SceneDocument::CollectAssets() const {
	std::vector<Asset> assets;
	if(!valid) return assets;
	std::set<std::tuple<Asset::Type, std::string, bool>> seen;
	for(const YAML::Node& entity : root["Entities"]){
		const YAML::Node components = entity["Components"];
		if(!components || !components.IsSequence()) continue;
		for(const YAML::Node& component : components){
			if(!component.IsMap()) continue;
			const std::string type = component["Component"].as<std::string>("");
			const std::string file = component["FilePath"].as<std::string>("");
			if(type == "DecalComponent"){
				for(const char* key : { "Texture", "NormalMap" }){
					const std::string texture = component[key].as<std::string>("");
					if(!texture.empty() && seen.emplace(Asset::Type::Texture, texture, false).second) assets.push_back({ Asset::Type::Texture, texture });
				}
			}
			if(file.empty()) continue;
			Asset asset{ Asset::Type::Texture, file };
			if(type == "ModelRendererComponent"){
				asset.type = Asset::Type::Model;
				asset.isBlender = component["isBlender"].as<bool>(false);
			}else if(type == "AudioComponent"){
				if(component["Stream"].as<bool>(false)) continue;   // 鳴らしながら読む
				asset.type = Asset::Type::Audio;
			}else if(type != "TextureComponent" && type != "BumpMapComponent"){
				continue;   // Effect は描画と共有する Manager を通すので、Main Thread で読む
			}
			if(seen.emplace(asset.type, asset.path, asset.isBlender).second) assets.push_back(std::move(asset));
		}
	}
	return assets;
}
