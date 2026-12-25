// =======================================================================
//
// HubSettings.h
//
// `%APPDATA%\GameEngineHub\Hub.yaml` に保存するHubの設定。
//   - RecentProjects : 最近開いた/登録したProject
//   - Engines        : 登録済み GameEngine.exe
//   - DefaultEngine  : 既定で使う Engine の exe パス
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hub {

struct EngineInstall {
	std::filesystem::path exePath;
	std::string label;
	// 空なら exe の位置から自動検出する (DetectEngineRoot)。
	std::filesystem::path engineRoot;
};

struct RecentProject {
	std::filesystem::path root;
	std::string name;
	// UNIX時刻 (秒)。0 = 未起動。
	std::int64_t lastOpened = 0;
};

struct HubSettings {
	std::vector<EngineInstall> engines;
	std::filesystem::path defaultEngine;
	std::vector<RecentProject> recentProjects;
	std::filesystem::path lastProjectLocation;
	// 一覧から外した物。フォルダに残っていても、勝手に一覧へ戻さない。
	std::vector<std::filesystem::path> hiddenProjects;
	// Open時に `--background` を付ける (フォーカスを奪わない)。
	bool launchInBackground = false;
	// Engines 画面の "Build from source" で最後に選んだもの。
	std::filesystem::path sourceRoot;
	std::string buildConfiguration = "Release";

	EngineInstall* FindEngine(const std::filesystem::path& exePath);
	const EngineInstall* FindEngine(const std::filesystem::path& exePath) const;
	// defaultEngine が見つからなければ先頭のEngineを返す。無ければ nullptr。
	const EngineInstall* DefaultEngine() const;

	RecentProject* FindProject(const std::filesystem::path& root);
	// 既存なら名前を更新し、無ければ追加する。
	RecentProject& UpsertProject(const std::filesystem::path& root, const std::string& name);
	void RemoveProject(const std::filesystem::path& root);
	// lastProjectLocation にあって、まだ一覧に無い Project を先頭へ足す。足した数を返す。
	int DiscoverProjects();

	// 追加済みならfalse。
	bool AddEngine(const EngineInstall& engine);
	void RemoveEngine(const std::filesystem::path& exePath);
};

// `GAMEENGINEHUB_HOME` 環境変数があればそれを、無ければ `%APPDATA%\GameEngineHub` を返す。
std::filesystem::path SettingsDirectory();
std::filesystem::path SettingsFilePath();

// ファイルが無い場合は空の設定で true を返す。
bool LoadSettings(const std::filesystem::path& file, HubSettings& settings, std::string* error = nullptr);
bool SaveSettings(const HubSettings& settings, const std::filesystem::path& file, std::string* error = nullptr);

std::int64_t NowUnixSeconds();
// "2026-11-25 22:10" 形式 (ローカル時刻)。0 なら "—"。
std::string FormatTimestamp(std::int64_t unixSeconds);

} // namespace hub
