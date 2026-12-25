// ISSUE-054: ファイル監視の生イベントのまとめ方 (FileChangeDebouncer) と、
// Hot Reload の分類規則・依存の解析 (HotReloadRules.h) のスモークテスト。OS に依存しない。
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "Engine/Assets/FileWatchDebounce.h"
#include "Engine/Assets/HotReloadRules.h"
#include "Engine/Build/ScriptBuildRules.h"

using namespace assets::filewatch;
using assets::hotreload::Category;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int g_failures = 0;

static void Check(bool condition, const char* message){
	std::printf("%s: %s\n", condition ? "ok" : "FAILED", message);
	if(!condition) ++g_failures;
}

static const fs::path kRoot = L"C:/Project/Asset";

static RawEvent Event(const wchar_t* name, RawAction action){
	return RawEvent{ "project.asset", kRoot / name, action };
}

static const FileChange* Find(const FileChangeBatch& batch, const wchar_t* name){
	for(const FileChange& change : batch.changes){
		if(PathKey(change.path) == PathKey(kRoot / name)) return &change;
	}
	return nullptr;
}

static void TestCoalescing(){
	const Clock::time_point t0{};
	{
		FileChangeDebouncer debouncer;
		debouncer.Add(Event(L"Texture/a.png", RawAction::Modified), t0);
		debouncer.Add(Event(L"Texture/a.png", RawAction::Modified), t0 + 10ms);
		debouncer.Add(Event(L"texture/A.PNG", RawAction::Modified), t0 + 20ms); // 大文字小文字違いも同じファイル
		const FileChangeBatch batch = debouncer.Take();
		Check(batch.changes.size() == 1 && batch.changes[0].kind == ChangeKind::Modified, "repeated writes -> one Modified");
		Check(debouncer.Empty(), "Take empties the debouncer");
	}
	{
		// Photoshop 等: 一時ファイルに書いて、元を消して、rename で置き換える。
		FileChangeDebouncer debouncer;
		debouncer.Add(Event(L"Texture/a.png.tmp", RawAction::Added), t0);
		debouncer.Add(Event(L"Texture/a.png.tmp", RawAction::Modified), t0 + 1ms);
		debouncer.Add(Event(L"Texture/a.png", RawAction::Removed), t0 + 2ms);
		debouncer.Add(Event(L"Texture/a.png.tmp", RawAction::RenamedOld), t0 + 3ms);
		debouncer.Add(Event(L"Texture/a.png", RawAction::RenamedNew), t0 + 3ms);
		const FileChangeBatch batch = debouncer.Take();
		const FileChange* change = Find(batch, L"Texture/a.png");
		Check(batch.changes.size() == 1, "temp file + rename -> one change");
		Check(change && change->kind == ChangeKind::Modified, "temp file + rename -> the target is Modified");
		Check(change && PathKey(change->renamedFrom) == PathKey(kRoot / L"Texture/a.png.tmp") &&
			IsTemporaryFileName(change->renamedFrom), "renamedFrom keeps the temp file name");
	}
	{
		// VS / Office 系: 元を backup へ rename、新しく作って、backup を消す。
		FileChangeDebouncer debouncer;
		debouncer.Add(Event(L"Model/cube.mtl", RawAction::RenamedOld), t0);
		debouncer.Add(Event(L"Model/cube.mtl~", RawAction::RenamedNew), t0);
		debouncer.Add(Event(L"Model/cube.mtl", RawAction::Added), t0 + 1ms);
		debouncer.Add(Event(L"Model/cube.mtl", RawAction::Modified), t0 + 2ms);
		debouncer.Add(Event(L"Model/cube.mtl~", RawAction::Removed), t0 + 3ms);
		const FileChangeBatch batch = debouncer.Take();
		const FileChange* change = Find(batch, L"Model/cube.mtl");
		Check(batch.changes.size() == 1 && change && change->kind == ChangeKind::Modified, "backup rename + recreate -> one Modified");
	}
	{
		FileChangeDebouncer debouncer;
		debouncer.Add(Event(L"Texture/new.png", RawAction::Added), t0);
		debouncer.Add(Event(L"Texture/new.png", RawAction::Modified), t0 + 1ms);
		debouncer.Add(Event(L"Texture/old.png", RawAction::Removed), t0 + 2ms);
		debouncer.Add(Event(L"Texture/flash.png", RawAction::Added), t0 + 3ms);
		debouncer.Add(Event(L"Texture/flash.png", RawAction::Removed), t0 + 4ms);
		const FileChangeBatch batch = debouncer.Take();
		const FileChange* added = Find(batch, L"Texture/new.png");
		const FileChange* removed = Find(batch, L"Texture/old.png");
		Check(added && added->kind == ChangeKind::Added, "new file -> Added");
		Check(removed && removed->kind == ChangeKind::Removed, "deleted file -> Removed");
		Check(!Find(batch, L"Texture/flash.png"), "created and deleted in one window -> dropped");
		Check(batch.changes.size() == 2 && batch.changes[0].path.filename() == L"new.png", "changes keep the first-event order");
	}
	{
		// 移動: 元は Removed、先は Added (renamedFrom = 元)。
		FileChangeDebouncer debouncer;
		debouncer.Add(Event(L"Texture/a.png", RawAction::RenamedOld), t0);
		debouncer.Add(Event(L"Texture/b.png", RawAction::RenamedNew), t0);
		const FileChangeBatch batch = debouncer.Take();
		const FileChange* from = Find(batch, L"Texture/a.png");
		const FileChange* to = Find(batch, L"Texture/b.png");
		Check(from && from->kind == ChangeKind::Removed, "move: source Removed");
		Check(to && to->kind == ChangeKind::Added && PathKey(to->renamedFrom) == PathKey(kRoot / L"Texture/a.png"),
			"move: destination Added with renamedFrom");
	}
	{
		FileChangeDebouncer debouncer;
		debouncer.AddOverflow("project.asset", t0);
		debouncer.AddOverflow("project.asset", t0);
		const FileChangeBatch batch = debouncer.Take();
		Check(batch.overflowRoots.size() == 1 && batch.changes.empty() && !batch.Empty(), "overflow is reported once per root");
	}
}

