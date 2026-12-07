// =======================================================================
//
// AutomationService.h
//
// Engine Module `engine.automation`。外部ツール (Tools/MCP の MCP Bridge、自動テスト) から
// Engine を操作するためのローカル専用 JSON-RPC 2.0 サーバー。
//
//   起動: `--automation-port <port>` (Module を強制有効化する)、または Project で
//         engine.automation を有効にしたとき (既定ポート kDefaultPort)。
//   通信: TCP 127.0.0.1 のみ。1行 = 1 JSON-RPC メッセージ (改行区切り, UTF-8)。
//         127.0.0.1 以外には bind しない。接続元が loopback 以外なら即切断する。認証は無い。
//   実行: 受信はバックグラウンドスレッド、実行はすべて Main Thread の Frame 境界
//         (PumpFrameStart = Frame先頭、capture.view だけ BeforePresent)。
//
// メソッド一覧は Docs/Design/Hub_Project_Module_Platform.md「Automation / MCP」と
// Tools/MCP/README.md を参照。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "Service/IService.h"

class DebugLogService;
class SceneManager;
class GraphicsContext;
class TimeService;
class WindowService;
class InputService;

namespace automation {

inline constexpr int kDefaultPort = 47811;

// `--automation-port <port>` を取り出す。無ければ nullopt、不正値なら 0。
std::optional<int> ParsePortFromCommandLine(std::wstring_view commandLine);
std::optional<int> ParsePortFromCommandLine();

struct AutomationContext {
	DebugLogService* debug = nullptr;
	SceneManager* scenes = nullptr;
	GraphicsContext* graphics = nullptr;
	TimeService* time = nullptr;
	WindowService* window = nullptr;
	InputService* input = nullptr;   // input.* (Input Action の注入 / Rebind)。無ければ input.* はエラー
};

class AutomationService final : public IService {
public:
	AutomationService();
	~AutomationService() override;

	// Engine::Initialize の最後で呼ぶ。サーバーを開始する (失敗しても Engine は続行)。
	void Initialize(const AutomationContext& context);
	void Shutdown() override;

	// Frame 先頭 (Update 前) に毎Frame呼ぶ。届いた要求を Main Thread で実行する。
	void PumpFrameStart(std::uint64_t frameIndex);
	// Present 直前に毎Frame呼ぶ。capture.view をここで処理する。
	void BeforePresent(GraphicsContext& graphics, SceneManager* scenes);

	bool IsListening() const noexcept;
	int Port() const noexcept;

	struct Impl;
private:
	std::unique_ptr<Impl> m_impl;
};

} // namespace automation
