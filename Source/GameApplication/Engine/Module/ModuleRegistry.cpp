// =======================================================================
//
// ModuleRegistry.cpp
//
// =======================================================================
#include "Module/ModuleRegistry.h"

#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <yaml-cpp/yaml.h>

#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
#include <windows.h>
#include <shellapi.h>
#endif
#include "Platform/Abstraction/DebugOutput.h"
#include "Diagnostics/StartupTimeline.h"

#include "Project/ProjectManifest.h"

namespace module {

const char* ToString(ModuleCategory category){
	switch(category){
	case ModuleCategory::Core:    return "Core";
	case ModuleCategory::Feature: return "Feature";
	case ModuleCategory::Editor:  return "Editor";
	case ModuleCategory::Game:    return "Game";
	}
	return "Feature";
}

bool ModuleResolution::Contains(std::string_view id) const {
	for(const std::string& entry : order){
		if(entry == id) return true;
	}
	return false;
}

ModuleRegistry& ModuleRegistry::Builtin(){
	static ModuleRegistry* registry = [](){
		auto* created = new ModuleRegistry();
		RegisterBuiltinModules(*created);
		return created;
	}();
	return *registry;
}

bool ModuleRegistry::Add(std::unique_ptr<IEngineModule> module, std::vector<std::string> orderAfter){
	if(!module) return false;
	const std::string& id = module->Descriptor().id;
	if(id.empty() || FindEntry(id)){
		platform::DebugOutput(("ModuleRegistry: duplicate or empty module id '" + id + "'\n").c_str());
		return false;
	}
	m_entries.push_back(Entry{ std::move(module), std::move(orderAfter) });
	return true;
}

const ModuleRegistry::Entry* ModuleRegistry::FindEntry(std::string_view id) const {
	for(const Entry& entry : m_entries){
		if(entry.module->Descriptor().id == id) return &entry;
	}
	return nullptr;
}

const ModuleDescriptor* ModuleRegistry::Find(std::string_view id) const {
	const Entry* entry = FindEntry(id);
	return entry ? &entry->module->Descriptor() : nullptr;
}

IEngineModule* ModuleRegistry::FindModule(std::string_view id) const {
	const Entry* entry = FindEntry(id);
	return entry ? entry->module.get() : nullptr;
}

std::vector<const ModuleDescriptor*> ModuleRegistry::Descriptors() const {
	std::vector<const ModuleDescriptor*> result;
	result.reserve(m_entries.size());
	for(const Entry& entry : m_entries) result.push_back(&entry.module->Descriptor());
	return result;
}

std::optional<std::string> ModuleRegistry::FindCycle() const {
	// 0 = 未訪問, 1 = 探索中, 2 = 完了
	std::unordered_map<std::string, int> state;
	std::vector<std::string> stack;
	std::optional<std::string> cycle;

	auto visit = [&](auto&& self, const std::string& id) -> void {
		if(cycle) return;
		int& mark = state[id];
		if(mark == 2) return;
		if(mark == 1){
			std::string message;
			bool inCycle = false;
			for(const std::string& item : stack){
				if(item == id) inCycle = true;
				if(inCycle) message += item + " -> ";
			}
			cycle = message + id;
			return;
		}
		mark = 1;
		stack.push_back(id);
		if(const Entry* entry = FindEntry(id)){
			for(const std::string& dependency : entry->module->Descriptor().dependencies){
				if(FindEntry(dependency)) self(self, dependency);
				if(cycle) return;
			}
		}
		stack.pop_back();
		state[id] = 2;
	};

	for(const Entry& entry : m_entries){
		visit(visit, entry.module->Descriptor().id);
		if(cycle) break;
	}
	return cycle;
}

ModuleResolution ModuleRegistry::Resolve(const project::ProjectManifest& manifest, bool hasProject,
	const std::vector<std::string>& launchDisabled,
	const std::vector<std::string>& launchEnabled) const {
	ModuleResolution result;

	if(auto cycle = FindCycle()){
		result.errors.push_back("Module dependency cycle: " + *cycle);
		return result;
	}

	const size_t count = m_entries.size();
	std::unordered_map<std::string, size_t> indexOf;
	for(size_t i = 0; i < count; ++i) indexOf[m_entries[i].module->Descriptor().id] = i;

	// 未登録の依存は組み込みModule側の定義ミスなので起動を止める。
	for(const Entry& entry : m_entries){
		const ModuleDescriptor& descriptor = entry.module->Descriptor();
		for(const std::string& dependency : descriptor.dependencies){
			if(!indexOf.contains(dependency)){
				result.errors.push_back(
					"Module '" + descriptor.id + "' depends on unknown module '" + dependency + "'");
			}
		}
	}
	if(!result.errors.empty()) return result;

	std::vector<bool> enabled(count, false);
	std::vector<bool> explicitState(count, false);

	if(hasProject){
		for(const project::ModuleReference& reference : manifest.modules){
			if(!indexOf.contains(reference.id)){
				result.warnings.push_back(
					"Project references unknown module '" + reference.id + "' (ignored)");
			}
		}
	}

	for(size_t i = 0; i < count; ++i){
		const ModuleDescriptor& descriptor = m_entries[i].module->Descriptor();
		const project::ModuleReference* reference =
			hasProject ? manifest.FindModule(descriptor.id) : nullptr;
		if(descriptor.required){
			enabled[i] = true;
			explicitState[i] = true;
			if(reference && !reference->enabled){
				result.warnings.push_back(
					"Module '" + descriptor.id + "' is required and cannot be disabled");
			}
		} else if(reference){
			enabled[i] = reference->enabled;
			explicitState[i] = true;
		} else{
			enabled[i] = descriptor.enabledByDefault;
		}
	}

	// 起動オプションによる強制有効化。依存は下の不動点処理で自動有効化される。
	for(const std::string& id : launchEnabled){
		auto found = indexOf.find(id);
		if(found == indexOf.end()){
			result.warnings.push_back("launch option enables unknown module '" + id + "' (ignored)");
			continue;
		}
		enabled[found->second] = true;
		explicitState[found->second] = true;
	}

	// 起動オプション `--disable-module`。manifestの上書きなので明示的な無効化として扱う。
	for(const std::string& id : launchDisabled){
		auto found = indexOf.find(id);
		if(found == indexOf.end()){
			result.warnings.push_back("--disable-module: unknown module '" + id + "' (ignored)");
			continue;
		}
		if(m_entries[found->second].module->Descriptor().required){
			result.errors.push_back("--disable-module: module '" + id + "' is required and cannot be disabled");
			continue;
		}
		enabled[found->second] = false;
		explicitState[found->second] = true;
	}
	if(!result.errors.empty()) return result;

	// 依存の充足 (不動点まで繰り返す)。
	bool changed = true;
	while(changed){
		changed = false;
		for(size_t i = 0; i < count; ++i){
			if(!enabled[i]) continue;
			const ModuleDescriptor& descriptor = m_entries[i].module->Descriptor();
			for(const std::string& dependency : descriptor.dependencies){
				const size_t d = indexOf.at(dependency);
				if(enabled[d]) continue;

				if(explicitState[d] && !explicitState[i] && !descriptor.required){
					enabled[i] = false;
					// 以後は明示的に無効化されたものとして扱い、再有効化との振動を防ぐ。
					explicitState[i] = true;
					result.warnings.push_back(
						"Module '" + descriptor.id + "' disabled because its dependency '" +
						dependency + "' is disabled by the project");
				} else{
					enabled[d] = true;
					result.warnings.push_back(
						"Module '" + dependency + "' auto-enabled (required by '" + descriptor.id + "')");
				}
				changed = true;
				break;
			}
		}
	}

	// トポロジカル順。同順位は宣言順 (= 従来のService登録順) を優先する。
	std::vector<std::vector<size_t>> predecessors(count);
	for(size_t i = 0; i < count; ++i){
		if(!enabled[i]) continue;
		const Entry& entry = m_entries[i];
		for(const std::string& dependency : entry.module->Descriptor().dependencies){
			predecessors[i].push_back(indexOf.at(dependency));
		}
		for(const std::string& after : entry.orderAfter){
			auto found = indexOf.find(after);
			if(found != indexOf.end() && enabled[found->second]){
				predecessors[i].push_back(found->second);
			}
		}
	}

	std::vector<bool> placed(count, false);
	size_t remaining = 0;
	for(size_t i = 0; i < count; ++i) if(enabled[i]) ++remaining;

	while(remaining > 0){
		size_t pick = count;
		for(size_t i = 0; i < count && pick == count; ++i){
			if(!enabled[i] || placed[i]) continue;
			bool ready = true;
			for(size_t p : predecessors[i]){
				if(!placed[p]){ ready = false; break; }
			}
			if(ready) pick = i;
		}
		if(pick == count){
			// 依存循環は先に検出済みなので、ここに来るのは orderAfter が絡む循環のみ。
			std::string message = "Module ordering cycle among:";
			for(size_t i = 0; i < count; ++i){
				if(enabled[i] && !placed[i]) message += " " + m_entries[i].module->Descriptor().id;
			}
			result.errors.push_back(message);
			result.order.clear();
			return result;
		}
		placed[pick] = true;
		result.order.push_back(m_entries[pick].module->Descriptor().id);
		--remaining;
	}

	result.ok = true;
	return result;
}

bool ModuleRegistry::RegisterServices(EngineContext& context, const ModuleResolution& resolution, std::string* error) const {
	if(!resolution.ok){
		if(error) *error = resolution.errors.empty() ? "Module resolution failed" : resolution.errors.front();
		return false;
	}
	diagnostics::startup::Scope registerScope("modules.register");
	for(const std::string& id : resolution.order){
		IEngineModule* module = FindModule(id);
		if(!module){
			if(error) *error = "Module '" + id + "' is not registered";
			return false;
		}
		platform::DebugOutput(("ModuleRegistry: registering module " + id + "\n").c_str());
		diagnostics::startup::Scope moduleScope("module." + id);
		if(!module->RegisterServices(context)){
			if(error) *error = "Module '" + id + "' failed to register its services";
			return false;
		}
	}
	return true;
}

bool ModuleRegistry::WriteCatalog(const std::filesystem::path& outputPath, std::string* error) const {
	auto writeList = [](YAML::Emitter& out, const std::vector<std::string>& values){
		out << YAML::Flow << YAML::BeginSeq;
		for(const std::string& value : values) out << value;
		out << YAML::EndSeq;
	};

	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << kCatalogFormatVersion;
	out << YAML::Key << "EngineVersion" << YAML::Value << kEngineVersion;
	out << YAML::Key << "Modules" << YAML::Value << YAML::BeginSeq;
	for(const ModuleDescriptor* descriptor : Descriptors()){
		out << YAML::BeginMap;
		out << YAML::Key << "Id" << YAML::Value << descriptor->id;
		out << YAML::Key << "DisplayName" << YAML::Value << descriptor->displayName;
		out << YAML::Key << "Version" << YAML::Value << descriptor->version;
		out << YAML::Key << "Category" << YAML::Value << ToString(descriptor->category);
		out << YAML::Key << "Required" << YAML::Value << descriptor->required;
		out << YAML::Key << "EnabledByDefault" << YAML::Value << descriptor->enabledByDefault;
		out << YAML::Key << "Description" << YAML::Value << descriptor->description;
		out << YAML::Key << "Dependencies" << YAML::Value;
		writeList(out, descriptor->dependencies);
		out << YAML::Key << "Capabilities" << YAML::Value;
		writeList(out, descriptor->capabilities);
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap;

	if(!out.good()){
		if(error) *error = std::string("YAML emit failed: ") + out.GetLastError();
		return false;
	}

	std::error_code ec;
	if(outputPath.has_parent_path()) std::filesystem::create_directories(outputPath.parent_path(), ec);
	std::ofstream stream(outputPath, std::ios::binary | std::ios::trunc);
	if(!stream){
		if(error) *error = "Cannot open catalog output file";
		return false;
	}
	stream << out.c_str() << '\n';
	if(!stream){
		if(error) *error = "Failed while writing catalog";
		return false;
	}
	return true;
}

// -----------------------------------------------------------------------

namespace {
ModuleResolution& BootResolutionStorage(){
	static ModuleResolution resolution;
	return resolution;
}
}

const ModuleResolution& BootResolution(){ return BootResolutionStorage(); }
void SetBootResolution(ModuleResolution resolution){ BootResolutionStorage() = std::move(resolution); }

std::optional<int> TryRunCatalogDump(std::wstring_view commandLine){
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	if(commandLine.empty()) return std::nullopt;

	std::wstring buffer(commandLine);
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(buffer.c_str(), &argc);
	if(!argv) return std::nullopt;

	std::optional<std::filesystem::path> output;
	bool requested = false;
	for(int i = 0; i < argc; ++i){
		const std::wstring_view option = argv[i];
		if(option == L"--dump-module-catalog"){
			requested = true;
			if(i + 1 < argc) output = std::filesystem::path(argv[i + 1]);
			break;
		}
	}
	LocalFree(argv);

	if(!requested) return std::nullopt;
	if(!output || output->empty()){
		platform::DebugOutput("--dump-module-catalog requires an output path\n");
		return 2;
	}

	std::string error;
	if(!ModuleRegistry::Builtin().WriteCatalog(*output, &error)){
		platform::DebugOutput(("--dump-module-catalog failed: " + error + "\n").c_str());
		return 1;
	}
	return 0;
#else
	// Portable Player は main(argc, argv) 側で --dump-module-catalog を扱う。
	(void)commandLine;
	return std::nullopt;
#endif
}

std::optional<int> TryRunCatalogDump(){
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	const wchar_t* commandLine = GetCommandLineW();
	return TryRunCatalogDump(commandLine ? std::wstring_view(commandLine) : std::wstring_view{});
#else
	return std::nullopt;
#endif
}

} // namespace module
