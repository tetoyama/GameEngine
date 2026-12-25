// =======================================================================
//
// ScriptLocation.h
//
// どの Script.dll を使い、どこでビルドするか。
//
//   Project に Script/ (C++ ソース) がある : その Project だけの DLL。
//       ソース <Project>/Script/**、出力 <Project>/Library/Script/<構成>/Script.dll
//       中身は Engine の Script (GameMenu などの部品) + Project のソース。
//       同じ相対パスのファイルが Engine の Script/Script にもあれば、Project のものを使う。
//   無い                                   : Engine の Script/Bin/<構成>/Script.dll
//   書き出したゲーム (Script.vcxproj が無い) : Script/Script.dll
//
// Project の DLL は Engine と型の並びを共有するので、別のビルドの Engine で読むと壊れる。Engine を作り直しても
// Project の DLL は一緒に作られないため、ビルドした時の GameEngine.exe の更新時刻を Script.engine に残し、
// 読み込む前に比べる (書くのは Script/ProjectScripts.targets)。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "Build/ScriptBuildRules.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"

namespace scriptbuild {

// Script.dll は Engine と CRT / STL の型を共有するので、構成を合わせる。
#ifdef _DEBUG
inline constexpr const wchar_t* kConfiguration = L"Debug";
#else
inline constexpr const wchar_t* kConfiguration = L"Release";
#endif

inline std::filesystem::path EngineScriptRoot(){
	return (project::EngineRoot().empty() ? std::filesystem::current_path() : project::EngineRoot()) / "Script";
}

inline bool HasScriptProject(){
	std::error_code error;
	return std::filesystem::is_regular_file(EngineScriptRoot() / "Script.vcxproj", error);
}

// 開いている Project の Script フォルダ (まだ無くても返す)。Engine 自身を開いているときは空。
inline std::filesystem::path ProjectScriptFolder(){
	if(!project::HasProject() || project::ProjectRoot() == project::EngineRoot()) return {};
	return project::ProjectRoot() / "Script";
}

// Project が自分の Script を持っていれば、そのフォルダ。
inline std::filesystem::path ProjectScriptRoot(){
	const std::filesystem::path root = ProjectScriptFolder();
	if(root.empty() || !HasScriptProject()) return {};
	std::error_code error;
	for(std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)){
		std::error_code typeError;
		if(LowerAscii(it->path().extension().wstring()) == L".cpp" && it->is_regular_file(typeError)) return root;
	}
	return {};
}

inline std::filesystem::path ProjectScriptOutput(const std::wstring& name){ return project::ProjectRoot() / "Library" / "Script" / name; }

inline std::filesystem::path ModulePath(){
	if(!HasScriptProject()) return EngineScriptRoot() / "Script.dll";
	if(!ProjectScriptRoot().empty()) return ProjectScriptOutput(kConfiguration) / "Script.dll";
	return EngineScriptRoot() / "Bin" / kConfiguration / "Script.dll";
}

// MSBuild へ渡す引数 (先頭に空白)。Project の Script が無ければ空。outputName は Library/Script の下の出力先。
inline std::wstring ProjectBuildArguments(const std::wstring& configuration, const std::wstring& outputName){
	const std::filesystem::path root = ProjectScriptRoot();
	if(root.empty()) return {};
	// 末尾の \ を 2 つにして引用符を閉じる。
	return L" \"/p:ProjectScriptDir=" + root.wstring() + L"\" \"/p:OutDir=" + ProjectScriptOutput(outputName).wstring() +
		L"\\\\\" \"/p:IntDir=" + (ProjectScriptOutput(L"obj") / configuration).wstring() + L"\\\\\"";
}

// module が executable (空なら動いている Engine) 用にビルドされているか。印の要らない Engine の DLL は常に true。
inline bool BuiltForEngine(const std::filesystem::path& module, std::filesystem::path executable = {}){
	if(ProjectScriptRoot().empty()) return true;
	std::ifstream file(module.parent_path() / "Script.engine");
	long long built = 0;
	if(!(file >> built)) return false;
	if(executable.empty()){
		wchar_t path[32768]{};
		GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
		executable = path;
	}
	std::error_code error;
	const auto time = std::filesystem::last_write_time(executable, error);
	return !error && built == time.time_since_epoch().count();  // どちらも 1601 年からの 100 ns
}

} // namespace scriptbuild
