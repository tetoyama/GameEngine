// =======================================================================
//
// HubSettings.cpp
//
// =======================================================================
#include "HubSettings.h"

#include "HubText.h"
#include "ProjectOps.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <yaml-cpp/yaml.h>

#include <Windows.h>
#include <ShlObj.h>

namespace hub {

namespace {

constexpr int kSettingsFormatVersion = 1;

std::string ReadString(const YAML::Node& node, const char* key) {
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return {};
	return value.as<std::string>();
}

} // namespace

EngineInstall* HubSettings::FindEngine(const std::filesystem::path& exePath) {
	for(auto& engine : engines){
		if(SamePath(engine.exePath, exePath)) return &engine;
	}
	return nullptr;
}

const EngineInstall* HubSettings::FindEngine(const std::filesystem::path& exePath) const {
	return const_cast<HubSettings*>(this)->FindEngine(exePath);
}

const EngineInstall* HubSettings::DefaultEngine() const {
	if(const EngineInstall* engine = FindEngine(defaultEngine)) return engine;
	return engines.empty() ? nullptr : &engines.front();
}

RecentProject* HubSettings::FindProject(const std::filesystem::path& root) {
	for(auto& project : recentProjects){
		if(SamePath(project.root, root)) return &project;
	}
	return nullptr;
}

RecentProject& HubSettings::UpsertProject(const std::filesystem::path& root, const std::string& name) {
	std::erase_if(hiddenProjects, [&](const std::filesystem::path& hidden){ return SamePath(hidden, root); });
	if(RecentProject* existing = FindProject(root)){
		if(!name.empty()) existing->name = name;
		return *existing;
	}
	recentProjects.push_back(RecentProject{ root, name, 0 });
	return recentProjects.back();
}

void HubSettings::RemoveProject(const std::filesystem::path& root) {
	if(std::erase_if(recentProjects, [&](const RecentProject& project){ return SamePath(project.root, root); }) > 0) hiddenProjects.push_back(root);
}

int HubSettings::DiscoverProjects() {
	if(lastProjectLocation.empty()) return 0;
	int added = 0;
	std::error_code ec;
	for(std::filesystem::directory_iterator it(lastProjectLocation, ec), end; !ec && it != end; it.increment(ec)){
		const std::filesystem::path root = it->path();
		if(FindProject(root) || std::any_of(hiddenProjects.begin(), hiddenProjects.end(), [&](const std::filesystem::path& hidden){ return SamePath(hidden, root); })) continue;
		const ProjectSummary summary = LoadProjectSummary(root);
		if(!summary.exists) continue;
		recentProjects.insert(recentProjects.begin(), RecentProject{ root, summary.name, 0 });
		++added;
	}
	return added;
}

bool HubSettings::AddEngine(const EngineInstall& engine) {
	if(FindEngine(engine.exePath)) return false;
	engines.push_back(engine);
	if(defaultEngine.empty()) defaultEngine = engine.exePath;
	return true;
}

void HubSettings::RemoveEngine(const std::filesystem::path& exePath) {
	std::erase_if(engines, [&](const EngineInstall& engine){ return SamePath(engine.exePath, exePath); });
	if(SamePath(defaultEngine, exePath)){
		defaultEngine = engines.empty() ? std::filesystem::path{} : engines.front().exePath;
	}
}

std::filesystem::path SettingsDirectory() {
	wchar_t buffer[MAX_PATH * 2] = {};
	const DWORD length = GetEnvironmentVariableW(L"GAMEENGINEHUB_HOME", buffer, static_cast<DWORD>(std::size(buffer)));
	if(length > 0 && length < std::size(buffer)) return std::filesystem::path(buffer);

	PWSTR appData = nullptr;
	std::filesystem::path result;
	if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData){
		result = std::filesystem::path(appData) / L"GameEngineHub";
	}
	CoTaskMemFree(appData);
	if(result.empty()){
		std::error_code ec;
		result = std::filesystem::temp_directory_path(ec) / L"GameEngineHub";
	}
	return result;
}

std::filesystem::path SettingsFilePath() {
	return SettingsDirectory() / L"Hub.yaml";
}

