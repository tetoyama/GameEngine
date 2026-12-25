// =======================================================================
//
// AutomationProjectMethods.cpp
//
// 制作操作の JSON-RPC メソッド (ISSUE-099) のうち、ファイルとプロセスを扱うもの。
//
//   assetdb (assets.search / import / create / move / rename) : AssetDatabase (ISSUE-053) の操作。GUID は保たれる
//   script  (script.list / create / build / reload / autoBuild.*) : Script.dll の Script の作成・ビルド・再読み込み
//   build   (project.export / job.status)                       : Portable Player 用の書き出し (GameEngineAssetPacker)
//
// ファイルを作る / 動かす操作も 1 回の editor.undo で戻せる (作ったファイルを消す / 元の場所へ戻す)。
// script.build と project.export は外部プロセス (MSBuild / Asset Packer) を裏で走らせ、job.status で結果を見る。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationAuthoring.h"

#include <chrono>
#include <fstream>
#include <mutex>
#include <regex>
#include <sstream>
#include <thread>

#include "Assets/AssetDatabase.h"
#include "Build/BackgroundJob.h"
#include "Export/GameExporter.h"
#include "Build/ScriptHotReloadService.h"
#include "Build/ScriptLocation.h"
#include "Scene/Component/materialComponent.h"

namespace automation {
namespace {

using namespace authoring;
using namespace jobs;

std::string ReadTextFile(const std::filesystem::path& file){
	std::ifstream in(file, std::ios::binary);
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

bool WriteTextFile(const std::filesystem::path& file, const std::string& text){
	std::error_code ec;
	if(file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream out(file, std::ios::binary | std::ios::trunc);
	if(!out.is_open()) return false;
	out << text;
	return out.good();
}

std::wstring Lower(std::wstring text){
	for(auto& c : text) c = static_cast<wchar_t>(towlower(c));
	return text;
}

// ---------------------------------------------------------------------
// assets.*
// ---------------------------------------------------------------------

Json RecordJson(assets::AssetDatabase& database, const assets::AssetRecord& record){
	return Json{
		{ "guid", record.guid.ToString() },
		{ "path", record.path },
		{ "importer", record.meta.importer },
		{ "root", record.root },
		{ "file", PathToUtf8(database.ToFileSystemPath(record)) },
	};
}

// Project Root の "Asset/..." にある (書いてよい) か。Engine 同梱の資産は Automation から動かさない。
std::optional<std::filesystem::path> ProjectAssetFile(assets::AssetDatabase& database, const std::string& path, std::string* logical, std::string* error){
	const std::optional<std::string> resolved = database.ToLogicalPath(path);
	if(!resolved){
		*error = "invalid asset path: " + path;
		return std::nullopt;
	}
	std::string key = *resolved;
	for(auto& c : key) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
	if(key.rfind("asset/", 0) != 0){
		*error = "asset paths must be under Asset/: " + *resolved;
		return std::nullopt;
	}
	*logical = *resolved;
	return (project::ProjectRoot() / Utf8ToPath(*resolved)).lexically_normal();
}

constexpr const char* kAssetDbDefs = R"json({
	"assetRecord": {
		"type": "object",
		"properties": {
			"guid": {"type": "string"},
			"path": {"type": "string", "description": "Logical path (Asset/...)"},
			"importer": {"type": "string", "description": "Texture / Model / Material / Scene / Prefab / Audio / ..."},
			"root": {"type": "integer", "description": "0 = project root (engine root after it in project mode)"},
			"file": {"type": "string", "description": "Absolute file path"}
		},
		"required": ["guid", "path", "importer", "root", "file"]
	}
})json";

#define ASSETDB_ERRORS R"json({"code": -32000, "when": "the asset database or editor is unavailable, or the play state is not stopped"})json"

const MethodSpec kAssetDbMethods[] = {
	{ "assets.search",
	  "Search the asset database (project and engine assets) by file name / path text, importer and folder.",
	  R"json({"properties": {
		"text": {"type": "string", "description": "Substring of the path (case-insensitive)"},
		"importer": {"type": "string", "description": "Texture, Model, Material, Scene, Prefab, Audio, Data, Effect, Font, BakedLighting"},
		"folder": {"type": "string", "description": "Logical folder prefix, e.g. Asset/Prefab"},
		"limit": {"type": "integer", "minimum": 1, "description": "Maximum results (default 200)"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"assets": {"type": "array", "items": {"$ref": "#/$defs/assetRecord"}},
		"total": {"type": "integer"},
		"truncated": {"type": "boolean"}
	  }, "required": ["assets", "total", "truncated"]})json",
	  R"json([{"code": -32000, "when": "the asset database is unavailable"}])json" },
	{ "assets.import",
	  "Copy a file into the project's Asset folder and register it (a .meta with a GUID is created), as one undoable command "
	  "(undo deletes the copy).",
	  R"json({"properties": {
		"source": {"type": "string", "minLength": 1, "description": "Absolute path of the file to import"},
		"path": {"type": "string", "minLength": 1, "description": "Destination file or folder (ending in /), e.g. Asset/Texture/ (default Asset/Imported/)"},
		"overwrite": {"type": "boolean", "description": "Replace an existing file (default false)"}
	  }, "required": ["source"]})json",
	  R"json({"$ref": "#/$defs/assetRecord", "properties": {"undo": {"type": "string"}}, "required": ["undo"]})json",
	  "[" ASSETDB_ERRORS R"json(, {"code": -32000, "when": "the source does not exist, the type is not an importable asset, or the destination exists"}])json" },
	{ "assets.create",
	  "Create a folder, a material (.mat: MaterialComponent fields as data; the engine has no .mat importer yet, apply it with "
	  "component.set) or an empty scene (.scene) in the project's Asset folder, as one undoable command.",
	  R"json({"properties": {
		"kind": {"type": "string", "enum": ["folder", "material", "scene"]},
		"path": {"type": "string", "minLength": 1, "description": "Logical path, e.g. Asset/Material/Gold.mat"},
		"fields": {"$ref": "#/$defs/fieldPatch", "description": "material: MaterialComponent fields merged into the defaults"}
	  }, "required": ["kind", "path"]})json",
	  R"json({"type": "object", "properties": {
		"kind": {"type": "string"},
		"path": {"type": "string"},
		"file": {"type": "string"},
		"guid": {"type": "string", "description": "Empty for folders"},
		"content": {"type": ["object", "null"], "description": "The written material / scene document as JSON (null for folders)"},
		"undo": {"type": "string"}
	  }, "required": ["kind", "path", "file", "guid", "content", "undo"]})json",
	  "[" ASSETDB_ERRORS R"json(, {"code": -32000, "when": "the path exists, is not under Asset/, or has the wrong extension"},
		{"code": -32602, "when": "material fields are rejected"}])json" },
	{ "assets.move",
	  "Move (or rename) a project asset or folder together with its .meta, keeping the GUID so references stay valid, as one "
	  "undoable command.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1, "description": "Current logical path"},
		"to": {"type": "string", "minLength": 1, "description": "New logical path (full path, not a folder)"}
	  }, "required": ["path", "to"]})json",
	  R"json({"type": "object", "properties": {
		"from": {"type": "string"}, "to": {"type": "string"},
		"guid": {"type": "string", "description": "GUID after the move (empty for folders)"},
		"guidKept": {"type": "boolean"},
		"undo": {"type": "string"}
	  }, "required": ["from", "to", "guid", "guidKept", "undo"]})json",
	  "[" ASSETDB_ERRORS R"json(, {"code": -32000, "when": "the source is not a project asset, or the destination exists / is invalid"}])json" },
	{ "assets.rename",
	  "Rename a project asset or folder in place (same as assets.move within its folder), keeping the GUID, as one undoable command.",
	  R"json({"properties": {
		"path": {"type": "string", "minLength": 1},
		"name": {"type": "string", "minLength": 1, "description": "New file name with extension"}
	  }, "required": ["path", "name"]})json",
	  R"json({"type": "object", "properties": {
		"from": {"type": "string"}, "to": {"type": "string"}, "guid": {"type": "string"}, "guidKept": {"type": "boolean"}, "undo": {"type": "string"}
	  }, "required": ["from", "to", "guid", "guidKept", "undo"]})json",
	  "[" ASSETDB_ERRORS R"json(, {"code": -32000, "when": "the source is not a project asset, or the name is invalid / taken"}])json" },
};

