// =======================================================================
//
// AutomationService.cpp
//
// ローカル専用 JSON-RPC 2.0 サーバー (受信スレッド) と、Main Thread での要求実行。
// メソッドの登録と params 検証は AutomationRegistry.cpp、本体は AutomationMethods.cpp ほか。
//
// =======================================================================
#include <winsock2.h>
#include <ws2tcpip.h>

#include "Automation/AutomationService.h"
#include "Automation/AutomationInternal.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwchar>

#include <shellapi.h>

#include "DebugTools/DebugSystem.h"

#pragma comment(lib, "ws2_32.lib")

namespace automation {

// -----------------------------------------------------------------------
// コマンドライン
// -----------------------------------------------------------------------

std::optional<int> ParsePortFromCommandLine(std::wstring_view commandLine){
	if(commandLine.empty()) return std::nullopt;
	std::wstring buffer(commandLine);
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(buffer.c_str(), &argc);
	if(!argv) return std::nullopt;

	std::optional<int> port;
	for(int i = 0; i < argc; ++i){
		if(std::wstring_view(argv[i]) == L"--automation-port"){
			port = 0;
			if(i + 1 < argc){
				wchar_t* end = nullptr;
				const long value = std::wcstol(argv[i + 1], &end, 10);
				if(end && *end == L'\0' && value >= 1024 && value <= 65535) port = static_cast<int>(value);
			}
			break;
		}
	}
	LocalFree(argv);
	return port;
}

std::optional<int> ParsePortFromCommandLine(){
	const wchar_t* commandLine = GetCommandLineW();
	return ParsePortFromCommandLine(commandLine ? std::wstring_view(commandLine) : std::wstring_view{});
}

// -----------------------------------------------------------------------
// ログ (log.tail 用リングバッファ)
// -----------------------------------------------------------------------

void AutomationLogSink::Write(const LogEntry& entry){
	std::lock_guard<std::mutex> lock(m_mutex);
	Record record;
	record.seq = ++m_lastSeq;
	record.level = static_cast<int>(entry.level);
	record.function = entry.function;
	record.message = entry.message;
	record.timeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
		entry.timestamp.time_since_epoch()).count();
	m_records.push_back(std::move(record));
	while(m_records.size() > kCapacity) m_records.pop_front();
}

std::vector<AutomationLogSink::Record> AutomationLogSink::Since(std::uint64_t since, int minLevel, size_t limit, std::uint64_t* lastSeq) const {
	std::lock_guard<std::mutex> lock(m_mutex);
	std::vector<Record> result;
	for(const Record& record : m_records){
		if(record.seq <= since || record.level < minLevel) continue;
		result.push_back(record);
	}
	if(result.size() > limit) result.erase(result.begin(), result.end() - static_cast<std::ptrdiff_t>(limit));
	if(lastSeq) *lastSeq = m_lastSeq;
	return result;
}

// -----------------------------------------------------------------------
// 接続
// -----------------------------------------------------------------------

void Connection::Send(const std::string& line){
	std::lock_guard<std::mutex> lock(sendMutex);
	if(closed.load()) return;
	std::string data = line;
	data.push_back('\n');
	const char* cursor = data.data();
	int remaining = static_cast<int>(data.size());
	while(remaining > 0){
		const int sent = ::send(static_cast<SOCKET>(socket), cursor, remaining, 0);
		if(sent == SOCKET_ERROR){
			closed = true;
			return;
		}
		cursor += sent;
		remaining -= sent;
	}
}

// -----------------------------------------------------------------------
// Impl
// -----------------------------------------------------------------------

namespace {
constexpr size_t kMaxClients = 4;
constexpr size_t kMaxLineBytes = 1 << 20;

bool IsLoopback(const sockaddr_in& address){
	return (ntohl(address.sin_addr.s_addr) >> 24) == 127;
}
}

AutomationService::AutomationService() : m_impl(std::make_unique<Impl>()){}
AutomationService::~AutomationService(){ Shutdown(); }

bool AutomationService::IsListening() const noexcept { return m_impl && m_impl->listening.load(); }
int AutomationService::Port() const noexcept { return m_impl ? m_impl->port : 0; }

