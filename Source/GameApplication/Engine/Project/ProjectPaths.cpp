// =======================================================================
//
// ProjectPaths.cpp
//
// =======================================================================
#include "ProjectPaths.h"

#include <cstdlib>
#include <cwchar>
#include <optional>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace project {

namespace {

struct State {
	ProjectLaunchOptions options;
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

// 共通オプション解析。値を取るオプションは `next` で次の引数を受け取る。
template<typename StringView, typename NextValue, typename ToPath, typename ToNarrow>
bool ApplyOption(ProjectLaunchOptions& options, StringView option, NextValue&& next, ToPath&& toPath, ToNarrow&& toNarrow) {
	auto is = [&](const char* name) {
		const std::string_view expected(name);
		if(option.size() != expected.size()) return false;
		for(size_t i = 0; i < expected.size(); ++i){
			if(static_cast<wchar_t>(option[i]) != static_cast<wchar_t>(expected[i])) return false;
		}
		return true;
	};
	if(is("--project") || is("-project")){
		if(auto value = next()) options.projectRoot = toPath(*value);
	} else if(is("--engine-root")){
		if(auto value = next()) options.engineRoot = toPath(*value);
	} else if(is("--hidden")){
		options.windowMode = WindowLaunchMode::Hidden;
	} else if(is("--background")){
		options.windowMode = WindowLaunchMode::Background;
	} else if(is("--quit-after-frames")){
		if(auto value = next()) options.quitAfterFrames = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--quit-after-seconds")){
		if(auto value = next()) options.quitAfterSeconds = std::strtod(toNarrow(*value).c_str(), nullptr);
	} else if(is("--disable-module")){
		if(auto value = next()) options.disabledModules.push_back(toNarrow(*value));
	} else {
		return false;
	}
	return true;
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
		ApplyOption(options, option,
			[&]() -> std::optional<std::wstring_view> {
				if(i + 1 >= argc) return std::nullopt;
				return std::wstring_view(argv[++i]);
			},
			[](std::wstring_view value) { return std::filesystem::path(value); },
			[](std::wstring_view value) { return std::filesystem::path(value).string(); });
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
		ApplyOption(options, option,
			[&]() -> std::optional<std::string_view> {
				if(i + 1 >= argc) return std::nullopt;
				return std::string_view(argv[++i]);
			},
			[](std::string_view value) {
				return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
			},
			[](std::string_view value) { return std::string(value); });
	}
	return options;
}

bool Initialize(const ProjectLaunchOptions& options, std::string* error) {
	State& state = GetState();
	state = State{};
	state.options = options;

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

const ProjectLaunchOptions& LaunchOptions() {
	const State& state = GetState();
	if(state.initialized) return state.options;
	// Initialize()より前 (例: 起動直後の致命的エラー表示) でも起動モードを尊重できるよう、
	// プロセスのコマンドラインを一度だけ解析しておく。
#ifdef _WIN32
	static const ProjectLaunchOptions fallback = ParseLaunchOptions(GetCommandLineW());
#else
	static const ProjectLaunchOptions fallback{};
#endif
	return fallback;
}

bool IsInteractiveLaunch() {
	return LaunchOptions().windowMode == WindowLaunchMode::Normal;
}

ManifestResult SaveActiveManifest(const ProjectManifest& manifest) {
	State& state = GetState();
	if(!state.hasProject) return { false, "No project is open" };
	ManifestResult result = SaveManifest(manifest, ManifestPathFor(state.projectRoot));
	if(result.ok) state.manifest = manifest;
	return result;
}

} // namespace project