#undef ASSETDB_ERRORS

MethodResult MoveAsset(EditorService* editor, assets::AssetDatabase& database, const std::string& from, const std::string& to){
	std::string error, fromLogical, toLogical;
	const std::optional<std::filesystem::path> source = ProjectAssetFile(database, from, &fromLogical, &error);
	if(!source) return MethodResult::AppError(error);
	std::error_code ec;
	if(!std::filesystem::exists(*source, ec)) return MethodResult::AppError("not a project asset: " + fromLogical);
	if(!ProjectAssetFile(database, to, &toLogical, &error)) return MethodResult::AppError(error);
	const std::optional<assets::AssetRecord> before = database.FindByPath(PathToUtf8(*source));
	if(!database.Move(fromLogical, toLogical, &error)) return MethodResult::AppError("move failed: " + error);
	const std::optional<assets::AssetRecord> after = database.FindByPath(toLogical);
	editor->commandManager.Push(std::make_unique<FunctionCommand>("資産を移動: " + fromLogical + " → " + toLogical,
		[fromLogical, toLogical](){ if(auto* db = assets::ActiveAssetDatabase()) db->Move(fromLogical, toLogical); },
		[fromLogical, toLogical](){ if(auto* db = assets::ActiveAssetDatabase()) db->Move(toLogical, fromLogical); }));
	return MethodResult::Ok(Json{
		{ "from", fromLogical },
		{ "to", toLogical },
		{ "guid", after ? after->guid.ToString() : std::string{} },
		{ "guidKept", before && after ? before->guid == after->guid : (!before && !after) },
		{ "undo", editor->commandManager.PeekUndoDescription() },
	});
}

// 作ったファイル (と .meta) を Undo で消し、Redo で同じ内容を書き直す。
void PushCreatedFile(EditorService* editor, const std::string& description, const std::string& logical,
	const std::filesystem::path& file, std::string content){
	editor->commandManager.Push(std::make_unique<FunctionCommand>(description,
		[file, content](){
			if(WriteTextFile(file, content)){
				if(auto* db = assets::ActiveAssetDatabase()) db->Refresh(true);
			}
		},
		[logical, file](){
			if(auto* db = assets::ActiveAssetDatabase(); db && db->Delete(logical)) return;
			std::error_code ec;
			std::filesystem::remove(file, ec);
			std::filesystem::remove(std::filesystem::path(file.wstring() + L".meta"), ec);
		}));
}

