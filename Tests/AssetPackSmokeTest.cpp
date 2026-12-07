// =======================================================================
//
// AssetPackSmokeTest.cpp
//
// .gepak (Engine/Assets/AssetPack.h) と Asset Access Layer の往復確認。
//   - 書き込み → 読み込み → CRC 検証
//   - 大文字小文字 / '\' 区切りを無視した検索 (Scene の "Asset\Model\Cube.obj")
//   - 重複パスの拒否、壊れたファイルの拒否
//   - Scene YAML / OBJ からの参照収集
//
// smoke: sources Source/GameApplication/Engine/Assets/AssetPack.cpp Source/GameApplication/Engine/Assets/AssetFileSystem.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetDependencies.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetReferences.cpp Source/GameApplication/Engine/Assets/AssetMeta.cpp
//
// =======================================================================
#include "Assets/AssetDependencies.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool condition, const char* what){
	if(!condition){
		std::fprintf(stderr, "FAIL: %s\n", what);
		++failures;
	}
}

std::vector<std::byte> Bytes(const std::string& text){
	std::vector<std::byte> bytes(text.size());
	std::memcpy(bytes.data(), text.data(), text.size());
	return bytes;
}

bool Contains(const std::vector<std::string>& list, const std::string& value){
	return std::find(list.begin(), list.end(), value) != list.end();
}

} // namespace

int main(){
	const std::filesystem::path directory = std::filesystem::temp_directory_path() / "GameEngineAssetPackSmokeTest";
	std::filesystem::remove_all(directory);
	std::filesystem::create_directories(directory);
	const std::filesystem::path packPath = directory / "test.gepak";

	// ---- normalization
	Check(assets::NormalizeAssetPath("Asset\\Model\\Cube.obj") == "Asset/Model/Cube.obj", "normalize backslashes");
	Check(assets::NormalizeAssetPath("./Asset//Texture/./a.png") == "Asset/Texture/a.png", "normalize dot segments");
	Check(assets::AssetLookupKey("Asset\\Model\\Cube.OBJ") == "asset/model/cube.obj", "lookup key lowercases");
	Check(assets::AssetExtension("Asset\\Model\\Cube.OBJ") == ".obj", "extension lowercases");
	Check(assets::Crc32(Bytes("123456789")) == 0xCBF43926u, "crc32 check value");

	// ---- write / read
	{
		assets::AssetPackWriter writer;
		Check(writer.Add("Project.geproject", Bytes("FormatVersion: 1\nStartScene: Asset/Scene/Main.scene\n")), "add manifest");
		Check(writer.Add("Asset/Model/cube.obj", Bytes("v 0 0 0\n")), "add model");
		Check(writer.Add("Asset/Texture/empty.bin", {}), "add empty entry");
		Check(!writer.Add("asset\\model\\CUBE.obj", Bytes("dup")), "duplicate path rejected");
		std::string error;
		Check(writer.Write(packPath, &error), "write pack");
	}
	{
		assets::AssetPackReader reader;
		std::string error;
		Check(reader.Open(packPath, &error), "open pack");
		Check(reader.Verify(&error), "crc verify");
		Check(reader.Entries().size() == 3, "entry count");
		auto view = reader.View("ASSET\\Model\\Cube.obj");
		Check(view.has_value() && view->size() == 8 && std::memcmp(view->data(), "v 0 0 0\n", 8) == 0, "case-insensitive lookup returns content");
		Check(reader.Find("Asset/Model/missing.obj") == nullptr, "missing entry");
		for(const auto& entry : reader.Entries()) Check(entry.offset % 16 == 0, "16-byte aligned entries");

		auto source = assets::PackAssetSource::Open(packPath, &error);
		Check(source != nullptr, "pack source");
		assets::AssetFileSystem files;
		files.Mount(std::move(source));
		Check(files.Exists("asset/model/cube.obj"), "file system exists through pack");
		auto blob = files.Read("Asset/Texture/empty.bin");
		Check(blob.has_value() && blob->Size() == 0, "empty entry readable");
	}

	// ---- corruption is rejected
	{
		std::fstream file(packPath, std::ios::in | std::ios::out | std::ios::binary);
		file.seekp(0);
		file.write("XXXX", 4);
	}
	{
		assets::AssetPackReader reader;
		std::string error;
		Check(!reader.Open(packPath, &error), "bad magic rejected");
	}

	// ---- directory source fallback order (project before engine)
	{
		std::filesystem::create_directories(directory / "project" / "Asset");
		std::filesystem::create_directories(directory / "engine" / "Asset");
		std::ofstream(directory / "project" / "Asset" / "a.txt") << "project";
		std::ofstream(directory / "engine" / "Asset" / "a.txt") << "engine";
		std::ofstream(directory / "engine" / "Asset" / "b.txt") << "engine-only";
		assets::AssetFileSystem files;
		files.Mount(std::make_unique<assets::DirectoryAssetSource>(directory / "project"));
		files.Mount(std::make_unique<assets::DirectoryAssetSource>(directory / "engine"));
		auto a = files.Read("Asset\\a.txt");
		auto b = files.Read("Asset/B.TXT");
		Check(a && a->Text() == "project", "project wins over engine");
		Check(b && b->Text() == "engine-only", "engine fallback (case-insensitive)");
		Check(!files.Read("Asset/../secret.txt"), "parent traversal rejected");
	}

	// ---- reference collection
	{
		const std::string scene =
			"Entities:\n"
			"  - Entity: 1\n"
			"    Components:\n"
			"      - Component: TextureComponent\n"
			"        FilePath: Asset\\Texture\\grass.jpg\n"
			"      - Component: ModelRendererComponent\n"
			"        FilePath: Asset\\Model\\cube.obj\n"
			"        Name: not-an-asset\n";
		std::string error;
		const auto references = assets::CollectYamlReferences(scene, &error);
		Check(error.empty(), "scene parses");
		Check(references.size() == 2 && Contains(references, "Asset\\Texture\\grass.jpg") && Contains(references, "Asset\\Model\\cube.obj"), "scene references");
		const auto obj = assets::CollectObjReferences("mtllib cube.mtl\nv 0 0 0\n", "Asset\\Model\\cube.obj");
		Check(obj.size() == 1 && obj[0] == "Asset/Model/cube.mtl", "obj mtllib reference");
	}

	std::filesystem::remove_all(directory);
	if(failures){
		std::fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	std::printf("AssetPackSmokeTest: all checks passed\n");
	return 0;
}
