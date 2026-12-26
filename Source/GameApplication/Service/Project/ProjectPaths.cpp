// =======================================================================
//
// ProjectPaths.cpp
//
// =======================================================================
#include "ProjectPaths.h"
#include "ProjectAssetPaths.h"

#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <optional>
#include <system_error>

#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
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

// Engine Rootの目印。Engine同梱Shaderがあるディレクトリを Engine Root とみなす。
bool LooksLikeEngineRoot(const std::filesystem::path& directory) {
	std::error_code ec;
	return !directory.empty() &&
		std::filesystem::is_directory(directory / "Asset" / "Shader", ec);
}

std::filesystem::path ExecutableDirectory() {
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	std::wstring buffer(MAX_PATH, L'\0');
	for(;;){
		const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
		if(length == 0) return {};
		if(length < buffer.size()){
			buffer.resize(length);
			break;
		}
		buffer.resize(buffer.size() * 2);
	}
	return std::filesystem::path(buffer).parent_path();
#else
	return {};
#endif
}

// `--engine-root` 未指定のProject modeで Engine Root を推定する。
// 1. カレントディレクトリ (VSデバッガ / Hubは通常Engine Rootで起動する)
// 2. 実行ファイルのディレクトリとその親 (<Engine>/GameEngine/x64/Debug/GameEngine.exe)
std::filesystem::path DetectEngineRoot() {
	const auto current = CurrentDirectory();
	if(LooksLikeEngineRoot(current)) return current;
	auto directory = ExecutableDirectory();
	for(int depth = 0; depth < 5 && !directory.empty(); ++depth){
		if(LooksLikeEngineRoot(directory)) return directory;
		const auto parent = directory.parent_path();
		if(parent == directory) break;
		directory = parent;
	}
	return current;
}

