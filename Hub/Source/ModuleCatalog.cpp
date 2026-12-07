// =======================================================================
//
// ModuleCatalog.cpp
//
// =======================================================================
#include "ModuleCatalog.h"

#include "HubPlatform.h"
#include "HubText.h"
#include "ProjectOps.h"

#include "Service/Project/ProjectManifest.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <yaml-cpp/yaml.h>

namespace hub {

const CatalogModule* ModuleCatalog::Find(const std::string& id) const {
	for(const auto& module : modules){
		if(module.id == id) return &module;
	}
	return nullptr;
}

namespace {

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
			if(item.IsScalar()) result.push_back(item.as<std::string>());
		}
	} else if(value.IsScalar() && !value.as<std::string>().empty()){
		result.push_back(value.as<std::string>());
	}
	return result;
}

void Validate(ModuleCatalog& catalog) {
	std::set<std::string> seen;
	for(const auto& module : catalog.modules){
		if(!seen.insert(module.id).second) catalog.warnings.push_back("Duplicate module id: " + module.id);
		for(const auto& dependency : module.dependencies){
			if(!catalog.Find(dependency)){
				catalog.warnings.push_back(module.id + " depends on unknown module " + dependency);
			}
		}
	}

	// 循環検出 (DFS)。
	enum class Mark { None, Visiting, Done };
	std::map<std::string, Mark> marks;
	std::function<bool(const std::string&)> visit = [&](const std::string& id) -> bool {
		Mark& mark = marks[id];
		if(mark == Mark::Visiting) return false;
		if(mark == Mark::Done) return true;
		mark = Mark::Visiting;
		if(const CatalogModule* module = catalog.Find(id)){
			for(const auto& dependency : module->dependencies){
				if(!visit(dependency)){
					marks[id] = Mark::Done;
					return false;
				}
			}
		}
		marks[id] = Mark::Done;
		return true;
	};
	for(const auto& module : catalog.modules){
		if(marks[module.id] == Mark::None && !visit(module.id)){
			catalog.warnings.push_back("Dependency cycle involving " + module.id);
		}
	}
}

std::optional<ModuleCatalog> ParseCatalogNode(const YAML::Node& root, std::string* error) {
	if(!root || !root.IsMap()){
		if(error) *error = "Module catalog root must be a map";
		return std::nullopt;
	}
	ModuleCatalog catalog;
	try {
		if(const YAML::Node version = root["FormatVersion"]; version && version.IsScalar()){
			catalog.formatVersion = version.as<int>(1);
		}
		catalog.engineVersion = ReadString(root, "EngineVersion");
		const YAML::Node modules = root["Modules"];
		if(!modules || !modules.IsSequence()){
			if(error) *error = "Module catalog has no Modules list";
			return std::nullopt;
		}
		for(const YAML::Node& entry : modules){
			if(!entry.IsMap()) continue;
			CatalogModule module;
			module.id = ReadString(entry, "Id");
			if(module.id.empty()) continue;
			module.displayName = ReadString(entry, "DisplayName", module.id);
			module.version = ReadString(entry, "Version");
			module.category = ReadString(entry, "Category", "Feature");
			module.description = ReadString(entry, "Description");
			module.required = ReadBool(entry, "Required", false);
			module.enabledByDefault = ReadBool(entry, "EnabledByDefault", true);
			module.dependencies = ReadList(entry, "Dependencies");
			module.capabilities = ReadList(entry, "Capabilities");
			module.external = ReadString(entry, "Source") == "External";
			module.directory = ReadString(entry, "Directory");
			module.library = ReadString(entry, "Library");
			module.nativeLibraries = ReadList(entry, "NativeLibraries");
			if(const YAML::Node tables = entry["ScriptTables"]; tables && tables.IsSequence()){
				for(const YAML::Node& table : tables){
					if(table.IsMap()){
						const std::string id = ReadString(table, "Id");
						if(!id.empty()) module.scriptTables.push_back(id + "@" + ReadString(table, "Version", "1"));
					} else if(table.IsScalar()){
						module.scriptTables.push_back(table.as<std::string>());
					}
				}
			}
			if(const YAML::Node ship = entry["Ship"]; ship && ship.IsMap()){
				module.shipInPlayer = ReadBool(ship, "Player", true);
				module.shipInPortable = ReadBool(ship, "Portable", true);
			}
			catalog.modules.push_back(std::move(module));
		}
	} catch(const YAML::Exception& exception){
		if(error) *error = std::string("Module catalog format error: ") + exception.what();
		return std::nullopt;
	}
	if(catalog.formatVersion > 1){
		catalog.warnings.push_back("Catalog FormatVersion " + std::to_string(catalog.formatVersion) + " is newer than this Hub understands");
	}
	Validate(catalog);
	return catalog;
}

} // namespace

