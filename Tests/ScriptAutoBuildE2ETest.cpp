// スクリプトの自動ビルドと再読み込み (ISSUE-068) の通しテスト。CI では動かさない (Debug の Engine と Visual Studio 2022 が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test ScriptAutoBuildE2ETest
//
// Templates/BlankProject の写しを --script-auto-build on の非表示エディタで開き、Script に確認用のスクリプトを作って、
// script.build / script.reload を呼ばずに次を確かめる。
//   create  Script.dll がビルド・再読み込みされ、付けて値を入れられる
//   edit    増やしたフィールドが現れ、前に入れた値は残る
//   error   コンパイルエラーがログに出て、前のスクリプトが動き続ける
//   play    再生中の変更はビルドだけされ、再読み込みは止めた後
//   off     切っている間はビルドされず、入れると変更がビルドされる
//   idle    ビルドの出力自体は次のビルドを起こさない
// 終わったら確認用のファイルを消し、Script.vcxproj と Script.dll / .lib / .exp を元へ戻す。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 1500
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <yaml-cpp/yaml.h>   // JSON は YAML の部分集合なので応答をそのまま読める

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

const fs::path kRepository = fs::absolute(fs::path(__FILE__)).parent_path().parent_path();
const fs::path kScript = kRepository / "Script";
const std::string kName = "AutoBuildProbe";
const fs::path kHeader = kScript / "Script" / (kName + ".h");
const fs::path kSource = kScript / "Script" / (kName + ".cpp");

void Check(bool condition, const std::string& message){
	if(!condition) throw std::runtime_error(message);
	std::printf("ok: %s\n", message.c_str());
	std::fflush(stdout);
}

std::string ReadFile(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), {});
}
void WriteFile(const fs::path& path, const std::string& data){ std::ofstream(path, std::ios::binary | std::ios::trunc) << data; }

void Edit(const fs::path& path, const std::string& before, const std::string& after){
	std::string text = ReadFile(path);
	const size_t at = text.find(before);
	if(at == std::string::npos) throw std::runtime_error(path.filename().string() + " does not contain: " + before);
	WriteFile(path, text.replace(at, before.size(), after));
}

SOCKET Connect(int port){
	const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<u_short>(port));
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if(s != INVALID_SOCKET && connect(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) return s;
	if(s != INVALID_SOCKET) closesocket(s);
	return INVALID_SOCKET;
}

int FreePort(){
	const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int length = sizeof(address);
	if(bind(s, reinterpret_cast<sockaddr*>(&address), length) != 0 || getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) != 0){
		closesocket(s);
		throw std::runtime_error("no free port");
	}
	closesocket(s);
	return ntohs(address.sin_port);
}

