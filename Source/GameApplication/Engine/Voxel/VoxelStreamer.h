// =======================================================================
//
// VoxelStreamer.h
//
// 見る場所の周りの立方体と遠景を、別スレッドで作って渡す。描画にも物理にも依存しない。
//
//   1. SetView で「どこから、どこまで見るか」を伝える (Player と Editor で別々に持てる)
//   2. 縦の列ごとに、外から見える高さの範囲 (地表・木・空の光が届く穴) を調べ、その立方体だけを作る。
//      見る場所の近くでは、地下の立方体も作る
//   3. できた物は近い順に Take で受け取る。離れた物も同じ所で知らせる
//   4. RequestBodies で当たり判定の立方体を頼む。三角形を物理の形にする処理は Cook で渡す
//   5. SetCell / Break は結果がすぐ GetCell に出て、見た目と当たり判定は次に作り終えた時に変わる
//   6. TerrainCache を渡すと、できた物をディスクに取っておき、次からは読む。読めた所のブロックの中身は、要る時に作る
//
// 座標はすべてブロックの世界の座標。高さに上限は無い。
//
// =======================================================================
#pragma once

#include <condition_variable>
#include <optional>
#include <set>
#include <thread>

#include "VoxelCache.h"
#include "VoxelEdit.h"
#include "VoxelMesh.h"

namespace voxel {

struct ColumnKey { int x = 0, z = 0; auto operator<=>(const ColumnKey&) const = default; };
struct FarKey { int step = 0, x = 0, z = 0; auto operator<=>(const FarKey&) const = default; };      // 1 枚 = step * 64 m

// 描く時は、この数の立方体を 1 つにまとめる (横 2 × 2、縦 4)。
inline constexpr int kBatchWide = 2, kBatchTall = 4;

struct CubeResult {
	CubeKey key;
	std::shared_ptr<const ChunkMesh> mesh;                      // 空 = key.x, key.z の列が全部そろった知らせ (その列の立方体より後に来る)
	std::array<std::array<float, 3>, 4> grass{}, foliage{};     // まとまりの角ごとの色の倍率
	std::array<std::array<float, 2>, 4> climate{};              // 同じく、気温と湿り気
};
struct FarResult { FarKey key; std::vector<FarVertex> points; std::vector<FarTree> trees; float low = 0.0f, high = 0.0f; bool water = false; };
struct BodyResult { CubeKey key; std::shared_ptr<void> shape; };             // shape が空 = 当たる面が無い
struct StreamResults { std::vector<CubeKey> removed; std::vector<ColumnKey> removedColumns; std::vector<CubeResult> cubes; std::vector<FarResult> tiles; };

struct StreamView { double x = 0.0, y = 0.0, z = 0.0; int radius = 12; float farDistance = 0.0f; };

class Streamer {
public:
	using Cook = std::function<std::shared_ptr<void>(const std::vector<float>& vertices, const std::vector<std::uint32_t>& indices)>;

	explicit Streamer(Rules rules, int threads = 0, std::unique_ptr<TerrainCache> cache = nullptr);
	~Streamer();
	Streamer(const Streamer&) = delete;
	Streamer& operator=(const Streamer&) = delete;

	const World& GetWorld() const noexcept { return m_world; }
	const TerrainCache* GetCache() const noexcept { return m_cache.get(); }

	void SetView(int id, const StreamView& view);
	void RemoveView(int id);
	void SetCook(Cook cook);
	void RequestBodies(const std::set<CubeKey>& bodies);             // 要る物の全部。ここに無い物は捨てる

	// 当たり判定と面が、今の中身で作り終わっているか。頼まれていない立方体は数えない。
	std::set<CubeKey> BodiesReady() const;
	bool MeshesReady(const std::set<CubeKey>& cubes) const;
	// まとまりの角の、気候と色 (grass, foliage, climate だけを埋める)。
	void Tint(const CubeKey& batch, CubeResult& result) const;

	StreamResults Take();
	std::vector<BodyResult> TakeBodies();
	// 遠景のうち、今の見る場所に要る物。これ以外は捨ててよい。
	std::set<FarKey> WantedFar() const;

	// 頼んだ物が全部できるまで待つ。bodiesOnly = 当たり判定だけ。seconds > 0 なら、その時間が過ぎたらやめる (近い所からできている)。
	void Wait(bool bodiesOnly, double seconds = 0.0);
	bool Busy() const;