static void TestTiming(){
	const Clock::time_point t0 = Clock::time_point{} + 1h;
	FileChangeDebouncer debouncer(200ms, 2000ms);
	Check(!debouncer.Ready(t0), "empty debouncer is never ready");
	debouncer.Add(Event(L"a.png", RawAction::Modified), t0);
	Check(!debouncer.Ready(t0 + 100ms), "not ready inside the quiet period");
	Check(debouncer.Ready(t0 + 200ms), "ready after the quiet period");
	// 書き込みが続くと quiet にならないが、maxDelay で出す。
	FileChangeDebouncer busy(200ms, 2000ms);
	Clock::time_point now = t0;
	bool readyEarly = false;
	for(int i = 0; i < 19; ++i){
		busy.Add(Event(L"big.fbx", RawAction::Modified), now);
		now += 100ms;
		readyEarly = readyEarly || busy.Ready(now);
	}
	Check(!readyEarly, "continuous writes keep postponing the batch");
	busy.Add(Event(L"big.fbx", RawAction::Modified), now);
	Check(busy.Ready(t0 + 2000ms), "continuous writes are flushed after maxDelay");
	busy.Take();
	busy.Add(Event(L"big.fbx", RawAction::Modified), now + 10s);
	Check(!busy.Ready(now + 10s + 50ms), "the next batch starts a new window");
}