void AutomationService::Initialize(const AutomationContext& context){
	Impl& s = *m_impl;
	s.context = context;

	const std::optional<int> requested = ParsePortFromCommandLine();
	if(requested && *requested == 0){
		s.Log(LogLevel::Error, "--automation-port requires a port number in 1024..65535; automation server not started");
		return;
	}
	s.port = requested.value_or(kDefaultPort);

	if(s.context.debug){
		s.logSink = std::make_shared<AutomationLogSink>();
		s.context.debug->AddSink(s.logSink);
	}

	WSADATA wsa{};
	if(WSAStartup(MAKEWORD(2, 2), &wsa) != 0){
		s.Log(LogLevel::Error, "WSAStartup failed; automation server not started");
		return;
	}
	s.wsaStarted = true;

	SOCKET listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if(listener == INVALID_SOCKET){
		s.Log(LogLevel::Error, "socket() failed; automation server not started");
		return;
	}
	// 他プロセスに同じポートを奪われないよう排他 bind。
	BOOL exclusive = TRUE;
	::setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

	// 127.0.0.1 固定。他のアドレスへ bind する経路は持たない。
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(static_cast<u_short>(s.port));
	if(::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
		::listen(listener, SOMAXCONN) == SOCKET_ERROR){
		s.Log(LogLevel::Error, "cannot listen on 127.0.0.1:" + std::to_string(s.port) +
			" (WSA error " + std::to_string(WSAGetLastError()) + "); automation server not started");
		::closesocket(listener);
		return;
	}
	s.listener = static_cast<std::uintptr_t>(listener);
	s.listening = true;
	s.running = true;
	s.thread = std::thread([&s](){ s.IoLoop(); });

	const MethodCatalog& catalog = MethodCatalog::Get();
	for(const std::string& problem : catalog.Problems()) s.Log(LogLevel::Error, "method schema: " + problem);
	s.Log(LogLevel::Info, "listening on 127.0.0.1:" + std::to_string(s.port) + " (JSON-RPC 2.0, newline-delimited, " +
		std::to_string(catalog.Methods().size()) + " methods)");
	// 起動を待つ外部ツール向けの機械可読行 (非対話起動では stderr が Invoke-EngineCheck のログに入る)。
	std::fprintf(stderr, "[automation] listening 127.0.0.1:%d\n", s.port);
	std::fflush(stderr);
}

void AutomationService::Shutdown(){
	if(!m_impl) return;
	Impl& s = *m_impl;
	s.running = false;
	if(s.thread.joinable()) s.thread.join();
	if(s.listener){
		::closesocket(static_cast<SOCKET>(s.listener));
		s.listener = 0;
	}
	{
		std::lock_guard<std::mutex> lock(s.clientsMutex);
		for(auto& client : s.clients){
			client->closed = true;
			::closesocket(static_cast<SOCKET>(client->socket));
		}
		s.clients.clear();
	}
	if(s.wsaStarted){
		WSACleanup();
		s.wsaStarted = false;
	}
	if(s.logSink && s.context.debug){
		s.context.debug->RemoveSink(s.logSink);
		s.logSink.reset();
	}
	s.listening = false;
}

void AutomationService::Impl::Log(LogLevel level, const std::string& message){
	if(context.debug) context.debug->Log(level, "Automation: " + message, "AutomationService", __FILE__, __LINE__);
	else OutputDebugStringA(("Automation: " + message + "\n").c_str());
}

void AutomationService::Impl::IoLoop(){
	while(running.load()){
		fd_set readSet;
		FD_ZERO(&readSet);
		FD_SET(static_cast<SOCKET>(listener), &readSet);
		std::vector<std::shared_ptr<Connection>> snapshot;
		{
			std::lock_guard<std::mutex> lock(clientsMutex);
			snapshot = clients;
		}
		for(auto& client : snapshot){
			if(!client->closed.load()) FD_SET(static_cast<SOCKET>(client->socket), &readSet);
		}

		timeval timeout{ 0, 100 * 1000 };
		const int ready = ::select(0, &readSet, nullptr, nullptr, &timeout);
		if(ready == SOCKET_ERROR){
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			continue;
		}

		if(FD_ISSET(static_cast<SOCKET>(listener), &readSet)){
			sockaddr_in peer{};
			int peerLength = sizeof(peer);
			SOCKET accepted = ::accept(static_cast<SOCKET>(listener), reinterpret_cast<sockaddr*>(&peer), &peerLength);
			if(accepted != INVALID_SOCKET){
				if(!IsLoopback(peer)){
					::closesocket(accepted);
				} else{
					std::lock_guard<std::mutex> lock(clientsMutex);
					if(clients.size() >= kMaxClients){
						::closesocket(accepted);
					} else{
						auto connection = std::make_shared<Connection>();
						connection->socket = static_cast<std::uintptr_t>(accepted);
						clients.push_back(connection);
					}
				}
			}
		}

		for(auto& client : snapshot){
			if(client->closed.load() || !FD_ISSET(static_cast<SOCKET>(client->socket), &readSet)) continue;
			char buffer[8192];
			const int received = ::recv(static_cast<SOCKET>(client->socket), buffer, sizeof(buffer), 0);
			if(received <= 0){
				client->closed = true;
				continue;
			}
			client->readBuffer.append(buffer, static_cast<size_t>(received));
			size_t newline;
			while((newline = client->readBuffer.find('\n')) != std::string::npos){
				std::string line = client->readBuffer.substr(0, newline);
				client->readBuffer.erase(0, newline + 1);
				if(!line.empty() && line.back() == '\r') line.pop_back();
				if(line.find_first_not_of(" \t") == std::string::npos) continue;
				Enqueue(client, std::move(line));
			}
			if(client->readBuffer.size() > kMaxLineBytes){
				client->Send(MakeError(nullptr, -32600, "request line too long").dump());
				client->closed = true;
			}
		}

		// 閉じた接続を片付ける。
		std::lock_guard<std::mutex> lock(clientsMutex);
		clients.erase(std::remove_if(clients.begin(), clients.end(), [](const std::shared_ptr<Connection>& client){
			if(!client->closed.load()) return false;
			std::lock_guard<std::mutex> sendLock(client->sendMutex);
			::closesocket(static_cast<SOCKET>(client->socket));
			return true;
		}), clients.end());
	}
}

