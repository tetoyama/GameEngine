// =======================================================================
//
// HubText.h
//
// UTF-8 (ImGui / YAML) と UTF-16 (Win32) と std::filesystem::path の相互変換。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace hub {

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view wide);

inline std::string PathToUtf8(const std::filesystem::path& path) {
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

inline std::filesystem::path PathFromUtf8(std::string_view text) {
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

// 大文字小文字・区切り文字・末尾区切りの差を無視して同一パスか判定する (Windows前提)。
bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b);
// 比較・キー用に正規化した小文字ワイド文字列。
std::wstring PathKey(const std::filesystem::path& path);

// ASCII大文字小文字を無視した部分一致 (検索ボックス用)。
bool ContainsInsensitive(std::string_view haystack, std::string_view needle);

} // namespace hub
