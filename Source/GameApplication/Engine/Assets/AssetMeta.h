// =======================================================================
//
// AssetMeta.h
//
// 資産の GUID と `.meta` ファイル (Docs/Design/Asset_Database.md)。
//
//   Asset/Texture/grass.jpg
//   Asset/Texture/grass.jpg.meta   ← GUID / Importer / Import 設定
//
// `.meta` は資産の隣に置き、資産と一緒に移動・リネームする。GUID は資産の
// 生涯を通じて変わらないので、Scene / Prefab は GUID で資産を参照する。
//
// OS / Engine Service 非依存 (Packer・Portable Player・Web Player と共有)。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assets {

// `.meta` 自体の形式。
inline constexpr int kMetaFormatVersion = 1;
inline constexpr std::string_view kMetaExtension = ".meta";

// Scene / Prefab 文書の形式 (ルートの `FormatVersion`)。
//   1 (キー無し) = 旧形式: 資産参照は生のパス文字列
//   2            = GUID 参照 `{guid: <32hex>, path: <保存時のパス>}`。旧形式のパス文字列も読める
inline constexpr int kSceneFormatVersionLegacy = 1;
inline constexpr int kSceneFormatVersion = 2;

// 128 bit の資産 ID。文字列表現は 32 桁の小文字 16 進。
struct AssetGuid {
	uint64_t high = 0;
	uint64_t low = 0;

	bool IsValid() const { return high != 0 || low != 0; }
	std::string ToString() const;
	static std::optional<AssetGuid> Parse(std::string_view text);
	// 種文字列から決定的に作る。`.meta` の無い資産には論理パスから作るので、
	// どのマシン・どの worktree で生成しても同じ GUID になる。
	static AssetGuid FromSeed(std::string_view seed);

	friend bool operator==(const AssetGuid&, const AssetGuid&) = default;
	friend bool operator<(const AssetGuid& a, const AssetGuid& b){
		return a.high != b.high ? a.high < b.high : a.low < b.low;
	}
};

struct AssetGuidHash {
	size_t operator()(const AssetGuid& guid) const noexcept {
		return static_cast<size_t>(guid.high ^ (guid.low * 0x9E3779B97F4A7C15ull));
	}
};

// Importer 名 ("Texture", "Model", "Audio", "Effect", "Scene", "Prefab", "Material", "Font", "Data", "BakedLighting")。
std::string_view ImporterForPath(std::string_view path);
// GUID を振る資産か。論理パス ("Asset/...") で判定する。
//   - 拡張子が既知の資産 (画像 / モデル / 音 / Scene / Prefab / YAML / Effekseer / Font)
//   - Asset/Temp/ 配下と、Asset 直下の設定ファイル (*Config.yaml) は除く
bool IsImportableAsset(std::string_view logicalPath);
bool IsMetaPath(std::string_view path);
std::string MetaPathFor(std::string_view assetPath);

// Importer ごとの設定。キーの順序を保つ (`.meta` の差分を安定させるため)。
class ImportSettings {
public:
	const std::string* Find(std::string_view key) const;
	std::string GetString(std::string_view key, std::string_view fallback) const;
	bool GetBool(std::string_view key, bool fallback) const;
	float GetFloat(std::string_view key, float fallback) const;
	void Set(std::string_view key, std::string value);
	void SetBool(std::string_view key, bool value){ Set(key, value ? "true" : "false"); }
	void SetFloat(std::string_view key, float value);
	const std::vector<std::pair<std::string, std::string>>& Values() const { return m_values; }
	bool Empty() const { return m_values.empty(); }
	friend bool operator==(const ImportSettings&, const ImportSettings&) = default;
private:
	std::vector<std::pair<std::string, std::string>> m_values;
};

// 既定値は ISSUE-053 以前のローダーの挙動と同じ (既存の見た目を変えない)。
struct TextureImportSettings {
	bool sRGB = false;             // true: SRV を *_SRGB で作る (ガンマ → リニア変換をサンプラに任せる)
	bool generateMips = false;     // true: 読み込み時にミップマップを生成する
	std::string compression = "None"; // None | BC1 | BC3 | BC7 (現状 None 以外は予約。ローダーは None として扱う)
	static TextureImportSettings From(const ImportSettings& settings);
	void WriteTo(ImportSettings& settings) const;
};

struct ModelImportSettings {
	float scale = 1.0f;            // 読み込み時の全体スケール (assimp GlobalScale)
	std::string upAxis = "Auto";   // Auto (Component の isBlender に従う) | Y | Z (Z-up → Y-up 変換)
	static ModelImportSettings From(const ImportSettings& settings);
	void WriteTo(ImportSettings& settings) const;
};

struct AssetMeta {
	int formatVersion = kMetaFormatVersion;
	AssetGuid guid;
	std::string importer;
	ImportSettings settings;
};

// Importer ごとの既定設定を入れた meta。
AssetMeta DefaultMeta(std::string_view assetPath, const AssetGuid& guid);
std::string SerializeMeta(const AssetMeta& meta);
std::optional<AssetMeta> ParseMeta(std::string_view text, std::string* error = nullptr);

} // namespace assets
