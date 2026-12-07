// =======================================================================
//
// AutomationInternal.h
//
// AutomationService.cpp / AutomationMethods.cpp だけが使う内部型。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Backends/llama/vendor/nlohmann/json.hpp"

#include "Automation/AutomationService.h"
#include "DebugTools/DebugSystem.h"

namespace automation {

using Json = nlohmann::json;

// log.tail 用。DebugLogService の Sink として登録する。
class AutomationLogSink final : public ILogSink {
public:
	struct Record {
		std::uint64_t seq = 0;
		int level = 0;
		std::string function;
		std::string message;
		long long timeMs = 0;
	};
	static constexpr size_t kCapacity = 4000;

	void Write(const LogEntry& entry) override;
	std::vector<Record> Since(std::uint64_t since, int minLevel, size_t limit, std::uint64_t* lastSeq) const;

private:
	mutable std::mutex m_mutex;
	std::deque<Record> m_records;
	std::uint64_t m_lastSeq = 0;
};

struct Connection {
	std::uintptr_t socket = 0;
	std::atomic<bool> closed{ false };
	std::mutex sendMutex;
	std::string readBuffer; // IO thread only
	void Send(const std::string& line);
};

struct PendingRequest {
	std::shared_ptr<Connection> connection;
	bool hasId = false;
	Json id;
	std::string method;
	Json params;
};

struct MethodResult {
	bool ok = true;
	Json value;
	int code = 0;
	std::string error;

	static MethodResult Ok(Json value){ MethodResult r; r.value = std::move(value); return r; }
	static MethodResult Fail(int code, std::string message){
		MethodResult r; r.ok = false; r.code = code; r.error = std::move(message); return r;
	}
	// JSON-RPC: -32602 = invalid params。アプリ定義のエラーは -32000 番台。
	static MethodResult InvalidParams(std::string message){ return Fail(-32602, std::move(message)); }
	static MethodResult AppError(std::string message){ return Fail(-32000, std::move(message)); }
};

Json MakeError(const Json& id, int code, const std::string& message);
Json MakeResult(const Json& id, Json result);

struct AutomationService::Impl {
	AutomationContext context;
	int port = 0;
	bool wsaStarted = false;
	std::uintptr_t listener = 0;
	std::atomic<bool> listening{ false };
	std::atomic<bool> running{ false };
	std::thread thread;

	std::mutex clientsMutex;
	std::vector<std::shared_ptr<Connection>> clients;

	std::mutex queueMutex;
	std::deque<PendingRequest> queue;

	// Main Thread only
	std::vector<PendingRequest> pendingCaptures;
	std::uint64_t frameIndex = 0;
	bool quitRequested = false;

	std::shared_ptr<AutomationLogSink> logSink;

	void Log(LogLevel level, const std::string& message);
	void IoLoop();
	void Enqueue(const std::shared_ptr<Connection>& connection, std::string line);
	void Respond(PendingRequest& request, const MethodResult& result);

	// AutomationMethods.cpp
	MethodResult Dispatch(const std::string& method, const Json& params);
	MethodResult Capture(const Json& params, GraphicsContext& graphics, SceneManager* scenes);
};

// rpc.discover / engine.info で返すメソッド名。
const std::vector<std::string>& MethodNames();

// AutomationInputMethods.cpp: input.* (Input Action の注入 / Map 切り替え / Rebind)。input.* 以外は nullopt。
const std::vector<std::string>& InputMethodNames();
std::optional<MethodResult> DispatchInputMethod(InputService* service, const std::string& method, const Json& params);

// AutomationUIMethods.cpp: ui.* (Runtime UI の Widget を名前で Click / Focus、ISSUE-059)。ui.* 以外は nullopt。
const std::vector<std::string>& UIMethodNames();
std::optional<MethodResult> DispatchUIMethod(SceneManager* scenes, const std::string& method, const Json& params);
// AutomationPhysicsMethods.cpp: physics.* (Joint / Character Controller の状態, ISSUE-062)。physics.* 以外は nullopt。
const std::vector<std::string>& PhysicsMethodNames();
std::optional<MethodResult> DispatchPhysicsMethod(SceneManager* scenes, const std::string& method, const Json& params);
// AutomationSchemaMethods.cpp: schema.* (Component / System の記述と Scene 検査, ISSUE-100)。schema.* 以外は nullopt。
const std::vector<std::string>& SchemaMethodNames();
std::optional<MethodResult> DispatchSchemaMethod(SceneManager* scenes, const std::string& method, const Json& params);

} // namespace automation
