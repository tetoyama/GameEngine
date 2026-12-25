// =======================================================================
//
// AssetHotReloadService.h
//
// ISSUE-054。資産フォルダと Shader フォルダの変更を FileWatchService で受け取り、
// エディタを再起動せずに読み直して、参照しているものへ反映する。engine.editor Module が登録する。
//
//   監視する Root (FileWatchService の Root ID)
//     "project.asset"  <Project Root>/Asset
//     "engine.asset"   <Engine Root>/Asset   (Project mode で Engine Root が別のとき)
//     "engine.shader"  <Engine Root>/Source/Shader (あれば)
//
//   1 回の変更一覧 (FileWatchService が 200 ms 静かになったらまとめて渡す) ごとに:
//     1. 追加・削除・移動・.meta・フォルダの変更があれば AssetDatabase を走査し直す
//        (.meta は保たれ、新しい資産に .meta ができる。移動は .meta が一緒なら GUID を保つ)
//     2. 読み込み済みの資産を GUID 単位で読み直す (Cache に無い資産は何もしない。次に読むとき新しい内容になる)
//        - Texture: 同じ TextureData の中身 (SRV) を入れ替える。.meta の Import 設定 (sRGB / Mips) も読み直す
//        - Model:   Cache を新しい ModelData に差し替え、それを使っている ModelRendererComponent を作り直す
//                   (.mtl と Model のフォルダの Texture の変更も、その Model の読み直しになる)
//        - .cso:    PixelShaderData / VertexShaderData の中身を入れ替える (MSBuild で Shader を作り直したとき)
//     3. Shader Root の .hlsl / .hlsli / .h が変わったら
//        - RenderSystem::ReCompilePixelShaders (Material Shader。内容ハッシュで変わったものだけ)
//        - 読み込み済みの FxCompile Shader (Asset/Shader/<名前>.cso) のうち、その include を辿るものを
//          D3DCompile で作り直して中身を入れ替える (PS / VS。CS は対象外)
//        - コンパイルエラーは Console に Error で出し、直前の Shader を使い続ける
//     4. 何か差し替えたら RenderSystem に描画 Packet / GPU Runtime を作り直させる
//   読み直しに失敗した資産 (保存の途中でまだ読めない等) は 300 ms 後に 3 回までやり直す。
//
//   Shader のコンパイルだけは Worker Thread で行い (ShaderCompileBatch)、終わるまで前の Shader で描画を続ける。
//   それ以外と差し替えはすべて Main Thread のフレーム先頭 (Update の前、前フレームの描画の後) で行うので、描画と競合しない。
//
//   有効/無効: 対話起動の Editor は既定で有効。非対話起動 (--hidden 等の検証) は既定で無効
//   (描画回帰の結果を変えないため)。`--hot-reload on|off` で上書き。Asset Browser のチェックで切り替え。
//   無効の間の変更は溜めておき、有効にしたとき (または Apply) にまとめて反映する。
//
// =======================================================================
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Service/IService.h"
#include "Assets/FileWatchDebounce.h"
#include "Graphics/ShaderCompileBatch.h"
#include "System/Render/RenderSystem/renderSystem.h"

class DebugLogService;
class ResourceService;
class SceneManager;
class AssetDatabaseService;
class FileWatchService;
class GraphicsContext;
struct PixelShaderData;
struct VertexShaderData;

class AssetHotReloadService final : public IService {
public:
	struct Dependencies {
		DebugLogService* debug = nullptr;
		ResourceService* resources = nullptr;
		SceneManager* scenes = nullptr;
		AssetDatabaseService* database = nullptr;
		FileWatchService* watch = nullptr;
		GraphicsContext* graphics = nullptr;
	};

	// 1 件の読み直しの記録 (log と automation の assets.hotReload.status が使う)。
	struct Record {
		std::uint64_t seq = 0;
		std::string kind;       // texture / model / material / compiled-shader / shader / material-shader / database
		std::string path;       // 論理パス (分かれば) か絶対パス
		std::string guid;       // 分かれば
		bool ok = true;
		std::string message;
		double milliseconds = 0.0;
	};

