// =======================================================================
//
// GameExporter.cpp
//
// =======================================================================
#include "GameExporter.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <thread>

#include <windows.h>

#include "Backends/yaml-cpp/yaml.h"
#include "Build/BackgroundJob.h"
#include "Build/ScriptLocation.h"
#include "Export/ExportReferences.h"
#include "Module/ModuleRegistry.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/System/Render/MaterialGraph/MaterialGraphRuntime.h"
#include "Scene/System/Render/PostGraph/PostGraphExport.h"

namespace fs = std::filesystem;

namespace gameexport {
namespace {

constexpr const char* kMarker = "export.yaml";
constexpr const char* kOrigins = "ASSET_ORIGINS.yaml";

// Scene などから参照されていなくても Engine 自身が読むもの。
constexpr const char* kEngineAssets[] = {
	"Asset/Font/NotoSansJP-Regular.ttf", "Asset/Audio/Default.audiomixer",
	"Asset/Texture/Surface/Grid.png", "Asset/Model/Basic/block.obj",
	"Asset/Texture/white.tga", "Asset/Model/cube.obj", "Asset/EngineConfig.yaml", "Asset/ApplicationConfig.yaml",
};

std::string ReadAll(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), {});
}

bool Exists(const fs::path& path){
	std::error_code ec;
	return fs::is_regular_file(path, ec);
}

bool IsTextAsset(const std::string& extension){
	static const std::set<std::string> kText = { ".scene", ".prefab", ".yaml", ".yml", ".json", ".inputactions", ".audiomixer", ".mat", ".material", ".matgraph",
		".geproject", ".txt", ".csv", ".mtl", ".gltf" };
	return kText.contains(extension);
}
// 種類の一覧に無くても、中身が文字なら参照を探す (.animator など、後から増える形式を漏らさない)。
bool LooksLikeText(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	char head[4096];
	file.read(head, sizeof(head));
	const std::streamsize size = file.gcount();
	return size > 0 && std::find(head, head + size, '\0') == head + size;
}
bool ImageHasCompanions(const std::string& extension){
	return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".dds" || extension == ".bmp";
}
bool IsModel(const std::string& extension){
	static const std::set<std::string> kModel = { ".fbx", ".obj", ".mtl", ".gltf", ".pmx", ".x", ".dae" };
	return kModel.contains(extension);
}

std::string FileName(std::string name){
	for(char& c : name) if(static_cast<unsigned char>(c) < 0x20 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) c = '_';
	while(!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
	return name.empty() ? "Game" : name;
}

// .ico を実行ファイルのアイコン (IDI_ICON1 = 101) にする。
bool ReplaceIcon(const fs::path& executable, const fs::path& icon, std::string* error){
#pragma pack(push, 2)
	struct Header { WORD reserved, type, count; };
	struct Entry { BYTE width, height, colors, reserved; WORD planes, bits; DWORD size, offset; };
	struct GroupEntry { BYTE width, height, colors, reserved; WORD planes, bits; DWORD size; WORD id; };
#pragma pack(pop)
	const std::string data = ReadAll(icon);
	Header header{};
	if(data.size() >= sizeof(header)) std::memcpy(&header, data.data(), sizeof(header));
	if(header.type != 1 || header.count == 0 || header.count > 64 || data.size() < sizeof(header) + header.count * sizeof(Entry)){
		*error = "not an .ico file: " + project::PathToUtf8(icon);
		return false;
	}
	HANDLE update = BeginUpdateResourceW(executable.c_str(), FALSE);
	if(!update){
		*error = "BeginUpdateResource failed (" + std::to_string(GetLastError()) + ")";
		return false;
	}
	const WORD language = MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT); // Resource.rc と同じ言語でないと置き換わらない
	std::string group(sizeof(Header) + header.count * sizeof(GroupEntry), '\0');
	std::memcpy(group.data(), &header, sizeof(header));
	bool ok = true;
	for(WORD i = 0; i < header.count && ok; ++i){
		Entry entry{};
		std::memcpy(&entry, data.data() + sizeof(header) + i * sizeof(Entry), sizeof(entry));
		if(static_cast<uint64_t>(entry.offset) + entry.size > data.size()){
			ok = false;
			break;
		}
		const GroupEntry groupEntry{ entry.width, entry.height, entry.colors, entry.reserved, entry.planes, entry.bits, entry.size, static_cast<WORD>(i + 1) };
		std::memcpy(group.data() + sizeof(Header) + i * sizeof(GroupEntry), &groupEntry, sizeof(groupEntry));
		ok = UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(i + 1), language, const_cast<char*>(data.data()) + entry.offset, entry.size);
	}
	ok = ok && UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(101), language, group.data(), static_cast<DWORD>(group.size()));
	if(!EndUpdateResourceW(update, !ok) || !ok){
		*error = "writing the icon failed: " + project::PathToUtf8(icon);
		return false;
	}
	return true;
}

