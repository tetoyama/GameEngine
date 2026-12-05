// =======================================================================
//
// AssetDependencies.h
//
// Scene / Prefab / Model から参照される資産パスを集める (Packer 用)。
// Component の型を知らなくても動くよう、YAML の全スカラーのうち
// 「既知の資産拡張子で終わる文字列」を参照とみなす。
//
// =======================================================================
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace assets {

// 資産として扱う拡張子か (".png", ".fbx", ".scene", ...)。
bool IsAssetExtension(std::string_view extension);
// 中身を再帰的に辿る資産か (Scene / Prefab / Material YAML)。
bool IsYamlAssetExtension(std::string_view extension);

// YAML 文書中の資産参照 (生の表記のまま、重複除去済み)。parse 失敗時は error を埋めて空。
std::vector<std::string> CollectYamlReferences(std::string_view yamlText, std::string* error = nullptr);
// Wavefront OBJ の `mtllib` と MTL の `map_*` (相対パスは OBJ と同じディレクトリ基準)。
std::vector<std::string> CollectObjReferences(std::string_view objOrMtlText, std::string_view ownerPath);
// Effekseer .efkefc の INFO Chunk にある Texture / Model / Curve (Effect と同じディレクトリ基準、".." は畳む)。
// Custom Material (.efkmat) と Sound は Portable Player が使わないので含めない。
std::vector<std::string> CollectEffekseerReferences(const std::byte* data, size_t size, std::string_view ownerPath);

} // namespace assets