std::optional<ModuleCatalog> ParseCatalogText(const std::string& text, std::string* error) {
	try {
		return ParseCatalogNode(YAML::Load(text), error);
	} catch(const YAML::Exception& exception){
		if(error) *error = std::string("Module catalog parse error: ") + exception.what();
		return std::nullopt;
	}
}

std::optional<ModuleCatalog> ParseCatalogFile(const std::filesystem::path& file, std::string* error) {
	std::ifstream stream(file, std::ios::binary);
	if(!stream){
		if(error) *error = "Cannot open module catalog: " + PathToUtf8(file);
		return std::nullopt;
	}
	std::stringstream buffer;
	buffer << stream.rdbuf();
	return ParseCatalogText(buffer.str(), error);
}

// ---------------------------------------------------------------- module state

bool IsModuleEnabled(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id) {
	const CatalogModule* module = catalog.Find(id);
	if(module && module->required) return true;
	if(const project::ModuleReference* reference = manifest.FindModule(id)) return reference->enabled;
	return module ? module->enabledByDefault : false;
}

std::vector<std::string> CollectMissingDependencies(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id) {
	std::vector<std::string> result;
	std::set<std::string> visited{ id };
	std::function<void(const std::string&)> walk = [&](const std::string& current) {
		const CatalogModule* module = catalog.Find(current);
		if(!module) return;
		for(const auto& dependency : module->dependencies){
			if(!visited.insert(dependency).second) continue;
			walk(dependency);
			if(catalog.Find(dependency) && !IsModuleEnabled(catalog, manifest, dependency)) result.push_back(dependency);
		}
	};
	walk(id);
	return result;
}

std::vector<std::string> CollectEnabledDependents(const ModuleCatalog& catalog, const project::ProjectManifest& manifest, const std::string& id) {
	std::vector<std::string> result;
	std::set<std::string> affected{ id };
	bool grew = true;
	while(grew){
		grew = false;
		for(const auto& module : catalog.modules){
			if(affected.count(module.id) || !IsModuleEnabled(catalog, manifest, module.id)) continue;
			for(const auto& dependency : module.dependencies){
				if(affected.count(dependency)){
					affected.insert(module.id);
					result.push_back(module.id);
					grew = true;
					break;
				}
			}
		}
	}
	return result;
}

ModuleChange EnableModule(const ModuleCatalog& catalog, project::ProjectManifest& manifest, const std::string& id) {
	ModuleChange change;
	const CatalogModule* module = catalog.Find(id);
	if(!module){
		change.error = "Unknown module: " + id;
		return change;
	}
	std::vector<std::string> toEnable = CollectMissingDependencies(catalog, manifest, id);
	toEnable.push_back(id);
	for(const auto& target : toEnable){
		const CatalogModule* targetModule = catalog.Find(target);
		const bool wasEnabled = IsModuleEnabled(catalog, manifest, target);
		manifest.SetModuleEnabled(target, true, targetModule ? targetModule->version : std::string{});
		if(!wasEnabled) change.changed.push_back(target);
	}
	change.ok = true;
	return change;
}

