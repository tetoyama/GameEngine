// =======================================================================
//
// AssetPackerMain.cpp  (CMake: GameEngineAssetPacker)
//
// Project の Scene が参照する資産だけを集めて .gepak を作る。
//
//   GameEngineAssetPacker --project <ProjectRoot> [--engine-root <dir>] --out <file.gepak>
//                         [--scene <path>]... [--include <path>]... [--shaders <dir>]
//                         [--list <file.txt>] [--strict]
//   GameEngineAssetPacker --import --project <ProjectRoot> [--engine-root <dir>] [--migrate]
//
// 収集規則 (pack):
//   1. Project.geproject と StartScene (+ --scene, --include)
//   2. Scene / Prefab / YAML の GUID 参照 {guid, path} を AssetDatabase で今のパスへ解決 (ISSUE-053)。
//      旧形式 (パス文字列) は資産拡張子で終わるスカラーを参照とみなす (再帰)
//   3. OBJ の mtllib と MTL の map_* (OBJ と同じディレクトリ基準)
//   解決は Project Root → Engine Root の順 (Engine の ResolveAssetFsPath と同じ)。
//   格納パスは解決した論理パス ("Asset/Texture/grass.jpg")。各資産の .meta も隣に入れる
//   (Player が GUID → パス表を作る)。
//   --shaders <dir> を付けると <dir> 直下の Shader を "Engine/Shader/Portable/<name>" へ入れる (Web 配布用)。
//
// --import: Project Root (と Engine Root) の資産に .meta を生成する (エディタ起動時と同じ)。
//   --migrate を付けると Project Root の旧形式 Scene / Prefab を GUID 形式へ書き換える (書式は保つ)。
//
// Exit: 0 = 成功, 1 = 書き込み失敗 / --strict で参照欠落, 2 = 引数エラー
//
// =======================================================================
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDependencies.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"
#include "Project/ProjectManifest.h"

namespace {

std::filesystem::path FromUtf8(const std::string& text){ return std::filesystem::path(std::u8string(text.begin(), text.end())); }
std::string Utf8(const std::filesystem::path& path){ const auto t = path.u8string(); return std::string(t.begin(), t.end()); }

int Usage(const char* message){
	std::fprintf(stderr, "error: %s\n"
		"usage: GameEngineAssetPacker --project <root> [--engine-root <dir>] --out <file.gepak>\n"
		"       [--scene <path>]... [--include <path>]... [--shaders <dir>] [--list <file.txt>] [--strict]\n"
		"       GameEngineAssetPacker --import --project <root> [--engine-root <dir>] [--migrate]\n", message);
	return 2;
}

int Import(const std::filesystem::path& projectRoot, const std::filesystem::path& engineRoot, bool migrate){
	assets::AssetDatabase database;
	database.AddRoot(projectRoot, true, "project");
	database.AddRoot(engineRoot, true, "engine");
	const assets::AssetRefreshReport report = database.Refresh(true);
	std::printf("[import] %s: %zu assets, %zu .meta created, %zu GUID conflicts fixed, %zu orphan .meta, %zu shadowed\n",
		Utf8(projectRoot).c_str(), report.assets, report.metasCreated, report.guidConflictsFixed, report.orphanMetas, report.shadowed);
	for(const auto& message : report.messages) std::fprintf(stderr, "[import] %s\n", message.c_str());
	if(migrate){
		std::vector<std::string> changed;
		database.MigrateLegacyDocuments(size_t{ 0 }, &changed);
		for(const auto& file : changed) std::printf("[import] migrated %s\n", file.c_str());
		std::printf("[import] %zu scene/prefab files migrated to FormatVersion %d\n", changed.size(), assets::kSceneFormatVersion);
	}
	return 0;
}

} // namespace