void AutomationService::Impl::Enqueue(const std::shared_ptr<Connection>& connection, std::string line){
	Json message;
	try{
		message = Json::parse(line);
	} catch(const std::exception& exception){
		connection->Send(MakeError(nullptr, -32700, std::string("parse error: ") + exception.what()).dump());
		return;
	}
	if(!message.is_object() || message.value("jsonrpc", "") != "2.0" || !message.contains("method") ||
		!message["method"].is_string()){
		connection->Send(MakeError(message.is_object() && message.contains("id") ? message["id"] : Json(nullptr),
			-32600, "invalid request (expected a JSON-RPC 2.0 object with a method)").dump());
		return;
	}
	PendingRequest request;
	request.connection = connection;
	request.hasId = message.contains("id");
	request.id = request.hasId ? message["id"] : Json(nullptr);
	request.method = message["method"].get<std::string>();
	request.params = message.contains("params") ? message["params"] : Json::object();
	std::lock_guard<std::mutex> lock(queueMutex);
	queue.push_back(std::move(request));
}

Json MakeError(const Json& id, int code, const std::string& message){
	return Json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
}

Json MakeResult(const Json& id, Json result){
	return Json{ { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(result) } };
}

void AutomationService::Impl::Respond(PendingRequest& request, const MethodResult& result){
	if(!request.hasId) return; // notification
	const Json response = result.ok
		? MakeResult(request.id, result.value)
		: MakeError(request.id, result.code, result.error);
	request.connection->Send(response.dump(-1, ' ', false, Json::error_handler_t::replace));
}

void AutomationService::PumpFrameStart(std::uint64_t frameIndex){
	if(!m_impl || !m_impl->listening.load()) return;
	Impl& s = *m_impl;
	s.frameIndex = frameIndex;

	std::deque<PendingRequest> requests;
	{
		std::lock_guard<std::mutex> lock(s.queueMutex);
		requests.swap(s.queue);
	}
	const MethodCatalog& catalog = MethodCatalog::Get();
	for(PendingRequest& request : requests){
		if(request.connection->closed.load()) continue;
		// params を登録された Schema で検証する (capture.view も遅らせる前に)。未知のメソッドは Dispatch が -32601。
		if(std::optional<MethodResult> invalid = catalog.ValidateParams(request.method, request.params)){
			s.Respond(request, *invalid);
			continue;
		}
		if(request.method == "capture.view"){
			// 描画結果が揃う Present 直前まで遅らせる。
			s.pendingCaptures.push_back(std::move(request));
			continue;
		}
		MethodResult result;
		try{
			result = s.Dispatch(request.method, request.params);
		} catch(const std::exception& exception){
			result = MethodResult::Fail(-32603, std::string("internal error: ") + exception.what());
		}
		s.Respond(request, result);
	}
}

void AutomationService::BeforePresent(GraphicsContext& graphics, SceneManager* scenes){
	if(!m_impl || m_impl->pendingCaptures.empty()) return;
	Impl& s = *m_impl;
	std::vector<PendingRequest> captures;
	captures.swap(s.pendingCaptures);
	for(PendingRequest& request : captures){
		MethodResult result;
		try{
			result = s.Capture(request.params, graphics, scenes);
		} catch(const std::exception& exception){
			result = MethodResult::Fail(-32603, std::string("internal error: ") + exception.what());
		}
		s.Respond(request, result);
	}
}

} // namespace automation