class Exporter {
public:
	Exporter(const Options& options, const Log& log)
		: m_options(options), m_log(log), m_engine(project::EngineRoot()), m_project(project::ProjectRoot()), m_manifest(project::ActiveManifest()){}

	Result Run(){
		if(!Prepare() || (m_options.build && !Build()) || !CheckBinaries() || !CopyBinaries() || !CopyProject() || !CopyEngineAssets() || !BuildPostShaders() ||
			!CopyModules() || !CheckImports() || !Finish()){
			std::error_code ec;
			if(!m_stage.empty()) fs::remove_all(m_stage, ec);
			m_result.ok = false;
			return m_result;
		}
		m_result.ok = !m_options.check || Check();
		return m_result;
	}

private:
	bool Fail(std::string message){
		m_result.error = std::move(message);
		return false;
	}
	void Warn(const std::string& message){
		m_result.warnings.push_back(message);
		m_log("warning: " + message);
	}
	static std::string U(const fs::path& path){ return project::PathToUtf8(path); }

	bool Copy(const fs::path& from, const fs::path& relative){
		const fs::path to = m_stage / relative;
		std::error_code ec;
		fs::create_directories(to.parent_path(), ec);
		if(!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) return Fail("cannot copy " + U(from) + " to " + U(to) + ": " + ec.message());
		// 元が読み取り専用 (Perforce など) でも、次の書き出しで消せるように。
		fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, ec);
		return true;
	}

	bool Prepare(){
		if(!project::HasProject()) return Fail("open a project first (--project <dir>)");
		if(m_options.output.empty() || !m_options.output.is_absolute()) return Fail("the output folder must be an absolute path");
		if(m_options.configuration != "Release" && m_options.configuration != "Debug") return Fail("the configuration must be Release or Debug");
		m_output = m_options.output.lexically_normal();
		if(m_output.filename().empty()) m_output = m_output.parent_path();
		if(!m_output.has_relative_path()) return Fail("the output folder must not be a drive root");
		auto inside = [](const fs::path& path, const fs::path& root){
			const fs::path relative = path.lexically_relative(root.lexically_normal());
			return !relative.empty() && *relative.begin() != L"..";
		};
		// 書き出し先が入力の中にあると、次の書き出しが自分自身をコピーする。逆に入力を含むと消してしまう。
		if(inside(m_output, m_project / project::PathFromEngineString(m_manifest.assetDirectory)) || inside(m_output, m_engine / "Asset") ||
			inside(m_output, m_engine / "Source") || inside(m_project, m_output) || inside(m_engine, m_output)){
			return Fail("the output folder must be outside the project's asset folder and must not contain the project or the engine: " + U(m_output));
		}
		std::error_code ec;
		if(fs::exists(m_output, ec) && !fs::is_empty(m_output, ec) && !Exists(m_output / "GameData" / kMarker)){
			return Fail("the output folder is not empty and is not an earlier export: " + U(m_output));
		}
		if(m_manifest.startScene.empty() || !Exists(project::ResolveProjectPath(m_manifest.startScene))){
			return Fail("the start scene does not exist: '" + m_manifest.startScene + "' (StartScene in Project.geproject)");
		}
		m_name = FileName(m_manifest.name);
		m_stage = m_output;
		m_stage += L".partial";
		fs::remove_all(m_stage, ec);
		fs::create_directories(m_stage, ec);
		if(ec) return Fail("cannot create " + U(m_stage) + ": " + ec.message());
		m_binaries = m_engine / "GameEngine" / "x64" / m_options.configuration;
		const bool release = m_options.configuration == "Release";
		if(!scriptbuild::ProjectScriptRoot().empty()) m_script = scriptbuild::ProjectScriptOutput(release ? L"Export" : L"Debug") / "Script.dll";
		else m_script = release ? m_binaries / "ExportScript" / "Script.dll" : m_engine / "Script" / "Bin" / "Debug" / "Script.dll";
		return true;
	}

	bool Build(){
		if(m_options.configuration != "Release") return true; // Debug は起動中の Editor が使っているので、今あるものを使う
		std::string error;
		const fs::path msbuild = jobs::FindMSBuild(&error);
		if(msbuild.empty()) return Fail("cannot build the Release engine: " + error);
		const std::wstring common = L" /p:Configuration=Release /p:Platform=x64 \"/p:SolutionDir=" + m_engine.wstring() + L"\\\\\" /nologo /v:minimal";
		m_log("building the engine (Release; the first build takes several minutes)");
		int code = jobs::RunProcess(jobs::Quote(msbuild) + L" " + jobs::Quote(m_engine / "GameEngine.vcxproj") + common + L" /m", m_engine, m_log, &error);
		if(code != 0) return Fail(error.empty() ? "building the engine failed (exit " + std::to_string(code) + ")" : error);
		m_log("building the scripts (Release)");
		code = jobs::RunProcess(jobs::Quote(msbuild) + L" " + jobs::Quote(m_engine / "Script" / "Script.vcxproj") + common + (scriptbuild::ProjectScriptRoot().empty()
			? L" \"/p:OutDir=" + m_script.parent_path().wstring() + L"\\\\\""
			: scriptbuild::ProjectBuildArguments(L"Release", L"Export")), m_engine, m_log, &error);
		if(code != 0) return Fail(error.empty() ? "building the scripts failed (exit " + std::to_string(code) + ")" : error);
		return true;
	}

	bool CheckBinaries(){
		if(!Exists(m_binaries / "GameEngine.exe")) return Fail("not built: " + U(m_binaries / "GameEngine.exe"));
		if(!Exists(m_script)) return Fail("not built: " + U(m_script));
		if(!scriptbuild::BuiltForEngine(m_script, m_binaries / "GameEngine.exe")) return Fail("built for another build of the engine (build the scripts again): " + U(m_script));
		if(m_options.configuration == "Debug") Warn("this is a Debug export: it is slow and needs Visual Studio's debug runtime. Export Release to distribute");
		return true;
	}

	bool CopyBinaries(){
		m_log("copying the engine");
		const fs::path executable = project::PathFromEngineString(m_name + ".exe");
		if(!Copy(m_binaries / "GameEngine.exe", executable)) return false;
		if(!m_manifest.game.icon.empty()){
			std::string error;
			if(!ReplaceIcon(m_stage / executable, project::ResolveProjectPath(m_manifest.game.icon), &error)) return Fail(error);
		}
		m_result.executable = m_output / executable;

		const bool llama = std::any_of(m_manifest.modules.begin(), m_manifest.modules.end(),
			[](const project::ModuleReference& reference){ return reference.id == "engine.llm.llama" && reference.enabled; });
		std::error_code ec;
		for(const auto& entry : fs::directory_iterator(m_binaries, ec)){
			const std::string name = LowerAscii(U(entry.path().filename()));
			if(!entry.is_regular_file() || Extension(name) != ".dll") continue;
			if(!llama && (name.starts_with("ggml") || name.starts_with("llama"))) continue;
			if(!Copy(entry.path(), entry.path().filename())) return false;
		}
		if(!Copy(m_script, fs::path("Script") / "Script.dll")) return false;
		if(m_options.configuration == "Release" && !CopyRuntime()) return false;

		// Steamworks の再頒布可能 DLL は Engine に含めない。使うゲームが Project に置く。
		const fs::path steam = m_project / "steam_api64.dll";
		if(Exists(steam)){
			if(!Copy(steam, steam.filename())) return false;
		} else if(m_manifest.game.steamAppId != 0){
			Warn("SteamAppId is set but steam_api64.dll is not in the project folder; the game will run without Steam");
		}
		for(const char* license : { "LICENSE", "NOTICE", "THIRD_PARTY_NOTICES.md" }){
			if(Exists(m_engine / license) && !Copy(m_engine / license, fs::path("Licenses") / license)) return false;
		}
		return true;
	}

	// VC++ ランタイムを実行ファイルの隣に置く (プレイヤーに再頒布可能パッケージのインストールを求めない)。
	bool CopyRuntime(){
		std::string error;
		const fs::path msbuild = jobs::FindMSBuild(&error); // <VS>/MSBuild/Current/Bin/[amd64/]MSBuild.exe
		fs::path best;
		for(fs::path root = msbuild.parent_path(); !msbuild.empty() && root.has_relative_path(); root = root.parent_path()){
			std::error_code ec;
			const fs::path redist = root / "VC" / "Redist" / "MSVC";
			if(!fs::is_directory(redist, ec)) continue;
			for(const auto& version : fs::directory_iterator(redist, ec)){
				const fs::path crt = version.path() / "x64" / "Microsoft.VC143.CRT";
				if(Exists(crt / "vcruntime140.dll") && (best.empty() || version.path().filename().wstring() > best.parent_path().parent_path().filename().wstring())) best = crt;
			}
			break;
		}
		if(best.empty()){
			Warn("the VC++ runtime was not found; players need the Visual C++ 2015-2022 redistributable (x64)");
			return true;
		}
		for(const char* name : { "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "concrt140.dll" }){
			if(Exists(best / name) && !Copy(best / name, name)) return false;
		}
		return true;
	}

	bool CopyProject(){
		m_log("copying the project");
		if(!Copy(m_project / project::kManifestFileName, fs::path("GameData") / project::kManifestFileName)) return false;
		const fs::path assets = project::PathFromEngineString(m_manifest.assetDirectory);
		std::error_code ec;
		for(fs::recursive_directory_iterator it(m_project / assets, ec), end; it != end; it.increment(ec)){
			if(ec) return Fail("cannot read the project: " + ec.message());
			const fs::path relative = it->path().lexically_relative(m_project);
			const std::string name = LowerAscii(U(it->path().filename()));
			if(it->is_directory()){
				// 一時 Scene と、Editor だけが使う隠しフォルダ。
				if(name.starts_with(".") || (name == "temp" && it.depth() == 0)) it.disable_recursion_pending();
				continue;
			}
			static const std::set<std::string> kSources = { ".blend", ".blend1", ".psd", ".kra", ".pdb", ".tmp", ".bak" };
			if(name.starts_with(".") || name == "imgui.ini" || kSources.contains(Extension(name))) continue;
			if(!Copy(it->path(), fs::path("GameData") / relative)) return false;
			WarnFont(name);
			m_pending.push_back({ it->path(), U(relative.generic_wstring()) });
		}
		m_pending.push_back({ m_project / project::kManifestFileName, project::kManifestFileName });
		return true;
	}

	void WarnFont(const std::string& name){
		for(const char* font : { "meiryo", "msgothic", "msmincho", "yugoth", "yumin", "segoeui", "arial" }){
			if(name.starts_with(font) && !name.ends_with(".meta")) Warn("the font " + name + " belongs to Windows and may not be redistributed; use another font");
		}
	}

	bool AddEngineAsset(const std::string& logical){
		if(!m_added.insert(LowerAscii(logical)).second) return true;
		const fs::path relative = project::PathFromEngineString(logical);
		if(!Copy(m_engine / relative, relative)) return false;
		fs::path meta = relative;
		meta += L".meta"; // GUID 参照のため
		if(Exists(m_engine / meta) && !Copy(m_engine / meta, meta)) return false;
		if(NeedsOrigin(Extension(logical))) m_media.push_back(logical);
		WarnFont(LowerAscii(U(relative.filename())));
		m_pending.push_back({ m_engine / relative, logical });
		return true;
	}

	bool InEngine(const std::string& logical) const {
		if(logical.find("/../") != std::string::npos) return false;
		const fs::path relative = project::PathFromEngineString(logical);
		return !Exists(m_project / relative) && Exists(m_engine / relative);
	}

	bool CopyTree(const char* directory){
		std::error_code ec;
		for(fs::recursive_directory_iterator it(m_engine / directory, ec), end; it != end; it.increment(ec)){
			if(ec) return Fail(std::string("cannot read ") + directory + ": " + ec.message());
			if(it->is_regular_file() && !Copy(it->path(), it->path().lexically_relative(m_engine))) return false;
		}
		if(ec) return Fail(std::string("cannot read ") + directory + ": " + ec.message());
		return true;
	}

	bool CopyEngineAssets(){
		m_log("collecting the engine assets the project uses");
		if(!CopyTree("Asset/Shader") || !CopyTree("Source/Shader")) return false;
		for(const char* asset : kEngineAssets) if(InEngine(asset) && !AddEngineAsset(asset)) return false;
		for(std::string asset : m_manifest.game.includeAssets){
			std::replace(asset.begin(), asset.end(), '\\', '/');
			if(InEngine(asset)){
				if(!AddEngineAsset(asset)) return false;
			} else if(!Exists(m_project / project::PathFromEngineString(asset))){
				return Fail("Game.IncludeAssets: '" + asset + "' does not exist");
			}
		}

		std::set<std::string> missing;
		while(!m_pending.empty()){
			const Pending file = m_pending.front();
			m_pending.pop_front();
			const std::string extension = Extension(file.logical);
			if(IsTextAsset(extension) || (!IsModel(extension) && LooksLikeText(file.source))){
				for(const std::string& path : CollectAssetPaths(ReadAll(file.source), [this](const std::string& p){
					return InEngine(p) || Exists(m_project / project::PathFromEngineString(p)); }, &missing)){
					if(InEngine(path) && !AddEngineAsset(path)) return false;
				}
			}
			const bool engineFile = m_added.contains(LowerAscii(file.logical));
			// Texture の付属マップは名前の規約で読まれ、どこにも参照が書かれない (textureLoader.h)。
			if(engineFile && ImageHasCompanions(extension)){
				const std::string stem = file.logical.substr(0, file.logical.size() - extension.size());
				for(const char* suffix : { "_normal", "_orm", "_emissive" }){
					for(const char* type : { ".png", ".jpg", ".tga", ".dds" }){
						const std::string companion = stem + suffix + type;
						if(!InEngine(companion)) continue;
						if(!AddEngineAsset(companion)) return false;
						break;
					}
				}
			}
			const size_t slash = file.logical.find_last_of('/');
			const std::string folder = slash == std::string::npos ? std::string{} : file.logical.substr(0, slash);
			if(IsModel(extension) && !folder.empty()){
				for(const std::string& name : CollectSiblingNames(ReadAll(file.source))){
					for(const std::string& candidate : { folder + "/" + name, folder + "/textures/" + name, std::string("Asset/Texture/") + name }){
						if(!InEngine(candidate)) continue;
						if(!AddEngineAsset(candidate)) return false;
						break;
					}
				}
			}
			// Effekseer は隣のフォルダの画像などを相対パスで読む。
			if(engineFile && extension.starts_with(".efk")){
				const std::string effect = ReadAll(file.source);
				std::error_code ec;
				for(fs::recursive_directory_iterator it(file.source.parent_path(), ec), end; it != end; it.increment(ec)){
					if(ec) break;
					if(!it->is_regular_file() || it->path().extension() == L".meta") continue;
					const std::string logical = U(it->path().lexically_relative(m_engine).generic_wstring());
					// 名前を読めるのは英数字だけ。それ以外の名前は、使われていなくても入れる。
					const std::string name = U(it->path().filename());
					const bool ascii = std::all_of(name.begin(), name.end(), [](unsigned char c){ return c < 0x80; });
					if(Extension(logical).starts_with(".efkefc") || (ascii && !EffectMentions(effect, name))) continue;
					if(!AddEngineAsset(logical)) return false;
				}
			}
		}
		int shown = 0;
		for(const std::string& path : missing) if(++shown <= 20) Warn("referenced but not found: " + path);

		// Script が文字列で読む Engine 資産は、どのゲームの Script か分からないので自動では入れずに知らせる。
		std::string candidates;
		int count = 0;
		for(const std::string& path : CollectAssetPaths(ReadAll(m_script), [this](const std::string& p){ return InEngine(p); })){
			if(m_added.contains(LowerAscii(path))) continue;
			if(++count <= 8) candidates += (count > 1 ? ", " : "") + path;
		}
		if(count > 0) m_log("note: Script.dll mentions " + std::to_string(count) + " engine asset(s) that are not included (" + candidates +
			(count > 8 ? ", ..." : "") + "). If your scripts load them, list them in Project.geproject: Game: { IncludeAssets: [...] }");
		m_log(std::to_string(m_added.size()) + " engine asset(s) included");
		WarnOrigins();
		return true;
	}

	// 権利を確かめていない同梱素材が、気付かないまま売り物に入らないように。
	void WarnOrigins(){
		std::vector<std::string> recorded;
		try{
			for(const YAML::Node& entry : YAML::Load(ReadAll(m_engine / kOrigins))["Origins"]) recorded.push_back(entry["Path"].as<std::string>());
		} catch(const std::exception& e){
			Warn(std::string(kOrigins) + " cannot be read, so the origin of the engine assets was not checked: " + e.what());
			return;
		}
		std::sort(m_media.begin(), m_media.end());
		for(const std::string& path : m_media){
			if(!OriginRecorded(path, recorded)) Warn("the origin and license of " + path + " are not recorded; confirm them before you distribute the game (" + kOrigins + ")");
		}
	}

	bool CopyModules(){
		const module::ModuleRegistry& registry = module::ModuleRegistry::Builtin();
		const module::ModuleResolution resolution = registry.Resolve(m_manifest, true, project::LaunchOptions().disabledModules);
		if(!resolution.ok) return Fail(resolution.errors.empty() ? "the project's modules cannot be resolved" : resolution.errors.front());
		const module::ModuleDeployment deployment = module::CollectModuleDeployment(registry, resolution, m_manifest, true, module::DeployTarget::Player);
		if(!deployment.errors.empty()) return Fail(deployment.errors.front());
		for(const auto& entry : deployment.modules){
			if(!entry.included) continue;
			for(const auto& file : entry.files) if(!Copy(file.source, file.destination)) return false;
		}
		return true;
	}

	bool Finish(){
		YAML::Emitter out;
		out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << m_manifest.name << YAML::Key << "Version" << YAML::Value << YAML::DoubleQuoted
			<< m_manifest.game.version << YAML::Key << "Configuration" << YAML::Value << m_options.configuration << YAML::EndMap;
		std::ofstream(m_stage / "GameData" / kMarker, std::ios::binary) << out.c_str() << "\n";

		std::error_code ec;
		for(fs::recursive_directory_iterator it(m_stage, ec), end; it != end; it.increment(ec)){
			if(ec) break;
			if(!it->is_regular_file()) continue;
			++m_result.files;
			m_result.bytes += it->file_size();
		}
		fs::remove_all(m_output, ec);
		if(ec) return Fail("cannot replace the earlier export (is the game running?): " + ec.message());
		fs::rename(m_stage, m_output, ec);
		if(ec) return Fail("cannot move the export to " + U(m_output) + ": " + ec.message());
		m_stage.clear();

		fs::path symbols = m_output;
		symbols += L".symbols";
		fs::create_directories(symbols, ec);
		for(const fs::path& pdb : { m_binaries / "GameEngine.pdb", fs::path(m_script).replace_extension(".pdb") }){
			if(Exists(pdb)) fs::copy_file(pdb, symbols / pdb.filename(), fs::copy_options::overwrite_existing, ec);
		}
		m_log("wrote " + U(m_output) + " (" + std::to_string(m_result.files) + " files, " + std::to_string(m_result.bytes / (1024 * 1024)) + " MB)");
		return true;
	}

	// 起動に要る DLL がそろっているか。この PC にあっても、遊ぶ人の PC に無いものは足りないとみなす。
	bool CheckImports(){
		std::set<std::string> missing;
		std::error_code ec;
		wchar_t systemPath[MAX_PATH]{};
		GetSystemDirectoryW(systemPath, MAX_PATH);
		for(const auto& entry : fs::recursive_directory_iterator(m_stage, ec)){
			const std::string extension = LowerAscii(U(entry.path().extension()));
			if(!entry.is_regular_file() || (extension != ".exe" && extension != ".dll")) continue;
			for(const std::string& name : CollectImportedDlls(ReadAll(entry.path()))){
				if(Exists(m_stage / name) || Exists(entry.path().parent_path() / name) || name.starts_with("api-ms-win-") || name.starts_with("ext-ms-")) continue;
				const bool runtime = name.starts_with("vcruntime") || name.starts_with("msvcp") || name.starts_with("concrt") || name.starts_with("vcomp");
				if(!runtime && Exists(fs::path(systemPath) / name)) continue;
				if(runtime && (m_options.configuration == "Debug" || !Exists(m_stage / "vcruntime140.dll"))) continue; // CopyBinaries が警告済み
				if(name == U(m_result.executable.filename()) || name == "gameengine.exe") continue;
				missing.insert(name + " (needed by " + U(entry.path().filename()) + ")");
			}
		}
		if(missing.empty()) return true;
		std::string list;
		for(const std::string& name : missing) list += (list.empty() ? "" : ", ") + name;
		return Fail("the game would not start on another PC; missing: " + list);
	}

	// カメラのグラフから作る Shader。無くてもゲームの中で作られるので、失敗は警告にとどめる。
	bool BuildPostShaders(){
		m_log("compiling the post-process graphs");
		std::vector<fs::path> files;
		std::error_code ec;
		for(const auto& entry : fs::recursive_directory_iterator(m_stage, ec)){
			const std::string extension = LowerAscii(U(entry.path().extension()));
			if(entry.is_regular_file() && (extension == ".scene" || extension == ".prefab")) files.push_back(entry.path());
		}
		const PostGraphExportResult made = ExportPostGraphShaders(files, m_stage / "Library" / "PostGraph");
		for(const std::string& error : made.errors) Warn("post-process graph: " + error);
		m_log(std::to_string(made.graphs) + " camera graph(s), " + std::to_string(made.shaders) + " shader(s)");

		m_log("compiling the material graphs");
		files.clear();
		for(const auto& entry : fs::recursive_directory_iterator(m_stage, ec)){
			if(entry.is_regular_file() && LowerAscii(U(entry.path().extension())) == ".matgraph") files.push_back(entry.path());
		}
		const MaterialGraphExportResult materials = ExportMaterialGraphShaders(files, m_stage / "Library" / "MaterialGraph");
		for(const std::string& error : materials.errors) Warn("material graph: " + error);
		m_log(std::to_string(materials.graphs) + " material graph(s), " + std::to_string(materials.shaders) + " shader(s)");
		return true;
	}

	bool Check(){
		m_log("checking that the game starts (hidden)");
		std::string error;
		// 足りない資産があってもゲームは起動する。遊ぶ前に気付けるよう、警告に数える。
		std::set<std::string> problems;
		const Log watch = [&](const std::string& line){
			m_log(line);
			if(line.find("[log] warning") != std::string::npos || line.find("[log] error") != std::string::npos || line.find("[log] critical") != std::string::npos) problems.insert(line);
		};
		const int code = jobs::RunProcess(jobs::Quote(m_result.executable) + L" --hidden --quit-after-seconds 5", m_output, watch, &error);
		std::error_code ec;
		fs::remove_all(m_output / "GameData" / project::PathFromEngineString(m_manifest.assetDirectory) / "Temp", ec);
		if(code != 0) return Fail(error.empty() ? "the exported game did not run (exit " + std::to_string(code) + ")" : error);
		int shown = 0;
		for(const std::string& line : problems) if(++shown <= 20) Warn("while the game started: " + line);
		m_log("the exported game runs");
		return true;
	}

	struct Pending { fs::path source; std::string logical; };

	const Options& m_options;
	const Log& m_log;
	const fs::path m_engine;
	const fs::path m_project;
	const project::ProjectManifest m_manifest;
	Result m_result;
	std::string m_name;
	fs::path m_output, m_stage, m_binaries, m_script;
	std::deque<Pending> m_pending;
	std::set<std::string> m_added; // 小文字の論理パス
	std::vector<std::string> m_media; // 入れた Engine 資産のうち、出どころを確かめるもの
};

} // namespace