MethodResult DispatchAssetDb(SceneManager* scenes, const std::string& method, const Json& params){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	if(!database) return MethodResult::AppError("the asset database is unavailable");
	std::string error;

	if(method == "assets.search"){
		assets::AssetSearchQuery query;
		query.text = params.value("text", std::string{});
		query.importer = params.value("importer", std::string{});
		query.folder = params.value("folder", std::string{});
		const std::size_t limit = params.value("limit", static_cast<std::size_t>(200));
		std::vector<assets::AssetRecord> records = database->Search(query);
		std::sort(records.begin(), records.end(), [](const auto& a, const auto& b){ return a.path < b.path; });
		Json list = Json::array();
		for(std::size_t index = 0; index < records.size() && index < limit; ++index) list.push_back(RecordJson(*database, records[index]));
		return MethodResult::Ok(Json{ { "assets", list }, { "total", records.size() }, { "truncated", records.size() > limit } });
	}

	EditorService* editor = EditorOf(scenes);
	if(!editor) return MethodResult::AppError(kNoEditorError);
	if(!IsStopped(scenes)) return MethodResult::AppError(kStoppedError);

	if(method == "assets.move") return MoveAsset(editor, *database, params["path"].get<std::string>(), params["to"].get<std::string>());

	if(method == "assets.rename"){
		const std::string name = params["name"].get<std::string>();
		if(name.find_first_of("/\\:*?\"<>|") != std::string::npos) return MethodResult::AppError("invalid name: " + name);
		std::string logical;
		if(!ProjectAssetFile(*database, params["path"].get<std::string>(), &logical, &error)) return MethodResult::AppError(error);
		const size_t slash = logical.find_last_of('/');
		const std::string parent = slash == std::string::npos ? std::string{} : logical.substr(0, slash);
		return MoveAsset(editor, *database, logical, parent.empty() ? name : parent + "/" + name);
	}

	if(method == "assets.import"){
		const std::filesystem::path source = Utf8ToPath(params["source"].get<std::string>());
		std::error_code ec;
		if(!source.is_absolute() || !std::filesystem::is_regular_file(source, ec)) return MethodResult::AppError("source must be an existing absolute file path");
		std::string destination = params.value("path", std::string("Asset/Imported/"));
		if(destination.back() == '/' || destination.back() == '\\') destination += PathToUtf8(source.filename());
		std::string logical;
		const std::optional<std::filesystem::path> file = ProjectAssetFile(*database, destination, &logical, &error);
		if(!file) return MethodResult::AppError(error);
		if(!assets::IsImportableAsset(logical)) return MethodResult::AppError("not an importable asset type: " + logical);
		const bool overwrite = params.value("overwrite", false);
		if(std::filesystem::exists(*file, ec) && !overwrite) return MethodResult::AppError("destination exists: " + logical + " (overwrite: true replaces it)");
		std::filesystem::create_directories(file->parent_path(), ec);
		std::filesystem::copy_file(source, *file, std::filesystem::copy_options::overwrite_existing, ec);
		if(ec) return MethodResult::AppError("copy failed: " + ec.message());
		database->Refresh(true);
		const std::optional<assets::AssetRecord> record = database->FindByPath(logical);
		if(!record) return MethodResult::AppError("the copy was not registered in the asset database: " + logical);
		const std::filesystem::path target = *file;
		editor->commandManager.Push(std::make_unique<FunctionCommand>("資産を取り込み: " + logical,
			[source, target](){
				std::error_code copyError;
				std::filesystem::create_directories(target.parent_path(), copyError);
				std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, copyError);
				if(auto* db = assets::ActiveAssetDatabase()) db->Refresh(true);
			},
			[logical](){ if(auto* db = assets::ActiveAssetDatabase()) db->Delete(logical); }));
		Json result = RecordJson(*database, *record);
		result["undo"] = editor->commandManager.PeekUndoDescription();
		return MethodResult::Ok(std::move(result));
	}

	if(method == "assets.create"){
		const std::string kind = params["kind"].get<std::string>();
		std::string logical;
		const std::optional<std::filesystem::path> file = ProjectAssetFile(*database, params["path"].get<std::string>(), &logical, &error);
		if(!file) return MethodResult::AppError(error);
		std::error_code ec;
		if(std::filesystem::exists(*file, ec)) return MethodResult::AppError("already exists: " + logical);
		const std::wstring extension = Lower(file->extension().wstring());

		if(kind == "folder"){
			if(!extension.empty()) return MethodResult::AppError("a folder path must not have an extension");
			std::filesystem::create_directories(*file, ec);
			if(ec) return MethodResult::AppError("cannot create the folder: " + ec.message());
			database->Refresh(true); // Asset Browser の表示を更新する (Revision が進む)
			const std::filesystem::path folder = *file;
			editor->commandManager.Push(std::make_unique<FunctionCommand>("フォルダを作成: " + logical,
				[folder](){ std::error_code e; std::filesystem::create_directories(folder, e); if(auto* db = assets::ActiveAssetDatabase()) db->Refresh(true); },
				[folder](){ std::error_code e; std::filesystem::remove(folder, e); if(auto* db = assets::ActiveAssetDatabase()) db->Refresh(true); }));
			return MethodResult::Ok(Json{
				{ "kind", kind }, { "path", logical }, { "file", PathToUtf8(*file) }, { "guid", "" }, { "content", nullptr },
				{ "undo", editor->commandManager.PeekUndoDescription() },
			});
		}

		YAML::Node document;
		if(kind == "material"){
			if(extension != L".mat") return MethodResult::AppError("a material path must end with .mat");
			MaterialComponent defaults;
			YAML::Node material = YAML::Clone(defaults.encode());
			const Json fields = params.value("fields", Json::object());
			try{
				MergeInto(material, fields);
				// 書く前に decode できるか確かめる (型の誤りをここで返す)。
				MaterialComponent probe;
				probe.decode(nullptr, material);
			} catch(const std::exception& exception){
				return MethodResult::InvalidParams("material fields rejected: " + std::string(exception.what()));
			}
			document["FormatVersion"] = 1;
			document["Kind"] = "Material";
			document["Material"] = material;
		} else if(kind == "scene"){
			if(extension != L".scene") return MethodResult::AppError("a scene path must end with .scene");
			document["FormatVersion"] = assets::kSceneFormatVersion;
			document["Entities"] = YAML::Node(YAML::NodeType::Sequence);
		} else{
			return MethodResult::InvalidParams("kind must be folder | material | scene");
		}
		YAML::Emitter emitter;
		emitter << document;
		const std::string content = std::string(emitter.c_str()) + "\n";
		if(!WriteTextFile(*file, content)) return MethodResult::AppError("cannot write " + PathToUtf8(*file));
		database->Refresh(true);
		const std::optional<assets::AssetRecord> record = database->FindByPath(logical);
		PushCreatedFile(editor, (kind == "material" ? "マテリアルを作成: " : "Scene を作成: ") + logical, logical, *file, content);
		return MethodResult::Ok(Json{
			{ "kind", kind }, { "path", logical }, { "file", PathToUtf8(*file) },
			{ "guid", record ? record->guid.ToString() : std::string{} },
			{ "content", YamlToJson(document) },
			{ "undo", editor->commandManager.PeekUndoDescription() },
		});
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchAssetDbGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchAssetDb(context.scenes, method, params);
}

const MethodGroupRegistration kAssetDbGroup({ "assetdb", 80, kAssetDbMethods, &DispatchAssetDbGroup, kAssetDbDefs });

// ---------------------------------------------------------------------
// script.*
// ---------------------------------------------------------------------

std::filesystem::path ScriptProjectDirectory(){ return project::EngineRoot() / "Script"; }

