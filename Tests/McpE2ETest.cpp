// MCP だけでエンジンを操作する通しテスト (ISSUE-098 / 099)。CI では動かさない (Debug の Engine が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test McpE2ETest
//
// 1. MCP サーバーの engine_launch で、Templates/BlankProject の写しを非表示のエディタで開く。
// 2. 全メソッドの記述 (説明・引数と結果の JSON Schema) と、メソッドから作ったツールを調べる。
// 3. 「Coin Garden」を作る: 部品とスクリプト、Prefab、素材、保存と読み直し。各編集は undo / redo する。
//    呼び出しの結果はすべて、そのメソッドの result schema で検証する。
// 4. Templates の関節・キャラクター・UI のシーンで、physics / ui / input / profiler / schema のメソッドを呼ぶ。
// Script.vcxproj に足した CoinSpinner は undo で消え、失敗しても最後に元へ戻す。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 1800
#include <functional>
#include "McpTestClient.h"

#include <cmath>
#include <map>
#include <set>

#include "Automation/AutomationSchema.cpp"

using namespace mcp_test;

namespace {

const fs::path kScript = kRepository / "Script";
const std::string kSpinner = "CoinSpinner";
const std::string kCube = "Asset/Model/Basic/block.obj";

std::string Path(const fs::path& path){
	const std::u8string text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}
std::string Read(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), {});
}
bool Near(const Json& value, double expected){ return std::abs(value.get<double>() - expected) < 1e-3; }

// ツール呼び出し。結果を schema で検証し、呼んだメソッドを数える。
class Author {
public:
	Author(Bridge& bridge, fs::path project) : m_Bridge(bridge), m_Project(std::move(project)){}

	void CheckMethods(){
		const Json discovered = Call("rpc.discover");
		Check(discovered["problems"].empty(), "no schema registration problems");
		std::map<std::string, Json> tools;
		for(const Json list = m_Bridge.Result("tools/list")["tools"]; const Json& tool : list) tools[tool["name"]] = tool;
		for(const Json& method : discovered["descriptors"]){
			const std::string name = method["name"];
			const Json& params = method["params"];
			if(method["description"] == "" || params["type"] != "object" || params["additionalProperties"] != false || !method["result"].is_object()
				|| method.dump().find("$ref") != std::string::npos) throw std::runtime_error(name + ": incomplete descriptor");
			for(const Json& error : method["errors"]) if(!error["code"].is_number_integer() || error["when"] == "") throw std::runtime_error(name + ": bad errors entry");
			const Json* tool = nullptr;
			for(const auto& [toolName, candidate] : tools) if(candidate.value("title", "") == name) tool = &candidate;
			if(!tool || (*tool)["inputSchema"] != params || tool->value("outputSchema", Json()) != method["result"]) throw std::runtime_error(name + ": no matching tool");
			m_Results[name] = method["result"];
		}
		Check(tools.size() == m_Results.size() + 1, std::to_string(m_Results.size()) + " methods are complete and each has a matching tool");
	}

	Json Call(const std::string& method, const Json& arguments = Json::object()){
		const Json reply = m_Bridge.Result("tools/call", {{"name", method}, {"arguments", arguments}});
		m_Content = reply["content"];
		const std::string text = m_Content[0]["text"];
		if(reply["isError"] == true) throw std::runtime_error(method + ": " + text);
		const Json& result = reply["structuredContent"];
		if(m_Results.contains(method)){
			const std::string problem = automation::schema::Validate(m_Results[method], result, "result");
			if(!problem.empty()) throw std::runtime_error(method + ": the result does not match its schema: " + problem);
		}
		m_Called.insert(method);
		return result;
	}
	// 断られるはずの呼び出し。
	void Refused(const std::string& method, int code, const Json& arguments, const std::string& fragment = ""){
		const Json reply = m_Bridge.Result("tools/call", {{"name", method}, {"arguments", arguments}});
		const std::string text = reply["content"][0]["text"];
		m_Called.insert(method);
		Check(reply["isError"] == true && text.find(std::to_string(code)) != std::string::npos && text.find(fragment) != std::string::npos,
			method + " is refused: " + text.substr(0, 110));
	}

