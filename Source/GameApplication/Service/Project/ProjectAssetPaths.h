// =======================================================================
//
// ProjectAssetPaths.h
//
// ProjectPaths.h の上に載る、Engine内部の文字列パス向け補助関数。
// 実装は ProjectPaths.cpp。
//
// 方針:
//   - Project mode ではプロセスのカレントディレクトリを Project Root にする。
//     したがって従来の相対 "Asset/..." は Project 所有資産として解決される。
//   - Engine同梱資産 (Shader / Editor Icon / Font / Template Prefab /
//     LLM Model / Script DLL) は EngineAssetPath() で明示的に解決する。
//   - Scene や Material から参照される相対パスが Project に無い場合は
//     Engine Root へフォールバックする (ResolveAssetPathWithFallback)。
//   - 従来互換モード (--project 無し) と Engine Root == Project Root の場合、
//     すべての関数は入力文字列をそのまま返す。
//
// 文字列パスの文字コード:
//   Engine内部の std::string パスは歴史的に UTF-8 と ANSI が混在している。
//   返す文字列は UTF-8。ファイルを開く側は PathFromEngineString() で
//   std::filesystem::path へ変換すること。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace project {

// UTF-8 として妥当な非ASCII文字列は UTF-8、それ以外は ANSI として解釈する。
std::filesystem::path PathFromEngineString(std::string_view path);
// std::filesystem::path を UTF-8 文字列へ変換する。
std::string PathToUtf8(const std::filesystem::path& path);

// Engine同梱資産のパス (UTF-8)。Engine Root と Project Root が同じなら入力のまま。
std::string EngineAssetPath(std::string_view relativePath);

// 相対パスを Project → Engine の順に探す。見つからなければ入力のまま。
std::filesystem::path ResolveAssetFsPath(std::string_view path);
// ResolveAssetFsPath の文字列版 (Engine側に解決した場合のみ UTF-8 絶対パス)。
std::string ResolveAssetPathWithFallback(std::string_view path);

} // namespace project