bool IsValidUtf8(std::string_view text) {
	size_t i = 0;
	while(i < text.size()){
		const unsigned char c = static_cast<unsigned char>(text[i]);
		size_t extra = 0;
		if(c < 0x80) extra = 0;
		else if((c & 0xE0) == 0xC0 && c >= 0xC2) extra = 1;
		else if((c & 0xF0) == 0xE0) extra = 2;
		else if((c & 0xF8) == 0xF0 && c <= 0xF4) extra = 3;
		else return false;
		if(extra > text.size() - i - 1) return false;
		for(size_t k = 1; k <= extra; ++k){
			if((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
		}
		i += extra + 1;
	}
	return true;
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
	} else if(is("--autosave-seconds")){
		if(auto value = next()) options.autosaveSeconds = std::strtod(toNarrow(*value).c_str(), nullptr);
	} else if(is("--disable-module")){
		if(auto value = next()) options.disabledModules.push_back(toNarrow(*value));
	} else if(is("--module-path")){
		if(auto value = next()){
			std::error_code ec;
			std::filesystem::path path = toPath(*value);
			std::filesystem::path absolute = std::filesystem::absolute(path, ec);
			options.modulePaths.push_back(ec ? path : absolute.lexically_normal());
		}
	} else if(is("--list-module-deployment")){
		if(auto value = next()){
			std::error_code ec;
			std::filesystem::path path = toPath(*value);
			std::filesystem::path absolute = std::filesystem::absolute(path, ec);
			options.moduleDeploymentPath = ec ? path : absolute;
		}
	} else if(is("--deploy-target")){
		if(auto value = next()) options.deployTarget = toNarrow(*value);
	} else if(is("--export-game")){
		if(auto value = next()) options.exportGamePath = std::filesystem::absolute(toPath(*value)).lexically_normal();
	} else if(is("--export-configuration")){
		if(auto value = next()) options.exportConfiguration = toNarrow(*value);
	} else if(is("--export-no-build")){
		options.exportNoBuild = true;
	} else if(is("--export-no-check")){
		options.exportNoCheck = true;
	} else if(is("--imgui-ini")){
		if(auto value = next()) options.imguiIniPath = toPath(*value);
	} else if(is("--play")){
		options.playOnStart = true;
	} else if(is("--game")){
		options.gameMode = true;
		options.playOnStart = true;
	} else if(is("--user-data")){
		if(auto value = next()) options.userDataPath = std::filesystem::absolute(toPath(*value));
	} else if(is("--host")){
		options.netHost = true;
	} else if(is("--join")){
		if(auto value = next()) options.netJoin = toNarrow(*value);
	} else if(is("--net-name")){
		if(auto value = next()) options.netName = toNarrow(*value);
	} else if(is("--net-local")){
		options.netLocal = true;
	} else if(is("--net-lag")){
		if(auto value = next()) options.netLag = std::atoi(toNarrow(*value).c_str());
	} else if(is("--window-mouse")){
		options.windowMouse = true;
	} else if(is("--language")){
		if(auto value = next()) options.language = toNarrow(*value);
	} else if(is("--scene")){
		if(auto value = next()) options.startScene = toNarrow(*value);
	} else if(is("--capture-frame")){
		if(auto value = next()) options.captureFrame = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--capture-path")){
		if(auto value = next()) options.capturePath = toPath(*value);
	} else if(is("--capture-view")){
		if(auto value = next()) options.captureView = toNarrow(*value);
	} else if(is("--perf-report")){
		if(auto value = next()) options.perfReportPath = toPath(*value);
	} else if(is("--perf-frames")){
		if(auto value = next()) options.perfFrames = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--perf-warmup")){
		if(auto value = next()) options.perfWarmupFrames = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--export-schema")){
		// 相対パスは起動時のカレントディレクトリ基準 (--project でカレントが移る前に確定する)。
		if(auto value = next()) options.schemaExportDirectory = std::filesystem::absolute(toPath(*value));
		options.windowMode = WindowLaunchMode::Hidden;
	} else if(is("--validate-scene")){
		if(auto value = next()) options.validateScenePaths.push_back(std::filesystem::absolute(toPath(*value)));
		options.windowMode = WindowLaunchMode::Hidden;
	} else if(is("--validate-output")){
		if(auto value = next()) options.validateOutputPath = std::filesystem::absolute(toPath(*value));
	} else if(is("--profile-record")){
		if(auto value = next()) options.profileRecordPath = toPath(*value);
	} else if(is("--profile-frames")){
		if(auto value = next()) options.profileFrames = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--profile-start")){
		if(auto value = next()) options.profileStartFrame = std::strtoull(toNarrow(*value).c_str(), nullptr, 10);
	} else if(is("--startup-report")){
		if(auto value = next()) options.startupReportPath = toPath(*value);
	} else {
		return false;
	}
	return true;
}

bool IsAscii(std::string_view text) {
	for(char c : text){
		if(static_cast<unsigned char>(c) >= 0x80) return false;
	}
	return true;
}

// Engine RootとProject Rootが別の場所を指している時だけフォールバックが要る。
bool RootsDiffer() {
	const State& state = GetState();
	return state.hasProject && state.engineRoot != state.projectRoot;
}

} // namespace

ProjectLaunchOptions ParseLaunchOptions(std::wstring_view commandLine) {
	ProjectLaunchOptions options;
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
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
			[](std::wstring_view value) { return PathToUtf8(std::filesystem::path(value)); });
	}
	LocalFree(argv);
	// 書き出したゲーム: <Game>.exe の隣の GameData が Project。
	if(options.projectRoot.empty()){
		const std::filesystem::path directory = ExecutableDirectory();
		if(!directory.empty() && IsProjectDirectory(directory / "GameData")){
			options.projectRoot = directory / "GameData";
			options.engineRoot = directory;
			options.gameMode = true;
			options.playOnStart = true;
		}
	}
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

	if(options.projectRoot.empty()){
		// 従来互換: カレントディレクトリ(リポジトリ直下)を両Rootとして扱う。
		state.engineRoot = Normalize(options.engineRoot.empty() ? CurrentDirectory() : options.engineRoot);
		state.projectRoot = state.engineRoot;
		state.initialized = true;
		return true;
	}

	state.engineRoot = Normalize(options.engineRoot.empty() ? DetectEngineRoot() : options.engineRoot);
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

