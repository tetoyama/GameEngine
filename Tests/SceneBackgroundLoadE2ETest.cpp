// Scene の裏読み込みの通しテスト。CI では動かさない (Debug の Engine が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test SceneBackgroundLoadE2ETest
//
// 大きな画像を使う Scene を、その場で読む場合と裏で読む場合の「画面が止まった時間」を比べる。
// 壊れた Scene では今の Scene のまま、途中で別の Scene を読めばそちらへ移ることも確かめる。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 600
#include "McpTestClient.h"

using namespace mcp_test;

namespace {

using Clock = std::chrono::steady_clock;
double Seconds(Clock::time_point start){ return std::chrono::duration<double>(Clock::now() - start).count(); }

constexpr int kTextures = 10, kSize = 2048;

std::string Utf8(const fs::path& path){
	const std::u8string text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}
void Write(const fs::path& path, const std::string& text){ std::ofstream(path, std::ios::binary | std::ios::trunc) << text; }

// kTextures 枚の画像と、それを使う Scene。Cache に残っていない画像で測るため、名前は Scene ごとに違う。
void WriteScene(const fs::path& asset, const std::string& name){
	std::string image(18, '\0');
	image[2] = 2; image[12] = image[14] = 0; image[13] = image[15] = static_cast<char>(kSize >> 8); image[16] = 32;
	for(int i = 0; i < kSize * kSize; ++i) image += {static_cast<char>(i), static_cast<char>(i >> 8), static_cast<char>(i >> 16), static_cast<char>(255)};
	std::string scene = "Entities:\n";
	for(int i = 1; i <= kTextures; ++i){
		const std::string file = name + std::to_string(i) + ".tga";
		Write(asset / "Texture" / file, image);
		scene += "  - Entity: " + std::to_string(i) + "\n    Components:\n      - Component: NameComponent\n        name: Picture " + std::to_string(i) +
			"\n      - Component: TextureComponent\n        FilePath: Asset/Texture/" + file + "\n";
	}
	Write(asset / "Scene" / (name + ".scene"), scene);
}

class Test {
public:
	explicit Test(Bridge& bridge) : m_Bridge(bridge){}
	Json Call(const std::string& method, const Json& arguments = Json::object()){
		const Json reply = m_Bridge.Result("tools/call", {{"name", method}, {"arguments", arguments}});
		if(reply["isError"] == true) throw std::runtime_error(method + ": " + reply["content"][0]["text"].get<std::string>());
		return reply["structuredContent"];
	}
	// 裏の読み込みが終わるまで待ち、最後の scene.list を返す。
	Json Wait(){
		m_Stall = 0.0;
		m_Seen = 0;
		double last = 0.0;
		for(int i = 0; i < 6000; ++i, std::this_thread::sleep_for(10ms)){
			// エンジンはフレームごとに返事をするので、返事までの時間が「画面が止まった時間」になる。
			const auto asked = Clock::now();
			const Json list = Call("scene.list");
			m_Stall = (std::max)(m_Stall, Seconds(asked));
			if(!list.contains("backgroundLoadProgress")) return list;
			const double progress = list["backgroundLoadProgress"];
			if(progress < last) throw std::runtime_error("the progress went back");
			if(progress > last) ++m_Seen;
			last = progress;
		}
		throw std::runtime_error("the background load did not finish");
	}
	double Stall() const { return m_Stall; }
	int Steps() const { return m_Seen; }

private:
	Bridge& m_Bridge;
	double m_Stall = 0.0;
	int m_Seen = 0;
};

bool Only(const Json& list, const std::string& name, int entities){
	return list["scenes"].size() == 1 && list["scenes"][0]["name"] == name && list["scenes"][0]["entityCount"] == entities;
}

void Run(){
	const fs::path work = fs::temp_directory_path() / "SceneBackgroundLoadE2ETest", project = work / "project", asset = project / "Asset";
	fs::remove_all(work);
	fs::create_directories(work);
	fs::copy(kRepository / "Templates/BlankProject", project, fs::copy_options::recursive);
	fs::create_directories(asset / "Texture");
	fs::create_directories(asset / "Scene");
	for(const char* name : {"Front", "Back", "Other", "Last"}) WriteScene(asset, name);
	Write(asset / "Scene/Small.scene", "Entities:\n  - Entity: 1\n    Components:\n      - Component: NameComponent\n        name: Alone\n");
	Write(asset / "Scene/Broken.scene", "Entities: [\n");

	Bridge bridge(BuildBridge(), L"--port 1 --no-cache");
	bridge.Result("initialize", {{"protocolVersion", "2025-06-18"}});
	const Json launched = bridge.Result("tools/call", {{"name", "engine_launch"}, {"arguments", {{"project", Utf8(project)}}}});
	Check(launched["isError"] == false, "engine_launch");
	Test test(bridge);

	const auto start = Clock::now();
	Check(test.Call("scene.load", {{"path", "Asset/Scene/Front.scene"}})["entityCount"] == kTextures, "a scene loads at once");
	const double front = Seconds(start);

	test.Call("scene.load", {{"path", "Asset/Scene/Back.scene"}, {"background", true}});
	Check(Only(test.Call("scene.list"), "Front", kTextures), "the old scene stays while the next one loads");
	const Json loaded = test.Wait();
	std::printf("      stopped for %.3f s at once, %.3f s in the background (%d progress steps)\n", front, test.Stall(), test.Steps());
	Check(Only(loaded, "Back", kTextures), "the scene changes when it is ready");
	Check(test.Steps() >= 3, "the progress moves");
	Check(test.Stall() < front / 3, "the background load does not stop the engine");

	const Json cursor = test.Call("log.tail", {{"since", 0}, {"limit", 1}})["last"];
	test.Call("scene.load", {{"path", "Asset/Scene/Broken.scene"}, {"background", true}});
	Check(Only(test.Wait(), "Back", kTextures), "a broken scene keeps the current one");
	Check(!test.Call("log.tail", {{"since", cursor}, {"limit", 500}, {"minLevel", 4}})["entries"].empty(), "and says why in the log");

	test.Call("scene.load", {{"path", "Asset/Scene/Other.scene"}, {"background", true}});
	test.Call("scene.load", {{"path", "Asset/Scene/Small.scene"}, {"background", true}});
	Check(Only(test.Wait(), "Small", 1), "a newer request replaces the older one");
	test.Call("scene.load", {{"path", "Asset/Scene/Other.scene"}, {"background", true}});
	test.Call("scene.load", {{"path", "Asset/Scene/Front.scene"}});
	std::this_thread::sleep_for(3s);
	Check(Only(test.Wait(), "Front", kTextures), "loading at once cancels the background load");

	test.Call("play.start");
	for(int i = 0; i < 100 && test.Call("play.state")["state"] != "playing"; ++i) std::this_thread::sleep_for(50ms);
	test.Call("scene.load", {{"path", "Asset/Scene/Small.scene"}, {"background", true}});
	Check(Only(test.Wait(), "Small", 1), "the scene changes during play");
	test.Call("scene.load", {{"path", "Asset/Scene/Other.scene"}, {"background", true}});
	test.Call("play.stop");
	std::this_thread::sleep_for(3s);
	Check(Only(test.Wait(), "Front", kTextures), "stopping cancels the load and returns to the edited scene");

	test.Call("scene.load", {{"path", "Asset/Scene/Last.scene"}, {"background", true}});
	Check(bridge.Result("tools/call", {{"name", "engine_quit"}})["isError"] == false, "quitting while a scene loads");
	std::error_code ignored;
	fs::remove_all(work, ignored);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	try {
		Run();
		std::puts("SceneBackgroundLoadE2ETest: PASS");
		return 0;
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		return 1;
	}
}
