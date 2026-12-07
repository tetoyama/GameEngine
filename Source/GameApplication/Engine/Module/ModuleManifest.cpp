// =======================================================================
//
// ModuleManifest.cpp
//
// =======================================================================
#include "Module/ModuleManifest.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <yaml-cpp/yaml.h>

namespace module {

namespace {

std::string Utf8(const std::filesystem::path& path) {
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::string ReadString(const YAML::Node& node, const char* key, const std::string& fallback = {}) {
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	return value.as<std::string>();
}

bool ReadBool(const YAML::Node& node, const char* key, bool fallback) {
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	return value.as<bool>(fallback);
}

std::vector<std::string> ReadList(const YAML::Node& node, const char* key) {
	std::vector<std::string> result;
	const YAML::Node value = node[key];
	if(!value) return result;
	if(value.IsSequence()){
		for(const YAML::Node& item : value){
			if(item.IsScalar() && !item.as<std::string>().empty()) result.push_back(item.as<std::string>());
		}
	} else if(value.IsScalar() && !value.as<std::string>().empty()){
		result.push_back(value.as<std::string>());
	}
	return result;
}

// Library は "x.dll" か、Platform 別の map ({Windows: x.dll, Linux: libx.so, MacOS: libx.dylib})。
std::string ReadLibrary(const YAML::Node& node) {
	const YAML::Node value = node["Library"];
	if(!value) return {};
	if(value.IsScalar()) return value.as<std::string>();
	if(value.IsMap()){
#if defined(_WIN32)
		return ReadString(value, "Windows");
#elif defined(__APPLE__)
		return ReadString(value, "MacOS");
#else
		return ReadString(value, "Linux");
#endif
	}
	return {};
}

// Module ディレクトリの外を指すパス (絶対パス / "..") を拒否する。
bool IsContainedRelativePath(const std::string& text) {
	if(text.empty()) return false;
	const std::filesystem::path path(std::u8string(text.begin(), text.end()));
	if(path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
	for(const auto& part : path.lexically_normal()){
		if(part == "..") return false;
	}
	return true;
}

std::optional<ModuleCategory> ParseCategory(const std::string& text) {
	if(text.empty() || text == "Feature") return ModuleCategory::Feature;
	if(text == "Editor") return ModuleCategory::Editor;
	if(text == "Game") return ModuleCategory::Game;
	if(text == "Core") return ModuleCategory::Core;
	return std::nullopt;
}

} // namespace

bool IsValidModuleId(std::string_view id) {
	if(id.empty() || id.size() > 128) return false;
	if(id.front() < 'a' || id.front() > 'z') return false;
	return std::all_of(id.begin(), id.end(), [](char c){
		return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
	});
}

std::optional<ModuleDescriptor> ParseModuleManifest(std::string_view text, const std::filesystem::path& directory, std::string* error) {
	auto fail = [&](std::string message) -> std::optional<ModuleDescriptor> {
		if(error) *error = std::move(message);
		return std::nullopt;
	};

	YAML::Node root;
	try {
		root = YAML::Load(std::string(text));
	} catch(const YAML::Exception& exception){
		return fail(std::string("module.yaml parse error: ") + exception.what());
	}
	if(!root || !root.IsMap()) return fail("module.yaml root must be a map");

	ModuleDescriptor descriptor;
	try {
		int formatVersion = 1;
		if(const YAML::Node version = root["FormatVersion"]; version && version.IsScalar()){
			formatVersion = version.as<int>(1);
		}
		if(formatVersion > kModuleManifestFormatVersion){
			return fail("module.yaml FormatVersion " + std::to_string(formatVersion) + " is newer than this engine supports");
		}

		descriptor.id = ReadString(root, "Id");
		if(!IsValidModuleId(descriptor.id)){
			return fail("module.yaml Id '" + descriptor.id + "' is missing or invalid (use lower-case letters, digits, '.', '_' or '-')");
		}
		descriptor.displayName = ReadString(root, "DisplayName", descriptor.id);
		descriptor.version = ReadString(root, "Version", "1.0.0");
		descriptor.description = ReadString(root, "Description");
		const std::string categoryText = ReadString(root, "Category", "Feature");
		const std::optional<ModuleCategory> category = ParseCategory(categoryText);
		if(!category) return fail("module.yaml Category '" + categoryText + "' is unknown (Feature | Editor | Game)");
		if(*category == ModuleCategory::Core) return fail("External modules cannot use Category: Core");
		descriptor.category = *category;
		// External Module は必須になれない (無効化でき、DLL が無くても Engine が起動すること)。
		descriptor.required = false;
		descriptor.enabledByDefault = ReadBool(root, "EnabledByDefault", false);
		descriptor.dependencies = ReadList(root, "Dependencies");
		descriptor.capabilities = ReadList(root, "Capabilities");

		descriptor.source = ModuleSource::External;
		descriptor.directory = directory;
		descriptor.library = ReadLibrary(root);
		descriptor.nativeLibraries = ReadList(root, "NativeLibraries");
		if(!descriptor.library.empty() && !IsContainedRelativePath(descriptor.library)){
			return fail("module.yaml Library must be a path inside the module directory: " + descriptor.library);
		}
		for(const std::string& library : descriptor.nativeLibraries){
			if(!IsContainedRelativePath(library)){
				return fail("module.yaml NativeLibraries entry must be a path inside the module directory: " + library);
			}
		}

		if(const YAML::Node tables = root["ScriptTables"]; tables && tables.IsSequence()){
			std::set<std::string> seen;
			for(const YAML::Node& entry : tables){
				ScriptTableDescriptor table;
				if(entry.IsScalar()){
					table.id = entry.as<std::string>();
				} else if(entry.IsMap()){
					table.id = ReadString(entry, "Id");
					if(const YAML::Node version = entry["Version"]; version && version.IsScalar()){
						table.version = version.as<uint32_t>(1);
					}
				}
				if(table.id.empty() || table.version == 0) return fail("module.yaml ScriptTables entries need an Id and a Version >= 1");
				if(!seen.insert(table.id).second) return fail("module.yaml ScriptTables lists '" + table.id + "' twice");
				descriptor.scriptTables.push_back(std::move(table));
			}
		}
		if(!descriptor.scriptTables.empty() && descriptor.library.empty()){
			return fail("module.yaml declares ScriptTables but no Library to provide them");
		}

		if(const YAML::Node ship = root["Ship"]; ship && ship.IsMap()){
			descriptor.shipInPlayer = ReadBool(ship, "Player", true);
			descriptor.shipInPortable = ReadBool(ship, "Portable", true);
		}
	} catch(const YAML::Exception& exception){
		return fail(std::string("module.yaml format error: ") + exception.what());
	}

	for(const std::string& dependency : descriptor.dependencies){
		if(dependency == descriptor.id) return fail("module.yaml: module depends on itself");
	}
	return descriptor;
}

std::optional<ModuleDescriptor> LoadModuleManifest(const std::filesystem::path& manifestPath, std::string* error) {
	std::ifstream stream(manifestPath, std::ios::binary);
	if(!stream){
		if(error) *error = "Cannot open " + Utf8(manifestPath);
		return std::nullopt;
	}
	const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	std::error_code ec;
	std::filesystem::path directory = std::filesystem::absolute(manifestPath, ec).parent_path();
	if(ec) directory = manifestPath.parent_path();
	return ParseModuleManifest(text, directory.lexically_normal(), error);
}

ModuleManifestScan ScanModuleManifests(const std::vector<std::filesystem::path>& roots) {
	ModuleManifestScan scan;
	std::set<std::string> seen;

	auto take = [&](const std::filesystem::path& manifestPath){
		std::string error;
		std::optional<ModuleDescriptor> descriptor = LoadModuleManifest(manifestPath, &error);
		if(!descriptor){
			scan.warnings.push_back(Utf8(manifestPath) + ": " + error);
			return;
		}
		if(!seen.insert(descriptor->id).second){
			scan.warnings.push_back(Utf8(manifestPath) + ": module id '" + descriptor->id + "' is already provided by another module directory (ignored)");
			return;
		}
		scan.modules.push_back(std::move(*descriptor));
	};

	for(const std::filesystem::path& root : roots){
		std::error_code ec;
		if(root.empty() || !std::filesystem::is_directory(root, ec)) continue;
		if(std::filesystem::is_regular_file(root / kModuleManifestFileName, ec)){
			take(root / kModuleManifestFileName);
			continue;
		}
		// ディレクトリ名順で決定的にする。
		std::vector<std::filesystem::path> directories;
		for(std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)){
			if(it->is_directory(ec)) directories.push_back(it->path());
		}
		std::sort(directories.begin(), directories.end());
		for(const std::filesystem::path& directory : directories){
			const std::filesystem::path manifestPath = directory / kModuleManifestFileName;
			if(std::filesystem::is_regular_file(manifestPath, ec)) take(manifestPath);
		}
	}
	return scan;
}

} // namespace module
