// =======================================================================
//
// ProjectManifest.h
//
// Project単位の構成を表す共有契約。
// Engine(Editor/Player)とHubの両方がこのヘッダーだけを通じて
// `<ProjectRoot>/Project.geproject` を読み書きする。
//
// このファイルはWindows / D3D / Engine Serviceへ依存してはならない。
// (Hubは別実行ファイルとしてこのファイルとyaml-cppだけを取り込む)
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace project {

// Project manifestのファイル名。Project Rootの直下に置く。
inline constexpr const char* kManifestFileName = "Project.geproject";

// Manifest書式のバージョン。互換性のない変更時のみ上げる。
inline constexpr int kManifestFormatVersion = 1;

// Projectが利用するEngine Moduleの参照。
// `id` は ModuleDescriptor::id と一致させる (例: "engine.physics.physx")。
struct ModuleReference {
	std::string id;
	// 空なら任意のバージョンを受け入れる。
	std::string version;
	bool enabled = true;
	// 有効な External Module を Player / Portable の配布物へ同梱するか (ISSUE-104)。
	// false なら Editor でだけ使う。Module 側の module.yaml Ship が false なら、こちらに関係なく同梱しない。
	// manifest には false のときだけ `Ship: false` を書く。
	bool ship = true;
};

// 書き出したゲームの情報 (manifest の `Game:`)。既定値の項目は書かない。
struct GameInfo {
	std::string version = "1.0.0";
	// セーブデータの場所 %APPDATA%/<company か GameEngine>/<Project 名>。発売後に変えると前のセーブを読めなくなる。
	std::string company;
	// Steam の App ID。0 なら Steam からの起動を強制しない。
	uint32_t steamAppId = 0;
	// 実行ファイルのアイコン (.ico、Project Root からの相対パス)。
	std::string icon;
	// Scene などから参照されていないが同梱する Engine 資産 (スクリプトが文字列で読むもの)。
	std::vector<std::string> includeAssets;

	bool operator==(const GameInfo&) const = default;
};

struct ProjectManifest {
	int formatVersion = kManifestFormatVersion;

	// 表示名。Hubの一覧とEditorのタイトルに使う。
	std::string name;
	// このProjectを作成/最後に開いたEngineのバージョン文字列。
	std::string engineVersion;

	// Project Rootからの相対パス (例: "Asset/Scene/Main.scene")。
	std::string startScene;
	// Project Rootからの相対パス。既定は "Asset"。
	std::string assetDirectory = "Asset";

	std::vector<ModuleReference> modules;
	GameInfo game;

	const ModuleReference* FindModule(const std::string& id) const;
	ModuleReference* FindModule(const std::string& id);
	bool IsModuleEnabled(const std::string& id) const;
	// 既存なら有効状態を更新し、無ければ追加する。
	void SetModuleEnabled(const std::string& id, bool enabled, const std::string& version = {});
};

struct ManifestResult {
	bool ok = false;
	std::string error;
};

// `manifestPath` はファイルそのものへのパス。
std::optional<ProjectManifest> LoadManifest(const std::filesystem::path& manifestPath, std::string* error = nullptr);
// 文字列から読む (.gepak 内の Project.geproject 用)。LoadManifest もこれを使う。
std::optional<ProjectManifest> ParseManifest(std::string_view text, std::string* error = nullptr);
ManifestResult SaveManifest(const ProjectManifest& manifest, const std::filesystem::path& manifestPath);

// `directory` 直下に Project.geproject があるか。
bool IsProjectDirectory(const std::filesystem::path& directory);
std::filesystem::path ManifestPathFor(const std::filesystem::path& projectRoot);

} // namespace project
