// =======================================================================
//
// GameExporter.h
//
// 今開いている Project を、配れるゲームのフォルダとして書き出す。
//
//   <output>/
//     <Game>.exe            GameEngine.exe (Release)。隣の GameData を見つけるとゲームモードで起動する
//     *.dll                 PhysX / assimp / VC++ ランタイム (llama は Project が使うときだけ)
//     Script/Script.dll     Script (Release)
//     Asset/ Source/Shader/ Engine 同梱資産のうち使うもの
//     Modules/              有効な External Module (Ship: true)
//     GameData/             Project
//     Licenses/             同梱したソフトウェアのライセンス
//   <output>.symbols/       .pdb (クラッシュダンプの解析用。配らない)
//
// コマンドライン: GameEngine.exe --project <dir> --export-game <output> [--export-configuration Release|Debug]
//                 [--export-no-build] [--export-no-check]
// Editor の File > Export Game... と Automation の game.export も同じ関数を裏で実行する。
//
// 書き出しは <output>.partial に作り、全部できてから置き換える。前回の書き出し (export.yaml がある) 以外の
// フォルダは消さない。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace jobs { struct Job; }

namespace gameexport {

struct Options {
	std::filesystem::path output;
	std::string configuration = "Release";
	// Release の Engine と Script を先に MSBuild でビルドする (差分だけ)。
	bool build = true;
	// 書き出したゲームを非表示で数秒動かし、起動できることを確かめる (Shader の Cache もここで揃う)。
	bool check = true;
};

struct Result {
	bool ok = false;
	std::string error;
	std::vector<std::string> warnings;
	std::filesystem::path executable;
	size_t files = 0;
	uintmax_t bytes = 0;
};

using Log = std::function<void(const std::string&)>;

// 既定の書き出し先: <Project>/Build/Windows
std::filesystem::path DefaultOutput();
Result ExportGame(const Options& options, const Log& log);
// 裏で実行する。始められなければ nullptr と理由。
std::shared_ptr<jobs::Job> StartGameExport(const Options& options, std::string* error);
// `--export-game` が指定されていれば実行して終了コードを返す (project::Initialize の後)。
std::optional<int> TryRunExport();

} // namespace gameexport
