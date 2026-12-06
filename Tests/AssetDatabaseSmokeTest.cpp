// =======================================================================
//
// AssetDatabaseSmokeTest.cpp
//
// ISSUE-053: GUID と .meta による AssetDatabase。
//   1. GUID の解決: .meta 自動生成 (論理パスから決定的)、GUID ⇔ パスの双方向、絶対パス / '\' / 大文字小文字
//   2. 移動・リネーム後も参照が保たれる: 資産と .meta が一緒に動き、GUID 参照の Scene は新しいパスへ解決し、
//      旧形式 (パス参照) の Scene も Move 前に GUID 形式へ移行される。メモリ上の旧パスも GUID を引ける
//   3. 旧形式からの移行: 書式を保ったテキスト移行 → GUID 参照 → 読み戻すと元のパス
//   + 複製 (新 GUID)、削除、GUID 衝突の修復、依存関係 (Packer) と Player の GUID 表 (.gepak)
//
// smoke: sources Source/GameApplication/Engine/Assets/AssetPack.cpp Source/GameApplication/Engine/Assets/AssetFileSystem.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetDependencies.cpp Source/GameApplication/Engine/Assets/AssetMeta.cpp
// smoke: sources Source/GameApplication/Engine/Assets/AssetReferences.cpp Source/GameApplication/Engine/Assets/AssetDatabase.cpp
//
// =======================================================================
#include "Assets/AssetDatabase.h"
#include "Assets/AssetDependencies.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <yaml-cpp/yaml.h>