	Json Find(const std::string& name){ return Call("entity.query", {{"name", name}})["entities"]; }
	Json One(const std::string& name){
		const Json found = Find(name);
		if(found.size() != 1) throw std::runtime_error("expected one entity named " + name + ", found " + std::to_string(found.size()));
		return found[0];
	}
	Json Id(const std::string& name){ return One(name)["id"]; }
	Json Fields(const std::string& name, const std::string& component){
		return Call("component.get", {{"id", Id(name)}, {"component", component}})["components"][component];
	}
	bool Has(const std::string& name, const std::string& component){ return Call("component.get", {{"id", Id(name)}})["components"].contains(component); }
	// 直前の編集を戻して before、やり直して after を確かめる。
	void UndoRedo(const std::string& what, const std::function<bool()>& before, const std::function<bool()>& after){
		if(Call("editor.undo")["undone"] != true || !before()) throw std::runtime_error("undo failed: " + what);
		if(Call("editor.redo")["redone"] != true || !after()) throw std::runtime_error("redo failed: " + what);
		Check(true, "undo / redo: " + what);
	}
	void WaitPlayState(const std::string& state){
		for(int i = 0; i < 300; ++i, std::this_thread::sleep_for(100ms)){
			const Json current = Call("play.state");
			if(current["state"] == state && current["transitioning"] == false) return;
		}
		throw std::runtime_error("play.state did not reach " + state);
	}
	fs::path File(const std::string& logical) const { return m_Project / fs::path(logical); }
	const Json& Content() const { return m_Content; }
	const std::set<std::string>& Called() const { return m_Called; }

private:
	Bridge& m_Bridge;
	fs::path m_Project;
	std::map<std::string, Json> m_Results;
	std::set<std::string> m_Called;
	Json m_Content;
};

Json Component(const std::string& name, const Json& fields = Json::object()){ return {{"component", name}, {"fields", fields}}; }

void CheckValidation(Author& a){
	a.Refused("entity.get", -32602, Json::object(), "missing required property 'id'");
	a.Refused("entity.get", -32602, {{"id", "7"}}, "expected integer");
	a.Refused("scene.load", -32602, {{"path", "x.scene"}, {"addtive", true}}, "unknown property 'addtive'");
	a.Refused("log.tail", -32602, {{"minLevel", 9}}, "must be <= 5");
	a.Refused("capture.view", -32602, {{"path", "C:/x.png"}, {"view", "side"}}, "must be one of");
}

void BuildScene(Author& a){
	Check(a.Call("scene.new", {{"name", "CoinGarden"}, {"template", "empty"}})["entityCount"] == 0, "scene.new empty");
	std::set<std::string> types;
	for(const Json list = a.Call("component.types")["types"]; const Json& type : list) types.insert(type["name"]);
	Check(types.contains("CameraComponent") && types.contains("ScriptComponent"), "component.types");
	a.Call("entity.create", {{"name", "Camera"}, {"position", {0, 6, -12}}, {"rotationEuler", {0.45, 0, 0}}, {"components", {Component("CameraComponent")}}});
	a.Call("entity.create", {{"name", "Sun"}, {"rotationEuler", {0.9, 0.4, 0}}, {"components", {Component("LightComponent")}}});
	const Json floor = a.Call("entity.create", {{"name", "Floor"}, {"position", {0, -0.1, 0}}, {"scale", {12, 0.2, 12}}, {"strict", true}, {"components", {
		Component("ModelRendererComponent", {{"FilePath", kCube}}),
		Component("ColliderComponent", {{"isDynamic", false}, {"colliders", {{{"type", 0}, {"size", {1, 1, 1}}}}}})}}});
	Check(floor["ignored"].empty() && a.Fields("Floor", "ModelRendererComponent")["FilePath"] == kCube, "entity.create with a model and a collider");

	a.Call("entity.create", {{"name", "Player"}, {"position", {0, 1, 0}}, {"components", {Component("ModelRendererComponent", {{"FilePath", kCube}})}}});
	const Json collider = a.Call("component.add", {{"id", a.Id("Player")}, {"component", "ColliderComponent"}, {"fields", {{"isDynamic", true}, {"colliders", {{{"type", 1}, {"radius", 0.5}}}}}}});
	Check(Near(collider["fields"]["colliders"][0]["radius"], 0.5), "component.add with a sphere collider");
	a.UndoRedo("component.add", [&]{ return !a.Has("Player", "ColliderComponent"); }, [&]{ return a.Has("Player", "ColliderComponent"); });

	a.Call("script.attach", {{"id", a.Id("Player")}, {"script", "Character"}, {"fields", {{"speed", 7.5}, {"hp", 3}}}, {"strict", true}});
	a.UndoRedo("script.attach", [&]{ return !a.Has("Player", "ScriptComponent"); }, [&]{ return Near(a.Fields("Player", "ScriptComponent")["Character"]["speed"], 7.5); });
	a.Refused("script.attach", -32602, {{"id", a.Id("Player")}, {"script", "Character"}, {"fields", {{"bogus", 1}}}, {"strict", true}});
	a.Refused("script.attach", -32000, {{"id", a.Id("Player")}, {"script", "NoSuchScript"}});

	a.Call("entity.rename", {{"id", a.Id("Player")}, {"name", "Hero"}});
	a.UndoRedo("entity.rename", [&]{ return a.Find("Player").size() == 1; }, [&]{ return a.Find("Hero").size() == 1; });
	a.Call("component.set", {{"id", a.Id("Hero")}, {"component", "TransformComponent"}, {"fields", {{"Position", {{"y", 2.5}}}}}});
	a.UndoRedo("component.set keeps the other axes", [&]{ return Near(a.One("Hero")["transform"]["position"][1], 1); },
		[&]{ return Near(a.One("Hero")["transform"]["position"][1], 2.5) && Near(a.One("Hero")["transform"]["position"][0], 0); });
	Check(a.Call("component.set", {{"id", a.Id("Hero")}, {"component", "TransformComponent"}, {"fields", {{"NotAField", 1}}}})["ignored"] == Json({"NotAField"}), "component.set reports ignored fields");
	a.Refused("component.set", -32602, {{"id", a.Id("Hero")}, {"component", "TransformComponent"}, {"fields", {{"Parent", 0}}}}, "Parent");
	a.Refused("component.remove", -32000, {{"id", a.Id("Hero")}, {"component", "TransformComponent"}});
}