const MethodSpec kScriptMethods[] = {
	{ "script.list", "Scripts registered in the loaded Script.dll and the script sources (the engine's Script project, and the open project's Script folder).",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"dll": {"type": "string", "description": "Script.dll that script.reload loads"},
		"loaded": {"type": "boolean"},
		"scripts": {"type": "array", "items": {"type": "string"}, "description": "Script names in the loaded DLL (script.attach accepts these)"},
		"sources": {"type": "array", "items": {"type": "string"}, "description": "Headers built by script.build"},
		"building": {"type": ["integer", "null"], "description": "Job id of a running script.build"}
	  }, "required": ["dll", "loaded", "scripts", "sources", "building"]})json",
	  R"json([{"code": -32000, "when": "SceneManager is unavailable"}])json" },
	{ "script.create",
	  "Create a script class from the template (<name>.h / .cpp with reflected fields, OnStart and OnUpdate), as one undoable command. "
	  "With a project open the files go to its Script folder and are built into a Script.dll of that project only; otherwise they go to "
	  "the engine's Script/Script and Script.vcxproj. "
	  "Build it with script.build and load it with script.reload before script.attach.",
	  R"json({"properties": {
		"name": {"type": "string", "minLength": 1, "description": "C++ class / script name, e.g. CoinSpinner"},
		"fields": {"type": "array", "items": {"type": "object", "properties": {
			"name": {"type": "string", "minLength": 1},
			"type": {"type": "string", "enum": ["float", "int", "bool", "string"]},
			"default": {"type": ["number", "boolean", "string"]}
		}, "required": ["name", "type"], "additionalProperties": false}, "description": "Inspector / scene fields (SCRIPT_REFLECT_FIELD)"},
		"onUpdate": {"type": "string", "description": "C++ statements for OnUpdate(float deltaTime) (default: empty)"}
	  }, "required": ["name"]})json",
	  R"json({"type": "object", "properties": {
		"name": {"type": "string"},
		"header": {"type": "string"},
		"source": {"type": "string"},
		"project": {"type": "string", "description": "Script.vcxproj that builds the files"},
		"undo": {"type": "string"}
	  }, "required": ["name", "header", "source", "project", "undo"]})json",
	  R"json([{"code": -32602, "when": "the name or a field name is not a C++ identifier, or a default does not match its type"},
		{"code": -32000, "when": "the editor is unavailable, the script already exists, or Script.vcxproj cannot be updated"}])json" },
	{ "script.build",
	  "Build Script.dll (x64, same configuration as the engine; with the open project's Script folder if it has one) with MSBuild in the background; poll job.status. When it succeeds, call script.reload. "
	  "Needs Visual Studio 2022 with the C++ workload (found through vswhere).",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"job": {"type": "integer", "description": "Pass to job.status"},
		"project": {"type": "string"}
	  }, "required": ["job", "project"]})json",
	  R"json([{"code": -32000, "when": "not available: vswhere / MSBuild not found, or a script build is already running"}])json" },
	{ "script.reload",
	  "Reload Script.dll (the editor's Reload Script DLL): script states are kept, new scripts become available.",
	  nullptr,
	  R"json({"type": "object", "properties": {
		"reloaded": {"type": "boolean"},
		"scripts": {"type": "array", "items": {"type": "string"}}
	  }, "required": ["reloaded", "scripts"]})json",
	  R"json([{"code": -32000, "when": "the script system is unavailable, a script build is running, or loading the DLL failed (see log.tail)"}])json" },
	{ "script.autoBuild.status",
	  "Script auto build: saving a source in the engine's or the project's Script folder builds Script.dll and reloads it (after play mode stops).",
	  nullptr,
	  R"json({"$ref": "#/$defs/scriptAutoBuild"})json",
	  R"json([{"code": -32000, "when": "script auto build is not available (editor builds only)"}])json" },
	{ "script.autoBuild.set",
	  "Turn script auto build on or off. Source changes made while it is off are built when it is turned on again. "
	  "Hidden / background launches start with it off unless --script-auto-build on. While it is on, script.build and "
	  "script.reload are not needed after script.create or an edit. Returns the status.",
	  R"json({"properties": {"enabled": {"type": "boolean"}}, "required": ["enabled"]})json",
	  R"json({"$ref": "#/$defs/scriptAutoBuild"})json",
	  R"json([{"code": -32000, "when": "script auto build is not available (editor builds with Script/Script.vcxproj only)"}])json" },
};

constexpr const char* kScriptDefs = R"json({
	"scriptAutoBuild": {
		"type": "object",
		"properties": {
			"available": {"type": "boolean", "description": "The engine root has Script/Script.vcxproj"},
			"enabled": {"type": "boolean"},
			"building": {"type": "boolean", "description": "Any script build is running (auto, menu or script.build)"},
			"sourcesDirty": {"type": "boolean", "description": "Changed sources wait for a build"},
			"reloadPending": {"type": "boolean", "description": "A new Script.dll waits to be loaded (for example until play mode stops)"},
			"lastJob": {"type": "integer", "description": "Last build started by auto build or the menu; pass to job.status (0 = none)"},
			"builds": {"type": "integer", "description": "Successful builds"},
			"failures": {"type": "integer", "description": "Failed builds and reloads"},
			"reloads": {"type": "integer", "description": "Successful reloads"},
			"message": {"type": "string", "description": "Latest result"}
		},
		"required": ["available", "enabled", "building", "sourcesDirty", "reloadPending", "lastJob", "builds", "failures", "reloads", "message"]
	}
})json";

bool IsIdentifier(const std::string& text){
	static const std::regex pattern("^[A-Za-z_][A-Za-z0-9_]*$");
	return text.size() <= 64 && std::regex_match(text, pattern);
}

std::optional<std::string> FieldLine(const Json& field, std::string* error){
	const std::string name = field["name"].get<std::string>();
	const std::string type = field["type"].get<std::string>();
	if(!IsIdentifier(name)){
		*error = "field name is not a C++ identifier: " + name;
		return std::nullopt;
	}
	std::string cppType, value;
	const Json fallback = field.contains("default") ? field["default"] : Json(nullptr);
	if(type == "float"){
		cppType = "float";
		if(!fallback.is_null() && !fallback.is_number()){ *error = name + ": default must be a number"; return std::nullopt; }
		char buffer[64]{};
		std::snprintf(buffer, sizeof(buffer), "%.9g", fallback.is_number() ? fallback.get<double>() : 0.0);
		value = buffer;
		if(value.find_first_of(".eE") == std::string::npos) value += ".0";
		value += "f";
	} else if(type == "int"){
		cppType = "int";
		if(!fallback.is_null() && !fallback.is_number_integer()){ *error = name + ": default must be an integer"; return std::nullopt; }
		value = std::to_string(fallback.is_number_integer() ? fallback.get<long long>() : 0);
	} else if(type == "bool"){
		cppType = "bool";
		if(!fallback.is_null() && !fallback.is_boolean()){ *error = name + ": default must be a boolean"; return std::nullopt; }
		value = fallback.is_boolean() && fallback.get<bool>() ? "true" : "false";
	} else{
		cppType = "std::string";
		if(!fallback.is_null() && !fallback.is_string()){ *error = name + ": default must be a string"; return std::nullopt; }
		std::string text = fallback.is_string() ? fallback.get<std::string>() : std::string{};
		std::string escaped;
		for(char c : text){
			if(c == '"' || c == '\\') escaped += '\\';
			if(c == '\n'){ escaped += "\\n"; continue; }
			escaped += c;
		}
		value = "\"" + escaped + "\"";
	}
	return "\t\tSCRIPT_REFLECT_FIELD(" + cppType + ", " + name + ", " + value + ")\r\n";
}