namespace {

int failures = 0;

void Check(bool condition, const char* what){
	if(!condition){
		std::fprintf(stderr, "FAIL: %s\n", what);
		++failures;
	}
}

void WriteFile(const std::filesystem::path& path, const std::string& text){
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	file << text;
}

std::string ReadFile(const std::filesystem::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

bool Contains(const std::string& text, const std::string& part){ return text.find(part) != std::string::npos; }

// 旧形式 (ISSUE-053 以前のエディタが保存した形)。'\' 区切り・flow map・数値表記を含む。
const char* kLegacyScene =
	"SceneSettings:\n"
	"  Storage:\n"
	"    ExpectedEntities: 2\n"
	"Entities:\n"
	"  - Entity: 1\n"
	"    Components:\n"
	"      - Component: NameComponent\n"
	"        Name: Ground\n"
	"      - Component: TransformComponent\n"
	"        Position: {x: 0, y: -0.5, z: 0}\n"
	"        Rotation: [0, 0, 0, 1]\n"
	"      - Component: TextureComponent\n"
	"        FilePath: Asset\\Texture\\grass.jpg\n"
	"        UV_Slice_X: 0.02\n"
	"      - Component: ModelRendererComponent\n"
	"        FilePath: Asset\\Model\\cube.obj\n"
	"        isBlender: false\n"
	"        Animations:\n"
	"          Run: Asset/Model/Run Cycle.fbx\n"
	"  - Entity: 2\n"
	"    Components:\n"
	"      - Component: AudioComponent\n"
	"        FilePath: 'Asset/Audio/hit, loud.wav'\n"
	"        Volume: 1.0\n"
	"      - Component: NameComponent\n"
	"        Name: Asset/Texture/not-an-asset.png\n";

std::string Resolve(const std::string& text, const assets::AssetDatabase& database, const char* entityKey, int entityIndex, int componentIndex){
	YAML::Node root = YAML::Load(text);
	assets::ResolveAssetReferences(root["Entities"], database.GuidLookup());
	const YAML::Node component = root["Entities"][entityIndex]["Components"][componentIndex];
	return component[entityKey].IsScalar() ? component[entityKey].Scalar() : std::string{};
}

} // namespace

int main(){
	namespace fs = std::filesystem;
	const fs::path root = fs::temp_directory_path() / "GameEngineAssetDatabaseSmoke";
	std::error_code ec;
	fs::remove_all(root, ec);

	WriteFile(root / "Asset/Texture/grass.jpg", "jpg-bytes");
	WriteFile(root / "Asset/Model/cube.obj", "v 0 0 0\n");
	WriteFile(root / "Asset/Model/Run Cycle.fbx", "fbx");
	WriteFile(root / "Asset/Audio/hit, loud.wav", "RIFF");
	WriteFile(root / "Asset/Temp/Temp_Main.yaml", "Entities: []\n");      // 対象外
	WriteFile(root / "Asset/EngineConfig.yaml", "Window: {}\n");          // 対象外 (Asset 直下の設定)
	WriteFile(root / "Asset/Shader/a.cso", "dxbc");                        // 対象外 (拡張子)
	WriteFile(root / "Asset/Scene/Main.scene", kLegacyScene);

	// ---- 1. GUID の解決 -------------------------------------------------------
	assets::AssetDatabase database;
	database.AddRoot(root, true, "project");
	const assets::AssetRefreshReport first = database.Refresh(true);
	Check(first.assets == 5, "five importable assets (texture, 2 models, audio, scene)");
	Check(first.metasCreated == 5, ".meta created for each asset");
	Check(fs::exists(root / "Asset/Texture/grass.jpg.meta"), "grass.jpg.meta written next to the asset");
	Check(!fs::exists(root / "Asset/Temp/Temp_Main.yaml.meta"), "Asset/Temp is not imported");
	Check(!fs::exists(root / "Asset/EngineConfig.yaml.meta"), "Asset/*Config.yaml is not imported");
	Check(!fs::exists(root / "Asset/Shader/a.cso.meta"), "compiled shaders are not imported");

	const auto grassGuid = database.GuidForPath("Asset/Texture/grass.jpg");
	Check(grassGuid.has_value(), "GUID for a logical path");
	Check(grassGuid && *grassGuid == assets::AssetGuid::FromSeed("asset/texture/grass.jpg"), "generated GUID is derived from the logical path (same on every machine)");
	Check(database.GuidForPath("asset\\TEXTURE\\Grass.JPG") == grassGuid, "lookup ignores case and backslashes");
	Check(database.GuidForPath((root / "Asset" / "Texture" / "grass.jpg").string()) == grassGuid, "lookup accepts an absolute path under the root");
	Check(grassGuid && database.PathForGuid(*grassGuid) == std::string("Asset/Texture/grass.jpg"), "path for GUID");
	Check(!database.GuidForPath("Asset/Texture/missing.png").has_value(), "unknown path has no GUID");

	const auto meta = assets::ParseMeta(ReadFile(root / "Asset/Texture/grass.jpg.meta"));
	Check(meta && meta->importer == "Texture", ".meta records the importer");
	Check(meta && meta->settings.Find("sRGB") && meta->settings.Find("GenerateMips") && meta->settings.Find("Compression"), "texture import settings in .meta");
	Check(meta && grassGuid && meta->guid == *grassGuid, ".meta GUID matches the database");
	const auto modelMeta = assets::ParseMeta(ReadFile(root / "Asset/Model/cube.obj.meta"));
	Check(modelMeta && modelMeta->importer == "Model" && modelMeta->settings.GetFloat("Scale", 0) == 1.0f &&
		modelMeta->settings.GetString("UpAxis", "") == "Auto", "model import settings (scale, axis) in .meta");
	Check(assets::AssetGuid::Parse(grassGuid ? grassGuid->ToString() : "") == grassGuid, "GUID string round trip");
	Check(!assets::AssetGuid::Parse("xyz").has_value(), "bad GUID text is rejected");

	// 2 回目の Refresh は何も書かず、同じ GUID を返す。
	const std::string metaBefore = ReadFile(root / "Asset/Texture/grass.jpg.meta");
	const assets::AssetRefreshReport second = database.Refresh(true);
	Check(second.metasCreated == 0 && second.assets == 5, "second refresh writes nothing");
	Check(database.GuidForPath("Asset/Texture/grass.jpg") == grassGuid && ReadFile(root / "Asset/Texture/grass.jpg.meta") == metaBefore, "GUID stable across refresh");

	// ---- 3. 旧形式からの移行 --------------------------------------------------
	assets::ReferenceStats stats;
	const auto migrated = assets::MigrateSceneText(kLegacyScene, database.PathLookup(), &stats);
	Check(migrated.has_value(), "legacy scene migrates");
	const std::string migratedText = migrated.value_or("");
	Check(stats.converted == 4 && stats.skipped == 0, "four path references converted (texture, model, animation, audio)");
	Check(migratedText.rfind("FormatVersion: 2\n", 0) == 0, "FormatVersion 2 added at the top");
	Check(Contains(migratedText, "        FilePath: {guid: " + grassGuid.value_or(assets::AssetGuid{}).ToString() + ", path: Asset\\Texture\\grass.jpg}\n"),
		"texture reference becomes {guid, path} on the same line");
	Check(Contains(migratedText, "path: 'Asset/Audio/hit, loud.wav'}"), "quoted scalar keeps its quotes");
	Check(Contains(migratedText, "        Position: {x: 0, y: -0.5, z: 0}\n") && Contains(migratedText, "        UV_Slice_X: 0.02\n"),
		"other lines are byte-identical (formatting preserved)");
	Check(Contains(migratedText, "Name: Asset/Texture/not-an-asset.png"), "strings that are not known assets stay");
	Check(Contains(migratedText, "      - Component: NameComponent\n"), "component names untouched");
	{
		YAML::Node parsed = YAML::Load(migratedText);
		Check(assets::SceneDocumentVersion(parsed) == 2, "migrated document is version 2");
		Check(assets::IsAssetReference(parsed["Entities"][0]["Components"][2]["FilePath"]), "texture FilePath parses as an asset reference");
		const assets::ReferenceStats resolved = assets::ResolveAssetReferences(parsed["Entities"], database.GuidLookup());
		Check(resolved.resolved == 4 && resolved.unresolved == 0 && resolved.moved == 0, "all references resolve");
		Check(parsed["Entities"][0]["Components"][2]["FilePath"].Scalar() == "Asset\\Texture\\grass.jpg", "resolved path keeps the saved spelling");
		Check(parsed["Entities"][0]["Components"][3]["Animations"]["Run"].Scalar() == "Asset/Model/Run Cycle.fbx", "animation map value resolves");
		Check(parsed["Entities"][1]["Components"][0]["FilePath"].Scalar() == "Asset/Audio/hit, loud.wav", "audio path resolves");
	}
	// 既に移行済みのテキストは変化しない (2 回目の移行で参照は増えない)。
	{
		assets::ReferenceStats again;
		const auto twice = assets::MigrateSceneText(migratedText, database.PathLookup(), &again);
		Check(twice && *twice == migratedText && again.converted == 0, "migration is idempotent");
	}
	// Encode (エディタの保存経路) も同じ参照を作る。
	{
		YAML::Node legacy = YAML::Load(kLegacyScene);
		const assets::ReferenceStats encoded = assets::EncodeAssetReferences(legacy["Entities"], database.PathLookup());
		Check(encoded.converted == 4, "Encode converts the same four references");
		YAML::Emitter emitter;
		emitter << legacy;
		const std::string saved = emitter.c_str();
		Check(Contains(saved, "{guid: " + grassGuid.value_or(assets::AssetGuid{}).ToString()), "saved YAML uses flow-style GUID references");
		Check(!Contains(saved, "Component: {guid"), "component type names are not encoded");
	}
	// Scene 以外の YAML は移行しない。
	Check(!assets::MigrateSceneText("Window:\n  Width: 1280\n", database.PathLookup()).has_value(), "non-scene YAML is not migrated");

	// ---- 2. 移動・リネーム後も参照が保たれる ------------------------------------
	// (a) GUID 形式の Prefab と (b) 旧形式のままの Scene をディスクに置いてから動かす。
	WriteFile(root / "Asset/Prefab/Rock.prefab", *assets::MigrateSceneText(kLegacyScene, database.PathLookup()));
	database.Refresh(true);
	const auto cubeGuid = database.GuidForPath("Asset/Model/cube.obj");
	std::string error;
	Check(database.Move("Asset/Texture/grass.jpg", "Asset/Texture/Ground/grass_albedo.jpg", &error), "move texture into a new folder");
	Check(fs::exists(root / "Asset/Texture/Ground/grass_albedo.jpg") && fs::exists(root / "Asset/Texture/Ground/grass_albedo.jpg.meta"), "asset and .meta moved together");
	Check(!fs::exists(root / "Asset/Texture/grass.jpg.meta"), "old .meta is gone");
	Check(database.GuidForPath("Asset/Texture/Ground/grass_albedo.jpg") == grassGuid, "GUID kept by the move");
	Check(grassGuid && database.PathForGuid(*grassGuid) == std::string("Asset/Texture/Ground/grass_albedo.jpg"), "GUID resolves to the new path");
	Check(database.GuidForPath("Asset\\Texture\\grass.jpg") == grassGuid, "old path still finds the GUID during the session (in-memory components)");
	Check(Resolve(ReadFile(root / "Asset/Prefab/Rock.prefab"), database, "FilePath", 0, 2) == "Asset/Texture/Ground/grass_albedo.jpg",
		"GUID prefab resolves to the moved texture");
	const std::string sceneAfterMove = ReadFile(root / "Asset/Scene/Main.scene");
	Check(sceneAfterMove.rfind("FormatVersion: 2", 0) == 0, "legacy scene on disk was migrated before the move");
	Check(Resolve(sceneAfterMove, database, "FilePath", 0, 2) == "Asset/Texture/Ground/grass_albedo.jpg", "legacy scene resolves to the moved texture");

	Check(database.Rename("Asset/Model/cube.obj", "box.obj", &error), "rename model");
	Check(database.GuidForPath("Asset/Model/box.obj") == cubeGuid && fs::exists(root / "Asset/Model/box.obj.meta"), "rename keeps GUID and .meta");
	Check(Resolve(sceneAfterMove, database, "FilePath", 0, 3) == "Asset/Model/box.obj", "scene resolves to the renamed model");

	// フォルダごとの移動。
	Check(database.Move("Asset/Model", "Asset/Meshes", &error), "move a folder");
	Check(database.GuidForPath("Asset/Meshes/box.obj") == cubeGuid, "folder move updates contained assets");
	Check(Resolve(sceneAfterMove, database, "FilePath", 0, 3) == "Asset/Meshes/box.obj", "scene follows the folder move");
	Check(!database.Move("Asset/Meshes", "Asset/Meshes/Inner", &error), "cannot move a folder into itself");
	Check(!database.Move("Asset/Meshes/box.obj", "Asset/Audio/hit, loud.wav", &error), "cannot overwrite an existing asset");

	// 新しい Database (= 次回起動) でも同じ結果。
	{
		assets::AssetDatabase reopened;
		reopened.AddRoot(root, true, "project");
		reopened.Refresh(true);
		Check(reopened.GuidForPath("Asset/Texture/Ground/grass_albedo.jpg") == grassGuid, "moved GUID persists across restarts (.meta moved)");
		Check(Resolve(sceneAfterMove, reopened, "FilePath", 0, 3) == "Asset/Meshes/box.obj", "reference resolves after restart");
	}

	// ---- 複製・削除・衝突 -------------------------------------------------------
	const auto copy = database.Duplicate("Asset/Meshes/box.obj", &error);
	Check(copy == std::string("Asset/Meshes/box 1.obj"), "duplicate gets a numbered name");
	const auto copyGuid = copy ? database.GuidForPath(*copy) : std::nullopt;
	Check(copyGuid && copyGuid != cubeGuid, "duplicate has a new GUID");
	Check(fs::exists(root / "Asset/Meshes/box 1.obj.meta"), "duplicate has its own .meta");
	Check(database.Delete("Asset/Meshes/box 1.obj", &error), "delete");
	Check(!fs::exists(root / "Asset/Meshes/box 1.obj") && !fs::exists(root / "Asset/Meshes/box 1.obj.meta"), "delete removes the asset and its .meta");
	Check(copyGuid && !database.PathForGuid(*copyGuid), "deleted GUID no longer resolves");

	// Explorer で .meta ごとコピーした (GUID 重複) → Refresh で新しい GUID に直す。
	fs::copy_file(root / "Asset/Meshes/box.obj", root / "Asset/Meshes/box copy.obj", ec);
	fs::copy_file(root / "Asset/Meshes/box.obj.meta", root / "Asset/Meshes/box copy.obj.meta", ec);
	const assets::AssetRefreshReport conflict = database.Refresh(true);
	Check(conflict.guidConflictsFixed == 1, "duplicate GUID detected and fixed");
	Check(database.GuidForPath("Asset/Meshes/box.obj") == cubeGuid, "original keeps its GUID");
	Check(database.GuidForPath("Asset/Meshes/box copy.obj") != cubeGuid, "copy gets a new GUID");

	// 検索 / フィルター。
	Check(database.Search({ "grass", "", "" }).size() == 1, "search by name");
	Check(database.Search({ "", "Model", "" }).size() == 3, "filter by importer (box, box copy, Run Cycle)");
	Check(database.Search({ "", "", "Asset/Meshes" }).size() == 3, "filter by folder");

	// Import 設定の保存。
	{
		assets::TextureImportSettings texture;
		texture.sRGB = true;
		texture.generateMips = true;
		assets::ImportSettings settings;
		texture.WriteTo(settings);
		Check(grassGuid && database.SaveImportSettings(*grassGuid, settings, &error), "save import settings");
		const auto saved = assets::ParseMeta(ReadFile(root / "Asset/Texture/Ground/grass_albedo.jpg.meta"));
		Check(saved && assets::TextureImportSettings::From(saved->settings).sRGB && saved->guid == *grassGuid, "import settings written to .meta, GUID unchanged");
	}

	// ---- 依存関係 (Packer) と Player の GUID 表 ---------------------------------
	{
		assets::ReferenceStats dependencyStats;
		const auto references = assets::CollectYamlReferences(sceneAfterMove, nullptr, database.GuidLookup(), &dependencyStats);
		Check(std::find(references.begin(), references.end(), "Asset/Texture/Ground/grass_albedo.jpg") != references.end(), "dependency follows the GUID to the moved file");
		Check(std::find(references.begin(), references.end(), "Asset/Meshes/box.obj") != references.end(), "dependency for the renamed model");
		Check(std::find(references.begin(), references.end(), "Asset\\Texture\\grass.jpg") == references.end(), "stale path hint is not a dependency");
		Check(dependencyStats.resolved == 4 && dependencyStats.unresolved == 0, "all dependencies resolved through GUIDs");

		assets::AssetPackWriter writer;
		auto bytes = [](const std::string& text){ std::vector<std::byte> b(text.size()); std::memcpy(b.data(), text.data(), text.size()); return b; };
		writer.Add("Asset/Texture/Ground/grass_albedo.jpg", bytes(ReadFile(root / "Asset/Texture/Ground/grass_albedo.jpg")));
		writer.Add("Asset/Texture/Ground/grass_albedo.jpg.meta", bytes(ReadFile(root / "Asset/Texture/Ground/grass_albedo.jpg.meta")));
		const fs::path packFile = root / "test.gepak";
		Check(writer.Write(packFile, &error), "write pack with .meta");
		assets::AssetFileSystem files;
		files.Mount(assets::PackAssetSource::Open(packFile, &error));
		files.Mount(std::make_unique<assets::DirectoryAssetSource>(root));
		assets::AssetGuidIndex index;
		Check(index.BuildFrom(files) >= 4, "GUID index from pack + directory .meta files");
		Check(grassGuid && index.Find(*grassGuid) == std::string("Asset/Texture/Ground/grass_albedo.jpg"), "player resolves GUID through the pack .meta");
		YAML::Node scene = YAML::Load(sceneAfterMove);
		assets::ResolveAssetReferences(scene["Entities"], index.Resolver());
		Check(scene["Entities"][0]["Components"][3]["FilePath"].Scalar() == "Asset/Meshes/box.obj", "player resolves the renamed model from directory .meta");
		// GUID 表が無くても保存時のパスで読める (劣化動作)。
		YAML::Node noIndex = YAML::Load(sceneAfterMove);
		const assets::ReferenceStats fallback = assets::ResolveAssetReferences(noIndex["Entities"], {});
		Check(noIndex["Entities"][0]["Components"][2]["FilePath"].Scalar() == "Asset\\Texture\\grass.jpg" && fallback.unresolved == 4, "unknown GUID falls back to the saved path");
	}

	fs::remove_all(root, ec);
	if(failures == 0) std::printf("AssetDatabaseSmokeTest: all checks passed\n");
	return failures == 0 ? 0 : 1;
}