bool CoinsInPlace(Author& a){
	for(int i = 0; i < 3; ++i){
		const Json world = a.One("Coin" + std::to_string(i))["transform"]["worldPosition"];
		if(!Near(world[0], i * 2 - 2) || !Near(world[2], 4)) return false;
	}
	return true;
}

void BuildCoins(Author& a){
	const std::string prefab = "Asset/Prefab/Coin.prefab";
	a.Call("entity.create", {{"name", "Coin"}, {"position", {0, 0.6, 0}}, {"scale", {0.4, 0.4, 0.1}}, {"components", {Component("ModelRendererComponent", {{"FilePath", kCube}}),
		Component("ColliderComponent", {{"isDynamic", false}, {"colliders", {{{"type", 1}, {"radius", 0.5}, {"isTrigger", true}}}}})}}});
	a.Call("prefab.create", {{"id", a.Id("Coin")}, {"path", prefab}});
	auto linked = [&](const std::string& name){ return a.Call("prefab.status", {{"id", a.Id(name)}})["instance"] == true; };
	a.UndoRedo("prefab.create", [&]{ return !linked("Coin") && fs::exists(a.File(prefab)); }, [&]{ return linked("Coin"); });
	a.Call("entity.delete", {{"id", a.Id("Coin")}});
	a.Call("entity.create", {{"name", "Coins"}, {"position", {0, 0, 4}}});
	for(int i = 0; i < 3; ++i) a.Call("prefab.instantiate", {{"path", prefab}, {"position", {i * 2.0 - 2, 0.6, 0}}, {"name", "Coin" + std::to_string(i)}});
	a.UndoRedo("prefab.instantiate", [&]{ return a.Find("Coin2").empty(); }, [&]{ return a.Find("Coin2").size() == 1; });
	for(int i = 0; i < 3; ++i) a.Call("entity.reparent", {{"id", a.Id("Coin" + std::to_string(i))}, {"parent", a.Id("Coins")}});
	a.UndoRedo("entity.reparent", [&]{ return Near(a.One("Coin2")["transform"]["worldPosition"][2], 0); }, [&]{ return CoinsInPlace(a); });

	// 1 つだけ変えて戻す
	a.Call("prefab.instantiate", {{"path", prefab}, {"position", {0, 0.6, -3}}, {"name", "CoinProbe"}});
	Json collider = a.Fields("CoinProbe", "ColliderComponent");
	collider["colliders"][0]["isTrigger"] = false;
	a.Call("component.set", {{"id", a.Id("CoinProbe")}, {"component", "ColliderComponent"}, {"fields", {{"colliders", collider["colliders"]}}}});
	const Json root = a.Call("prefab.revert", {{"id", a.Id("CoinProbe")}})["root"];
	Check(root["name"] == "Coin" && Near(root["transform"]["position"][2], -3) && a.Fields("Coin", "ColliderComponent")["colliders"][0]["isTrigger"] == true, "prefab.revert keeps only the placement");
	a.UndoRedo("prefab.revert", [&]{ return a.Fields("CoinProbe", "ColliderComponent")["colliders"][0]["isTrigger"] == false; }, [&]{ return a.Find("CoinProbe").empty(); });
	a.Call("entity.delete", {{"id", a.Id("Coin")}});

	// 変更を Prefab へ書き、ほかの Coin にも反映する
	collider = a.Fields("Coin0", "ColliderComponent");
	collider["colliders"][0]["radius"] = 0.75;
	a.Call("component.set", {{"id", a.Id("Coin0")}, {"component", "ColliderComponent"}, {"fields", {{"colliders", collider["colliders"]}}}});
	a.Call("prefab.apply", {{"id", a.Id("Coin0")}});
	Check(Near(a.Fields("Coin2", "ColliderComponent")["colliders"][0]["radius"], 0.75) && CoinsInPlace(a) && Read(a.File(prefab)).find("Coin0") == std::string::npos,
		"prefab.apply updates the other instances and keeps every name and placement");

	a.Call("entity.duplicate", {{"id", a.Id("Coin0")}, {"name", "CoinExtra"}, {"position", {4, 0.6, 0}}});
	a.UndoRedo("entity.duplicate", [&]{ return a.Find("CoinExtra").empty(); }, [&]{ return a.Find("CoinExtra").size() == 1; });
	a.Call("entity.delete", {{"id", a.Id("CoinExtra")}});
	a.UndoRedo("entity.delete", [&]{ return a.Find("CoinExtra").size() == 1; }, [&]{ return a.Find("CoinExtra").empty(); });
}

