// =======================================================================
//
// ScriptBuildRules.h
//
// ISSUE-068。Script フォルダの変更をどう扱うかの規則と、MSBuild 出力からエラー行を拾う小さな解析。
// OS / Engine Service に依存しない (Tests/FileWatchDebounceSmokeTest.cpp が単体で使う)。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "Assets/FileWatchDebounce.h"

namespace scriptbuild {

enum class Category {
	Ignore,   // 中間ファイル、.hotreload、一時ファイル、.pdb / .lib など
	Source,   // ビルドし直すもの (C++ ソースと Script.vcxproj)
};

inline std::wstring LowerAscii(std::wstring text){
	for(wchar_t& c : text){
		if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
	}
	return text;
}

inline bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b){
	return LowerAscii(a.lexically_normal().wstring()) == LowerAscii(b.lexically_normal().wstring());
}

// scriptRoot: <Engine Root>/Script か <Project>/Script
inline Category Classify(const std::filesystem::path& path, const std::filesystem::path& scriptRoot){
	if(assets::filewatch::IsTemporaryFileName(path)) return Category::Ignore;
	const std::filesystem::path relative = path.lexically_normal().lexically_relative(scriptRoot.lexically_normal());
	if(relative.empty() || *relative.begin() == L"..") return Category::Ignore;
	const std::wstring first = LowerAscii(relative.begin()->wstring());
	if(first == L"x64" || first == L"win32" || first == L"bin" || first.front() == L'.') return Category::Ignore;
	const std::wstring extension = LowerAscii(path.extension().wstring());
	if(extension == L".cpp" || extension == L".h" || extension == L".hpp" || extension == L".inl" || extension == L".vcxproj"){
		return Category::Source;
	}
	return Category::Ignore;
}

// "a.cpp(3,5): error C2065: ..." / "LINK : fatal error LNK1104: ..." / "error MSB8020: ..." の形か。
// "0 error(s)" や "error" を含むだけの行は拾わない。
inline bool IsErrorLine(std::string_view line){
	constexpr std::string_view kWord = "error ";
	for(size_t at = line.find(kWord); at != std::string_view::npos; at = line.find(kWord, at + 1)){
		if(at != 0 && line[at - 1] != ' ' && line[at - 1] != ':') continue;
		size_t cursor = at + kWord.size();
		const size_t letters = cursor;
		while(cursor < line.size() && line[cursor] >= 'A' && line[cursor] <= 'Z') ++cursor;
		if(cursor == letters) continue;
		const size_t digits = cursor;
		while(cursor < line.size() && line[cursor] >= '0' && line[cursor] <= '9') ++cursor;
		if(cursor > digits) return true;
	}
	return false;
}

} // namespace scriptbuild