ModuleChange DisableModuleAndDependents(const ModuleCatalog& catalog, project::ProjectManifest& manifest, const std::string& id) {
	ModuleChange change;
	const CatalogModule* module = catalog.Find(id);
	if(module && module->required){
		change.error = (module->displayName.empty() ? id : module->displayName) + " is required and cannot be disabled";
		return change;
	}
	std::vector<std::string> targets = CollectEnabledDependents(catalog, manifest, id);
	for(const auto& dependent : targets){
		const CatalogModule* dependentModule = catalog.Find(dependent);
		if(dependentModule && dependentModule->required){
			change.error = "Required module " + dependentModule->displayName + " depends on " + id;
			return change;
		}
	}
	targets.insert(targets.begin(), id);
	for(const auto& target : targets){
		const CatalogModule* targetModule = catalog.Find(target);
		const bool wasEnabled = IsModuleEnabled(catalog, manifest, target);
		manifest.SetModuleEnabled(target, false, targetModule ? targetModule->version : std::string{});
		if(wasEnabled) change.changed.push_back(target);
	}
	change.ok = true;
	return change;
}

void ApplyDefaultModules(const ModuleCatalog& catalog, project::ProjectManifest& manifest) {
	for(const auto& module : catalog.modules){
		if(manifest.FindModule(module.id)) continue;
		manifest.SetModuleEnabled(module.id, module.required || module.enabledByDefault, module.version);
	}
	// 既定有効Moduleの依存が既定無効だった場合も壊れないようにする。
	for(const auto& module : catalog.modules){
		if(!IsModuleEnabled(catalog, manifest, module.id)) continue;
		for(const auto& dependency : CollectMissingDependencies(catalog, manifest, module.id)){
			const CatalogModule* dependencyModule = catalog.Find(dependency);
			manifest.SetModuleEnabled(dependency, true, dependencyModule ? dependencyModule->version : std::string{});
		}
	}
}

// ---------------------------------------------------------------- dump

CatalogEntry DumpCatalogFromEngine(const EngineInstall& engine, const std::filesystem::path& cacheFile, std::uint32_t timeoutMs) {
	CatalogEntry entry;
	entry.state = CatalogState::Unavailable;

	std::error_code ec;
	if(!std::filesystem::is_regular_file(engine.exePath, ec)){
		entry.message = "Engine executable not found: " + PathToUtf8(engine.exePath);
		return entry;
	}

	std::filesystem::create_directories(cacheFile.parent_path(), ec);
	std::filesystem::path output = cacheFile;
	output += L".dump.yaml";
	std::filesystem::remove(output, ec);

	ProcessOptions options;
	options.executable = engine.exePath;
	options.arguments = { L"--dump-module-catalog", output.wstring() };
	options.workingDirectory = EffectiveEngineRoot(engine);
	options.hidden = true;

	const ProcessResult result = RunAndWait(options, timeoutMs);
	if(!result.started){
		entry.message = result.error;
		return entry;
	}

	const bool written = std::filesystem::is_regular_file(output, ec) && std::filesystem::file_size(output, ec) > 0;
	if(!written){
		if(result.timedOut){
			entry.message = "The engine did not exit within " + std::to_string(timeoutMs / 1000) +
				" s and wrote no catalog. This engine build probably does not support --dump-module-catalog yet.";
		} else {
			entry.message = "The engine exited (code " + std::to_string(result.exitCode) +
				") without writing a catalog. This engine build probably does not support --dump-module-catalog yet.";
		}
		std::filesystem::remove(output, ec);
		return entry;
	}

	std::string error;
	auto catalog = ParseCatalogFile(output, &error);
	if(!catalog){
		entry.message = error;
		std::filesystem::remove(output, ec);
		return entry;
	}
	std::filesystem::rename(output, cacheFile, ec);
	if(ec){
		std::filesystem::copy_file(output, cacheFile, std::filesystem::copy_options::overwrite_existing, ec);
		std::filesystem::remove(output, ec);
	}
	entry.state = CatalogState::Ready;
	entry.catalog = std::move(*catalog);
	entry.message = "Read from engine (--dump-module-catalog)";
	return entry;
}

// ---------------------------------------------------------------- cache

CatalogCache::CatalogCache(std::filesystem::path cacheDirectory)
	: cacheDirectory_(std::move(cacheDirectory)) {}