// 改行区切りの JSON-RPC 2.0 (Engine/Automation)。
class Client {
public:
	explicit Client(SOCKET socket) : m_socket(socket){
		const DWORD timeout = 120000;
		setsockopt(m_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
	}
	~Client(){ closesocket(m_socket); }
	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;

	YAML::Node Call(const std::string& method, const std::string& params = "{}"){
		const std::string request = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(++m_id) + ",\"method\":\"" + method + "\",\"params\":" + params + "}\n";
		for(size_t sent = 0; sent < request.size();){
			const int n = send(m_socket, request.data() + sent, static_cast<int>(request.size() - sent), 0);
			if(n <= 0) throw std::runtime_error(method + ": connection lost");
			sent += static_cast<size_t>(n);
		}
		while(true){
			const size_t end = m_buffer.find('\n');
			if(end != std::string::npos){
				const YAML::Node reply = YAML::Load(m_buffer.substr(0, end));
				m_buffer.erase(0, end + 1);
				if(!reply["id"] || reply["id"].as<int>(-1) != m_id) continue;
				if(reply["error"]) throw std::runtime_error(method + ": " + reply["error"]["message"].as<std::string>("error"));
				return reply["result"];
			}
			char chunk[65536];
			const int n = recv(m_socket, chunk, sizeof(chunk), 0);
			if(n <= 0) throw std::runtime_error(method + ": no reply");
			m_buffer.append(chunk, static_cast<size_t>(n));
		}
	}

private:
	SOCKET m_socket;
	int m_id = 0;
	std::string m_buffer;
};

struct Status {
	bool available, enabled, building, dirty, pending;
	int builds, reloads, failures;
};
Status GetStatus(Client& client){
	const YAML::Node s = client.Call("script.autoBuild.status");
	return { s["available"].as<bool>(), s["enabled"].as<bool>(), s["building"].as<bool>(), s["sourcesDirty"].as<bool>(),
		s["reloadPending"].as<bool>(), s["builds"].as<int>(), s["reloads"].as<int>(), s["failures"].as<int>() };
}

Status WaitStatus(Client& client, const std::string& what, const std::function<bool(const Status&)>& done, std::chrono::seconds timeout = 240s){
	const auto deadline = Clock::now() + timeout;
	while(true){
		const Status status = GetStatus(client);
		if(done(status)) return status;
		if(Clock::now() > deadline) throw std::runtime_error("timed out waiting for " + what);
		std::this_thread::sleep_for(100ms);
	}
}

Status WaitReload(Client& client, const Status& before, const std::string& what){
	const Status now = WaitStatus(client, what, [&](const Status& s){ return s.reloads > before.reloads || s.failures > before.failures; });
	Check(now.reloads == before.reloads + 1 && now.failures == before.failures, what + ": built and reloaded");
	return now;
}

void WaitPlayState(Client& client, const std::string& state){
	const auto deadline = Clock::now() + 60s;
	while(true){
		const YAML::Node now = client.Call("play.state");
		if(now["state"].as<std::string>("") == state && !now["transitioning"].as<bool>(false)) return;
		if(Clock::now() > deadline) throw std::runtime_error("play state did not become " + state);
		std::this_thread::sleep_for(100ms);
	}
}

YAML::Node Fields(Client& client, const std::string& entity){
	return client.Call("component.get", "{\"id\":" + entity + ",\"component\":\"ScriptComponent\"}")["components"]["ScriptComponent"][kName];
}
bool SpeedKept(const YAML::Node& fields){ return std::fabs(fields["speed"].as<double>(0) - 7.25) < 1e-4; }

void Exercise(Client& client){
	const Status first = GetStatus(client);
	Check(first.available && first.enabled, "auto build is available and enabled (--script-auto-build on)");
	Check(first.builds == 0 && !first.building, "starting the editor builds nothing");

	client.Call("script.create", "{\"name\":\"" + kName + "\",\"fields\":[{\"name\":\"speed\",\"type\":\"float\",\"default\":1.5}]}");
	Status now = WaitReload(client, first, "create");
	std::string entity = client.Call("entity.create", "{\"name\":\"Probe\"}")["id"].as<std::string>();
	client.Call("script.attach", "{\"id\":" + entity + ",\"script\":\"" + kName + "\",\"fields\":{\"speed\":7.25}}");
	Check(SpeedKept(Fields(client, entity)), "attached with speed = 7.25");

	Edit(kHeader, "SCRIPT_REFLECT_FIELD(float, speed, 1.5f)", "SCRIPT_REFLECT_FIELD(float, speed, 1.5f)\r\n\t\tSCRIPT_REFLECT_FIELD(int, lives, 3)");
	now = WaitReload(client, now, "edit");
	YAML::Node fields = Fields(client, entity);
	Check(fields["lives"].as<double>(0) == 3 && SpeedKept(fields), "a field was added and the old value kept: " + YAML::Dump(fields));

	const std::string cursor = client.Call("log.tail", "{\"since\":0,\"limit\":1}")["last"].as<std::string>();
	Edit(kSource, "(void)deltaTime;", "(void)deltaTime; undeclaredProbe = 1;");
	const Status failed = WaitStatus(client, "the compile error", [&](const Status& s){ return s.failures > now.failures; });
	bool reported = false;
	for(const YAML::Node& entry : client.Call("log.tail", "{\"since\":" + cursor + ",\"limit\":500,\"minLevel\":4}")["entries"]){
		const std::string message = entry["message"].as<std::string>("");
		reported |= message.find("C2065") != std::string::npos && message.find("undeclaredProbe") != std::string::npos;
	}
	Check(reported, "the compile error is in the log");
	Check(failed.reloads == now.reloads && Fields(client, entity)["lives"].as<double>(0) == 3, "the previous scripts stay loaded");
	Edit(kSource, " undeclaredProbe = 1;", "");
	// 直した後の中身は読み込み済みのものと同じ。DLL は再リンクされるので、再読み込みされるか、すでに最新のどちらか。
	now = WaitStatus(client, "the fix", [&](const Status& s){ return s.builds > failed.builds && !s.building && !s.pending; });
	Check(now.failures == failed.failures, "the fixed source builds again");

	client.Call("play.start");
	WaitPlayState(client, "playing");
	Edit(kHeader, "lives, 3)", "lives, 3)\r\n\t\tSCRIPT_REFLECT_FIELD(int, bonus, 9)");
	const Status pending = WaitStatus(client, "the build during play", [&](const Status& s){ return s.builds > now.builds && s.pending; });
	std::this_thread::sleep_for(1s);
	Check(GetStatus(client).reloads == now.reloads && !Fields(client, entity)["bonus"], "nothing is reloaded while playing");
	client.Call("play.stop");
	WaitPlayState(client, "stopped");
	now = WaitReload(client, pending, "stop");
	entity = client.Call("entity.query", "{\"name\":\"Probe\"}")["entities"][0]["id"].as<std::string>();
	fields = Fields(client, entity);
	Check(fields["bonus"].as<double>(0) == 9 && SpeedKept(fields), "reloaded after play stopped");

	client.Call("script.autoBuild.set", "{\"enabled\":false}");
	Edit(kHeader, "bonus, 9)", "bonus, 10)");
	const Status off = WaitStatus(client, "the change while off", [](const Status& s){ return s.dirty; }, 20s);
	std::this_thread::sleep_for(1s);
	Check(!GetStatus(client).building && off.builds == now.builds, "nothing is built while auto build is off");
	client.Call("script.autoBuild.set", "{\"enabled\":true}");
	now = WaitReload(client, now, "turn on");

	std::this_thread::sleep_for(5s);
	const Status idle = GetStatus(client);
	Check(idle.builds == now.builds && !idle.building && !idle.dirty, "the build output does not start another build");
}

std::wstring Quote(const std::wstring& value){
	std::wstring out = L"'";
	for(const wchar_t c : value) out += c == L'\'' ? std::wstring(L"''") : std::wstring(1, c);
	return out + L"'";
}

// Invoke-EngineCheck.ps1 で Engine を非表示で動かす (メモリ上限・時間切れ・ウィンドウ監視はそちらが行う)。
struct Engine {
	PROCESS_INFORMATION process{};
	Engine(const fs::path& project, int port){
		std::wstring command = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"& " + Quote(kRepository / "Tools/Verify/Invoke-EngineCheck.ps1") +
			L" -RepositoryRoot " + Quote(kRepository) + L" -Configuration Debug -Label 'ISSUE-068: script auto build' -Profile Minimal -Seconds 900"
			L" -TimeoutSeconds 1020 -ExtraArguments @('--automation-port','" + std::to_wstring(port) + L"','--script-auto-build','on') -Project " +
			Quote(project) + L" -Scene 'Asset/Scene/Main.scene'; exit $LASTEXITCODE\"";
		STARTUPINFOW startup{ sizeof(startup) };
		if(!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, kRepository.c_str(), &startup, &process)){
			throw std::runtime_error("cannot start Invoke-EngineCheck.ps1");
		}
	}
	~Engine(){
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
	}
	bool Running() const { return WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT; }
	SOCKET WaitForPort(int port) const {
		for(const auto deadline = Clock::now() + 600s; Clock::now() < deadline && Running(); std::this_thread::sleep_for(500ms)){
			const SOCKET s = Connect(port);
			if(s != INVALID_SOCKET) return s;
		}
		throw std::runtime_error("the automation server did not start");
	}
	DWORD Wait() const {
		if(WaitForSingleObject(process.hProcess, 180000) != WAIT_OBJECT_0) throw std::runtime_error("the engine did not quit");
		DWORD code = 1;
		GetExitCodeProcess(process.hProcess, &code);
		return code;
	}
};