void BuildAssets(Author& a, const fs::path& work){
	auto exists = [&](const char* path){ return fs::exists(a.File(path)); };
	a.Call("assets.create", {{"kind", "folder"}, {"path", "Asset/Material"}});
	a.Call("assets.create", {{"kind", "material"}, {"path", "Asset/Material/Gold.mat"}, {"fields", Json::object()}});
	a.UndoRedo("assets.create", [&]{ return !exists("Asset/Material/Gold.mat"); }, [&]{ return exists("Asset/Material/Gold.mat"); });
	a.Call("assets.move", {{"path", "Asset/Material/Gold.mat"}, {"to", "Asset/Prefab/Gold.mat"}});
	a.UndoRedo("assets.move", [&]{ return exists("Asset/Material/Gold.mat"); }, [&]{ return exists("Asset/Prefab/Gold.mat"); });

	const fs::path icon = work / L"コイン.png";
	fs::copy_file(kRepository / "Templates/StarterScene/thumbnail.png", icon);
	const Json imported = a.Call("assets.import", {{"source", Path(icon)}, {"path", "Asset/Texture/coin_icon.png"}});
	a.UndoRedo("assets.import (Japanese file name)", [&]{ return !exists("Asset/Texture/coin_icon.png"); }, [&]{ return exists("Asset/Texture/coin_icon.png"); });
	const Json guid = a.Call("assets.search", {{"text", "coin_icon"}})["assets"][0]["guid"];
	a.Call("assets.rename", {{"path", "Asset/Texture/coin_icon.png"}, {"name", "coin.png"}});
	a.UndoRedo("assets.rename", [&]{ return exists("Asset/Texture/coin_icon.png"); }, [&]{ return exists("Asset/Texture/coin.png.meta"); });
	Check(a.Call("assets.search", {{"text", "coin.png"}, {"importer", "Texture"}})["assets"][0]["guid"] == guid, "assets.rename keeps the GUID");
	a.Refused("assets.move", -32000, {{"path", "Asset/Texture/coin.png"}, {"to", "../outside.png"}});
}

