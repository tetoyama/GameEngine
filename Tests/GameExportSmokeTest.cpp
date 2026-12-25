// ゲームの書き出しで、ファイルの中身から Engine 資産への参照を拾う部分 (Export/ExportReferences.h) の単体テスト。
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "Export/ExportReferences.h"

using Names = std::set<std::string>;

int main(int, char** argv){
	const Names files = { "Asset/Model/ball.fbx", "Asset/Model/Jumping Up.fbx", "Asset/Texture/a.png", "Asset/Texture/a, b.png", "Asset/Scene/日本語.scene" };
	auto exists = [&](const std::string& path){ return files.contains(path); };
	auto collect = [&](std::string_view text, Names* missing = nullptr){ return gameexport::CollectAssetPaths(text, exists, missing); };

	// YAML の書き方の違い: 引用符 + \\、引用符なし、flow の {guid, path}、行末コメント。
	assert(collect("model: \"Asset\\\\Model\\\\ball.fbx\"\n") == Names{ "Asset/Model/ball.fbx" });
	assert(collect("model: Asset\\Model\\Jumping Up.fbx\r\nnext: 1") == Names{ "Asset/Model/Jumping Up.fbx" });
	assert(collect("t: {guid: 0123, path: Asset/Texture/a.png}") == Names{ "Asset/Texture/a.png" });
	assert(collect("[Asset/Texture/a.png, Asset/Model/ball.fbx]") == (Names{ "Asset/Texture/a.png", "Asset/Model/ball.fbx" }));
	assert(collect("t: Asset/Texture/a, b.png") == Names{ "Asset/Texture/a, b.png" });
	assert(collect("t: Asset/Texture/a.png # wood") == Names{ "Asset/Texture/a.png" });
	assert(collect("s: 'Asset/Scene/日本語.scene'") == Names{ "Asset/Scene/日本語.scene" });
	// 語の途中、資産でないもの。
	assert(collect("MyAsset/Texture/a.png AssetDirectory: Asset").empty());
	// DLL の中の文字列 (NUL 終端)。
	assert(collect(std::string_view("\0Asset/Texture/a.png\0Asset/x", 28)) == Names{ "Asset/Texture/a.png" });
	// 無いものは、拡張子があるときだけ知らせる。
	Names missing;
	assert(collect("a: Asset/Model/none.fbx\nb: Asset/Prefab/template\n", &missing).empty());
	assert(missing == Names{ "Asset/Model/none.fbx" });

	const Names names = gameexport::CollectSiblingNames("mtllib level one.mtl\nmap_Kd C:\\art\\Wood Floor.PNG\nx/y/stone.jpg\0z.pngx");
	assert(names.contains("level one.mtl") && names.contains("Wood Floor.PNG") && names.contains("stone.jpg") && !names.contains("z.png"));
	assert(gameexport::Extension("a.b/c") == "" && gameexport::Extension("a/B.FBX") == ".fbx");
	assert(gameexport::EffectMentions(std::string_view("xT\0a\0.\0p\0n\0g\0", 13), "a.png") && !gameexport::EffectMentions(std::string_view("b\0.\0p\0n\0g\0", 10), "a.png"));
	// 出どころの記録: フォルダは中すべて、ファイルはそれだけ。大文字小文字は区別しない。
	const std::vector<std::string> recorded = { "Asset/Model/Basic/", "Asset/Texture/white.tga", "" };
	assert(gameexport::OriginRecorded("Asset/Model/basic/tree.obj", recorded) && gameexport::OriginRecorded("Asset/Texture/White.tga", recorded));
	assert(!gameexport::OriginRecorded("Asset/Model/Basic2/a.obj", recorded) && !gameexport::OriginRecorded("Asset/Texture/white.tga.png", recorded));
	assert(gameexport::NeedsOrigin(".fbx") && gameexport::NeedsOrigin(".wav") && !gameexport::NeedsOrigin(".scene") && !gameexport::NeedsOrigin(""));
	// 自分自身の exe は kernel32.dll を必要とする。PE でないものと途中で切れたものは空か一部で、読み過ぎない。
	std::ifstream file(argv[0], std::ios::binary);
	const std::string image((std::istreambuf_iterator<char>(file)), {});
	assert(gameexport::CollectImportedDlls(image).contains("kernel32.dll"));
	assert(gameexport::CollectImportedDlls("MZ not an executable").empty());
	for(size_t size = 0; size < image.size(); size += 509) gameexport::CollectImportedDlls(std::string_view(image).substr(0, size));
	std::puts("GameExportSmokeTest passed");
	return 0;
}