// Script.vcxproj / .filters の最初の ClInclude / ClCompile の前に項目を足した文字列。
std::optional<std::string> InsertProjectItems(const std::string& text, const std::string& name, bool filters){
	std::string result = text;
	const std::string header = "Script\\" + name + ".h";
	const std::string source = "Script\\" + name + ".cpp";
	if(result.find("\"" + header + "\"") != std::string::npos) return std::nullopt;
	const bool hasScriptFilter = result.find("<Filter Include=\"Script\">") != std::string::npos;
	auto insertBefore = [&](const std::string& tag, const std::string& item) -> bool {
		const size_t at = result.find("    <" + tag + " Include=");
		if(at == std::string::npos) return false;
		std::string block;
		if(filters && hasScriptFilter){
			block = "    <" + tag + " Include=\"" + item + "\">\r\n      <Filter>Script</Filter>\r\n    </" + tag + ">\r\n";
		} else{
			block = "    <" + tag + " Include=\"" + item + "\" />\r\n";
		}
		result.insert(at, block);
		return true;
	};
	if(!insertBefore("ClInclude", header) || !insertBefore("ClCompile", source)) return std::nullopt;
	return result;
}

// InsertProjectItems で足した項目 (1 行形式と Filter 付きの 3 行形式) を外す。
std::string RemoveProjectItems(std::string text, const std::string& name){
	for(const std::string& item : { "Script\\" + name + ".h", "Script\\" + name + ".cpp" }){
		for(const char* tag : { "ClInclude", "ClCompile" }){
			const std::string open = std::string("    <") + tag + " Include=\"" + item + "\"";
			size_t at;
			while((at = text.find(open)) != std::string::npos){
				const std::string closeTag = std::string("</") + tag + ">";
				size_t end = text.find("/>", at);
				const size_t lineEnd = text.find('\n', at);
				if(end == std::string::npos || (lineEnd != std::string::npos && end > lineEnd)){
					end = text.find(closeTag, at);
					if(end == std::string::npos) break;
					end += closeTag.size();
				} else{
					end += 2;
				}
				if(end < text.size() && text[end] == '\r') ++end;
				if(end < text.size() && text[end] == '\n') ++end;
				text.erase(at, end - at);
			}
		}
	}
	return text;
}

