// =======================================================================
//
// ProjectManifest.cpp
//
// =======================================================================
#include "ProjectManifest.h"

#include <fstream>
#include <iterator>
#include <yaml-cpp/yaml.h>

namespace project {

const ModuleReference* ProjectManifest::FindModule(const std::string& id) const {
	for(const auto& module : modules){
		if(module.id == id) return &module;
	}
	return nullptr;
}

ModuleReference* ProjectManifest::FindModule(const std::string& id) {
	for(auto& module : modules){
		if(module.id == id) return &module;
	}
	return nullptr;
}

bool ProjectManifest::IsModuleEnabled(const std::string& id) const {
	const ModuleReference* module = FindModule(id);
	return module && module->enabled;
}

void ProjectManifest::SetModuleEnabled(const std::string& id, bool enabled, const std::string& version) {
	if(ModuleReference* module = FindModule(id)){
		module->enabled = enabled;
		if(!version.empty()) module->version = version;
		return;
	}
	modules.push_back(ModuleReference{ id, version, enabled });
}

namespace {

std::string ReadString(const YAML::Node& node, const char* key, const std::string& fallback = {}) {
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	return value.as<std::string>();
}

} // namespace

std::optional<ProjectManifest> LoadManifest(const std::filesystem::path& manifestPath, std::string* error) {
	auto fail = [&](std::string message) -> std::optional<ProjectManifest> {
		if(error) *error = std::move(message);
		return std::nullopt;
	};

	std::ifstream stream(manifestPath, std::ios::binary);
	if(!stream){
		const std::u8string path = manifestPath.u8string();
		return fail("Project manifest not found: " + std::string(path.begin(), path.end()));
	}
	const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	return ParseManifest(text, error);
}

std::optional<ProjectManifest> ParseManifest(std::string_view text, std::string* error) {
	auto fail = [&](std::string message) -> std::optional<ProjectManifest> {
		if(error) *error = std::move(message);
		return std::nullopt;
	};

	YAML::Node root;
	try {
		root = YAML::Load(std::string(text));
	} catch(const YAML::Exception& exception){
		return fail(std::string("Project manifest parse error: ") + exception.what());
	}
	if(!root || !root.IsMap()) return fail("Project manifest root must be a map");

	ProjectManifest manifest;
	if(const YAML::Node version = root["FormatVersion"]; version && version.IsScalar()){
		manifest.formatVersion = version.as<int>();
	}
	if(manifest.formatVersion > kManifestFormatVersion){
		return fail("Project manifest format is newer than this engine supports");
	}

	manifest.name = ReadString(root, "Name");
	manifest.engineVersion = ReadString(root, "EngineVersion");
	manifest.startScene = ReadString(root, "StartScene");
	manifest.assetDirectory = ReadString(root, "AssetDirectory", "Asset");

	if(const YAML::Node modules = root["Modules"]; modules && modules.IsSequence()){
		for(const YAML::Node& entry : modules){
			ModuleReference module;
			if(entry.IsScalar()){
				module.id = entry.as<std::string>();
			} else if(entry.IsMap()){
				module.id = ReadString(entry, "Id");
				module.version = ReadString(entry, "Version");
				if(const YAML::Node enabled = entry["Enabled"]; enabled && enabled.IsScalar()){
					module.enabled = enabled.as<bool>();
				}
				if(const YAML::Node ship = entry["Ship"]; ship && ship.IsScalar()){
					module.ship = ship.as<bool>(true);
				}
			}
			if(!module.id.empty() && !manifest.FindModule(module.id)){
				manifest.modules.push_back(std::move(module));
			}
		}
	}
	if(const YAML::Node game = root["Game"]; game && game.IsMap()){
		manifest.game.version = ReadString(game, "Version", manifest.game.version);
		manifest.game.company = ReadString(game, "Company");
		manifest.game.icon = ReadString(game, "Icon");
		if(const YAML::Node appId = game["SteamAppId"]; appId && appId.IsScalar()) manifest.game.steamAppId = appId.as<uint32_t>(0);
		if(const YAML::Node include = game["IncludeAssets"]; include && include.IsSequence()){
			for(const YAML::Node& entry : include) if(entry.IsScalar()) manifest.game.includeAssets.push_back(entry.as<std::string>());
		}
	}
	return manifest;
}

ManifestResult SaveManifest(const ProjectManifest& manifest, const std::filesystem::path& manifestPath) {
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << manifest.formatVersion;
	out << YAML::Key << "Name" << YAML::Value << manifest.name;
	out << YAML::Key << "EngineVersion" << YAML::Value << manifest.engineVersion;
	out << YAML::Key << "StartScene" << YAML::Value << manifest.startScene;
	out << YAML::Key << "AssetDirectory" << YAML::Value << manifest.assetDirectory;
	out << YAML::Key << "Modules" << YAML::Value << YAML::BeginSeq;
	for(const ModuleReference& module : manifest.modules){
		out << YAML::BeginMap;
		out << YAML::Key << "Id" << YAML::Value << module.id;
		if(!module.version.empty()) out << YAML::Key << "Version" << YAML::Value << module.version;
		out << YAML::Key << "Enabled" << YAML::Value << module.enabled;
		if(!module.ship) out << YAML::Key << "Ship" << YAML::Value << false;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	if(manifest.game != GameInfo{}){
		const GameInfo& game = manifest.game;
		out << YAML::Key << "Game" << YAML::Value << YAML::BeginMap;
		out << YAML::Key << "Version" << YAML::Value << YAML::DoubleQuoted << game.version;
		if(!game.company.empty()) out << YAML::Key << "Company" << YAML::Value << game.company;
		if(game.steamAppId != 0) out << YAML::Key << "SteamAppId" << YAML::Value << game.steamAppId;
		if(!game.icon.empty()) out << YAML::Key << "Icon" << YAML::Value << game.icon;
		if(!game.includeAssets.empty()) out << YAML::Key << "IncludeAssets" << YAML::Value << game.includeAssets;
		out << YAML::EndMap;
	}
	out << YAML::EndMap;

	std::error_code ec;
	if(manifestPath.has_parent_path()) std::filesystem::create_directories(manifestPath.parent_path(), ec);

	// 途中失敗で既存manifestを壊さないよう一時ファイル経由で置き換える。
	std::filesystem::path temporary = manifestPath;
	temporary += ".tmp";
	{
		std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
		if(!stream) return { false, "Cannot write project manifest" };
		stream << out.c_str() << '\n';
		if(!stream) return { false, "Failed while writing project manifest" };
	}
	std::filesystem::rename(temporary, manifestPath, ec);
	if(ec) return { false, "Cannot replace project manifest: " + ec.message() };
	return { true, {} };
}

bool IsProjectDirectory(const std::filesystem::path& directory) {
	std::error_code ec;
	return std::filesystem::is_regular_file(ManifestPathFor(directory), ec);
}

std::filesystem::path ManifestPathFor(const std::filesystem::path& projectRoot) {
	return projectRoot / kManifestFileName;
}

} // namespace project
