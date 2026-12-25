// =======================================================================
//
// ShaderCompileBatch.h
//
// HLSL のコンパイルを Worker Thread で並列に行う (D3DCompileFromFile は Device に触らないので並列に呼べる)。
// 結果の Bytecode から Shader Object を作って差し替えるのは呼び出し側 (Main Thread のフレーム先頭)。
//
//   - Start: 要求の一覧を渡して始める。前の結果を受け取る前は false。
//   - Done / TakeResults: 終わったか調べる / 結果を要求と同じ順で受け取る (終わっていなければ待つ)。
//   - D3DCompile は途中で止められない。Destructor は実行中のものを待ち、残りは始めない。
//
// 使う所: RenderSystem の Material Shader、AssetHotReloadService の FxCompile Shader。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace graphics {

struct ShaderCompileRequest {
	std::string key;                // 呼び出し側が結果を見分けるための名前
	std::filesystem::path source;
	std::string text;               // 空でなければ source の代わりにこれをコンパイルする (include なし)
	std::string target = "ps_5_0";
	unsigned int flags = 0;
};

struct ShaderCompileResult {
	std::string key;
	bool ok = false;
	std::vector<char> bytecode;
	std::string error;              // 失敗のときコンパイラの出力
	double milliseconds = 0.0;
};

class ShaderCompileBatch {
public:
	ShaderCompileBatch() = default;
	~ShaderCompileBatch();
	ShaderCompileBatch(const ShaderCompileBatch&) = delete;
	ShaderCompileBatch& operator=(const ShaderCompileBatch&) = delete;

	// background = true: 描画を邪魔しないよう Thread の数と優先度を下げ、進み具合の表示に数える。
	bool Start(std::vector<ShaderCompileRequest> requests, bool background);
	// 結果を持っている (実行中か、終わって TakeResults を待っている)。
	bool Active() const { return !m_requests.empty(); }
	bool Done() const { return Active() && m_finished.load(std::memory_order_acquire) == m_requests.size(); }
	std::vector<ShaderCompileResult> TakeResults();

private:
	void Work(bool background);
	void Join();

	std::vector<ShaderCompileRequest> m_requests;
	std::vector<ShaderCompileResult> m_results;
	std::vector<std::thread> m_threads;
	std::atomic<size_t> m_next{ 0 };
	std::atomic<size_t> m_finished{ 0 };
	std::atomic<bool> m_cancel{ false };
};

// 画面表示用。いま裏でコンパイルしている全 Batch の合計。total == 0 なら何もしていない。
struct ShaderCompileProgress {
	size_t finished = 0;
	size_t total = 0;
};
ShaderCompileProgress BackgroundShaderProgress();

} // namespace graphics