MethodResult DispatchScript(SceneManager* scenes, const std::string& method, const Json& params){
	ScriptSystem* scriptSystem = ScriptSystemOf(scenes);

	if(method == "script.list"){
		bool loaded = false;
		const std::vector<std::string> names = LoadedScriptNames(scenes, &loaded);
		Json sources = Json::array();
		std::error_code ec;
		for(const auto& entry : std::filesystem::directory_iterator(ScriptProjectDirectory() / "Script", ec)){
			if(entry.is_regular_file(ec) && Lower(entry.path().extension().wstring()) == L".h") sources.push_back(PathToUtf8(entry.path().stem()));
		}
		if(const std::filesystem::path folder = scriptbuild::ProjectScriptRoot(); !folder.empty()){
			for(const auto& entry : std::filesystem::recursive_directory_iterator(folder, ec)){
				if(entry.is_regular_file(ec) && Lower(entry.path().extension().wstring()) == L".h") sources.push_back(PathToUtf8(entry.path().stem()));
			}
		}
		const std::shared_ptr<Job> building = RunningJob(kScriptBuildKind);
		return MethodResult::Ok(Json{
			{ "dll", ScriptSystem::DefaultScriptDllPath() },
			{ "loaded", loaded },
			{ "scripts", names },
			{ "sources", sources },
			{ "building", building ? Json(building->id) : Json(nullptr) },
		});
	}

	if(method == "script.autoBuild.status" || method == "script.autoBuild.set"){
		ScriptHotReloadService* service = ScriptHotReloadService::Active();
		if(!service) return MethodResult::AppError("script auto build is not available (editor build only)");
		if(method == "script.autoBuild.set"){
			if(!service->GetStatus().available) return MethodResult::AppError("script auto build is not available: Script/Script.vcxproj not found under the engine root");
			service->SetEnabled(params["enabled"].get<bool>());
		}
		const ScriptHotReloadService::Status status = service->GetStatus();
		return MethodResult::Ok(Json{
			{ "available", status.available }, { "enabled", status.enabled }, { "building", status.building },
			{ "sourcesDirty", status.sourcesDirty }, { "reloadPending", status.reloadPending }, { "lastJob", status.lastJob },
			{ "builds", status.builds }, { "failures", status.failures }, { "reloads", status.reloads }, { "message", status.message },
		});
	}

	if(method == "script.reload"){
		if(!scriptSystem) return MethodResult::AppError("the script system is unavailable");
		if(RunningJob(kScriptBuildKind)) return MethodResult::AppError("a script build is running; wait for job.status");
		const bool reloaded = scriptSystem->ReloadScriptDLL(ScriptSystem::DefaultScriptDllPath().c_str());
		if(!reloaded) return MethodResult::AppError("reloading Script.dll failed (see log.tail): " + ScriptSystem::DefaultScriptDllPath());
		bool loaded = false;
		return MethodResult::Ok(Json{ { "reloaded", true }, { "scripts", LoadedScriptNames(scenes, &loaded) } });
	}

	if(method == "script.build"){
		std::string error;
		const std::shared_ptr<Job> job = StartScriptBuild(&error);
		if(!job) return MethodResult::AppError(error);
		const std::filesystem::path projectFile = ScriptProjectDirectory() / "Script.vcxproj";
		return MethodResult::Ok(Json{ { "job", job->id }, { "project", PathToUtf8(projectFile) } });
	}

	if(method == "script.create"){
		EditorService* editor = EditorOf(scenes);
		if(!editor) return MethodResult::AppError(kNoEditorError);
		const std::string name = params["name"].get<std::string>();
		if(!IsIdentifier(name)) return MethodResult::InvalidParams("name is not a C++ identifier: " + name);
		std::string fieldLines, error;
		for(const Json& field : params.value("fields", Json::array())){
			const std::optional<std::string> line = FieldLine(field, &error);
			if(!line) return MethodResult::InvalidParams(error);
			fieldLines += *line;
		}
		// Project を開いていれば Project の Script フォルダへ。ビルドはフォルダの中を全部見るので、vcxproj は変えない。
		const bool inProject = !scriptbuild::ProjectScriptFolder().empty();
		const std::filesystem::path directory = ScriptProjectDirectory();
		const std::filesystem::path folder = inProject ? scriptbuild::ProjectScriptFolder() : directory / "Script";
		const std::filesystem::path header = folder / Utf8ToPath(name + ".h");
		const std::filesystem::path source = folder / Utf8ToPath(name + ".cpp");
		const std::filesystem::path projectFile = directory / "Script.vcxproj";
		const std::filesystem::path filtersFile = directory / "Script.vcxproj.filters";
		std::error_code ec;
		if(std::filesystem::exists(header, ec) || std::filesystem::exists(source, ec)) return MethodResult::AppError("script already exists: " + name);
		if(!std::filesystem::is_regular_file(projectFile, ec)) return MethodResult::AppError("Script/Script.vcxproj not found under the engine root");
		bool loaded = false;
		const std::vector<std::string> loadedNames = LoadedScriptNames(scenes, &loaded);
		if(std::find(loadedNames.begin(), loadedNames.end(), name) != loadedNames.end()) return MethodResult::AppError("a script with this name is already registered: " + name);

		const std::string projectBefore = ReadTextFile(projectFile);
		const std::string filtersBefore = std::filesystem::is_regular_file(filtersFile, ec) ? ReadTextFile(filtersFile) : std::string{};
		const std::optional<std::string> projectAfter = inProject ? projectBefore : InsertProjectItems(projectBefore, name, false);
		if(!projectAfter) return MethodResult::AppError("cannot add the files to Script.vcxproj (already listed, or no ClInclude / ClCompile item group)");
		const std::optional<std::string> filtersAfter = inProject || filtersBefore.empty() ? std::optional<std::string>{} : InsertProjectItems(filtersBefore, name, true);

		std::string onUpdate = params.value("onUpdate", std::string{});
		std::string onUpdateBody;
		{
			std::istringstream lines(onUpdate);
			std::string line;
			while(std::getline(lines, line)){
				if(!line.empty() && line.back() == '\r') line.pop_back();
				onUpdateBody += "\t" + line + "\r\n";
			}
		}
		const std::string bom = "\xEF\xBB\xBF";
		const std::string headerText = bom +
			"#pragma once\r\n"
			"\r\n"
			"// Created by script.create (Automation / MCP, ISSUE-099).\r\n"
			"#include \"Scene/Interface/IScriptComponent.h\"\r\n"
			"#include \"ScriptRegistry.h\"\r\n"
			"#include <string>\r\n"
			"\r\n"
			"class " + name + " : public IScriptComponent {\r\n"
			"\r\n"
			"\tconst char* GetScriptName() const override {\r\n"
			"\t\treturn \"" + name + "\";\r\n"
			"\t}\r\n"
			"\r\n"
			"\tBEGIN_SCRIPT_REFLECT(" + name + ")\r\n" +
			fieldLines +
			"\r\n"
			"public:\r\n"
			"\t" + name + "() {\r\n"
			"\t\tSCRIPT_INSPECTOR_FIELDS();\r\n"
			"\t}\r\n"
			"\r\n"
			"\tYAML::Node Encode() override {\r\n"
			"\t\tYAML::Node n;\r\n"
			"\t\tSCRIPT_ENCODE_FIELDS(n);\r\n"
			"\t\treturn n;\r\n"
			"\t}\r\n"
			"\r\n"
			"\tvoid Decode(const YAML::Node& n) override {\r\n"
			"\t\tSCRIPT_DECODE_FIELDS(n);\r\n"
			"\t}\r\n"
			"\r\n"
			"\tvoid OnStart() override;\r\n"
			"\tvoid OnUpdate(float deltaTime) override;\r\n"
			"};\r\n"
			"REGISTER_SCRIPT(\"" + name + "\", " + name + ")\r\n";
		const std::string sourceText = bom +
			"#include \"" + name + ".h\"\r\n"
			"\r\n"
			"void " + name + "::OnStart() {\r\n"
			"}\r\n"
			"\r\n"
			"void " + name + "::OnUpdate(float deltaTime) {\r\n"
			"\t(void)deltaTime;\r\n" +
			onUpdateBody +
			"}\r\n";

		auto apply = [=]() -> bool {
			std::error_code folderError;
			std::filesystem::create_directories(folder, folderError);
			if(!WriteTextFile(header, headerText) || !WriteTextFile(source, sourceText)) return false;
			if(!inProject && !WriteTextFile(projectFile, *projectAfter)) return false;
			if(filtersAfter) WriteTextFile(filtersFile, *filtersAfter);
			if(ScriptHotReloadService* service = ScriptHotReloadService::Active()) service->OnSourcesChanged();
			return true;
		};
		auto revert = [=](){
			std::error_code removeError;
			std::filesystem::remove(header, removeError);
			std::filesystem::remove(source, removeError);
			// 後から別の変更が入っていなければ元の内容へ。入っていれば足した行だけを外す。
			auto restore = [name](const std::filesystem::path& file, const std::string& before, const std::string& after){
				const std::string current = ReadTextFile(file);
				WriteTextFile(file, current == after ? before : RemoveProjectItems(current, name));
			};
			if(!inProject) restore(projectFile, projectBefore, *projectAfter);
			if(filtersAfter) restore(filtersFile, filtersBefore, *filtersAfter);
			if(ScriptHotReloadService* service = ScriptHotReloadService::Active()) service->OnSourcesChanged();
		};
		if(!apply()){
			revert();
			return MethodResult::AppError("cannot write the script files under " + PathToUtf8(folder));
		}
		editor->commandManager.Push(std::make_unique<FunctionCommand>("Script を作成: " + name, apply, revert));
		return MethodResult::Ok(Json{
			{ "name", name },
			{ "header", PathToUtf8(header) },
			{ "source", PathToUtf8(source) },
			{ "project", PathToUtf8(projectFile) },
			{ "undo", editor->commandManager.PeekUndoDescription() },
		});
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchScriptGroup(const AutomationContext& context, const std::string& method, const Json& params){
	if(!context.scenes) return MethodResult::AppError("SceneManager is unavailable");
	return DispatchScript(context.scenes, method, params);
}

const MethodGroupRegistration kScriptGroup({ "script", 82, kScriptMethods, &DispatchScriptGroup, kScriptDefs });

// ---------------------------------------------------------------------
// project.export / job.status
// ---------------------------------------------------------------------

const MethodSpec kBuildMethods[] = {
	{ "project.export",
	  "Export the project for the Portable Player in the background: GameEngineAssetPacker packs the start scene (plus scenes) "
	  "and everything they reference into <output>/<name>.gepak; with includePlayer the Player exe, its DLLs and shaders and a "
	  "Run.bat are copied next to it. Save scenes first (scene.save). Poll job.status. "
	  "Needs a built packer (Tools/Portable/Build-PortablePlayer.ps1, or params.packer / env GAMEENGINE_ASSET_PACKER).",
	  R"json({"properties": {
		"output": {"type": "string", "minLength": 1, "description": "Output folder (absolute, or relative to the project root)"},
		"name": {"type": "string", "minLength": 1, "description": "Pack name (default: project name)"},
		"scenes": {"type": "array", "items": {"type": "string", "minLength": 1}, "description": "Extra scene files to include (logical paths)"},
		"packer": {"type": "string", "description": "GameEngineAssetPacker.exe to use"},
		"includePlayer": {"type": "boolean", "description": "Copy the Portable Player next to the pack (default true, when found)"}
	  }, "required": ["output"]})json",
	  R"json({"type": "object", "properties": {
		"job": {"type": "integer"},
		"packer": {"type": "string"},
		"player": {"type": "string", "description": "Player exe that will be copied (empty when not found or not requested)"},
		"pack": {"type": "string", "description": "The .gepak that will be written"}
	  }, "required": ["job", "packer", "player", "pack"]})json",
	  R"json([{"code": -32000, "when": "not available: GameEngineAssetPacker.exe was not found (build the Portable Player first), or an export is running"}])json" },
	{ "game.export",
	  "Export the project as a standalone Windows game folder in the background: <Game>.exe (this engine without the editor), DLLs, "
	  "scripts, the project and the engine assets it references. Builds the Release engine and scripts first (minutes the first time), "
	  "then starts the exported game hidden to check it. Save scenes first (scene.save). Poll job.status; artifacts holds the exe. "
	  "Version, company, Steam App ID, icon and extra assets come from Game: in Project.geproject.",
	  R"json({"properties": {
		"output": {"type": "string", "minLength": 1, "description": "Output folder (absolute, or relative to the project root; default Build/Windows). An earlier export there is replaced; any other non-empty folder is refused"},
		"configuration": {"type": "string", "enum": ["Release", "Debug"], "description": "Default Release. Debug uses the existing Debug build and is only for testing"},
		"build": {"type": "boolean", "description": "Build Release first (default true)"},
		"check": {"type": "boolean", "description": "Start the exported game hidden for a few seconds (default true)"}
	  }})json",
	  R"json({"type": "object", "properties": {
		"job": {"type": "integer"},
		"output": {"type": "string"}
	  }, "required": ["job", "output"]})json",
	  R"json([{"code": -32000, "when": "no project is open, or an export or script build is running"}])json" },
	{ "job.status", "State and output of a background job (script.build, project.export, game.export).",
	  R"json({"properties": {
		"job": {"type": "integer", "minimum": 1},
		"tail": {"type": "integer", "minimum": 0, "description": "Output lines to return (default 40)"}
	  }, "required": ["job"]})json",
	  R"json({"type": "object", "properties": {
		"job": {"type": "integer"},
		"kind": {"type": "string", "enum": ["script-build", "export"]},
		"state": {"type": "string", "enum": ["running", "succeeded", "failed"]},
		"exitCode": {"type": "integer", "description": "-1 while running or when the tool did not start"},
		"seconds": {"type": "number"},
		"error": {"type": "string"},
		"output": {"type": "array", "items": {"type": "string"}},
		"artifacts": {"type": "array", "items": {"type": "string"}, "description": "Files the job writes"}
	  }, "required": ["job", "kind", "state", "exitCode", "seconds", "error", "output", "artifacts"]})json",
	  R"json([{"code": -32000, "when": "unknown job id"}])json" },
};

