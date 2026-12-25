// MCP サーバー (Tools/MCP/gameengine_mcp.exe) を子プロセスとして動かすテスト用クライアント。
#pragma once

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "Backends/llama/vendor/nlohmann/json.hpp"

namespace mcp_test {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

inline const fs::path kRepository = fs::absolute(fs::path(__FILE__)).parent_path().parent_path();

inline void Check(bool condition, const std::string& message){
	if(!condition) throw std::runtime_error(message);
	static const auto start = std::chrono::steady_clock::now();
	std::printf("%5.1f ok: %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), message.c_str());
	std::fflush(stdout);
}

inline fs::path BuildBridge(){
	const std::wstring command = L"powershell -NoProfile -ExecutionPolicy Bypass -File \"" + (kRepository / "Tools/MCP/build_mcp.ps1").wstring() + L"\" >nul 2>&1";
	Check(_wsystem(command.c_str()) == 0, "Tools/MCP/build_mcp.ps1");
	return kRepository / "Tools/MCP/Bin/gameengine_mcp.exe";
}

class Bridge {
public:
	Bridge(const fs::path& executable, const std::wstring& arguments){
		SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
		HANDLE childIn = nullptr, childOut = nullptr;
		CreatePipe(&childIn, &m_In, &inherit, 0);
		CreatePipe(&m_Out, &childOut, &inherit, 0);
		SetHandleInformation(m_In, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(m_Out, HANDLE_FLAG_INHERIT, 0);
		std::wstring line = L"\"" + executable.wstring() + L"\" " + arguments;
		STARTUPINFOW startup{sizeof(startup)};
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = childIn;
		startup.hStdOutput = childOut;
		startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
		PROCESS_INFORMATION process{};
		const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
		CloseHandle(childIn);
		CloseHandle(childOut);
		if(!ok) throw std::runtime_error("could not start the MCP bridge");
		CloseHandle(process.hThread);
		m_Process = process.hProcess;
		m_Reader = std::thread([this]{ Read(); });
	}
	~Bridge(){
		if(m_In) CloseHandle(m_In);
		if(WaitForSingleObject(m_Process, 60'000) != WAIT_OBJECT_0) TerminateProcess(m_Process, 1);
		m_Reader.join();
		CloseHandle(m_Out);
		CloseHandle(m_Process);
	}

	void SendLine(const std::string& line){
		DWORD written = 0;
		WriteFile(m_In, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
	}
	Json Request(const std::string& method, const Json& params = Json::object(), std::chrono::seconds timeout = 700s){
		const int id = ++m_LastId;
		SendLine(Json{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}.dump() + "\n");
		return Wait([&](const Json& message){ return message.contains("id") && message["id"] == id; }, timeout, method);
	}
	Json Result(const std::string& method, const Json& params = Json::object()){
		const Json response = Request(method, params);
		if(response.contains("error")) throw std::runtime_error(method + ": " + response["error"].dump());
		return response["result"];
	}
	void Notify(const std::string& method){ SendLine(Json{{"jsonrpc", "2.0"}, {"method", method}}.dump() + "\n"); }
	Json Wait(const std::function<bool(const Json&)>& match, std::chrono::seconds timeout, const std::string& what){
		std::unique_lock lock(m_Mutex);
		const auto end = std::chrono::steady_clock::now() + timeout;
		while(true){
			for(auto it = m_Messages.begin(); it != m_Messages.end(); ++it){
				if(!match(*it)) continue;
				const Json message = *it;
				m_Messages.erase(it);
				return message;
			}
			if(m_Closed) throw std::runtime_error("the bridge ended while waiting for " + what);
			if(m_Changed.wait_until(lock, end) == std::cv_status::timeout) throw std::runtime_error("timed out waiting for " + what);
		}
	}
	void WaitNotification(const std::string& method, std::chrono::seconds timeout){
		Wait([&](const Json& message){ return message.value("method", "") == method; }, timeout, method);
	}

private:
	void Read(){
		std::string buffer;
		char chunk[65536];
		DWORD count = 0;
		while(ReadFile(m_Out, chunk, sizeof(chunk), &count, nullptr) && count > 0){
			buffer.append(chunk, count);
			for(size_t end; (end = buffer.find('\n')) != std::string::npos; buffer.erase(0, end + 1)){
				std::scoped_lock lock(m_Mutex);
				m_Messages.push_back(Json::parse(buffer.substr(0, end)));
				m_Changed.notify_all();
			}
		}
		std::scoped_lock lock(m_Mutex);
		m_Closed = true;
		m_Changed.notify_all();
	}

	HANDLE m_In = nullptr, m_Out = nullptr, m_Process = nullptr;
	int m_LastId = 0;
	bool m_Closed = false;
	std::deque<Json> m_Messages;
	std::mutex m_Mutex;
	std::condition_variable m_Changed;
	std::thread m_Reader;
};

} // namespace mcp_test
