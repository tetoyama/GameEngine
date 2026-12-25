// MCP サーバー (Tools/MCP/gameengine_mcp.cpp) の単体テスト。エンジンの代わりに、同じ JSON-RPC を話す小さなサーバーを立てる。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test McpBridgeSmokeTest
//
// smoke: libs ws2_32.lib
// smoke: timeout 300
#include <functional>
#include "McpTestClient.h"

#include <atomic>

using namespace mcp_test;

namespace {

const char* kPixel = "\x89PNG fake";

class FakeEngine {
public:
	FakeEngine(int port, fs::path image) : m_Image(std::move(image)){
		m_Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(static_cast<u_short>(port));
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if(bind(m_Listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(m_Listener, 4) != 0) throw std::runtime_error("fake engine: bind failed");
		int length = sizeof(address);
		getsockname(m_Listener, reinterpret_cast<sockaddr*>(&address), &length);
		this->port = ntohs(address.sin_port);
		m_Thread = std::thread([this]{
			while((m_Client = accept(m_Listener, nullptr, nullptr)) != INVALID_SOCKET) Talk();
		});
	}
	~FakeEngine(){
		closesocket(m_Listener);
		if(const SOCKET client = m_Client; client != INVALID_SOCKET) closesocket(client);
		m_Thread.join();
	}
	int port = 0;

private:
	static Json Descriptor(const char* name, Json properties = Json::object()){
		return {{"name", name}, {"group", "test"}, {"description", std::string("About ") + name + "."},
			{"params", {{"type", "object"}, {"properties", properties}, {"additionalProperties", false}}},
			{"result", {{"type", "object"}}}, {"errors", Json::array({{{"code", -32000}, {"when", "it is refused"}}})}};
	}
	Json Answer(const std::string& method, const Json& params){
		if(method == "rpc.discover"){
			return {{"descriptors", {Descriptor("engine.info"), Descriptor("scene.list"), Descriptor("entity.get", {{"id", {{"type", "integer"}}}}),
				Descriptor("entity.setTransform"), Descriptor("editor.sceneView.get"), Descriptor("capture.view"), Descriptor("play.start")}}};
		}
		if(method == "capture.view"){
			const std::u8string path = m_Image.u8string();
			return {{"path", std::string(path.begin(), path.end())}};
		}
		return {{"method", method}, {"params", params}};
	}
	void Talk(){
		std::string buffer;
		char chunk[4096];
		int count = 0;
		while((count = recv(m_Client, chunk, sizeof(chunk), 0)) > 0){
			buffer.append(chunk, count);
			for(size_t end; (end = buffer.find('\n')) != std::string::npos; buffer.erase(0, end + 1)){
				const Json request = Json::parse(buffer.substr(0, end));
				Json response = {{"jsonrpc", "2.0"}, {"id", request["id"]}};
				if(request["method"] == "play.start") response["error"] = {{"code", -32000}, {"message", "already playing"}};
				else response["result"] = Answer(request["method"], request["params"]);
				const std::string line = response.dump() + "\n";
				send(m_Client, line.data(), static_cast<int>(line.size()), 0);
			}
		}
		closesocket(m_Client);
	}

	SOCKET m_Listener;
	std::atomic<SOCKET> m_Client{INVALID_SOCKET};
	std::thread m_Thread;
	fs::path m_Image;
};

Json FindTool(const Json& tools, const std::string& name){
	for(const Json& tool : tools) if(tool["name"] == name) return tool;
	return nullptr;
}

void Run(const fs::path& executable){
	const fs::path work = fs::temp_directory_path() / L"McpBridgeSmokeTest";
	fs::remove_all(work);
	fs::create_directories(work);
	const fs::path image = work / L"撮影.png", cache = work / L"cache.json";
	std::ofstream(image, std::ios::binary) << kPixel;
	int port = 0;
	{ port = FakeEngine(0, image).port; }                   // 空いているポートを借りて、いったん閉じる
	const std::wstring arguments = L"--port " + std::to_wstring(port) + L" --cache \"" + cache.wstring() + L"\"";

	{
		Bridge bridge(executable, arguments);
		Json hello = bridge.Result("initialize", {{"protocolVersion", "2025-06-18"}});
		Check(hello["protocolVersion"] == "2025-06-18" && hello["serverInfo"]["name"] == "gameengine", "initialize keeps a supported protocol version");
		Check(hello["instructions"].get<std::string>().find("not attached") != std::string::npos, "instructions explain that no engine is attached");
		bridge.Notify("notifications/initialized");
		Check(bridge.Result("tools/list")["tools"].size() == 1, "without an engine only engine_launch is listed");
		const Json offline = bridge.Result("tools/call", {{"name", "scene_list"}});
		Check(offline["isError"] == true && offline["content"][0]["text"].get<std::string>().find("--automation-port") != std::string::npos, "a tool call without an engine explains how to start one");

		auto engine = std::make_unique<FakeEngine>(port, image);
		bridge.WaitNotification("notifications/tools/list_changed", 20s);
		Check(true, "the bridge attaches by itself and sends tools/list_changed");
		const Json tools = bridge.Result("tools/list")["tools"];
		const Json move = FindTool(tools, "entity_set_transform");
		Check(tools.size() == 8 && !move.is_null() && !FindTool(tools, "editor_scene_view_get").is_null(), "one tool per method, named in snake_case");
		Check(move["annotations"]["readOnlyHint"] == false && FindTool(tools, "entity_get")["annotations"]["readOnlyHint"] == true, "read-only methods are marked");
		Check(FindTool(tools, "entity_get")["inputSchema"]["properties"].contains("id") && move.contains("outputSchema"), "schemas are passed through");
		Check(move["description"].get<std::string>().find("-32000 when it is refused") != std::string::npos, "descriptions list the errors");

		const Json got = bridge.Result("tools/call", {{"name", "entity_get"}, {"arguments", {{"id", 7}}}});
		Check(got["isError"] == false && got["structuredContent"] == Json({{"method", "entity.get"}, {"params", {{"id", 7}}}}), "tools/call forwards the arguments");
		Check(Json::parse(got["content"][0]["text"].get<std::string>()) == got["structuredContent"], "text content equals structuredContent");
		Check(bridge.Result("tools/call", {{"name", "entity.get"}})["isError"] == false, "the dotted method name works too");
		const Json refused = bridge.Result("tools/call", {{"name", "play_start"}});
		Check(refused["isError"] == true && refused["content"][0]["text"] == "engine error -32000: already playing", "engine errors come back as tool errors");
		const Json shot = bridge.Result("tools/call", {{"name", "capture_view"}});
		Check(shot["content"][1]["type"] == "image" && shot["content"][1]["data"] == "iVBORyBmYWtl", "capture_view returns the image inline (Japanese path)");
		Check(bridge.Request("tools/call", {{"name", "nothing"}})["error"]["code"] == -32602, "unknown tool");
		Check(bridge.Request("no/such")["error"]["code"] == -32601, "unknown method");
		bridge.SendLine("{broken\n");
		Check(bridge.Wait([](const Json& m){ return m.contains("error") && m["id"].is_null(); }, 20s, "parse error")["error"]["code"] == -32700, "parse error");

		Check(bridge.Result("resources/list")["resources"].size() == 5, "resources/list");
		const Json entity = bridge.Result("resources/read", {{"uri", "gameengine://entity/42"}});
		Check(Json::parse(entity["contents"][0]["text"].get<std::string>())["params"]["id"] == 42, "resources/read entity/{id}");
		Check(bridge.Request("resources/read", {{"uri", "gameengine://entity/x"}})["error"]["code"] == -32002, "resources/read refuses a bad id");
		const Json prompt = bridge.Result("prompts/get", {{"name", "playtest_scene"}, {"arguments", {{"scene", "A.scene"}}}});
		const std::string text = prompt["messages"][0]["content"]["text"];
		Check(text.find("path=A.scene") != std::string::npos && text.find("about 5 seconds") != std::string::npos, "prompts/get fills the arguments");
		Check(bridge.Request("prompts/get", {{"name", "playtest_scene"}})["error"]["code"] == -32602, "prompts/get needs the required argument");

		engine.reset();
		Check(bridge.Result("tools/call", {{"name", "scene_list"}})["isError"] == true, "a closed engine is reported");
		engine = std::make_unique<FakeEngine>(port, image);
		Check(bridge.Result("tools/call", {{"name", "scene_list"}})["isError"] == false, "a restarted engine is attached on the next call");
	}
	{
		Bridge bridge(executable, arguments);
		Check(bridge.Result("initialize", {{"protocolVersion", "1999-01-01"}})["protocolVersion"] == "2025-11-25", "an unknown protocol version gets the newest");
		Check(bridge.Result("tools/list")["tools"].size() == 8, "the last tool list is remembered without an engine");
		Check(bridge.Result("tools/call", {{"name", "entity_get"}})["isError"] == true, "a remembered tool still reports the missing engine");
	}
	fs::remove_all(work);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	try {
		Run(BuildBridge());
		std::puts("McpBridgeSmokeTest: PASS");
		return 0;
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		return 1;
	}
}