	// 読み込み済みでなければ nullopt。
	std::optional<Cell> GetCell(int x, int y, int z) const;
	std::optional<BlockId> GetBlock(int x, int y, int z) const { const auto cell = GetCell(x, y, z); return cell ? std::optional(cell->block) : std::nullopt; }
	// そのマスを、渡した中身そのものにする。階段の角は、周りの階段に合わせて直る。奈落か、その列が無ければ false。
	bool SetCell(int x, int y, int z, const Cell& cell, bool cut = true);      // cut: 幹が無くなった時、隣の幹に切り口を付ける
	bool SetBlock(int x, int y, int z, BlockId block){ return SetCell(x, y, z, block); }
	bool Break(int x, int y, int z);                                 // 壊す。中の水は残り、支えの無くなった草花も消える
	// 変更を全部入れ替える (読み込み・消去)。まだ読んでいない所の分も覚える。
	void SetChanges(World::Changes changes);
	void MarkGrown(int x, int y, int z){ m_world.MarkGrown(x, y, z); }        // SetCell で生やした物 (World::MarkGrown)
	void SetGrown(World::Grown grown){ m_world.SetGrown(std::move(grown)); }      // SetChanges の後に呼ぶ
	void ClearChanges(){ SetChanges({}); }
	float SurfaceHeight(int x, int z) const;                         // 一番上の、立てるブロックの上面。読み込み前は生成時の高さ
	// 前に呼んでから Write で変わったマス (Load では、流れている途中の水)。Flow へ渡す。
	std::vector<std::array<int, 3>> TakeWritten(){ return std::exchange(m_written, {}); }
	BlockId LiquidAt(const std::array<int, 3>& cell, float x, float y, float z) const;       // x, y, z はマスの中の位置 (0..1)

	static constexpr int kNearWide = 8, kNearTall = 4;               // 地下も作る範囲 (立方体の数。横 / 縦)
	static constexpr float kFarSplit = 1.6f;                         // 1 枚の大きさのこの倍より近ければ 4 つに分ける
	static constexpr int kFarLeaf = 4, kFarRoot = 64;                // 一番細かい / 粗い格子の幅 (m)
	static float FarDistance(const FarKey& key, double x, double z);

private:
	struct Build { std::uint32_t wanted = 1, built = 0; bool running = false; bool Waiting() const { return built != wanted; } };
	// replaced: 変更を丸ごと差し替え、見える高さの範囲を調べ直している間 (built は false)。中身は尋ねられればその場で作る。
	struct ColumnState { bool built = false, running = false, warm = false, replaced = false; int low = 0, high = -1, left = 0; };     // left: まだ 1 度も作っていない立方体の数
	// Warm: ディスクから読んだ列の、ブロックの中身を先に作る (近くでは、掘ったり調べたりするのですぐ要る)。
	struct Job { enum class Kind { Body, Column, Cube, Far, Warm } kind; int x, y, z; };
	template<typename T> struct Slot { std::once_flag once; std::shared_ptr<const T> value; std::atomic<bool> ready{false}; };

	std::shared_ptr<const Cube> CubeAt(const CubeKey& key) const;
	std::shared_ptr<const SkyColumn> SkyAt(int cx, int cz) const;
	void Work();
	bool Next(Job& job);
	void Run(const Job& job, Mesher& mesher);
	void RunColumn(int cx, int cz);
	void RunWarm(int cx, int cz);
	FarResult MakeFar(const FarKey& key);
	CubeResult MakeMesh(const CubeKey& key, Mesher& mesher);
	bool Write(int x, int y, int z, const Cell& cell);               // SetCell のうち、1 マス分
	void Forget(const std::map<ColumnKey, ColumnState>& columns, const std::map<int, StreamView>& views, const std::set<CubeKey>& bodies);
	// ここから下は m_mutex を持って呼ぶ。
	void Refresh();
	void AddCubes(const ColumnKey& key, ColumnState& column);
	void AddWarm(const ColumnKey& key, const ColumnState& column);
	void AddCube(const CubeKey& key);
	void Touch(const CubeKey& key);                                  // もう 1 度作る
	void Enqueue(double priority, const Job& job);
	double CubePriority(const CubeKey& key, const Build& state) const;
	double Distance(const ColumnKey& key) const;                     // 一番近い見る場所までの 2 乗
	bool Near(const CubeKey& key, int slack) const;
	void AddFar(const StreamView& view, const FarKey& key, std::set<FarKey>& wanted) const;

	static constexpr int kWarmWide = 3;                              // この数の立方体までは、中身も先に作る
	std::vector<std::array<int, 3>> m_written;

	World m_world;
	std::unique_ptr<TerrainCache> m_cache;
	std::vector<std::thread> m_threads;
	mutable std::mutex m_mutex;
	mutable std::condition_variable m_wake, m_done;
	bool m_stop = false;

	std::map<int, StreamView> m_views;
	std::map<ColumnKey, ColumnState> m_columns;
	std::map<CubeKey, Build> m_cubes;
	std::map<FarKey, int> m_far;                                     // 0 = まだ、1 = 作っている、2 = できた
	std::map<CubeKey, Build> m_bodies;
	std::vector<std::pair<float, Job>> m_queue;                      // 先に作る物が後ろ。要らなくなった物も残る (Next が飛ばす)
	StreamResults m_results;
	std::vector<BodyResult> m_bodyResults;
	Cook m_cook;
	int m_running = 0;
	bool m_forget = false;
	std::uint32_t m_epoch = 0;                                       // SetChanges のたびに増える

	mutable std::mutex m_blockMutex;
	mutable std::unordered_map<CubeKey, std::shared_ptr<Slot<Cube>>, CubeHash> m_blocks;
	mutable std::map<ColumnKey, std::shared_ptr<Slot<SkyColumn>>> m_skies;
};

} // namespace voxel
