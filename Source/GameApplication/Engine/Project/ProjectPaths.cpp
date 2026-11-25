// =======================================================================
//
// ProjectPaths.cpp
//
// =======================================================================
#include "ProjectPaths.h"

#include <cwchar>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace project {

namespace {

struct State {
	std::filesystem::path engineRoot;
	std::filesystem::path projectRoot;
	ProjectManifest manifest;
	bool hasProject = false;
	bool initialized = false;
};

State& GetState() {
	static State state;
	return state;
}

std::filesystem::path CurrentDirectory() {
	std::error_code ec;
	auto path = std::filesystem::current_path(ec);
	return ec ? std::filesystem::path{} : path;
}

std::filesystem::path Normalize(const std::filesystem::path& path) {
	std::error_code ec;
	auto absolute = std::filesystem::weakly_canonical(path, ec);
	return ec ? std::filesystem::absolute(path) : absolute;
}

// "Asset/..." と "./Asset/..." の両方を同じ扱いにする。
std::filesystem::path Resolve(const std::filesystem::path& root, std::string_view relativePath) {
	std::filesystem::path relative(std::u8string(reinterpret_cast<const char8_t*>(relativePath.data()), relativePath.size()));
	if(relative.is_absolute() || root.empty()) return relative;
	return (root / relative).lexically_normal();
}

} // namespace

ProjectLaunchOptions ParseLaunchOptions(std::wstring_view commandLine) {
	ProjectLaunchOptions options;
#ifdef _WIN32
	if(commandLine.empty()) return options;
	std::wstring buffer(commandLine);
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(buffer.c_str(), &argc);
	if(!argv) return options;
	for(int i = 0; i < argc; ++i){
		const std::wstring_view option = argv[i];
		if((option == L"--project" || option == L"-project") && i + 1 < argc){
			options.projectRoot = argv[++i];
		} else if(option == L"--engine-root" && i + 1 < argc){
			options.engineRoot = argv[++i];
		}
	}
	LocalFree(argv);
#else
	(void)commandLine;
#endif
	return options;
}

ProjectLaunchOptions ParseLaunchOptions(int argc, char** argv) {
	ProjectLaunchOptions options;
	for(int i = 1; i < argc; ++i){
		const std::string_view option = argv[i];
		if((option == "--project" || option == "-project") && i + 1 < argc){
			options.projectRoot = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(argv[++i])));
		} else if(option == "--engine-root" && i + 1 < argc){
			options.engineRoot = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(argv[++i])));
		}
	}
	return options;
}

bool Initialize(const ProjectLaunchOptions& options, std::string* error) {
	State& state = GetState();
	state = State{};

	// 従来はカレントディレクトリ(リポジトリ直下)を両Rootとして扱っていた。
	state.engineRoot = Normalize(options.engineRoot.empty() ? CurrentDirectory() : options.engineRoot);

	if(options.projectRoot.empty()){
		state.projectRoot = state.engineRoot;
		state.initialized = true;
		return true;
	}

	state.projectRoot = Normalize(options.projectRoot);
	std::string loadError;
	auto manifest = LoadManifest(ManifestPathFor(state.projectRoot), &loadError);
	if(!manifest){
		if(error) *error = loadError;
		state.projectRoot = state.engineRoot;
		state.initialized = true;
		return false;
	}
	state.manifest = std::move(*manifest);
	state.hasProject = true;
	state.initialized = true;
	return true;
}

const std::filesystem::path& EngineRoot() { return GetState().engineRoot; }
const std::filesystem::path& ProjectRoot() { return GetState().projectRoot; }
const ProjectManifest& ActiveManifest() { return GetState().manifest; }
bool HasProject() { return GetState().hasProject; }

std::filesystem::path ResolveProjectPath(std::string_view relativePath) {
	return Resolve(GetState().projectRoot, relativePath);
}

std::filesystem::path ResolveEnginePath(std::string_view relativePath) {
	return Resolve(GetState().engineRoot, relativePath);
}

ManifestResult SaveActiveManifest(const ProjectManifest& manifest) {
	State& state = GetState();
	if(!state.hasProject) return { false, "No project is open" };
	ManifestResult result = SaveManifest(manifest, ManifestPathFor(state.projectRoot));
	if(result.ok) state.manifest = manifest;
	return result;
}

} // namespace project