// Build-PortablePlayer.ps1 の出力先 %LOCALAPPDATA%\GameEngineVerify\portable\<leaf>-<hash>\build\Debug を探す (新しいものを優先)。
std::filesystem::path FindPacker(const std::string& requested){
	std::error_code ec;
	if(!requested.empty()){
		const std::filesystem::path given = Utf8ToPath(requested);
		return std::filesystem::is_regular_file(given, ec) ? given : std::filesystem::path{};
	}
	wchar_t buffer[MAX_PATH * 2]{};
	if(GetEnvironmentVariableW(L"GAMEENGINE_ASSET_PACKER", buffer, MAX_PATH * 2)){
		const std::filesystem::path fromEnvironment(buffer);
		if(std::filesystem::is_regular_file(fromEnvironment, ec)) return fromEnvironment;
	}
	if(!GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH * 2)) return {};
	std::wstring leaf = project::EngineRoot().filename().wstring();
	if(leaf.empty()) leaf = project::EngineRoot().parent_path().filename().wstring();
	for(auto& c : leaf){
		if(!(iswalnum(c) && c < 128) && c != L'_' && c != L'.' && c != L'-') c = L'_';
	}
	const std::wstring prefix = Lower(leaf + L"-");
	std::filesystem::path best;
	std::filesystem::file_time_type bestTime{};
	for(const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(buffer) / L"GameEngineVerify" / L"portable", ec)){
		if(!entry.is_directory(ec) || Lower(entry.path().filename().wstring()).rfind(prefix, 0) != 0) continue;
		const std::filesystem::path candidate = entry.path() / L"build" / L"Debug" / L"GameEngineAssetPacker.exe";
		if(!std::filesystem::is_regular_file(candidate, ec)) continue;
		const auto time = std::filesystem::last_write_time(candidate, ec);
		if(best.empty() || time > bestTime){
			best = candidate;
			bestTime = time;
		}
	}
	return best;
}