std::filesystem::path EngineRootForModules() {
	const State& state = GetState();
	if(state.initialized && !state.engineRoot.empty()) return state.engineRoot;
	const ProjectLaunchOptions& options = LaunchOptions();
	if(!options.engineRoot.empty()) return Normalize(options.engineRoot);
	return Normalize(DetectEngineRoot());
}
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
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	static const ProjectLaunchOptions fallback = ParseLaunchOptions(GetCommandLineW());
#else
	static const ProjectLaunchOptions fallback{};
#endif
	return fallback;
}

bool IsInteractiveLaunch() {
	return LaunchOptions().windowMode == WindowLaunchMode::Normal;
}

std::filesystem::path DefaultUserDataDirectory() {
	std::filesystem::path base;
#if defined(_WIN32) && !defined(GAMEENGINE_PORTABLE)
	wchar_t* appData = nullptr;
	size_t length = 0;
	if(_wdupenv_s(&appData, &length, L"APPDATA") == 0 && appData){
		base = appData;
		free(appData);
	}
#endif
	if(base.empty()) return {};
	auto folder = [](std::string name, const char* fallback) {
		for(char& c : name){
			if(static_cast<unsigned char>(c) < 0x20 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) c = '_';
		}
		// 末尾の . と空白は Windows のフォルダ名に使えない ("." ".." も防ぐ)。
		while(!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
		return PathFromEngineString(name.empty() ? std::string(fallback) : name);
	};
	const ProjectManifest& manifest = GetState().manifest;
	return base / folder(manifest.game.company, "GameEngine") / folder(manifest.name, "Default");
}

ManifestResult SaveActiveManifest(const ProjectManifest& manifest) {
	State& state = GetState();
	if(!state.hasProject) return { false, "No project is open" };
	ManifestResult result = SaveManifest(manifest, ManifestPathFor(state.projectRoot));
	if(result.ok) state.manifest = manifest;
	return result;
}

std::filesystem::path PathFromEngineString(std::string_view path) {
	if(!IsAscii(path) && IsValidUtf8(path)){
		return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
	}
	// ASCII、またはANSI (CP_ACP) の文字列。std::filesystem::path(std::string) は変換できないバイト列で例外を投げるので使わない。
	// そういう名前 (壊れた参照、バイナリから拾った並び) は代替文字になり、「存在しないファイル」として扱われる。
	const int length = ::MultiByteToWideChar(CP_ACP, 0, path.data(), static_cast<int>(path.size()), nullptr, 0);
	std::wstring wide(static_cast<size_t>((std::max)(length, 0)), L'\0');
	if(length > 0) ::MultiByteToWideChar(CP_ACP, 0, path.data(), static_cast<int>(path.size()), wide.data(), length);
	return std::filesystem::path(std::move(wide));
}

std::string PathToUtf8(const std::filesystem::path& path) {
	const std::u8string utf8 = path.u8string();
	return std::string(utf8.begin(), utf8.end());
}

std::string EngineAssetPath(std::string_view relativePath) {
	if(!RootsDiffer()) return std::string(relativePath);
	return PathToUtf8(ResolveEnginePath(relativePath));
}

std::filesystem::path ResolveAssetFsPath(std::string_view path) {
	std::filesystem::path logical = PathFromEngineString(path);
	if(!RootsDiffer() || logical.empty() || logical.has_root_name() || logical.has_root_directory()){
		return logical;
	}
	const State& state = GetState();
	std::error_code ec;
	if(std::filesystem::exists(state.projectRoot / logical, ec)) return logical;
	std::filesystem::path enginePath = (state.engineRoot / logical).lexically_normal();
	if(std::filesystem::exists(enginePath, ec)) return enginePath;
	return logical;
}

std::string ResolveAssetPathWithFallback(std::string_view path) {
	if(!RootsDiffer()) return std::string(path);
	const std::filesystem::path resolved = ResolveAssetFsPath(path);
	if(resolved.is_relative()) return std::string(path);
	return PathToUtf8(resolved);
}

} // namespace project
