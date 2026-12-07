// =======================================================================
//
// AutomationInternal.h
//
// Automation/*.cpp だけが使う内部型 (接続・要求・メソッド登録)。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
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

// -----------------------------------------------------------------------
// メソッド登録 (ISSUE-098)
//
// メソッドは Group 単位で、Handler の隣に MethodSpec の表として登録する。1 メソッド = 表の 1 行
// (名前・説明・params / result の JSON Schema・エラー)。登録は各 .cpp の static な
// MethodGroupRegistration で行うので、新しい Group を足すときに中央のファイルを編集しなくてよい:
//
//   namespace {
//   const MethodSpec kFooMethods[] = {
//       { "foo.bar", "What it does.",
//         R"json({"properties": {"id": {"$ref": "#/$defs/entityId"}}, "required": ["id"]})json",
//         R"json({"type": "object", "properties": {"ok": {"type": "boolean"}}, "required": ["ok"]})json",
//         R"json([{"code": -32000, "when": "the entity does not exist"}])json" },
//   };
//   std::optional<MethodResult> DispatchFoo(const AutomationContext& context, const std::string& method, const Json& params);
//   const MethodGroupRegistration kFooGroup({ "foo", 100, kFooMethods, &DispatchFoo });
//   }
//
// params の Schema は type: object / additionalProperties: false が既定 (NormalizeParamsSchema)。
// Engine は Handler を呼ぶ前に params をこの Schema で検証し、合わなければ -32602 を返すので、
// Handler は型の確認を省略してよい (値の意味の検査は Handler の責任)。
// "$ref": "#/$defs/<name>" は共有定義 (AutomationRegistry.cpp の kCommonDefs と各 Group の defs) へ展開される。
// -----------------------------------------------------------------------

struct MethodSpec {
	const char* name = nullptr;
	const char* description = nullptr;
	const char* params = nullptr;   // JSON Schema (object)。nullptr / "{}" = パラメータなし
	const char* result = nullptr;   // JSON Schema
	const char* errors = nullptr;   // 任意: [{"code": -32000, "when": "..."}]。-32602 (Schema 違反) は全メソッド共通なので書かない
};

// Group の Handler。担当外のメソッドなら nullopt。
using MethodGroupDispatch = std::optional<MethodResult> (*)(const AutomationContext& context, const std::string& method, const Json& params);

struct MethodGroup {
	const char* name = nullptr;       // "input" など (rpc.discover の group)
	int order = 0;                    // rpc.discover での並び順 (小さい順、同じなら name 順)
	std::span<const MethodSpec> methods;
	MethodGroupDispatch dispatch = nullptr; // nullptr = AutomationService::Impl::Dispatch が直接処理する (core)
	const char* defs = nullptr;       // 任意: この Group が足す共有定義 {"name": schema, ...}
};

// 静的初期化で Group を登録する。登録順は不定なので order で並べる。
struct MethodGroupRegistration {
	explicit MethodGroupRegistration(const MethodGroup& group);
};

struct MethodDescriptor {
	std::string name;
	std::string group;
	std::string description;
	Json params;   // 展開・正規化済み
	Json result;   // 展開済み
	Json errors;   // array
	MethodGroupDispatch dispatch = nullptr;
};

// 登録された全メソッド。最初の使用時に Schema を解析・展開して作る (以後は不変)。
class MethodCatalog {
public:
	static const MethodCatalog& Get();

	const std::vector<MethodDescriptor>& Methods() const noexcept { return m_methods; }
	const std::vector<std::string>& Names() const noexcept { return m_names; }
	const MethodDescriptor* Find(const std::string& name) const;
	// Schema の構文エラー・未解決の $ref・名前の重複。空が正常 (AutomationService が起動時にログへ出す)。
	const std::vector<std::string>& Problems() const noexcept { return m_problems; }

	// rpc.discover の結果: {methods: [name], descriptors: [...], ...}。filter が空でなければその 1 件だけ。
	Json Discover(const std::string& filter) const;

	// params を正規化 (null → {}) して検証する。合わなければ -32602 の MethodResult。
	// 未知のメソッドは nullopt (Dispatch が -32601 を返す)。
	std::optional<MethodResult> ValidateParams(const std::string& method, Json& params) const;

private:
	MethodCatalog();
	std::vector<MethodDescriptor> m_methods;
	std::vector<std::string> m_names;
	std::vector<std::string> m_problems;
};

// rpc.discover の formatVersion。記述子の形を互換性なく変えたら上げる。
inline constexpr int kDescriptorFormatVersion = 1;

} // namespace automation