CatalogCache::~CatalogCache() {
	for(auto& [key, slot] : slots_){
		if(slot.pending.valid()) slot.pending.wait();
	}
}

std::filesystem::path CatalogCache::CacheFileFor(const EngineInstall& engine) const {
	// FNV-1a でexeパスから安定したファイル名を作る。
	std::uint64_t hash = 1469598103934665603ull;
	for(wchar_t c : PathKey(engine.exePath)){
		hash ^= static_cast<std::uint64_t>(c);
		hash *= 1099511628211ull;
	}
	char name[32] = {};
	std::snprintf(name, sizeof(name), "%016llx.yaml", static_cast<unsigned long long>(hash));
	return cacheDirectory_ / name;
}

CatalogCache::Slot& CatalogCache::SlotFor(const EngineInstall& engine) {
	return slots_[PathKey(engine.exePath)];
}

void CatalogCache::Start(Slot& slot, const EngineInstall& engine, bool allowDiskCache) {
	const std::filesystem::path cacheFile = CacheFileFor(engine);
	if(allowDiskCache){
		std::error_code ec;
		const auto cacheTime = std::filesystem::last_write_time(cacheFile, ec);
		const bool cacheExists = !ec;
		const auto exeTime = std::filesystem::last_write_time(engine.exePath, ec);
		const bool fresh = cacheExists && (ec || cacheTime >= exeTime);
		if(fresh){
			std::string error;
			if(auto catalog = ParseCatalogFile(cacheFile, &error)){
				slot.entry.state = CatalogState::Ready;
				slot.entry.catalog = std::move(*catalog);
				slot.entry.message = "Cached catalog";
				return;
			}
		}
	}
	slot.entry = CatalogEntry{};
	slot.entry.state = CatalogState::Loading;
	slot.entry.message = "Asking the engine for its module catalog…";
	const std::uint32_t timeout = timeoutMs;
	slot.pending = std::async(std::launch::async, [engine, cacheFile, timeout]() {
		return DumpCatalogFromEngine(engine, cacheFile, timeout);
	});
}

const CatalogEntry& CatalogCache::Request(const EngineInstall& engine) {
	Slot& slot = SlotFor(engine);
	if(slot.entry.state == CatalogState::NotLoaded) Start(slot, engine, true);
	return slot.entry;
}

const CatalogEntry& CatalogCache::RequestBlocking(const EngineInstall& engine) {
	Slot& slot = SlotFor(engine);
	if(slot.entry.state == CatalogState::NotLoaded) Start(slot, engine, true);
	if(slot.pending.valid()) slot.entry = slot.pending.get();
	return slot.entry;
}

void CatalogCache::Poll() {
	for(auto& [key, slot] : slots_){
		if(slot.pending.valid() && slot.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready){
			slot.entry = slot.pending.get();
		}
	}
}

void CatalogCache::Refresh(const EngineInstall& engine) {
	Slot& slot = SlotFor(engine);
	if(slot.pending.valid()) return; // 取得中
	std::error_code ec;
	std::filesystem::remove(CacheFileFor(engine), ec);
	Start(slot, engine, false);
}

bool CatalogCache::ImportFromFile(const EngineInstall& engine, const std::filesystem::path& file, std::string* error) {
	auto catalog = ParseCatalogFile(file, error);
	if(!catalog) return false;
	Slot& slot = SlotFor(engine);
	if(slot.pending.valid()) slot.pending.wait();
	slot.pending = {};

	const std::filesystem::path cacheFile = CacheFileFor(engine);
	std::error_code ec;
	std::filesystem::create_directories(cacheFile.parent_path(), ec);
	std::filesystem::copy_file(file, cacheFile, std::filesystem::copy_options::overwrite_existing, ec);
	// コピー元のタイムスタンプが残るので、Engineより新しいものとして扱われるよう更新する。
	std::filesystem::last_write_time(cacheFile, std::filesystem::file_time_type::clock::now(), ec);

	slot.entry.state = CatalogState::Ready;
	slot.entry.catalog = std::move(*catalog);
	slot.entry.message = "Imported from " + PathToUtf8(file.filename());
	return true;
}

} // namespace hub