void CreateScript(Author& a){
	const fs::path project = kScript / "Script.vcxproj", header = a.File("Script/" + kSpinner + ".h");     // Project のフォルダに作り、vcxproj は触らない
	const std::string before = Read(project);
	a.Call("script.create", {{"name", kSpinner}, {"fields", {{{"name", "turnSpeed"}, {"type", "float"}, {"default", 90}}}}, {"onUpdate", "(void)deltaTime;"}});
	Check(Read(header).find("SCRIPT_REFLECT_FIELD(float, turnSpeed") != std::string::npos && Read(project) == before, "script.create");
	a.Refused("script.create", -32602, {{"name", "1bad"}});
	a.UndoRedo("script.create", [&]{ return !fs::exists(header) && Read(project) == before; }, [&]{ return fs::exists(header); });
	Check(a.Call("editor.undo")["undone"] == true && Read(project) == before, "script.create leaves Script.vcxproj alone");
	const Json scripts = a.Call("script.list");
	Check(scripts["loaded"] == true && a.Call("script.reload")["reloaded"] == true, "script.reload");
}

void SaveAndPlay(Author& a){
	a.Refused("scene.save", -32000, Json::object(), "no file");
	const Json saved = a.Call("scene.saveAs", {{"path", "Asset/Scene/CoinGarden.scene"}});
	a.Call("component.set", {{"id", a.Id("Hero")}, {"component", "ScriptComponent"}, {"fields", {{"Character", {{"hp", 5}}}}}});
	a.Call("scene.save");
	Check(a.Call("scene.load", {{"path", "Asset/Scene/CoinGarden.scene"}})["entityCount"] == saved["entityCount"], "scene.saveAs / save / load");
	const Json character = a.Fields("Hero", "ScriptComponent")["Character"];
	Check(Near(character["speed"], 7.5) && Near(character["hp"], 5) && CoinsInPlace(a) && a.Call("prefab.status", {{"id", a.Id("Coin1")}})["instance"] == true, "everything survives the round trip");
	a.Call("play.start");
	a.WaitPlayState("playing");
	a.Refused("entity.create", -32000, {{"name", "Late"}});
	a.Call("play.stop");
	a.WaitPlayState("stopped");
}