int main(int argc, char** argv){
	std::filesystem::path projectRoot, engineRoot, output, listPath, shaderDirectory;
	std::vector<std::string> roots;
	bool strict = false, import = false, migrate = false;
	for(int i = 1; i < argc; ++i){
		const std::string option = argv[i];
		auto value = [&]() -> std::string { return i + 1 < argc ? std::string(argv[++i]) : std::string{}; };
		if(option == "--project") projectRoot = FromUtf8(value());
		else if(option == "--engine-root") engineRoot = FromUtf8(value());
		else if(option == "--out") output = FromUtf8(value());
		else if(option == "--scene" || option == "--include") roots.push_back(value());
		else if(option == "--list") listPath = FromUtf8(value());
		else if(option == "--shaders") shaderDirectory = FromUtf8(value());
		else if(option == "--strict") strict = true;
		else if(option == "--import") import = true;
		else if(option == "--migrate") migrate = true;
		else return Usage(("unknown option " + option).c_str());
	}
	if(engineRoot.empty()) engineRoot = std::filesystem::current_path();
	if(import){
		if(projectRoot.empty()) return Usage("--import needs --project");
		return Import(std::filesystem::absolute(projectRoot), std::filesystem::absolute(engineRoot), migrate);
	}
	if(projectRoot.empty() || output.empty()) return Usage("--project and --out are required");

	std::string error;
	auto manifest = project::LoadManifest(project::ManifestPathFor(projectRoot), &error);
	if(!manifest) return Usage(error.c_str());

	assets::DirectoryAssetSource projectSource(projectRoot), engineSource(engineRoot);
	// GUID 参照の解決用 (.meta は書かない)。
	assets::AssetDatabase database;
	database.AddRoot(std::filesystem::absolute(projectRoot), false, "project");
	database.AddRoot(std::filesystem::absolute(engineRoot), false, "engine");
	database.Refresh(false);
	const assets::GuidToPath resolveGuid = database.GuidLookup();
	size_t guidReferences = 0, unresolvedGuids = 0;
	assets::AssetPackWriter writer;
	std::deque<std::string> queue;
	std::set<std::string> seen, missing;
	std::vector<std::string> listing;

	auto enqueue = [&](const std::string& path){
		const std::string key = assets::AssetLookupKey(path);
		if(key.empty() || key.find("..") != std::string::npos) return;
		if(seen.insert(key).second) queue.push_back(path);
	};
	enqueue(project::kManifestFileName);
	if(!manifest->startScene.empty()) enqueue(manifest->startScene);
	for(const auto& root : roots) enqueue(root);
	// 入力 Action (Asset/Input/*.inputactions) は Scene から参照されないので、Project にあれば常に入れる。
	{
		std::error_code inputError;
		for(const auto& entry : std::filesystem::directory_iterator(projectRoot / "Asset" / "Input", inputError)){
			if(!entry.is_regular_file() || entry.path().extension() != ".inputactions") continue;
			enqueue("Asset/Input/" + Utf8(entry.path().filename()));
		}
	}
	// Audio Mixer (Asset/Audio/*.audiomixer、ISSUE-061) も Scene から参照されないので常に入れる。
	{
		std::error_code mixerError;
		for(const auto& entry : std::filesystem::directory_iterator(projectRoot / "Asset" / "Audio", mixerError)){
			if(!entry.is_regular_file() || entry.path().extension() != ".audiomixer") continue;
			enqueue("Asset/Audio/" + Utf8(entry.path().filename()));
		}
	}

	uint64_t fromProject = 0, fromEngine = 0;
	while(!queue.empty()){
		const std::string path = queue.front();
		queue.pop_front();
		std::optional<assets::AssetBlob> blob = projectSource.Read(path);
		const char* origin = "project";
		if(!blob){ blob = engineSource.Read(path); origin = "engine"; }
		if(!blob){
			missing.insert(path);
			std::fprintf(stderr, "[pack] missing: %s\n", path.c_str());
			continue;
		}
		(std::string(origin) == "project" ? fromProject : fromEngine) += blob->Size();
		const auto bytes = blob->Bytes();
		const std::string extension = assets::AssetExtension(path);
		std::vector<std::string> references;
		if(assets::IsYamlAssetExtension(extension) || path == project::kManifestFileName){
			std::string parseError;
			assets::ReferenceStats stats;
			references = assets::CollectYamlReferences(blob->Text(), &parseError, resolveGuid, &stats);
			if(!parseError.empty()) std::fprintf(stderr, "[pack] warning: YAML parse failed (%s): %s\n", path.c_str(), parseError.c_str());
			guidReferences += stats.resolved;
			unresolvedGuids += stats.unresolved;
			for(const auto& guid : stats.unresolvedGuids) std::fprintf(stderr, "[pack] warning: unknown asset GUID %s in %s (using the saved path)\n", guid.c_str(), path.c_str());
		} else if(extension == ".obj" || extension == ".mtl"){
			references = assets::CollectObjReferences(blob->Text(), path);
		} else if(extension == ".efkefc"){
			references = assets::CollectEffekseerReferences(bytes.data(), bytes.size(), path);
		}
		for(const auto& reference : references) enqueue(reference);
		writer.Add(path, std::vector<std::byte>(bytes.begin(), bytes.end()));
		listing.push_back(assets::NormalizeAssetPath(path) + "\t" + std::to_string(bytes.size()) + "\t" + origin);
		// 資産の .meta (GUID / Import 設定) も入れる。Player は .meta から GUID → パス表を作る。
		if(!assets::IsMetaPath(path)){
			const std::string metaPath = assets::MetaPathFor(assets::NormalizeAssetPath(path));
			std::optional<assets::AssetBlob> meta = std::string(origin) == "project" ? projectSource.Read(metaPath) : engineSource.Read(metaPath);
			if(meta && seen.insert(assets::AssetLookupKey(metaPath)).second){
				const auto metaBytes = meta->Bytes();
				writer.Add(metaPath, std::vector<std::byte>(metaBytes.begin(), metaBytes.end()));
				listing.push_back(metaPath + "\t" + std::to_string(metaBytes.size()) + "\t" + origin);
			}
		}
	}

	// Engine Shader (Web では実行ファイル横のディレクトリが無いので Pack に入れる)。
	if(!shaderDirectory.empty()){
		std::error_code ec;
		for(const auto& entry : std::filesystem::directory_iterator(shaderDirectory, ec)){
			if(!entry.is_regular_file()) continue;
			std::ifstream file(entry.path(), std::ios::binary);
			std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			std::vector<std::byte> bytes(data.size());
			std::memcpy(bytes.data(), data.data(), data.size());
			const std::string name = "Engine/Shader/Portable/" + Utf8(entry.path().filename());
			listing.push_back(name + "\t" + std::to_string(bytes.size()) + "\tshader");
			writer.Add(name, std::move(bytes));
		}
	}

	if(!writer.Write(output, &error)){
		std::fprintf(stderr, "[pack] error: %s\n", error.c_str());
		return 1;
	}
	// 書いたものを読み直して CRC を検証する。
	assets::AssetPackReader verify;
	if(!verify.Open(output, &error) || !verify.Verify(&error)){
		std::fprintf(stderr, "[pack] error: verification failed: %s\n", error.c_str());
		return 1;
	}
	if(!listPath.empty()){
		std::ofstream list(listPath, std::ios::binary | std::ios::trunc);
		for(const auto& line : listing) list << line << "\n";
	}
	const uint64_t packSize = std::filesystem::file_size(output);
	std::printf("[pack] %s: %zu entries, payload %llu bytes (project %llu, engine %llu), file %llu bytes, missing %zu, GUID references %zu (unresolved %zu)\n",
		Utf8(output).c_str(), writer.Count(), static_cast<unsigned long long>(writer.PayloadBytes()),
		static_cast<unsigned long long>(fromProject), static_cast<unsigned long long>(fromEngine),
		static_cast<unsigned long long>(packSize), missing.size(), guidReferences, unresolvedGuids);
	return strict && !missing.empty() ? 1 : 0;
}