fs::path DefaultOutput(){ return project::ProjectRoot() / "Build" / "Windows"; }

Result ExportGame(const Options& options, const Log& log){
	try{
		return Exporter(options, log).Run();
	} catch(const std::exception& e){
		Result result;
		result.error = e.what();
		return result;
	}
}

std::shared_ptr<jobs::Job> StartGameExport(const Options& options, std::string* error){
	if(!project::HasProject()){
		*error = "open a project first";
		return nullptr;
	}
	for(const char* kind : { "game-export", jobs::kScriptBuildKind }){
		if(const auto running = jobs::RunningJob(kind)){
			*error = std::string(kind) + " is already running (job " + std::to_string(running->id) + ")";
			return nullptr;
		}
	}
	std::shared_ptr<jobs::Job> job = jobs::NewJob("game-export");
	std::thread([job, options](){
		const Result result = ExportGame(options, [&job](const std::string& line){ job->AppendLine(line); });
		if(!result.executable.empty() && result.ok){
			std::lock_guard lock(job->mutex);
			job->artifacts.push_back(project::PathToUtf8(result.executable));
		}
		job->Finish(result.ok, result.ok ? 0 : 1, result.error);
	}).detach();
	return job;
}

std::optional<int> TryRunExport(){
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	if(launch.exportGamePath.empty()) return std::nullopt;
	Options options;
	options.output = launch.exportGamePath;
	if(!launch.exportConfiguration.empty()) options.configuration = launch.exportConfiguration;
	options.build = !launch.exportNoBuild;
	options.check = !launch.exportNoCheck;
	const Result result = ExportGame(options, [](const std::string& line){
		std::printf("[export] %s\n", line.c_str());
		std::fflush(stdout);
	});
	if(!result.ok) std::fprintf(stderr, "[export] FAILED: %s\n", result.error.c_str());
	return result.ok ? 0 : 1;
}

} // namespace gameexport