MethodResult DispatchBuild(SceneManager*, const std::string& method, const Json& params){
	if(method == "job.status"){
		const std::shared_ptr<Job> job = FindJob(params["job"].get<std::uint64_t>());
		if(!job) return MethodResult::AppError("unknown job " + std::to_string(params["job"].get<std::uint64_t>()));
		const std::size_t tail = params.value("tail", static_cast<std::size_t>(40));
		std::lock_guard lock(job->mutex);
		Json output = Json::array();
		const std::size_t first = job->lines.size() > tail ? job->lines.size() - tail : 0;
		for(std::size_t index = first; index < job->lines.size(); ++index) output.push_back(job->lines[index]);
		const double seconds = job->state == "running"
			? std::chrono::duration<double>(std::chrono::steady_clock::now() - job->started).count() : job->seconds;
		return MethodResult::Ok(Json{
			{ "job", job->id }, { "kind", job->kind }, { "state", job->state }, { "exitCode", job->exitCode },
			{ "seconds", seconds }, { "error", job->error }, { "output", output }, { "artifacts", job->artifacts },
		});
	}

	if(method == "game.export"){
		gameexport::Options options;
		options.output = gameexport::DefaultOutput();
		if(params.contains("output")){
			const std::filesystem::path given = Utf8ToPath(params["output"].get<std::string>());
			options.output = (given.is_absolute() ? given : project::ProjectRoot() / given).lexically_normal();
		}
		options.configuration = params.value("configuration", options.configuration);
		options.build = params.value("build", true);
		options.check = params.value("check", true);
		std::string error;
		const std::shared_ptr<Job> job = gameexport::StartGameExport(options, &error);
		if(!job) return MethodResult::AppError(error);
		return MethodResult::Ok(Json{ { "job", job->id }, { "output", PathToUtf8(options.output) } });
	}

	if(method == "project.export"){
		const std::filesystem::path packer = FindPacker(params.value("packer", std::string{}));
		if(packer.empty()){
			return MethodResult::AppError("project export is not available: GameEngineAssetPacker.exe was not found. Build the Portable Player "
				"with Tools/Portable/Build-PortablePlayer.ps1, or pass params.packer / set GAMEENGINE_ASSET_PACKER");
		}
		if(std::shared_ptr<Job> running = RunningJob("export")) return MethodResult::AppError("an export is already running (job " + std::to_string(running->id) + ")");
		const std::filesystem::path given = Utf8ToPath(params["output"].get<std::string>());
		const std::filesystem::path output = (given.is_absolute() ? given : project::ProjectRoot() / given).lexically_normal();
		std::string name = params.value("name", project::HasProject() ? project::ActiveManifest().name : std::string("Game"));
		for(char& c : name) if(std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) c = '_';
		if(name.empty()) name = "Game";
		const std::filesystem::path pack = output / Utf8ToPath(name + ".gepak");
		const std::filesystem::path list = output / Utf8ToPath(name + ".txt");
		std::error_code ec;
		std::filesystem::path player;
		if(params.value("includePlayer", true)){
			const std::filesystem::path candidate = packer.parent_path() / L"GameEnginePlayer.exe";
			if(std::filesystem::is_regular_file(candidate, ec)) player = candidate;
		}
		std::wstring command = Quote(packer) + L" --project " + Quote(project::ProjectRoot()) + L" --engine-root " + Quote(project::EngineRoot()) +
			L" --out " + Quote(pack) + L" --list " + Quote(list);
		for(const Json& scene : params.value("scenes", Json::array())) command += L" --scene \"" + Widen(scene.get<std::string>()) + L"\"";

		std::shared_ptr<Job> job = NewJob("export");
		job->artifacts = { PathToUtf8(pack), PathToUtf8(list) };
		const std::filesystem::path workingDirectory = project::ProjectRoot();
		std::thread([job, command, output, pack, player, name, workingDirectory](){
			std::error_code createError;
			std::filesystem::create_directories(output, createError);
			if(createError){
				job->Finish(false, -1, "cannot create " + PathToUtf8(output) + ": " + createError.message());
				return;
			}
			std::string error;
			job->AppendLine("[project.export] " + Narrow(command));
			const int exitCode = RunProcess(command, workingDirectory, [&job](const std::string& line){ job->AppendLine(line); }, &error);
			if(exitCode != 0){
				job->Finish(false, exitCode, error.empty() ? "GameEngineAssetPacker failed (exit " + std::to_string(exitCode) + ")" : error);
				return;
			}
			if(!player.empty()){
				std::error_code copyError;
				const std::filesystem::path playerDirectory = player.parent_path();
				std::filesystem::copy_file(player, output / player.filename(), std::filesystem::copy_options::overwrite_existing, copyError);
				for(const auto& entry : std::filesystem::directory_iterator(playerDirectory, copyError)){
					if(entry.is_regular_file() && Lower(entry.path().extension().wstring()) == L".dll"){
						std::filesystem::copy_file(entry.path(), output / entry.path().filename(), std::filesystem::copy_options::overwrite_existing, copyError);
					}
				}
				if(std::filesystem::is_directory(playerDirectory / L"shaders")){
					std::filesystem::copy(playerDirectory / L"shaders", output / L"shaders",
						std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, copyError);
				}
				const std::string runBat = "@echo off\r\n\"%~dp0" + PathToUtf8(player.filename()) + "\" --pack \"%~dp0" + name + ".gepak\" %*\r\n";
				WriteTextFile(output / L"Run.bat", runBat);
				std::lock_guard lock(job->mutex);
				job->artifacts.push_back(PathToUtf8(output / player.filename()));
				job->artifacts.push_back(PathToUtf8(output / L"Run.bat"));
				if(copyError){
					job->lines.push_back("[project.export] copying the player failed: " + copyError.message());
				}
			}
			std::error_code sizeError;
			job->AppendLine("[project.export] wrote " + PathToUtf8(pack) + " (" + std::to_string(std::filesystem::file_size(pack, sizeError)) + " bytes)");
			job->Finish(std::filesystem::is_regular_file(pack, sizeError), 0, std::filesystem::is_regular_file(pack, sizeError) ? std::string{} : "the pack was not written");
		}).detach();
		return MethodResult::Ok(Json{
			{ "job", job->id }, { "packer", PathToUtf8(packer) }, { "player", player.empty() ? std::string{} : PathToUtf8(player) }, { "pack", PathToUtf8(pack) },
		});
	}

	return MethodResult::Fail(-32601, "method not found: " + method);
}

std::optional<MethodResult> DispatchBuildGroup(const AutomationContext& context, const std::string& method, const Json& params){
	return DispatchBuild(context.scenes, method, params);
}

const MethodGroupRegistration kBuildGroup({ "build", 84, kBuildMethods, &DispatchBuildGroup });

} // namespace
} // namespace automation