static void TestRules(){
	Check(IsTemporaryFileName(L"a.png.tmp") && IsTemporaryFileName(L"a.png~") && IsTemporaryFileName(L"~$scene.psd") &&
		IsTemporaryFileName(L".a.png.swp") && IsTemporaryFileName(L"4913") && IsTemporaryFileName(L"A.TMP"),
		"temporary file names");
	Check(!IsTemporaryFileName(L"a.png") && !IsTemporaryFileName(L"tmp.png") && !IsTemporaryFileName(L"cube.obj"),
		"asset file names are not temporary");
	Check(IsUnder(L"C:/Project/Asset/Texture/a.png", L"c:\\project\\asset") && !IsUnder(L"C:/Project/AssetX/a.png", L"C:/Project/Asset"),
		"IsUnder is case-insensitive and stops at a separator");

	using assets::hotreload::Classify;
	const fs::path shaderRoot = L"C:/Engine/Source/Shader";
	Check(Classify(L"C:/P/Asset/Texture/a.PNG", false) == Category::Texture, "texture");
	Check(Classify(L"C:/P/Asset/Model/cube.obj", false) == Category::Model, "model");
	Check(Classify(L"C:/P/Asset/Model/cube.mtl", false) == Category::ModelMaterial, "obj material");
	Check(Classify(L"C:/P/Asset/Texture/a.png.meta", false) == Category::Meta, "meta");
	Check(Classify(L"C:/P/Asset/Texture/NewFolder", false) == Category::Folder, "folder (no extension)");
	Check(Classify(L"C:/P/Asset/imgui.ini", false) == Category::Ignore, "imgui.ini is ignored");
	Check(Classify(L"C:/P/Asset/EngineConfig.yaml", false) == Category::Ignore, "yaml is ignored");
	Check(Classify(L"C:/P/Asset/Texture/a.png.tmp", false) == Category::Ignore, "temp file is ignored");
	Check(Classify(L"C:/E/Asset/Shader/GBufferPS.cso", false) == Category::CompiledShader, "cso");
	Check(Classify(shaderRoot / L"Material/PBRShader.hlsli", true, shaderRoot) == Category::ShaderSource, "material shader source");
	Check(Classify(shaderRoot / L"commonDefine.h", true, shaderRoot) == Category::ShaderSource, "shader header");
	Check(Classify(shaderRoot / L"AutoGen/DeferredRenderingPS_0.hlsl", true, shaderRoot) == Category::Ignore, "generated shader is ignored");
	Check(Classify(shaderRoot / L"AutoGenHotReloadTest/ForwardRenderingPS_5.hlsl", true, shaderRoot) == Category::Ignore,
		"any AutoGen* output folder is ignored");
	Check(Classify(shaderRoot / L"AutoGen/ShaderCompileCache.yaml", true, shaderRoot) == Category::Ignore, "shader cache is ignored");

	const std::vector<std::string> includes = assets::hotreload::ParseShaderIncludes(
		"#include \"../commonDefine.h\"\r\n"
		"  #  include \"Material/MaterialFunc.hlsli\" // trailing\n"
		"// #include \"commented.hlsli\"\n"
		"/* #include \"block.hlsli\"\n"
		"   #include \"still-block.hlsli\" */ #include \"after-block.hlsli\"\n"
		"#include <system.h>\n"
		"float4 main() : SV_Target { return 0; } // \"#include \\\"no\\\"\"\n"
		"#include \"last.hlsli\"");
	// コメントは空白 1 つになるので、ブロックコメントの直後の #include は (C と同じく) 有効。
	Check(includes.size() == 4 && includes[0] == "../commonDefine.h" && includes[1] == "Material/MaterialFunc.hlsli" &&
		includes[2] == "after-block.hlsli" && includes[3] == "last.hlsli", "ParseShaderIncludes skips comments and <...>");

	const std::vector<std::string> libraries = assets::hotreload::ParseObjMaterialLibraries(
		"# Blender\r\nmtllib cube.mtl\r\no Cube\r\nv 0 0 0\r\n  mtllib  my material.mtl\nusemtl Red\n");
	Check(libraries.size() == 2 && libraries[0] == "cube.mtl" && libraries[1] == "my material.mtl", "ParseObjMaterialLibraries");

	using assets::hotreload::ShaderStageFromName;
	Check(ShaderStageFromName(L"GBufferPS.cso") == 'p' && ShaderStageFromName(L"commonVS.hlsl") == 'v' &&
		ShaderStageFromName(L"SkinningCS.hlsl") == 'c' && ShaderStageFromName(L"Blur.hlsl") == 0, "shader stage from name");
}

// ISSUE-068: ビルドの出力に反応すると、ビルド → 変更検知 → ビルドの繰り返しになる。
static void TestScriptRules(){
	using scriptbuild::Category;
	const fs::path root = L"C:/Engine/Script";
	auto is = [&root](const wchar_t* name, Category expected){ return scriptbuild::Classify(root / name, root) == expected; };
	Check(is(L"Script/Enemy.cpp", Category::Source) && is(L"Script/Enemy.H", Category::Source) &&
		is(L"ScriptRegistry.h", Category::Source) && is(L"Script.vcxproj", Category::Source), "script sources trigger a build");
	Check(is(L"Script.dll", Category::Ignore) && is(L"Bin/Debug/Script.dll", Category::Ignore), "the built module is not a source");
	Check(scriptbuild::SamePath(L"C:/Engine/Script/Bin/../Bin/Debug/Script.dll", L"c:\\engine\\script\\bin\\debug\\script.DLL") &&
		!scriptbuild::SamePath(L"C:/A/Script.dll", L"C:/B/Script.dll"), "the module is recognised by its path");
	Check(is(L"x64/Debug/Generated.cpp", Category::Ignore) && is(L".hotreload/Script_1_1.dll", Category::Ignore) &&
		is(L"Script.pdb", Category::Ignore) && is(L"Script.lib", Category::Ignore) && is(L"Script", Category::Ignore) &&
		is(L"Script/Enemy.cpp~", Category::Ignore), "build output, folders and temp files are ignored");
	Check(scriptbuild::Classify(L"C:/Engine/Source/a.cpp", root) == Category::Ignore, "files outside Script are ignored");

	Check(scriptbuild::IsErrorLine("C:\\a b\\Enemy.cpp(3,5): error C2065: 'x': undeclared identifier"), "compiler error line");
	Check(scriptbuild::IsErrorLine("LINK : fatal error LNK1104: cannot open file 'Script.dll'"), "linker error line");
	Check(!scriptbuild::IsErrorLine("Enemy.cpp(3,5): warning C4100: error is unused") &&
		!scriptbuild::IsErrorLine("    0 error(s)") && !scriptbuild::IsErrorLine("error "), "other lines are not errors");
}

int main(){
	TestCoalescing();
	TestTiming();
	TestRules();
	TestScriptRules();
	if(g_failures != 0){
		std::printf("FileWatchDebounceSmokeTest: %d check(s) failed\n", g_failures);
		return 1;
	}
	std::printf("FileWatchDebounceSmokeTest: all checks passed\n");
	return 0;
}