void OtherScenes(Author& a, const fs::path& work){
	std::ofstream(work / "broken.scene") << "Entities:\n  - Entity: 1\n   Components: [\n";
	a.Refused("scene.load", -32000, {{"path", Path(work / "broken.scene")}}, "scene load failed");
	std::ofstream(work / "badvalue.scene") << "Entities:\n  - Entity: 1\n    Components:\n      - {Component: NameComponent, Name: Kept}\n      - {Component: CameraComponent, FOV: wide}\n";
	a.Refused("scene.load", -32000, {{"path", Path(work / "badvalue.scene")}}, "scene load failed");
	const fs::path templates = kRepository / "Templates";
	const std::string joints = Path(templates / "CharacterPhysics/Asset/Scene/Joints.scene");
	const Json checked = a.Call("schema.validateScene", {{"path", joints}});
	Check(checked["errors"] == 0, "schema.validateScene");
	Check(a.Call("schema.components", {{"name", "LightComponent"}})["complete"] == true && a.Call("schema.systems")["taskCount"] > 0, "schema.components / systems");
	a.Call("scene.load", {{"path", joints}});
	a.Call("profiler.start", {{"capacity", 600}, {"clear", true}});
	a.Call("play.start");
	a.WaitPlayState("playing");
	std::this_thread::sleep_for(2s);
	int created = 0;
	for(const Json list = a.Call("physics.joints")["joints"]; const Json& joint : list) created += joint["created"] == true;
	Check(created >= 5, "physics.joints: " + std::to_string(created) + " joints while playing");
	a.Call("play.stop");
	a.WaitPlayState("stopped");
	const Json recorded = a.Call("profiler.stop");
	const std::string recording = Path(work / "profile.json");
	a.Call("profiler.save", {{"path", recording}});
	Check(recorded["frames"] >= 1 && a.Call("profiler.load", {{"path", recording}})["frames"] == recorded["frames"], "profiler start / stop / save / load");
	a.Call("perf.snapshot");
	a.Call("scene.load", {{"path", Path(templates / "CharacterPhysics/Asset/Scene/Cct.scene")}});
	Check(a.Call("physics.characters")["characters"].size() >= 1, "physics.characters");

	const Json ids = {a.Id("Plateau"), a.Id("Field")};
	a.Call("editor.selection.set", {{"ids", ids}});
	a.Call("editor.transformSelection", {{"translation", {0.5, 0, 0}}, {"snap", false}});
	Check(a.Call("editor.undo")["undone"] == true && Near(a.One("Plateau")["transform"]["position"][0], 13.5), "editor.transformSelection and undo");
	Check(a.Call("editor.inspector.set", {{"component", "TransformComponent"}, {"field", "Scale"}, {"axis", 1}, {"value", 2.0}})["changed"] == 2, "editor.inspector.set on two entities");
	a.Call("editor.undo");
	a.Call("editor.selection.duplicate");
	a.Call("editor.undo");
	a.Call("editor.frameSelected");

	a.Call("scene.load", {{"path", "Asset/Scene/CoinGarden.scene"}});
	const Json placed = a.Call("editor.placeAsset", {{"path", kCube}, {"position", {4, 3, -4}}});
	const Json block = placed["active"];
	auto height = [&]{ return a.Call("entity.get", {{"id", block}})["transform"]["position"][1].get<double>(); };
	Check(Near(height(), 3.5), "editor.placeAsset rests the bottom on the point");
	Check(a.Call("editor.snapToGround")["moved"] == 1 && Near(height(), 0.5), "editor.snapToGround while stopped");
	a.UndoRedo("editor.snapToGround", [&]{ return Near(height(), 3.5); }, [&]{ return Near(height(), 0.5); });
	a.Call("editor.component.copy", {{"component", "TransformComponent"}});
	a.Call("editor.component.reset", {{"component", "TransformComponent"}});
	Check(Near(height(), 0), "editor.component.reset");
	a.Call("editor.component.paste");
	Check(Near(height(), 0.5), "editor.component.copy / paste");
	a.Call("input.actions");
	a.Call("ui.widgets");
	a.Call("log.tail", {{"since", 0}, {"limit", 5}});
	bool captured = false;
	for(int i = 0; i < 20 && !captured; ++i){         // 読み込んだ直後は、まだ描かれていないことがある
		std::this_thread::sleep_for(500ms);
		try {
			a.Call("capture.view", {{"view", "player"}, {"path", Path(work / "player.png")}});
			captured = a.Content().size() == 2 && a.Content()[1]["type"] == "image";
		}
		catch(const std::exception&){}
	}
	Check(captured, "capture.view returns the picture");
}

void Run(){
	const fs::path work = fs::temp_directory_path() / L"McpE2ETest";
	fs::remove_all(work);
	fs::create_directories(work);
	fs::copy(kRepository / "Templates/BlankProject", work / "project", fs::copy_options::recursive);
	Bridge bridge(BuildBridge(), L"--port 1 --no-cache");       // 利用者が開いているエディタにはつながない
	bridge.Result("initialize", {{"protocolVersion", "2025-06-18"}});
	const Json launched = bridge.Result("tools/call", {{"name", "engine_launch"}, {"arguments", {{"project", Path(work / "project")}}}});
	Check(launched["isError"] == false, "engine_launch: " + launched["content"][0]["text"].get<std::string>().substr(0, 60));
	Author a(bridge, work / "project");
	a.CheckMethods();
	CheckValidation(a);
	BuildScene(a);
	BuildCoins(a);
	BuildAssets(a, work);
	CreateScript(a);
	SaveAndPlay(a);
	OtherScenes(a, work);
	std::printf("%zu methods were called through MCP\n", a.Called().size());
	Check(bridge.Result("tools/call", {{"name", "engine_quit"}})["isError"] == false, "engine_quit");
	std::error_code ignored;
	fs::remove_all(work, ignored);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	const fs::path files[] = {kScript / "Script.vcxproj", kScript / "Script.vcxproj.filters"};
	const std::string before[] = {Read(files[0]), Read(files[1])};
	int result = 0;
	try {
		Run();
		std::puts("McpE2ETest: PASS");
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		result = 1;
	}
	for(const char* extension : {".h", ".cpp"}) fs::remove(kScript / "Script" / (kSpinner + extension));
	for(int i = 0; i < 2; ++i) if(Read(files[i]) != before[i]) std::ofstream(files[i], std::ios::binary) << before[i];
	return result;
}
