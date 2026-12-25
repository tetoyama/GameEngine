// GameEngine の MCP サーバー (stdio)。AI クライアントのツール呼び出しを、エンジンの Automation サーバー
// (engine.automation、127.0.0.1 の JSON-RPC) へ渡す。使い方と設定例は README.md。
//
//   gameengine_mcp.exe [--port 47811]                              動いているエンジンにつなぐ
//   gameengine_mcp.exe --launch [--project <dir>] [--scene <path>] 最初の呼び出しで非表示の Debug エンジンを起動する
//
// ツールは rpc.discover の記述から作る: 1 メソッド = 1 ツール (entity.setTransform -> entity_set_transform)。
// エンジンが無い間は engine_launch と、最後に見たエンジンのツール (キャッシュ) を並べ、呼ばれたら起動方法を返す。
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma warning(push, 0)
#include <nlohmann/json.hpp>
#pragma warning(pop)

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kDefaultPort = 47811;
// 新しい順。クライアントの版に対応していればそれを、していなければ最新を返す。
constexpr const char* kProtocols[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr const char* kStructuredSince = "2025-06-18";   // outputSchema / structuredContent
constexpr const char* kAnnotationsSince = "2025-03-26";

// エンジンが返した JSON-RPC エラー。
struct EngineError : std::runtime_error {
	EngineError(int code, const std::string& message) : std::runtime_error("engine error " + std::to_string(code) + ": " + message){}
};
struct EngineUnavailable : std::runtime_error { using std::runtime_error::runtime_error; };
struct NotFound : std::runtime_error { using std::runtime_error::runtime_error; };
struct ConnectionLost : std::runtime_error { using std::runtime_error::runtime_error; };

std::string Utf8(const std::wstring& text){
	const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string result(size, '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
	return result;
}
std::wstring Wide(const std::string& text){
	const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(size, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
	return result;
}
std::string Dump(const Json& value, int indent = -1){ return value.dump(indent, ' ', false, Json::error_handler_t::replace); }

std::string ToolName(const std::string& method){
	std::string name;
	for(size_t i = 0; i < method.size(); ++i){
		const char c = method[i];
		if(c >= 'A' && c <= 'Z'){
			if(i > 0 && (std::islower(static_cast<unsigned char>(method[i - 1])) || std::isdigit(static_cast<unsigned char>(method[i - 1])))) name += '_';
			name += static_cast<char>(c - 'A' + 'a');
		}
		else name += c == '.' ? '_' : c;
	}
	return name;
}

// 状態を読むだけのメソッド (MCP の readOnlyHint)。ほかはエンジンを変えるかもしれない。
bool IsReadOnly(const std::string& method){
	for(const char* suffix : {".get", ".list", ".state", ".info", ".query", ".tail", ".snapshot", ".read", ".discover", ".actions", ".widgets",
		".selected", ".events", ".joints", ".characters", ".common", ".values", ".types", ".search", ".status"}){
		if(method.ends_with(suffix)) return true;
	}
	return false;
}

std::string Base64(const std::string& data){
	static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string text;
	text.reserve((data.size() + 2) / 3 * 4);
	for(size_t i = 0; i < data.size(); i += 3){
		unsigned value = 0;
		const size_t count = (std::min)(data.size() - i, size_t{3});
		for(size_t k = 0; k < 3; ++k) value = value << 8 | (k < count ? static_cast<unsigned char>(data[i + k]) : 0u);
		for(size_t k = 0; k < 4; ++k) text += k <= count ? kTable[value >> (18 - 6 * k) & 63] : '=';
	}
	return text;
}
std::string ReadFile(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), {});
}

// ---- Automation サーバーとの接続 (1 行 1 メッセージ) ----

// 誰も待っていないポートへの接続は、Windows では拒否されるまで 2 秒かかる。ループバックなら一瞬でつながるので短く打ち切る。
SOCKET ConnectLoopback(int port){
	const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if(s == INVALID_SOCKET) return s;
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<u_short>(port));
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	u_long nonBlocking = 1;
	ioctlsocket(s, FIONBIO, &nonBlocking);
	connect(s, reinterpret_cast<sockaddr*>(&address), sizeof(address));
	fd_set writable{};
	FD_SET(s, &writable);
	const timeval timeout{0, 300'000};
	if(select(0, nullptr, &writable, nullptr, &timeout) == 1){
		nonBlocking = 0;
		ioctlsocket(s, FIONBIO, &nonBlocking);
		return s;
	}
	closesocket(s);
	return INVALID_SOCKET;
}
int FreePort(){
	const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int length = sizeof(address);
	const bool ok = bind(s, reinterpret_cast<sockaddr*>(&address), length) == 0 && getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0;
	closesocket(s);
	if(!ok) throw std::runtime_error("no free port");
	return ntohs(address.sin_port);
}

class EngineClient {
public:
	explicit EngineClient(SOCKET socket) : m_Socket(socket){
		const DWORD timeout = 60'000;
		setsockopt(m_Socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
	}
	~EngineClient(){ closesocket(m_Socket); }
	EngineClient(const EngineClient&) = delete;
	EngineClient& operator=(const EngineClient&) = delete;

	Json Call(const std::string& method, const Json& params = Json::object()){
		const int id = ++m_LastId;
		const std::string request = Dump({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}) + "\n";
		for(size_t sent = 0; sent < request.size();){
			const int n = send(m_Socket, request.data() + sent, static_cast<int>(request.size() - sent), 0);
			if(n <= 0) throw ConnectionLost("send failed");
			sent += n;
		}
		while(true){
			const Json response = Json::parse(ReadLine(), nullptr, false);
			if(response.is_discarded()) throw ConnectionLost("the engine sent invalid JSON");
			if(!response.contains("id") || response["id"] != id) continue;   // 時間切れになった前の呼び出しの返事
			if(response.contains("error")) throw EngineError(response["error"].value("code", -32000), response["error"].value("message", ""));
			return response.value("result", Json());
		}
	}


	// 呼び出しの合間にエンジンが終わっていないか。
	bool IsOpen() const {
		fd_set readable{};
		FD_SET(m_Socket, &readable);
		const timeval now{0, 0};
		char byte;
		return select(0, &readable, nullptr, nullptr, &now) != 1 || recv(m_Socket, &byte, 1, MSG_PEEK) > 0;
	}
private:
	std::string ReadLine(){
		size_t end;
		while((end = m_Buffer.find('\n')) == std::string::npos){
			char chunk[65536];
			const int n = recv(m_Socket, chunk, sizeof(chunk), 0);
			if(n == 0) throw ConnectionLost("the engine closed the connection");
			if(n < 0) throw ConnectionLost(WSAGetLastError() == WSAETIMEDOUT ? "no answer within 60 s" : "recv failed");
			m_Buffer.append(chunk, n);
		}
		std::string line = m_Buffer.substr(0, end);
		m_Buffer.erase(0, end + 1);
		return line;
	}

	SOCKET m_Socket;
	int m_LastId = 0;
	std::string m_Buffer;
};

// ---- 非表示の Debug エンジン (Tools/Verify/Invoke-EngineCheck.ps1 経由) ----

struct LaunchOptions {
	std::string project, scene, profile = "Minimal";
};

class LaunchedEngine {
public:
	LaunchedEngine(const fs::path& repository, const LaunchOptions& options) : port(FreePort()){
		auto quote = [](std::string text){
			for(size_t at = 0; (at = text.find('\'', at)) != std::string::npos; at += 2) text.insert(at, 1, '\'');
			return "'" + text + "'";
		};
		// 非表示のエディタは Play View を自分では描き直さないので、--player-view-realtime で撮影を最新にする。
		std::string command = "& " + quote(Utf8((repository / "Tools/Verify/Invoke-EngineCheck.ps1").wstring())) + " -RepositoryRoot " + quote(Utf8(repository.wstring())) +
			" -Configuration Debug -Label 'mcp: gameengine bridge' -Profile " + options.profile + " -Seconds 1800 -TimeoutSeconds 1920"
			" -ExtraArguments @('--automation-port', '" + std::to_string(port) + "', '--player-view-realtime', '1280x720')";
		if(!options.project.empty()) command += " -Project " + quote(options.project);
		if(!options.scene.empty()) command += " -Scene " + quote(options.scene);
		if(command.find('"') != std::string::npos) throw std::runtime_error("paths must not contain a double quote");
		std::wstring line = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"" + Wide(command) + L"\"";

		// Job に入れておき、起動に失敗した時や MCP サーバーが終わる時に、待ち行列に残さない。
		m_Job = CreateJobObjectW(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(m_Job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
		const HANDLE null = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
		STARTUPINFOW startup{sizeof(startup)};
		startup.dwFlags = STARTF_USESTDHANDLES;                          // stdout は MCP の通信路なので渡さない
		startup.hStdInput = startup.hStdOutput = startup.hStdError = null;
		PROCESS_INFORMATION process{};
		const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
			repository.c_str(), &startup, &process);
		CloseHandle(null);
		if(!ok){
			CloseHandle(m_Job);
			throw std::runtime_error("could not start PowerShell");
		}
		AssignProcessToJobObject(m_Job, process.hProcess);
		ResumeThread(process.hThread);
		CloseHandle(process.hThread);
		m_Process = process.hProcess;
	}
	~LaunchedEngine(){
		CloseHandle(m_Job);
		CloseHandle(m_Process);
	}
	LaunchedEngine(const LaunchedEngine&) = delete;
	LaunchedEngine& operator=(const LaunchedEngine&) = delete;

	// 検証の待ち行列とエンジンの起動を合わせて待つ。
	void WaitUntilListening(std::chrono::seconds timeout) const {
		for(const auto end = Clock::now() + timeout; Clock::now() < end; std::this_thread::sleep_for(500ms)){
			if(WaitForExit(0ms)) throw std::runtime_error("the engine check ended before the automation server started; see %LOCALAPPDATA%\\GameEngineVerify");
			const SOCKET s = ConnectLoopback(port);
			if(s == INVALID_SOCKET) continue;
			closesocket(s);
			return;
		}
		throw std::runtime_error("the automation server did not start in time");
	}
	bool WaitForExit(std::chrono::milliseconds timeout) const { return WaitForSingleObject(m_Process, static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0; }

	const int port;

private:
	HANDLE m_Job = nullptr, m_Process = nullptr;
};

// ---- MCP ----

struct Options {
	int port = 0;
	bool launch = false, useCache = true;
	LaunchOptions engine;
	fs::path repository, cache;
};

struct Resource {
	const char *uri, *name, *description, *method;
	Json params;
};
const std::vector<Resource>& Resources(){
	static const std::vector<Resource> resources = {
		{"gameengine://methods", "methods", "Automation methods (rpc.discover descriptors with JSON Schemas)", "rpc.discover", Json::object()},
		{"gameengine://engine/info", "engine-info", "Engine version, project, modules, play state", "engine.info", Json::object()},
		{"gameengine://scenes", "scenes", "Active scenes and the play state", "scene.list", Json::object()},
		{"gameengine://log/tail", "log-tail", "The newest 200 engine log entries (info and above)", "log.tail", {{"limit", 200}}},
		{"gameengine://perf", "perf", "FPS, CPU frame breakdown and memory", "perf.snapshot", Json::object()},
	};
	return resources;
}

struct Prompt {
	const char *name, *description;
	Json arguments;
	const char* text;
};
const std::vector<Prompt>& Prompts(){
	static const std::vector<Prompt> prompts = {
		{"playtest_scene", "Load a scene, play it for a while, and report log errors, a capture and what moved.",
			Json::array({{{"name", "scene"}, {"description", "Scene file path"}, {"required", true}},
				{{"name", "seconds"}, {"description", "How long to play (default 5)"}, {"required", false}}}),
			"Playtest the GameEngine scene {scene}:\n"
			"1. play_state; if not stopped, play_stop and poll play_state until stopped.\n"
			"2. scene_load with path={scene}; then entity_query (limit 50) to note key entities and positions.\n"
			"3. log_tail with since=0, limit=1 and keep its `last` as the cursor.\n"
			"4. play_start, poll play_state until playing, wait about {seconds} seconds.\n"
			"5. capture_view (player, an absolute .png path in a temp folder), entity_query again, "
			"log_tail since the cursor with minLevel=3, and perf_snapshot.\n"
			"6. play_stop and poll until stopped.\n"
			"Report: warnings / errors from the log, what moved, FPS and memory, and anything that looks wrong in the capture."},
		{"inspect_entity", "Find an entity by name and explain its components and transform.",
			Json::array({{{"name", "name"}, {"description", "Entity name (substring allowed)"}, {"required", true}}}),
			"Inspect the GameEngine entity named like '{name}': entity_query with name='{name}' and contains=true, "
			"then entity_get for each match (at most 5). Summarize each entity's components and notable values, "
			"its transform and parent, and point out suspicious settings. Do not change anything."},
	};
	return prompts;
}

Json TextResult(const std::string& text, bool isError){
	return {{"content", Json::array({{{"type", "text"}, {"text", text}}})}, {"isError", isError}};
}

class Bridge {
public:
	explicit Bridge(Options options) : m_Options(std::move(options)), m_Port(m_Options.port ? m_Options.port : m_Options.launch ? 0 : kDefaultPort){
		LoadCache();
		TryAttach();
	}

	// 標準入力が閉じるまで。
	void Serve(){
		std::thread watcher([this]{ Watch(); });
		std::string line;
		while(std::getline(std::cin, line)){
			if(line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);         // Windows PowerShell のパイプは BOM を付ける
			if(line.find_first_not_of(" \t\r") == std::string::npos) continue;
			Handle(line);
		}
		m_Stop = true;
		watcher.join();
		CloseLaunched();
	}

private:
	// ---- エンジンとの接続 ----

	bool TryAttach(){
		if(m_Client) return true;
		if(!m_Port) return false;
		const SOCKET s = ConnectLoopback(m_Port);
		if(s == INVALID_SOCKET){
			m_Detached = "no engine is listening on 127.0.0.1:" + std::to_string(m_Port);
			return false;
		}
		auto client = std::make_unique<EngineClient>(s);
		Json discovered;
		try { discovered = client->Call("rpc.discover"); }
		catch(const std::exception& error){
			m_Detached = "the engine on port " + std::to_string(m_Port) + " did not answer rpc.discover: " + error.what();
			return false;
		}
		m_Client = std::move(client);
		m_Detached.clear();
		SetMethods(discovered.value("descriptors", Json::array()));
		return true;
	}

	void Detach(const std::string& reason){
		m_Client.reset();
		m_Detached = reason;
	}

	std::string NotRunning() const {
		std::string text = "GameEngine is not attached: " + m_Detached + ". To use the engine tools, ";
		if(m_Port) text += "start the engine with --automation-port " + std::to_string(m_Port) + " (or enable engine.automation in the project for port " + std::to_string(kDefaultPort) + "), or ";
		return text + "call the engine_launch tool to start a hidden Debug engine.";
	}

	void EnsureAttached(){
		if(m_Client && !m_Client->IsOpen()) Detach("the engine was closed");
		if(TryAttach()) return;
		if(!m_Options.launch) throw EngineUnavailable(NotRunning());
		StartEngine(m_Options.engine);
	}

	Json StartEngine(const LaunchOptions& options){
		CloseLaunched();
		Detach("replaced by engine_launch");
		m_Launched = std::make_unique<LaunchedEngine>(m_Options.repository, options);
		try { m_Launched->WaitUntilListening(600s); }
		catch(...){
			m_Launched.reset();
			throw;
		}
		m_Port = m_Launched->port;
		if(!TryAttach()) throw EngineUnavailable(NotRunning());
		return {{"port", m_Port}, {"info", m_Client->Call("engine.info")}};
	}

	// 自分で起動したエンジンは一緒に閉じる。
	void CloseLaunched(){
		if(!m_Launched) return;
		if(m_Client){
			try { m_Client->Call("engine.quit"); }
			catch(const std::exception&){}
			m_Launched->WaitForExit(30s);
		}
		m_Client.reset();
		m_Launched.reset();
	}

	Json CallEngine(const std::string& method, const Json& params){
		EnsureAttached();
		try { return m_Client->Call(method, params); }
		catch(const ConnectionLost& error){
			Detach(std::string("the connection to the engine was lost (") + error.what() + ")");
			throw EngineUnavailable(NotRunning());
		}
	}

	// 後から起動したエンジンを見つけてつなぐ。
	void Watch(){
		for(int tick = 0; !m_Stop; std::this_thread::sleep_for(100ms)){
			if(++tick % 30 != 0) continue;
			std::unique_lock lock(m_Mutex, std::try_to_lock);
			if(!lock) continue;
			if(m_Client && !m_Client->IsOpen()) Detach("the engine was closed");
			TryAttach();
		}
	}

	// ---- ツールの一覧 ----

	void SetMethods(const Json& methods){
		auto names = [](const Json& list){
			std::vector<std::string> result;
			for(const Json& method : list) result.push_back(method.value("name", ""));
			std::sort(result.begin(), result.end());
			return result;
		};
		const bool changed = names(m_Methods) != names(methods);
		m_Methods = methods;
		if(m_Options.useCache){
			std::error_code error;
			fs::create_directories(m_Options.cache.parent_path(), error);
			std::ofstream(m_Options.cache, std::ios::binary) << Dump(m_Methods);
		}
		if(changed && m_Initialized){
			Write({{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}});
			Write({{"jsonrpc", "2.0"}, {"method", "notifications/resources/list_changed"}});
		}
	}
	void LoadCache(){
		if(!m_Options.useCache) return;
		Json cached = Json::parse(ReadFile(m_Options.cache), nullptr, false);
		if(cached.is_array()) m_Methods = std::move(cached);
	}

	const Json* FindMethod(const std::string& name) const {
		for(const Json& method : m_Methods){
			const std::string dotted = method.value("name", "");
			if(name == dotted || name == ToolName(dotted)) return &method;
		}
		return nullptr;
	}

	Json ToolList() const {
		Json tools = Json::array();
		for(const Json& method : m_Methods){
			const std::string name = method.value("name", "");
			std::string description = method.value("description", "");
			std::string errors;
			for(const Json& error : method.value("errors", Json::array())){
				errors += (errors.empty() ? "" : "; ") + std::to_string(error.value("code", 0)) + " when " + error.value("when", "");
			}
			if(!errors.empty()) description += " Errors: " + errors + ".";
			if(name == "capture.view") description += " The image is also returned inline.";
			if(!m_Client) description += " [Engine not attached: " + m_Detached + ".]";
			Json tool = {{"name", ToolName(name)}, {"description", description}, {"inputSchema", method.value("params", Json{{"type", "object"}})}};
			if(m_Protocol >= kStructuredSince){
				tool["title"] = name;
				const Json result = method.value("result", Json());
				if(result.is_object() && result.value("type", Json()) == "object") tool["outputSchema"] = result;
			}
			if(m_Protocol >= kAnnotationsSince) tool["annotations"] = {{"readOnlyHint", IsReadOnly(name)}, {"openWorldHint", false}};
			tools.push_back(std::move(tool));
		}
		std::string launch = "Start a hidden Debug engine with the automation server (through Tools/Verify/Invoke-EngineCheck.ps1) and attach to it. "
			"Waits for the machine-wide check queue. Replaces the attached engine, if any.";
		if(!m_Client) launch += " " + NotRunning();
		tools.push_back({{"name", "engine_launch"}, {"description", launch}, {"inputSchema", {{"type", "object"}, {"properties", {
			{"project", {{"type", "string"}, {"description", "Project root (omit for legacy repo-root mode)"}}},
			{"scene", {{"type", "string"}, {"description", "Start scene"}}},
			{"profile", {{"type", "string"}, {"enum", {"Minimal", "Default", "Full"}}, {"description", "Module profile (default Minimal)"}}}}},
			{"additionalProperties", false}}}});
		return tools;
	}

	// ---- 要求の処理 ----

	Json CallTool(const std::string& name, const Json& arguments){
		if(name == "engine_launch"){
			LaunchOptions options{arguments.value("project", ""), arguments.value("scene", ""), arguments.value("profile", "Minimal")};
			if(options.profile != "Minimal" && options.profile != "Default" && options.profile != "Full") return TextResult("profile must be Minimal, Default or Full", true);
			return TextResult(Dump(StartEngine(options), 1), false);
		}
		const Json* found = FindMethod(name);
		if(!found && !m_Client){                        // まだ見ていないエンジンのツールかもしれない
			EnsureAttached();
			found = FindMethod(name);
		}
		if(!found) throw NotFound("unknown tool: " + name);
		const std::string method = found->value("name", "");
		const Json result = CallEngine(method, arguments);
		Json reply = TextResult(Dump(result, 1), false);
		if(method == "capture.view" && result.is_object()){
			const fs::path image = Wide(result.value("path", ""));
			std::error_code error;
			if(const auto size = fs::file_size(image, error); !error && size <= 8 * 1024 * 1024){
				reply["content"].push_back({{"type", "image"}, {"mimeType", "image/png"}, {"data", Base64(ReadFile(image))}});
			}
		}
		if(method == "engine.quit"){
			Detach("the engine was closed with engine_quit");
			if(m_Launched) m_Launched->WaitForExit(30s);
			m_Launched.reset();
		}
		if(m_Protocol >= kStructuredSince && result.is_object()) reply["structuredContent"] = result;
		return reply;
	}

	Json ReadResource(const std::string& uri){
		if(uri == "gameengine://methods" && !m_Client) return {{"attached", false}, {"note", NotRunning()}, {"descriptors", m_Methods}};
		for(const Resource& resource : Resources()) if(uri == resource.uri) return CallEngine(resource.method, resource.params);
		constexpr std::string_view entity = "gameengine://entity/", method = "gameengine://methods/";
		if(uri.starts_with(entity)){
			const std::string id = uri.substr(entity.size());
			if(!id.empty() && id.size() < 20 && id.find_first_not_of("0123456789") == std::string::npos) return CallEngine("entity.get", {{"id", std::stoull(id)}});
		}
		if(uri.starts_with(method)) if(const Json* found = FindMethod(uri.substr(method.size()))) return *found;
		throw NotFound("resource not found: " + uri);
	}

	static Json GetPrompt(const std::string& name, const Json& arguments){
		for(const Prompt& prompt : Prompts()){
			if(name != prompt.name) continue;
			std::string text = prompt.text;
			for(const Json& argument : prompt.arguments){
				const std::string key = argument["name"];
				if(argument["required"] == true && !arguments.contains(key)) throw NotFound("missing prompt argument '" + key + "'");
				const std::string value = !arguments.contains(key) ? "5" : arguments[key].is_string() ? arguments[key].get<std::string>() : Dump(arguments[key]);
				const std::string hole = "{" + key + "}";
				for(size_t at = 0; (at = text.find(hole, at)) != std::string::npos; at += value.size()) text.replace(at, hole.size(), value);
			}
			return {{"description", prompt.description}, {"messages", Json::array({{{"role", "user"}, {"content", {{"type", "text"}, {"text", text}}}}})}};
		}
		throw NotFound("unknown prompt: " + name);
	}

	Json Reply(const std::string& method, const Json& params){
		if(method == "initialize"){
			const std::string requested = params.value("protocolVersion", "");
			m_Protocol = std::find(std::begin(kProtocols), std::end(kProtocols), requested) != std::end(kProtocols) ? requested : kProtocols[0];
			return {{"protocolVersion", m_Protocol},
				{"capabilities", {{"tools", {{"listChanged", true}}}, {"resources", {{"listChanged", true}}}, {"prompts", {{"listChanged", false}}}}},
				{"serverInfo", {{"name", "gameengine"}, {"version", "0.3.0"}}},
				{"instructions", "Drives a GameEngine editor through its localhost automation server. Tools mirror the engine's automation methods "
					"(rpc.discover); parameters are validated by the engine against the published schemas. scene_load needs the stopped play state; "
					"after play_start / play_stop poll play_state. " +
					(m_Client ? "Attached to the engine on 127.0.0.1:" + std::to_string(m_Port) + "." : NotRunning())}};
		}
		if(method == "ping") return Json::object();
		if(method == "tools/list"){
			TryAttach();
			return {{"tools", ToolList()}};
		}
		if(method == "tools/call"){
			try { return CallTool(params.value("name", ""), params.value("arguments", Json::object())); }
			catch(const NotFound&){ throw; }
			catch(const std::exception& error){ return TextResult(error.what(), true); }   // ツールの失敗は結果として返す
		}
		if(method == "resources/list"){
			Json list = Json::array();
			for(const Resource& r : Resources()) list.push_back({{"uri", r.uri}, {"name", r.name}, {"description", r.description}, {"mimeType", "application/json"}});
			return {{"resources", list}};
		}
		if(method == "resources/templates/list"){
			return {{"resourceTemplates", Json::array({
				{{"uriTemplate", "gameengine://entity/{id}"}, {"name", "entity"}, {"description", "All components of one entity (entity.get); id from entity_query"}, {"mimeType", "application/json"}},
				{{"uriTemplate", "gameengine://methods/{name}"}, {"name", "method"}, {"description", "One automation method descriptor, e.g. gameengine://methods/scene.load"}, {"mimeType", "application/json"}}})}};
		}
		if(method == "resources/read"){
			const std::string uri = params.value("uri", "");
			return {{"contents", Json::array({{{"uri", uri}, {"mimeType", "application/json"}, {"text", Dump(ReadResource(uri), 1)}}})}};
		}
		if(method == "prompts/list"){
			Json list = Json::array();
			for(const Prompt& p : Prompts()) list.push_back({{"name", p.name}, {"description", p.description}, {"arguments", p.arguments}});
			return {{"prompts", list}};
		}
		if(method == "prompts/get") return GetPrompt(params.value("name", ""), params.value("arguments", Json::object()));
		throw std::invalid_argument("method not found: " + method);
	}

	void Handle(const std::string& line){
		const Json message = Json::parse(line, nullptr, false);
		auto fail = [&](const Json& id, int code, const std::string& text){
			Write({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", text}}}});
		};
		if(message.is_discarded()) return fail(nullptr, -32700, "parse error");
		if(!message.is_object() || !message.value("method", Json()).is_string()) return fail(nullptr, -32600, "not a JSON-RPC request (batches are not supported)");
		const std::string method = message["method"];
		if(!message.contains("id")){                    // 通知。返事はしない
			if(method == "notifications/initialized") m_Initialized = true;
			return;
		}
		const Json id = message["id"];
		std::scoped_lock lock(m_Mutex);
		try {
			const Json params = message.value("params", Json::object());
			Write({{"jsonrpc", "2.0"}, {"id", id}, {"result", Reply(method, params.is_object() ? params : Json::object())}});
		}
		catch(const std::invalid_argument& error){ fail(id, -32601, error.what()); }
		catch(const NotFound& error){ fail(id, method == "resources/read" ? -32002 : -32602, error.what()); }
		catch(const EngineError& error){ fail(id, -32000, error.what()); }
		catch(const EngineUnavailable& error){ fail(id, -32000, error.what()); }
		catch(const std::exception& error){ fail(id, -32603, std::string("internal error: ") + error.what()); }
	}

	void Write(const Json& message){
		const std::string line = Dump(message) + "\n";
		std::scoped_lock lock(m_WriteMutex);
		std::fwrite(line.data(), 1, line.size(), stdout);
		std::fflush(stdout);
	}

	const Options m_Options;
	std::mutex m_Mutex, m_WriteMutex;                    // m_Mutex: 接続とツール一覧
	std::atomic<bool> m_Stop{false}, m_Initialized{false};
	int m_Port;
	std::string m_Protocol = kProtocols[3];
	std::string m_Detached = "no engine attached yet";
	Json m_Methods = Json::array();
	std::unique_ptr<EngineClient> m_Client;
	std::unique_ptr<LaunchedEngine> m_Launched;
};

// Tools/Verify を持つ親フォルダ。
fs::path FindRepository(){
	std::wstring buffer(32768, L'\0');
	buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
	for(fs::path folder = fs::path(buffer).parent_path(); folder.has_relative_path(); folder = folder.parent_path()){
		if(fs::exists(folder / "Tools/Verify/Invoke-EngineCheck.ps1")) return folder;
	}
	return {};
}

int Usage(const std::string& problem){
	std::cerr << problem << "\nusage: gameengine_mcp [--port <port>] [--launch] [--project <dir>] [--scene <path>] [--profile Minimal|Default|Full]\n"
		"                      [--repository <dir>] [--cache <file>] [--no-cache]\n";
	return 2;
}

} // namespace

int wmain(int argc, wchar_t** argv){
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
	Options options;
	for(int i = 1; i < argc; ++i){
		const std::wstring name = argv[i];
		if(name == L"--launch"){ options.launch = true; continue; }
		if(name == L"--no-cache"){ options.useCache = false; continue; }
		if(i + 1 >= argc) return Usage("unknown option or missing value: " + Utf8(name));
		const std::wstring value = argv[++i];
		if(name == L"--port") options.port = _wtoi(value.c_str());
		else if(name == L"--project") options.engine.project = Utf8(value);
		else if(name == L"--scene") options.engine.scene = Utf8(value);
		else if(name == L"--profile") options.engine.profile = Utf8(value);
		else if(name == L"--repository") options.repository = value;
		else if(name == L"--cache") options.cache = value;
		else return Usage("unknown option: " + Utf8(name));
	}
	const std::string& profile = options.engine.profile;
	if(profile != "Minimal" && profile != "Default" && profile != "Full") return Usage("unknown profile: " + profile);
	if(options.port < 0 || options.port > 65535) return Usage("the port must be 1-65535");
	if(options.repository.empty()) options.repository = FindRepository();
	if(options.cache.empty()){
		const size_t repository = std::hash<std::wstring>{}(options.repository.wstring());
		options.cache = fs::temp_directory_path() / "GameEngineMCP" / ("methods-" + std::to_string(repository) + ".json");
	}
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	Bridge(std::move(options)).Serve();
	WSACleanup();
	return 0;
}