struct Cleanup {
	std::function<void()> run;
	~Cleanup(){ run(); }
};

void Run(const fs::path& work){
	if(fs::exists(kHeader) || fs::exists(kSource)) throw std::runtime_error(kName + " already exists in Script/Script");
	fs::copy(kRepository / "Templates/BlankProject", work / "project", fs::copy_options::recursive);
	std::vector<std::pair<fs::path, std::string>> backup;
	for(const char* name : { "Script.vcxproj", "Script.vcxproj.filters", "Bin/Debug/Script.dll", "Bin/Debug/Script.lib", "Bin/Debug/Script.exp" }){
		if(fs::exists(kScript / name)) backup.push_back({ kScript / name, ReadFile(kScript / name) });
	}
	const Cleanup restore{ [&]{
		std::error_code ec;
		fs::remove(kHeader, ec);
		fs::remove(kSource, ec);
		for(const auto& [path, data] : backup) if(ReadFile(path) != data) WriteFile(path, data);
	} };

	const int port = FreePort();
	const Engine engine(work / "project", port);
	Client client(engine.WaitForPort(port));
	std::string failure;
	try{
		Exercise(client);
	}catch(const std::exception& error){
		failure = error.what();
	}
	client.Call("engine.quit");
	const DWORD code = engine.Wait();
	if(!failure.empty()) throw std::runtime_error(failure);
	Check(code == 0, "Invoke-EngineCheck passed");
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	const fs::path work = fs::temp_directory_path() / ("GameEngineScriptAutoBuild-" + std::to_string(GetCurrentProcessId()));
	int result = 0;
	try{
		fs::create_directories(work);
		Run(work);
		std::printf("PASSED\n");
	}catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		result = 1;
	}
	std::error_code ec;
	fs::remove_all(work, ec);
	WSACleanup();
	return result;
}
