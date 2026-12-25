// セーブ / 多言語 / 設定 / 実績 / Project.geproject の Game 欄 (Engine/GameRuntime) の単体テスト。
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "GameRuntime/Achievements.h"
#include "GameRuntime/Localization.h"
#include "GameRuntime/SaveStore.h"
#include "GameRuntime/UserSettings.h"
#include "Service/Project/ProjectManifest.h"
#include "Service/Project/ProjectManifest.cpp"

namespace fs = std::filesystem;

namespace {

std::string Text(const std::vector<uint8_t>& data){ return std::string(data.begin(), data.end()); }
void Put(const fs::path& path, const std::string& text){ std::ofstream(path, std::ios::binary | std::ios::trunc) << text; }

void TestSaves(const fs::path& root){
	const game::SaveStore store(root / u8"セーブ");
	std::string error;
	assert(!store.Read("slot1", &error) && error == "no save data");
	assert(store.List().empty());
	assert(store.Write("slot1", "first"));
	assert(store.Write("slot1", "second"));
	assert(Text(store.Read("slot1")->data) == "second" && !store.Read("slot1")->recovered);

	// 途中で切れた / 書き換わったファイルは使わず、1 つ前へ戻る。
	const fs::path file = store.Directory() / "slot1.sav";
	const auto full = fs::file_size(file);
	fs::resize_file(file, full - 2);
	assert(Text(store.Read("slot1")->data) == "first" && store.Read("slot1")->recovered);
	// 壊れた .sav を .bak に回さない: 次のセーブの後も first が予備に残る。
	assert(store.Write("slot1", "third"));
	assert(Text(store.Read("slot1")->data) == "third");
	Put(file, "garbage");
	assert(Text(store.Read("slot1")->data) == "first");
	// 正しい長さで 1 bit だけ違う。
	assert(store.Write("slot1", "fourth"));
	{
		std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
		stream.seekp(-1, std::ios::end);
		stream.put('X');
	}
	assert(store.Read("slot1")->recovered);
	Put(store.Directory() / "slot1.bak", "garbage");
	assert(!store.Read("slot1", &error) && error == "the save data is corrupted");

	const std::string binary("\0\x1a\r\n\xff", 5);
	assert(store.Write("auto-save_2", binary) && Text(store.Read("auto-save_2")->data) == binary);
	assert(store.Write("empty", "") && store.Read("empty")->data.empty());
	assert(store.List().size() == 3);
	assert(store.Remove("empty") && !store.Exists("empty") && !store.Remove("empty"));

	for(const char* bad : { "", "../evil", "a/b", "a.b", "con", "COM1", "あ" }) assert(!store.Write(bad, "x"));
	assert(!store.Write(std::string(65, 'a'), "x") && store.Write(std::string(64, 'a'), "x"));
	assert(!game::SaveStore().Write("slot1", "x", &error));
}

void TestLocalization(const fs::path& root){
	const fs::path directory = root / "Localization";
	fs::create_directories(directory);
	Put(directory / "en.yaml", "LanguageName: English\nmenu:\n  start: Start\n  lives: '{0} of {1} left'\n  quit: Quit\n");
	Put(directory / "ja.yaml", "LanguageName: 日本語\nmenu:\n  start: はじめる\n");
	Put(directory / "zh-Hans.yaml", "menu: {start: 开始}\n");
	Put(directory / "broken.yaml", "menu: [\n");
	game::Localization text;
	assert(text.Resolve("@menu.start") == "menu.start"); // 表が無くても落ちない
	std::vector<std::string> errors;
	assert(text.LoadDirectory(directory, &errors) == 3 && errors.size() == 1);
	assert(text.Current() == "en");
	assert(text.Pick("ja-JP") == "ja" && text.Pick("zh-CN") == "zh-Hans" && text.Pick("fr-FR") == "en" && text.Pick("") == "en");
	const uint64_t revision = text.Revision();
	assert(text.SetLanguage("ja") && text.Revision() == revision + 1);
	assert(text.SetLanguage("ja") && text.Revision() == revision + 1);
	assert(!text.SetLanguage("fr") && text.Current() == "ja");
	assert(text.Translate("menu.start") == "はじめる");
	assert(text.Translate("menu.quit") == "Quit");       // 訳が無ければ英語
	assert(text.Translate("menu.none") == "menu.none");
	assert(text.Resolve("@menu.start") == "はじめる" && text.Resolve("@@home") == "@home" && text.Resolve("plain") == "plain" && text.Resolve("@") == "@");
	assert(game::Localization::Format(text.Translate("menu.lives"), { "3", "5" }) == "3 of 5 left");
	assert(game::Localization::Format("{0} {2} {x} {", { "a" }) == "a {2} {x} {");
	assert(text.MissingKeys("ja") == (std::vector<std::string>{ "menu.lives", "menu.quit" }));
}

void TestSettings(const fs::path& root){
	const fs::path path = root / "user" / "Settings.yaml";
	game::UserSettings defaults;
	defaults.width = 1280;
	defaults.height = 720;
	assert(game::UserSettings::Load(path, defaults) == defaults);
	game::UserSettings settings = defaults;
	settings.width = 1920;
	settings.height = 1080;
	settings.fullscreen = true;
	settings.vsync = false;
	settings.language = "ja";
	settings.volumes = { { "BGM", 0.25f }, { "Master", 1.0f } };
	settings.options = { { "MouseSensitivity", 1.5f }, { "InvertY", 1.0f } };
	assert(settings.Save(path) && game::UserSettings::Load(path, defaults) == settings);
	Put(path, "Width: abc\nHeight: -5\nVSync: maybe\nVolumes: {BGM: 9, SE: x, Master: .nan}\n");
	const game::UserSettings repaired = game::UserSettings::Load(path, defaults);
	assert(repaired.width == 1280 && repaired.height == 720 && repaired.vsync);
	assert(repaired.volumes == (std::map<std::string, float>{ { "BGM", 1.0f } }));
	Put(path, "{{{");
	assert(game::UserSettings::Load(path, defaults) == defaults);
}

void TestAchievements(const fs::path& root){
	const fs::path path = root / "user" / "Achievements.yaml";
	game::AchievementRecord record;
	record.unlocked = { "FIRST_CLEAR", "no-damage.1" };
	record.stats = { { "kills", 42 }, { "best", -3 } };
	assert(record.Save(path));
	const auto loaded = game::AchievementRecord::Load(path);
	assert(loaded.unlocked == record.unlocked && loaded.stats == record.stats);
	assert(!game::AchievementRecord::IsValidId("") && !game::AchievementRecord::IsValidId("a b") && game::AchievementRecord::IsValidId("ACH_1"));
	Put(path, "[broken");
	assert(game::AchievementRecord::Load(path).unlocked.empty());
}

void TestManifest(const fs::path& root){
	project::ProjectManifest manifest;
	manifest.name = "Game";
	const fs::path path = root / "Project.geproject";
	assert(project::SaveManifest(manifest, path).ok);
	assert(project::LoadManifest(path)->game == project::GameInfo{});
	manifest.game.version = "1.10";     // 数値の 1.1 に化けない
	manifest.game.company = "スタジオ";
	manifest.game.steamAppId = 480;
	manifest.game.icon = "Asset/Icon.ico";
	manifest.game.includeAssets = { "Asset/Model/sky.fbx" };
	assert(project::SaveManifest(manifest, path).ok);
	assert(project::LoadManifest(path)->game == manifest.game);
}

} // namespace

int main(){
	const fs::path root = fs::temp_directory_path() / "gameengine_game_runtime_smoke";
	fs::remove_all(root);
	fs::create_directories(root);
	TestSaves(root);
	TestLocalization(root);
	TestSettings(root);
	TestAchievements(root);
	TestManifest(root);
	fs::remove_all(root);
	std::puts("GameRuntimeSmokeTest passed");
	return 0;
}