	struct Status {
		bool enabled = false;
		bool initialized = false;
		std::uint64_t batches = 0;     // 処理した変更一覧の数
		std::uint64_t reloads = 0;     // 成功した読み直し
		std::uint64_t failures = 0;    // 失敗 (やり直しを使い切ったもの / コンパイルエラー)
		size_t pending = 0;            // 無効の間に溜まった変更
		std::uint64_t lastSeq = 0;
	};

	AssetHotReloadService();
	~AssetHotReloadService() override;
	void Shutdown() override;

	// Engine::Initialize (Scene 初期化の後) で 1 回呼ぶ。
	void Initialize(const Dependencies& dependencies);
	// Main Thread・フレーム先頭 (FileWatchService::Pump の後)。やり直しの期限が来たものを処理する。
	void Update();

	bool IsEnabled() const { return m_enabled; }
	void SetEnabled(bool enabled);
	// 無効の間に溜まった変更を今すぐ反映する。
	void ApplyPending();

	Status GetStatus() const;
	std::vector<Record> RecordsSince(std::uint64_t seq) const;
	std::vector<std::string> WatchedRoots() const;

	// 登録中なら返す (Asset Browser の切り替え、automation)。
	static AssetHotReloadService* Active();
	// 起動時に有効になるか (対話起動、または --hot-reload on)。
	static bool EnabledAtLaunch();

private:
	struct Change {
		std::string root;
		std::filesystem::path path;
		assets::filewatch::ChangeKind kind = assets::filewatch::ChangeKind::Modified;
		bool renamed = false;
		int attempt = 0;
		std::chrono::steady_clock::time_point due{};
	};

	void EnsureWatching();
	void OnBatch(const assets::filewatch::FileChangeBatch& batch);
	void Process(const std::vector<Change>& changes, bool rescan);

	// Shader の裏コンパイル (Update が毎フレーム終わったか調べる)
	void PollShaderBuilds();
	bool ReportMaterialShaders(RenderSystem& render, const RenderSystem::ShaderRecompileReport& report);
	void StartCompiledShaderBuild();
	bool FinishCompiledShaderBuild();
	RenderSystem* FindRenderSystem() const;
	// log = false: Console へは別の経路で出したもの (Shader のコンパイルエラー全文など)。
	void AddRecord(Record record, bool log = true);
	std::string LogicalPath(const std::filesystem::path& path) const;
	std::string GuidFor(const std::string& logicalPath) const;

	Dependencies m_deps;
	bool m_initialized = false;
	bool m_enabled = false;
	bool m_watching = false;
	int m_subscription = 0;
	std::filesystem::path m_shaderRoot;
	std::vector<std::string> m_roots;

	std::vector<Change> m_pending;            // 無効の間の変更
	bool m_pendingRescan = false;
	std::vector<Change> m_retries;            // 失敗したのでやり直すもの

	struct CompiledShaderTarget {
		std::string source;   // 表示用の論理パス
		std::string cso;
		std::shared_ptr<PixelShaderData> pixel;   // どちらか一方
		std::shared_ptr<VertexShaderData> vertex;
	};
	graphics::ShaderCompileBatch m_compiledBuild;
	std::vector<CompiledShaderTarget> m_compiledTargets;           // m_compiledBuild の要求と同じ順
	std::vector<std::filesystem::path> m_changedShaderSources;     // まだ始めていない変更
	std::chrono::steady_clock::time_point m_materialBuildStart = std::chrono::steady_clock::now();

	std::deque<Record> m_records;             // 直近 kRecordCapacity 件
	std::uint64_t m_nextSeq = 1;
	std::uint64_t m_batches = 0;
	std::uint64_t m_reloads = 0;
	std::uint64_t m_failures = 0;
};