bool LoadSettings(const std::filesystem::path& file, HubSettings& settings, std::string* error) {
	settings = HubSettings{};
	std::error_code ec;
	if(!std::filesystem::exists(file, ec)) return true;

	std::ifstream stream(file, std::ios::binary);
	if(!stream){
		if(error) *error = "Cannot open Hub settings";
		return false;
	}

	YAML::Node root;
	try {
		root = YAML::Load(stream);
	} catch(const YAML::Exception& exception){
		if(error) *error = std::string("Hub settings parse error: ") + exception.what();
		return false;
	}
	if(!root || !root.IsMap()) return true;

	try {
		settings.defaultEngine = PathFromUtf8(ReadString(root, "DefaultEngine"));
		settings.lastProjectLocation = PathFromUtf8(ReadString(root, "LastProjectLocation"));
		settings.sourceRoot = PathFromUtf8(ReadString(root, "SourceRoot"));
		if(ReadString(root, "BuildConfiguration") == "Debug") settings.buildConfiguration = "Debug";
		if(const YAML::Node background = root["LaunchInBackground"]; background && background.IsScalar()){
			settings.launchInBackground = background.as<bool>(false);
		}

		if(const YAML::Node engines = root["Engines"]; engines && engines.IsSequence()){
			for(const YAML::Node& entry : engines){
				if(!entry.IsMap()) continue;
				EngineInstall engine;
				engine.exePath = PathFromUtf8(ReadString(entry, "Path"));
				engine.label = ReadString(entry, "Label");
				engine.engineRoot = PathFromUtf8(ReadString(entry, "EngineRoot"));
				if(!engine.exePath.empty()) settings.AddEngine(engine);
			}
		}

		if(const YAML::Node hidden = root["HiddenProjects"]; hidden && hidden.IsSequence()){
			for(const YAML::Node& entry : hidden) if(entry.IsScalar()) settings.hiddenProjects.push_back(PathFromUtf8(entry.as<std::string>()));
		}

		if(const YAML::Node projects = root["RecentProjects"]; projects && projects.IsSequence()){
			for(const YAML::Node& entry : projects){
				if(!entry.IsMap()) continue;
				const std::filesystem::path projectRoot = PathFromUtf8(ReadString(entry, "Path"));
				if(projectRoot.empty() || settings.FindProject(projectRoot)) continue;
				RecentProject project;
				project.root = projectRoot;
				project.name = ReadString(entry, "Name");
				if(const YAML::Node opened = entry["LastOpened"]; opened && opened.IsScalar()){
					project.lastOpened = opened.as<std::int64_t>(0);
				}
				settings.recentProjects.push_back(std::move(project));
			}
		}
	} catch(const YAML::Exception& exception){
		if(error) *error = std::string("Hub settings format error: ") + exception.what();
		return false;
	}
	return true;
}

bool SaveSettings(const HubSettings& settings, const std::filesystem::path& file, std::string* error) {
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << kSettingsFormatVersion;
	out << YAML::Key << "DefaultEngine" << YAML::Value << PathToUtf8(settings.defaultEngine);
	out << YAML::Key << "LastProjectLocation" << YAML::Value << PathToUtf8(settings.lastProjectLocation);
	out << YAML::Key << "LaunchInBackground" << YAML::Value << settings.launchInBackground;
	out << YAML::Key << "SourceRoot" << YAML::Value << PathToUtf8(settings.sourceRoot);
	out << YAML::Key << "BuildConfiguration" << YAML::Value << settings.buildConfiguration;

	out << YAML::Key << "Engines" << YAML::Value << YAML::BeginSeq;
	for(const EngineInstall& engine : settings.engines){
		out << YAML::BeginMap;
		out << YAML::Key << "Path" << YAML::Value << PathToUtf8(engine.exePath);
		out << YAML::Key << "Label" << YAML::Value << engine.label;
		if(!engine.engineRoot.empty()) out << YAML::Key << "EngineRoot" << YAML::Value << PathToUtf8(engine.engineRoot);
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;

	out << YAML::Key << "HiddenProjects" << YAML::Value << YAML::BeginSeq;
	for(const std::filesystem::path& hidden : settings.hiddenProjects) out << PathToUtf8(hidden);
	out << YAML::EndSeq;

	out << YAML::Key << "RecentProjects" << YAML::Value << YAML::BeginSeq;
	for(const RecentProject& project : settings.recentProjects){
		out << YAML::BeginMap;
		out << YAML::Key << "Path" << YAML::Value << PathToUtf8(project.root);
		out << YAML::Key << "Name" << YAML::Value << project.name;
		out << YAML::Key << "LastOpened" << YAML::Value << project.lastOpened;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap;

	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);

	std::filesystem::path temporary = file;
	temporary += L".tmp";
	{
		std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
		if(!stream){
			if(error) *error = "Cannot write Hub settings";
			return false;
		}
		stream << out.c_str() << '\n';
		if(!stream){
			if(error) *error = "Failed while writing Hub settings";
			return false;
		}
	}
	std::filesystem::rename(temporary, file, ec);
	if(ec){
		if(error) *error = "Cannot replace Hub settings: " + ec.message();
		return false;
	}
	return true;
}

std::int64_t NowUnixSeconds() {
	using namespace std::chrono;
	return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string FormatTimestamp(std::int64_t unixSeconds) {
	if(unixSeconds <= 0) return "—";
	const std::time_t time = static_cast<std::time_t>(unixSeconds);
	std::tm local{};
	localtime_s(&local, &time);
	char buffer[32] = {};
	std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local);
	return buffer;
}

} // namespace hub
