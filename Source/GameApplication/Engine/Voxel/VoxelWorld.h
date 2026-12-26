// =======================================================================
//
// VoxelWorld.h
//
// 世界を 16 × 16 × 16 の立方体 (Cube) ごとに作る。高さにも深さにも上限が無く、要る所だけを作れる。
// どの順で、どのスレッドで作っても同じ結果になる。
//
//   Columns    : 縦の列ごとの高さ・気候・バイオーム (縦 1 列の立方体で共有)
//   Base       : 岩・鉱石・洞窟・地下水脈・地割れ・地表の層・海と川
//   ColumnPlan : 地表に生える物の一覧 (構造物・木・草・装飾・特殊地形)。立方体の高さごとに分けてある。
//                隣へはみ出す分も一覧に残しておき、隣が作られる時に使う (= まだ無い所へのバッファ)
//   CavePlan   : 洞窟の飾りの一覧。上下の立方体へはみ出す
//   Cube       : Base に、上下の CavePlan、周り 9 列の ColumnPlan を決まった順で重ね、最後にプレイヤーの変更を重ねる
//
// アルゴリズムは名前で引く表 (Algorithms) にあり、C++ から足せる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <climits>
#include <compare>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "VoxelRules.h"

namespace voxel {

inline constexpr int kChunk = 16;                            // 立方体の 1 辺

inline int FloorDiv(int value, int size) noexcept { return value >= 0 ? value / size : -((-value + size - 1) / size); }
inline int FloorMod(int value, int size) noexcept { return value - FloorDiv(value, size) * size; }
inline int CubeOf(int value) noexcept { return value >> 4; }

struct CubeKey {
	int x = 0, y = 0, z = 0;
	auto operator<=>(const CubeKey&) const = default;
};
struct CubeHash {
	std::size_t operator()(const CubeKey& key) const noexcept { return static_cast<std::size_t>(Hash(0x71c5, key.x, key.y, key.z)); }
};

// 1 種類だけの立方体は中身を持たない。形や液体のあるマスが 1 つも無ければ、状態 (m_states) も持たない。
class Cube {
public:
	explicit Cube(BlockId uniform = kAir) : m_uniform(uniform){}
	BlockId Get(int x, int y, int z) const noexcept { return m_cells.empty() ? m_uniform : m_cells[Index(x, y, z)]; }      // 0..15
	State StateAt(int x, int y, int z) const noexcept { return m_states.empty() ? State{0} : m_states[Index(x, y, z)]; }
	Cell CellAt(int x, int y, int z) const noexcept { return {Get(x, y, z), StateAt(x, y, z)}; }
	void Set(int x, int y, int z, const Cell& cell){
		if(m_cells.empty()){
			if(m_uniform == cell.block && cell.state == 0) return;
			m_cells.assign(kSize, m_uniform);
		}
		m_cells[Index(x, y, z)] = cell.block;
		if(m_states.empty()){
			if(cell.state == 0) return;
			m_states.assign(kSize, State{0});
		}
		m_states[Index(x, y, z)] = cell.state;
	}
	bool Uniform() const noexcept { return m_cells.empty(); }        // true なら、状態もすべて 0
	bool Shaped() const noexcept { return !m_states.empty(); }
	void Compact(){
		if(!m_states.empty() && std::none_of(m_states.begin(), m_states.end(), [](State state){ return state != 0; })) m_states = {};
		if(m_cells.empty() || !m_states.empty() || std::any_of(m_cells.begin(), m_cells.end(), [&](BlockId id){ return id != m_cells.front(); })) return;
		m_uniform = m_cells.front();
		m_cells = {};
	}
	const BlockId* Row(int y, int z) const noexcept { return m_cells.empty() ? nullptr : &m_cells[Index(0, y, z)]; }
	const State* States(int y, int z) const noexcept { return m_states.empty() ? nullptr : &m_states[Index(0, y, z)]; }
	std::size_t Bytes() const noexcept { return sizeof(Cube) + m_cells.capacity() + m_states.capacity(); }
private:
	static constexpr std::size_t kSize = kChunk * kChunk * kChunk;
	static std::size_t Index(int x, int y, int z) noexcept { return static_cast<std::size_t>((y * kChunk + z) * kChunk + x); }
	BlockId m_uniform;
	std::vector<BlockId> m_cells;
	std::vector<State> m_states;
};

struct Columns {
	static constexpr int kSide = kChunk + 1;                 // 角の色のために 1 列多い
	std::array<TerrainColumn, kSide * kSide> land;
	std::array<std::uint8_t, kSide * kSide> biome{};
	enum class Slab : std::uint8_t { None, Dry, Filled };
	std::array<Slab, kChunk * kChunk> slabs{};               // 地面 (Top) の上に載るスラブ。Filled = 水に浸かっている
	int lowest = 0, highest = 0;                             // 16 × 16 列の地面の高さの範囲。スラブは数えない
	int highestSlab = INT_MIN;                               // 一番高いスラブのマスの上
	int highestWater = INT_MIN;                              // 地面より上にある水面。無ければ INT_MIN
	std::array<bool, kChunk * kChunk> site{};                // 構造物の敷地。草木も飾りも生えない
	const TerrainColumn& At(int x, int z) const { return land[static_cast<std::size_t>(z * kSide + x)]; }
	int BiomeAt(int x, int z) const { return biome[static_cast<std::size_t>(z * kSide + x)]; }
	int Top(int x, int z) const { return static_cast<int>(std::floor(At(x, z).height)); }     // 地面はここより下
	int Water(int x, int z) const { return static_cast<int>(std::floor(At(x, z).water)); }    // 水はここより下
	Slab SlabAt(int x, int z) const { return slabs[static_cast<std::size_t>(z * kChunk + x)]; }           // 0..15
	int Skin(int x, int z) const { return Top(x, z) - (SlabAt(x, z) == Slab::None ? 1 : 0); }  // 一番上の地面のマス。スラブがあればそのマス
};

struct Edit {
	int x = 0, y = 0, z = 0;                 // 世界の座標
	Cell block;
	// Ground: 岩や土だけを、形を変えずに置き換える。Clear: 地形のスラブだけを取り除く (block は使わない)。
	enum class Mode : std::uint8_t { Replace, IntoAir, Ground, Clear } mode = Mode::Replace;
};
using Plan = std::vector<Edit>;
struct ColumnPlan {
	std::unordered_map<int, Plan> cubes;     // 立方体の高さ → その高さの物
	std::array<int, 9> top;                  // 周り 9 列それぞれへ出ている物の、一番上の面
};

class World;

// 特殊地形のアルゴリズム。1 チャンクの中の、そのバイオームの所にだけ働く。
struct TerrainContext {
	const World& world;
	const Rules& rules;
	const Columns& columns;
	int chunkX, chunkZ, biome;
	std::uint64_t seed;
	Random& random;
	Plan& plan;
	bool Here(int x, int z) const { return columns.BiomeAt(x, z) == biome; }
	void Put(int x, int y, int z, const Cell& block, Edit::Mode mode = Edit::Mode::Replace) const { plan.push_back({chunkX * kChunk + x, y, chunkZ * kChunk + z, block, mode}); }
};

// 構造物のアルゴリズム。置く前の形を変える。
struct Shape {
	int width = 0, height = 0, depth = 0;
	std::vector<Cell> cells;
	Cell At(int x, int y, int z) const { return Inside(x, y, z) ? cells[Index(x, y, z)] : Cell{kKeep}; }
	void Set(int x, int y, int z, const Cell& block){ if(Inside(x, y, z)) cells[Index(x, y, z)] = block; }
	bool Filled(int x, int y, int z) const { const BlockId block = At(x, y, z); return block != kKeep && block != kAir; }
	bool Inside(int x, int y, int z) const { return x >= 0 && y >= 0 && z >= 0 && x < width && y < height && z < depth; }
	std::size_t Index(int x, int y, int z) const { return static_cast<std::size_t>((y * depth + z) * width + x); }
};

class Algorithms {
public:
	using TerrainFunction = std::function<void(const TerrainContext&, const Params&)>;
	using ShapeFunction = std::function<void(Shape&, const Params&, const Rules&, Random&)>;
	static Algorithms& Instance(){ static Algorithms instance; return instance; }
	void AddTerrain(const std::string& type, TerrainFunction function){ m_terrain[type] = std::move(function); }
	void AddShape(const std::string& type, ShapeFunction function){ m_shape[type] = std::move(function); }
	const TerrainFunction* Terrain(const std::string& type) const { const auto found = m_terrain.find(type); return found == m_terrain.end() ? nullptr : &found->second; }
	const ShapeFunction* ShapeOf(const std::string& type) const { const auto found = m_shape.find(type); return found == m_shape.end() ? nullptr : &found->second; }
private:
	Algorithms();
	std::map<std::string, TerrainFunction> m_terrain;
	std::map<std::string, ShapeFunction> m_shape;
};

class World {
public:
	explicit World(Rules rules) : m_rules(std::move(rules)), m_terrain(m_rules.terrain){
		int reach = 0;
		for(const Biome& biome : m_rules.biomes) for(const Placement& placement : biome.structures) if(placement.ground.Shapes()){
			const Pattern& pattern = m_rules.patterns[static_cast<std::size_t>(placement.pattern)];
			const float scale = 1.0f + (std::max)(ScaleOf(placement), 0.0f);
			const int size = (std::max)(pattern.width, pattern.depth);
			reach = (std::max)(reach, (std::max)(size, (std::min)(static_cast<int>(std::ceil(static_cast<float>(size) * scale)), 32)) / 2 + 2 + placement.ground.margin + placement.ground.Ring());
		}
		if(reach) m_siteReach = (reach + 1) / kChunk + 1;
		for(const Biome& biome : m_rules.biomes) for(const Algorithm& algorithm : biome.algorithms){
			if(!Algorithms::Instance().Terrain(algorithm.type)) m_rules.errors.push_back("biomes/" + biome.name + ": unknown algorithm '" + algorithm.type + "'");
		}
		for(const Pattern& pattern : m_rules.patterns) for(const Algorithm& algorithm : pattern.algorithms){
			if(!Algorithms::Instance().ShapeOf(algorithm.type)) m_rules.errors.push_back("structures/" + pattern.name + ": unknown algorithm '" + algorithm.type + "'");
		}
	}
	const Rules& GetRules() const noexcept { return m_rules; }
	const voxel::Terrain& Land() const noexcept { return m_terrain; }
	int BottomLevel() const noexcept { return m_rules.terrain.bottomLevel; }

	std::shared_ptr<const Columns> ColumnsAt(int cx, int cz) const { return m_columns.Get({cx, 0, cz}, [&]{ return MakeColumns(cx, cz); }); }
	std::size_t SitesFor(int cx, int cz) const { return SitesAt(cx, cz)->size(); }    // このチャンクを中心に、地形をならす構造物の数
	std::shared_ptr<const Cube> BaseAt(int cx, int cy, int cz) const { return m_bases.Get({cx, cy, cz}, [&]{ return MakeBase(cx, cy, cz); }); }
	std::shared_ptr<const ColumnPlan> PlanAt(int cx, int cz) const { return m_plans.Get({cx, 0, cz}, [&]{ return MakePlan(cx, cz); }); }
	std::shared_ptr<const Plan> CavePlanAt(int cx, int cy, int cz) const { return m_cavePlans.Get({cx, cy, cz}, [&]{ return MakeCavePlan(cx, cy, cz); }); }

	std::shared_ptr<const Cube> MakeCube(int cx, int cy, int cz) const {
		const std::shared_ptr<const Cube> base = BaseAt(cx, cy, cz);
		std::shared_ptr<Cube> cube;                               // 変わる時だけ写す
		const auto apply = [&](const Plan& plan){
			for(const Edit& edit : plan){
				const int x = edit.x - cx * kChunk, y = edit.y - cy * kChunk, z = edit.z - cz * kChunk;
				if(x < 0 || y < 0 || z < 0 || x >= kChunk || y >= kChunk || z >= kChunk) continue;
				const Cell old = (cube ? *cube : *base).CellAt(x, y, z);
				if(edit.mode == Edit::Mode::IntoAir && old != kAir && m_rules.Of(old).shape != BlockShape::Cross) continue;
				if(edit.mode == Edit::Mode::Ground && !m_rules.Of(old).Opaque()) continue;
				if(edit.mode == Edit::Mode::Clear && (FormOf(old.state) != kSlab || !m_rules.Of(old).Solid())) continue;
				if(old == m_rules.bedrock && edit.y <= BottomLevel()) continue;
				const Cell next = edit.mode == Edit::Mode::Ground ? Cell{edit.block.block, old.state} : edit.mode == Edit::Mode::Clear ? m_rules.Drained(old) : m_rules.Soak(edit.block, old);
				if(next.Same(old)) continue;
				if(!cube) cube = std::make_shared<Cube>(*base);
				cube->Set(x, y, z, next);
			}
		};
		if((cy + 1) * kChunk >= BottomLevel()){
			if(cy <= CubeOf(ColumnsAt(cx, cz)->highest)) for(int dy = -1; dy <= 1; ++dy) apply(*CavePlanAt(cx, cy + dy, cz));
			for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
				const std::shared_ptr<const ColumnPlan> plan = PlanAt(cx + dx, cz + dz);
				if(const auto found = plan->cubes.find(cy); found != plan->cubes.end()) apply(found->second);
			}
		}
		{
			std::shared_lock lock(m_changeMutex);
			if(const auto found = m_changes.find({cx, cy, cz}); found != m_changes.end()){
				if(!cube) cube = std::make_shared<Cube>(*base);
				for(const auto& [index, block] : found->second) cube->Set(index & 15, index >> 8, (index >> 4) & 15, block);
			}
		}
		if(!cube) return base;
		cube->Compact();
		return cube;
	}

	// 縦の列の、何かがある一番上の高さ (木・水・プレイヤーの置いた物も)。これより上は空気だけ。
	int Highest(int cx, int cz) const {
		const std::shared_ptr<const Columns> columns = ColumnsAt(cx, cz);
		int top = (std::max)({columns->highest, columns->highestSlab, columns->highestWater});
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx) top = (std::max)(top, PlanAt(cx + dx, cz + dz)->top[static_cast<std::size_t>((1 - dz) * 3 + 1 - dx)]);
		std::shared_lock lock(m_changeMutex);
		if(const auto found = m_changeTops.find({cx, 0, cz}); found != m_changeTops.end()) top = (std::max)(top, found->second);
		return top;
	}

	// 生成されたままのマスか。生えた物 (MarkGrown) も入る。
	bool Natural(int x, int y, int z) const {
		const CubeKey key{CubeOf(x), CubeOf(y), CubeOf(z)};
		const int index = (y & 15) << 8 | (z & 15) << 4 | (x & 15);
		const auto has = [&](const auto& all){ const auto found = all.find(key); return found != all.end() && found->second.contains(index); };
		std::shared_lock lock(m_changeMutex);
		return !has(m_changes) || has(m_grown);
	}
	// 変えたマスのうち、人が置いたのではなく生えた物 (苗木から育った木)。そこを変えると消える。
	using Grown = std::map<CubeKey, std::set<int>>;
	void MarkGrown(int x, int y, int z){ std::unique_lock lock(m_changeMutex); m_grown[{CubeOf(x), CubeOf(y), CubeOf(z)}].insert((y & 15) << 8 | (z & 15) << 4 | (x & 15)); }
	Grown AllGrown() const { std::shared_lock lock(m_changeMutex); return m_grown; }
	void SetGrown(Grown grown){ std::unique_lock lock(m_changeMutex); m_grown = std::move(grown); }

	// プレイヤーの変更。MakeCube の結果へ反映される。
	void Change(int x, int y, int z, const Cell& block){
		std::unique_lock lock(m_changeMutex);
		m_changes[{CubeOf(x), CubeOf(y), CubeOf(z)}][(y & 15) << 8 | (z & 15) << 4 | (x & 15)] = block;
		if(const auto grown = m_grown.find({CubeOf(x), CubeOf(y), CubeOf(z)}); grown != m_grown.end()){ grown->second.erase((y & 15) << 8 | (z & 15) << 4 | (x & 15)); if(grown->second.empty()) m_grown.erase(grown); }
		m_changeColumns.insert({CubeOf(x), 0, CubeOf(z)});
		++m_changeCount;
		if(block != kAir){
			const auto top = m_changeTops.try_emplace({CubeOf(x), 0, CubeOf(z)}, y + 1).first;
			top->second = (std::max)(top->second, y + 1);
		}
	}
	using Changes = std::map<CubeKey, std::map<int, Cell>>;       // 立方体 → y << 8 | z << 4 | x → 中身
	Changes AllChanges() const { std::shared_lock lock(m_changeMutex); return m_changes; }
	void SetChanges(Changes changes){
		std::unique_lock lock(m_changeMutex);
		m_changes = std::move(changes);
		m_grown.clear();
		m_changeTops.clear();
		m_changeColumns.clear();
		++m_changeCount;
		for(const auto& [key, blocks] : m_changes) m_changeColumns.insert({key.x, 0, key.z});
		for(const auto& [key, blocks] : m_changes) for(const auto& [index, block] : blocks) if(block != kAir){
			const auto top = m_changeTops.try_emplace({key.x, 0, key.z}, INT_MIN).first;
			top->second = (std::max)(top->second, key.y * kChunk + (index >> 8) + 1);
		}
	}

	// 周り reach 列までに、誰の変更も無いか。無ければ変更の通し番号を返す (後で同じ番号なら、その間も変わっていない)。
	std::optional<std::uint64_t> Untouched(int cx, int cz, int reach) const {
		std::shared_lock lock(m_changeMutex);
		if(!m_changeColumns.empty()) for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx) if(m_changeColumns.contains({cx + dx, 0, cz + dz})) return std::nullopt;
		return m_changeCount;
	}

	int BiomeOf(const TerrainColumn& column, double x, double z) const {
		int best = 0;
		float bestScore = -1.0e9f;
		const bool wet = column.HasWater();
		for(std::size_t index = 0; index < m_rules.biomes.size(); ++index){
			const Biome& biome = m_rules.biomes[index];
			float score = 0.0f;
			// 合わない条件は強く減点する。どれも合わない所でも、一番近い物が選ばれる。
			if(biome.water != Biome::Water::Any && (biome.water == Biome::Water::Yes) != wet) score -= 100.0f;
			const auto range = [&](float value, float low, float high){ if(value < low || value > high) score -= 20.0f; };
			range(column.height, biome.minHeight, biome.maxHeight);
			range(column.slope, biome.minSlope, biome.maxSlope);
			range(column.mountain, biome.minMountain, biome.maxMountain);
			range(column.hard, biome.minHard, 1.0f);
			const float heat = column.temperature - biome.temperature, wetness = column.humidity - (0.7f * biome.humidity + 0.3f * biome.downfall);
			score -= heat * heat * 4.0f + wetness * wetness * 3.0f;
			score += 0.1f * std::log((std::max)(biome.weight, 0.01f));
			if(score + 0.35f < bestScore) continue;
			const std::uint64_t seed = Seed(1000 + index);
			if(biome.cellular) score += 0.3f * Cellular(seed, x / biome.average, z / biome.average);
			else score += 0.2f * Noise(seed, x / biome.average, z / biome.average) + 0.09f * Noise(seed + 1, x / biome.maxSize, z / biome.maxSize) + 0.05f * Noise(seed + 2, x / biome.minSize, z / biome.minSize);
			if(score > bestScore){ bestScore = score; best = static_cast<int>(index); }
		}
		return best;
	}

	std::uint64_t Seed(std::uint64_t what) const noexcept { return Mix(m_rules.terrain.seed * 0x9e3779b97f4a7c15ull + 0xabcdefull + what); }

private:
	// いちばん近い升の中心の値 (-1..1)。
	static float Cellular(std::uint64_t seed, double x, double z){
		const auto ix = static_cast<std::int64_t>(std::floor(x)), iz = static_cast<std::int64_t>(std::floor(z));
		double nearest = 1.0e9;
		float value = 0.0f;
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
			Random random(Hash(seed, ix + dx, iz + dz));
			const double ox = static_cast<double>(ix + dx) + random.Value() - x, oz = static_cast<double>(iz + dz) + random.Value() - z;
			if(const double d = ox * ox + oz * oz; d < nearest){ nearest = d; value = random.Range(-1.0f, 1.0f); }
		}
		return value;
	}

	std::shared_ptr<const Columns> MakeColumns(int cx, int cz) const {
		auto made = std::make_shared<Columns>();
		// 構造物の敷地が届いていれば、自然の高さをならしてから使う。
		std::vector<std::pair<std::shared_ptr<const std::vector<Site>>, const Site*>> sites;
		const int left = cx * kChunk, front = cz * kChunk;
		for(int dz = -m_siteReach; dz <= m_siteReach; ++dz) for(int dx = -m_siteReach; dx <= m_siteReach; ++dx){
			const std::shared_ptr<const std::vector<Site>> found = SitesAt(cx + dx, cz + dz);
			for(const Site& site : *found) if(site.x < left + kChunk + 2 && site.z < front + kChunk + 2 && site.x + site.width > left - 2 && site.z + site.depth > front - 2) sites.emplace_back(found, &site);
		}
		// スラブは隣の列も見て決めるので、手前にも 1 列。ならす時は、傾きを出し直すためにもう 1 列ずつ。
		const int before = sites.empty() ? 1 : 2, wide = sites.empty() ? Columns::kSide + 1 : Columns::kSide + 3;
		std::vector<TerrainColumn> region = m_terrain.Region(static_cast<double>(left - before), static_cast<double>(front - before), wide, wide, 1.0);
		const auto land = [&](int x, int z) -> TerrainColumn& { return region[static_cast<std::size_t>((z + before) * wide + x + before)]; };
		// バイオームは、もとの地形で決める。
		for(int z = 0; z < Columns::kSide; ++z) for(int x = 0; x < Columns::kSide; ++x) made->biome[static_cast<std::size_t>(z * Columns::kSide + x)] = static_cast<std::uint8_t>(BiomeOf(land(x, z), left + x, front + z));
		if(!sites.empty()){
			std::vector<bool> moved(region.size());
			// 裾を先に、敷地を後に。近くの構造物の裾が、敷地を崩さない。
			for(const bool pad : {false, true}) for(const auto& [owner, site] : sites) for(int z = -before; z < wide - before; ++z) for(int x = -before; x < wide - before; ++x){
				const float weight = site->WeightAt(left + x, front + z);
				if(weight <= 0.0f || (weight >= 1.0f) != pad) continue;
				TerrainColumn& at = land(x, z);
				if(pad && x >= 0 && z >= 0 && x < kChunk && z < kChunk) made->site[static_cast<std::size_t>(z * kChunk + x)] = true;
				const float height = site->Shaped(at, weight);
				if(height == at.height) continue;
				at.height = height;
				moved[static_cast<std::size_t>((z + before) * wide + x + before)] = true;
			}
			for(int z = 1 - before; z < wide - before - 1; ++z) for(int x = 1 - before; x < wide - before - 1; ++x){
				const auto index = static_cast<std::size_t>((z + before) * wide + x + before), row = static_cast<std::size_t>(wide);
				if(!moved[index] && !moved[index - 1] && !moved[index + 1] && !moved[index - row] && !moved[index + row]) continue;
				const float dx = region[index + 1].height - region[index - 1].height, dz = region[index + row].height - region[index - row].height;
				region[index].slope = std::sqrt(dx * dx + dz * dz) * 0.5f;
			}
		}
		for(int z = 0; z < Columns::kSide; ++z) for(int x = 0; x < Columns::kSide; ++x) made->land[static_cast<std::size_t>(z * Columns::kSide + x)] = land(x, z);
		made->lowest = INT_MAX;
		made->highest = INT_MIN;
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			made->lowest = (std::min)(made->lowest, made->Top(x, z));
			made->highest = (std::max)(made->highest, made->Top(x, z));
			if(made->Water(x, z) > made->Top(x, z)) made->highestWater = (std::max)(made->highestWater, made->Water(x, z));
			const Columns::Slab slab = SlabOf(cx * kChunk + x, cz * kChunk + z, m_rules.biomes[made->biome[static_cast<std::size_t>(z * Columns::kSide + x)]], [&](int dx, int dz) -> const TerrainColumn& { return land(x + dx, z + dz); });
			made->slabs[static_cast<std::size_t>(z * kChunk + x)] = slab;
			if(slab != Columns::Slab::None) made->highestSlab = (std::max)(made->highestSlab, made->Top(x, z) + 1);
		}
		return made;
	}

	// ---- 構造物の敷地 ----
	// 地形をならす構造物 (cut / raise / blend) は、地形の列より先に、自然の高さだけを見て場所と高さを決める。
	// 列はその結果を受けて作るので、地表の層もスラブも草木も、ならした後の地面に付く。
	struct Site {
		const Pattern* pattern = nullptr;
		const Ground* ground = nullptr;
		Shape shape;
		int turn = 0, centreX = 0, level = 0, centreZ = 0;
		int x = 0, z = 0, width = 0, depth = 0;                  // 影響する範囲
		std::uint64_t rank = 0;
		std::vector<float> weight;                               // 1 = 敷地、0 = もとの地形
		std::vector<int> natural;                                // もとの地面の高さ
		std::size_t Index(int wx, int wz) const { return static_cast<std::size_t>((wz - z) * width + wx - x); }
		bool Touches(const Site& other) const {                  // 裾を除いた範囲が、重なるか隣り合う
			const int a = ground->Ring(), b = other.ground->Ring();
			return x + a <= other.x + other.width - b && other.x + b <= x + width - a && z + a <= other.z + other.depth - b && other.z + b <= z + depth - a;
		}
		float WeightAt(int wx, int wz) const { return wx < x || wz < z || wx >= x + width || wz >= z + depth ? 0.0f : weight[Index(wx, wz)]; }
		float Shaped(const TerrainColumn& land, float amount) const {
			if(land.HasWater()) return land.height;              // 水の底は動かさない
			const float target = static_cast<float>(level), mixed = Lerp(land.height, target, amount);
			const float height = ground->fit == Ground::Fit::Cut ? (std::min)(land.height, mixed) : ground->fit == Ground::Fit::Raise ? (std::max)(land.height, mixed) : mixed;
			return amount >= 1.0f && std::floor(height) == target ? target : height;      // 敷地は端数を持たない (スラブが載らない)
		}
	};
	// 台座の領域の高さ。
	struct Levels {
		int low = INT_MAX, high = INT_MIN, count = 0;
		float sum = 0.0f;
		void Add(float height, int top){ low = (std::min)(low, top); high = (std::max)(high, top); sum += height; ++count; }
		int Of(const Ground& ground, int centre) const {
			Ground::Level level = ground.level;
			if(level == Ground::Level::Auto) level = ground.fit == Ground::Fit::Cut ? Ground::Level::Low : ground.fit == Ground::Fit::Blend ? Ground::Level::Average : Ground::Level::High;
			switch(level){
			case Ground::Level::Low: return low;
			case Ground::Level::High: return high;
			case Ground::Level::Average: return (std::clamp)(static_cast<int>(std::floor(sum / static_cast<float>(count))), low, high);
			default: return centre;
			}
		}
	};
	float ScaleOf(const Placement& placement) const { return placement.params.Number("scale_variation", m_rules.patterns[static_cast<std::size_t>(placement.pattern)].scaleVariation); }
	static std::pair<int, int> Turned(int dx, int dz, int turn){ for(int n = 0; n < turn; ++n){ const int old = dx; dx = -dz; dz = old; } return {dx, dz}; }

	// 敷地どうしが重なる時は、順位の高い方だけを残す。相手がさらに別の物に負けていても気にしない (どこから見ても同じ答えになる)。
	std::shared_ptr<const std::vector<Site>> SitesAt(int cx, int cz) const {
		static const auto none = std::make_shared<const std::vector<Site>>();
		if(m_siteReach < 0) return none;
		const std::shared_ptr<const std::vector<Site>> all = WantedSitesAt(cx, cz);
		if(all->empty()) return all;
		return m_sites.Get({cx, 0, cz}, [&]{
			auto made = std::make_shared<std::vector<Site>>();
			const int reach = m_siteReach * 2;
			for(const Site& site : *all){
				bool loses = false;
				for(int dz = -reach; dz <= reach && !loses; ++dz) for(int dx = -reach; dx <= reach && !loses; ++dx) for(const Site& other : *WantedSitesAt(cx + dx, cz + dz)) loses |= other.rank > site.rank && site.Touches(other);
				if(!loses) made->push_back(site);
			}
			return made;
		});
	}
	std::shared_ptr<const std::vector<Site>> WantedSitesAt(int cx, int cz) const {
		return m_wantedSites.Get({cx, 0, cz}, [&]{
			auto made = std::make_shared<std::vector<Site>>();
			for(std::size_t biome = 0; biome < m_rules.biomes.size(); ++biome) for(std::size_t n = 0; n < m_rules.biomes[biome].structures.size(); ++n){
				const Placement& placement = m_rules.biomes[biome].structures[n];
				if(!placement.ground.Shapes()) continue;
				Candidates(cx, cz, static_cast<int>(biome), static_cast<int>(n), [&](int wx, int wz, Random& own){
					if(Site site; MakeSite(placement, static_cast<int>(biome), wx, wz, own, site)) made->push_back(std::move(site));
				});
			}
			return made;
		});
	}

	bool MakeSite(const Placement& placement, int biome, int wx, int wz, Random& random, Site& site) const {
		const Pattern& pattern = m_rules.patterns[static_cast<std::size_t>(placement.pattern)];
		const Ground& ground = placement.ground;
		if(!random.Chance(pattern.randomChance)) return false;
		const TerrainColumn centre = m_terrain.Region(wx, wz, 1, 1, 1.0)[0];
		if(centre.HasWater() || centre.slope > 1.1f || BiomeOf(centre, wx, wz) != biome) return false;
		std::vector<std::uint8_t> pad = ground.pad;
		site.pattern = &pattern;
		site.ground = &ground;
		site.shape = MakeShape(pattern, ScaleOf(placement), random, &pad);
		site.turn = pattern.rotation ? random.Int(0, 3) : 0;
		site.centreX = wx;
		site.centreZ = wz;
		site.rank = Hash(Seed(81), wx, wz, placement.pattern);
		std::vector<std::pair<int, int>> cells;
		int x0 = INT_MAX, z0 = INT_MAX, x1 = INT_MIN, z1 = INT_MIN;
		for(int sz = 0; sz < site.shape.depth; ++sz) for(int sx = 0; sx < site.shape.width; ++sx) if(pad[static_cast<std::size_t>(sz * site.shape.width + sx)]){
			const auto [dx, dz] = Turned(sx - site.shape.width / 2, sz - site.shape.depth / 2, site.turn);
			cells.push_back({wx + dx, wz + dz});
			x0 = (std::min)(x0, wx + dx); z0 = (std::min)(z0, wz + dz); x1 = (std::max)(x1, wx + dx); z1 = (std::max)(z1, wz + dz);
		}
		if(cells.empty()) return false;
		const int ring = ground.Ring(), reach = ground.margin + ring;
		site.x = x0 - reach; site.z = z0 - reach; site.width = x1 - x0 + 1 + reach * 2; site.depth = z1 - z0 + 1 + reach * 2;
		const std::vector<TerrainColumn> land = m_terrain.Region(site.x, site.z, site.width, site.depth, 1.0);
		site.weight.resize(land.size());
		site.natural.resize(land.size());
		Levels levels;
		int water = INT_MIN;
		for(int z = 0; z < site.depth; ++z) for(int x = 0; x < site.width; ++x){
			const std::size_t index = static_cast<std::size_t>(z * site.width + x);
			int nearest = INT_MAX;
			for(const auto& [px, pz] : cells){ const int dx = px - site.x - x, dz = pz - site.z - z; nearest = (std::min)(nearest, dx * dx + dz * dz); }
			const float outside = std::sqrt(static_cast<float>(nearest)) - static_cast<float>(ground.margin) - 0.5f;
			const float weight = outside <= 0.0f ? 1.0f : SmoothStep(static_cast<float>(ring) + 0.5f, 0.0f, outside);
			site.weight[index] = weight;
			site.natural[index] = static_cast<int>(std::floor(land[index].height));
			if(weight <= 0.0f) continue;
			water = (std::max)(water, static_cast<int>(std::floor((std::max)(land[index].water, -1.0e6f))));
			if(weight < 1.0f) continue;
			if(land[index].HasWater()) return false;
			levels.Add(land[index].height, site.natural[index]);
		}
		if(levels.high - levels.low > ground.maxDifference) return false;
		site.level = levels.Of(ground, static_cast<int>(std::floor(centre.height)));
		return water <= site.level && site.level >= pattern.minY && site.level <= pattern.maxY;       // ならすと水が入る所には置かない
	}

	void Build(const Site& site, int cx, int cz, Plan& plan) const {
		const Ground& ground = *site.ground;
		for(int z = 0; z < site.depth; ++z) for(int x = 0; x < site.width; ++x){
			if(site.weight[static_cast<std::size_t>(z * site.width + x)] < 1.0f) continue;
			const int px = site.x + x, pz = site.z + z, bottom = (std::min)(site.natural[static_cast<std::size_t>(z * site.width + x)], site.level) - ground.footingDepth;
			if(!Reaches(px, pz, cx, cz)) continue;
			// 台座のブロックが無ければ、敷地に開いた洞窟の口だけをふさぐ。
			for(int y = site.level - 1; y >= bottom; --y) plan.push_back({px, y, pz, ground.footing ? ground.footing : m_rules.stone, ground.footing ? Edit::Mode::Replace : Edit::Mode::IntoAir});
		}
		PutShape(*site.pattern, site.shape, site.turn, site.centreX, site.centreZ, cx, cz, INT_MAX, plan, [&](int, int){ return site.level; });
	}
	// 計画に書けるのは、周り 1 列のチャンクまで。
	static bool Reaches(int px, int pz, int cx, int cz){ return px >= (cx - 1) * kChunk && pz >= (cz - 1) * kChunk && px < (cx + 2) * kChunk && pz < (cz + 2) * kChunk; }

	// ---- 地形のスラブ ----
	// 高さの端数が半分を超え、すぐ先に 1 段高い所がありそうな列。自分の列の値だけで決まる。
	bool Rising(const TerrainColumn& land, float amount) const {
		const float part = land.height - std::floor(land.height);
		return amount > 0.0f && part >= 1.0f - 0.5f * (std::min)(amount, 1.0f) && land.slope <= m_rules.slabs.maxSlope && land.slope * m_rules.slabs.reach >= 1.0f - part;
	}
	// at(dx, dz) は隣の列。周りより低くも高くもない、ぽつんとした物は置かない。
	template<typename At>
	Columns::Slab SlabOf(int wx, int wz, const Biome& biome, At&& at) const {
		const TerrainColumn& land = at(0, 0);
		const float amount = m_rules.slabs.amount * biome.slabs;
		if(!Rising(land, amount) || (biome.cliff && land.slope + CliffNoise(wx, wz) > biome.cliffSlope)) return Columns::Slab::None;
		const auto floor = [](float value){ return static_cast<int>(std::floor(value)); };
		const int top = floor(land.height);
		bool joined = false, filled = floor(land.water) > top;
		if(floor(land.water) == top + 1 && Frozen(land, wx, wz)) return Columns::Slab::None;      // 氷が張るマス
		for(const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}){
			const TerrainColumn& next = at(dx, dz);
			const int nextTop = floor(next.height);
			joined |= nextTop > top || (nextTop == top && Rising(next, amount));
			filled |= nextTop <= top && floor(next.water) > top;
		}
		if(filled && DropOf(WaterState(land)) >= 4) filled = false;       // 水面が、スラブの上の面より低い
		return !joined ? Columns::Slab::None : filled ? Columns::Slab::Filled : Columns::Slab::Dry;
	}
	float CliffNoise(int wx, int wz) const { return 0.18f * Noise(Seed(43), wx / 9.0, wz / 9.0); }

	// ---- 洞窟 ----
	// 地下水の区切り: 区画ごとに水面の高さが違い、境目は岩の壁で仕切る。海面の近くより下は 128 m ごとの階に分け、階ごとに別の水脈を持つ。
	static constexpr int kDry = INT_MIN / 2, kStorey = 128;
	static int StoreyOf(int y) noexcept { return (std::min)(FloorDiv(y, kStorey), 0); }
	struct Aquifer { int level = kDry; bool wall = false; int wallTop = kDry; };
	Aquifer AquiferAt(double x, double z, int storey) const {
		constexpr double size = 340.0;
		x += 26.0 * Noise(Seed(31), x / 70.0, z / 70.0);
		z += 26.0 * Noise(Seed(32), x / 70.0, z / 70.0);
		const auto ix = static_cast<std::int64_t>(std::floor(x / size)), iz = static_cast<std::int64_t>(std::floor(z / size));
		double first = 1.0e18, second = 1.0e18;
		int level = kDry, other = kDry;
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
			Random random(storey == 0 ? Hash(Seed(33), ix + dx, iz + dz) : Hash(Seed(34), ix + dx, storey, iz + dz));
			const double ox = (static_cast<double>(ix + dx) + random.Value()) * size - x, oz = (static_cast<double>(iz + dz) + random.Value()) * size - z;
			// 深い水脈と浅い水脈。乾いた区画もある。
			const float wet = random.Value();
			const int height = wet < 0.62f * m_rules.caves.water ? storey * kStorey + (random.Chance(0.5f) ? 26 + random.Int(0, 14) : 58 + random.Int(0, 26)) : kDry;
			const double distance = std::sqrt(ox * ox + oz * oz);
			if(distance < first){ second = first; other = level; first = distance; level = height; }
			else if(distance < second){ second = distance; other = height; }
		}
		return {level, second - first < 7.0 && level != other, (std::max)(level, other) + 1};
	}
	using Aquifers = std::array<Aquifer, kChunk * kChunk>;
	std::shared_ptr<const Aquifers> AquifersAt(int cx, int storey, int cz) const {
		return m_aquifers.Get({cx, storey, cz}, [&]{
			auto made = std::make_shared<Aquifers>();
			for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x) (*made)[static_cast<std::size_t>(z * kChunk + x)] = AquiferAt(cx * kChunk + x, cz * kChunk + z, storey);
			return made;
		});
	}

	// 洞窟のうち、縦の列ごとに決まる値。
	struct CaveColumn { int top, ceiling, splitFloor; float river, riverWidth, line, split, mouth; };
	using CaveColumns = std::array<CaveColumn, kChunk * kChunk>;
	std::shared_ptr<const CaveColumns> CaveColumnsAt(int cx, int cz) const {
		return m_caveColumns.Get({cx, 0, cz}, [&]{
			const std::shared_ptr<const Columns> columns = ColumnsAt(cx, cz);
			auto made = std::make_shared<CaveColumns>();
			const int sea = static_cast<int>(m_rules.terrain.seaLevel);
			for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
				CaveColumn& at = (*made)[static_cast<std::size_t>(z * kChunk + x)];
				const TerrainColumn& land = columns->At(x, z);
				const double wx = cx * kChunk + x, wz = cz * kChunk + z;
				at.top = columns->Top(x, z);
				// 海と川の底は抜かない。
				const bool shore = land.bank > 0.25f || land.HasWater() || at.top < sea + 6;
				at.ceiling = shore ? (std::min)(at.top, sea) - 9 : at.top;
				// 地下の川: 水面の高さをたどる長いトンネル。
				at.river = std::abs(Noise(Seed(21), wx / 230.0, wz / 230.0)) * 230.0f * 0.75f;
				at.riverWidth = 5.5f + 3.0f * Noise(Seed(22), wx / 60.0, wz / 60.0);
				// 地割れ。長い線の一部だけが開き、縁はぎざぎざになる。
				const double bendX = wx + 9.0 * Noise(Seed(26), wx / 21.0, wz / 21.0), bendZ = wz + 9.0 * Noise(Seed(27), wx / 21.0, wz / 21.0);
				at.line = std::abs(Noise(Seed(23), bendX / 310.0, bendZ / 310.0)) * 310.0f * 0.75f + 1.3f * Noise(Seed(28), wx / 4.0, wz / 4.0);
				at.split = shore ? 0.0f : m_rules.caves.ravines * 8.0f * SmoothStep(0.42f, 0.62f, Noise(Seed(24), wx / 420.0, wz / 420.0) + 0.12f * land.hard);
				// 洞窟の口は決まった所にだけ開く。
				at.mouth = SmoothStep(0.34f, 0.46f, Noise(Seed(29), wx / 85.0, wz / 85.0) + 0.12f * SmoothStep(0.5f, 1.2f, land.slope));
				at.splitFloor = at.top - 34 - static_cast<int>(18.0f * Noise(Seed(25), wx / 90.0, wz / 90.0));
			}
			return made;
		});
	}

	void Carve(int cx, int cy, int cz, Cube& blocks) const {
		if(m_rules.caves.amount <= 0.0f) return;
		// 4 m おきの格子で計算して間をつなぐ。格子は世界の座標で決まるので、隣の立方体と継ぎ目なくつながる。
		constexpr int step = 4, side = kChunk / step + 1;
		const int bottom = cy * kChunk, floor = BottomLevel();
		struct Field { float room, tunnelA, tunnelB, crackA, crackB; };
		std::array<Field, side * side * side> fields;
		for(int level = 0; level < side; ++level) for(int j = 0; j < side; ++j) for(int i = 0; i < side; ++i){
			const double x = cx * kChunk + i * step, y = bottom + level * step, z = cz * kChunk + j * step;
			Field& at = fields[static_cast<std::size_t>((level * side + j) * side + i)];
			at.room = Noise(Seed(11), x / 74.0, y / 38.0, z / 74.0) + 0.35f * Noise(Seed(12), x / 25.0, y / 17.0, z / 25.0);
			at.tunnelA = Noise(Seed(13), x / 58.0, y / 40.0, z / 58.0);
			at.tunnelB = Noise(Seed(14), x / 58.0, y / 40.0, z / 58.0);
			at.crackA = Noise(Seed(15), x / 27.0, y / 23.0, z / 27.0);
			at.crackB = Noise(Seed(16), x / 27.0, y / 23.0, z / 27.0);
		}
		const float amount = (std::min)(m_rules.caves.amount, 2.0f);
		const std::shared_ptr<const CaveColumns> caves = CaveColumnsAt(cx, cz);
		const int storey = StoreyOf(bottom);
		const std::shared_ptr<const Aquifers> aquifers = AquifersAt(cx, storey, cz);
		// 水のある階の床。平らに切れて見えないように波打つ。上の階の床は、この立方体の天井になる。
		constexpr int kFloorReach = 8;
		const int under = storey * kStorey, over = storey < 0 ? under + kStorey : INT_MAX - kFloorReach;
		const std::shared_ptr<const Aquifers> above = bottom + kChunk > over - kFloorReach ? AquifersAt(cx, storey + 1, cz) : nullptr;
		const bool nearFloor = bottom < under + kFloorReach;
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const CaveColumn& cave = (*caves)[static_cast<std::size_t>(z * kChunk + x)];
			const Aquifer& aquifer = (*aquifers)[static_cast<std::size_t>(z * kChunk + x)];
			int solidBelow = INT_MIN, solidAbove = INT_MAX;
			if(nearFloor && aquifer.level != kDry) solidBelow = under + 4 + static_cast<int>(3.9f * Noise(Seed(35), (cx * kChunk + x) / 13.0, (cz * kChunk + z) / 13.0));
			if(above && (*above)[static_cast<std::size_t>(z * kChunk + x)].level != kDry) solidAbove = over - 4 - static_cast<int>(3.9f * Noise(Seed(36), (cx * kChunk + x) / 15.0, (cz * kChunk + z) / 15.0));
			const int i = x / step, j = z / step;
			const float u = static_cast<float>(x % step) / step, v = static_cast<float>(z % step) / step;
			for(int local = 0; local < kChunk; ++local){
				const int y = bottom + local;
				if(y >= cave.ceiling) break;
				if(y <= floor || (aquifer.wall && y <= aquifer.wallTop)) continue;
				if(y < solidBelow || y >= solidAbove) continue;
				const float w = static_cast<float>(local % step) / step;
				const Field* at = &fields[static_cast<std::size_t>((local / step * side + j) * side + i)];
				const auto mix = [&](float Field::* value){
					const Field* up = at + side * side;
					return Lerp(Lerp(Lerp(at[0].*value, at[1].*value, u), Lerp(at[side].*value, at[side + 1].*value, u), v),
						Lerp(Lerp(up[0].*value, up[1].*value, u), Lerp(up[side].*value, up[side + 1].*value, u), v), w);
				};
				const float depth = static_cast<float>(cave.top - y);
				// 深い所ほど、広い空洞が増える。
				bool open = mix(&Field::room) > 0.43f + 0.6f * SmoothStep(30.0f, 8.0f, depth) + 0.3f * (1.0f - amount) + 0.2f * SmoothStep(14.0f, 3.0f, static_cast<float>(y - floor))
					- 0.13f * SmoothStep(-10.0f, -130.0f, static_cast<float>(y));
				if(!open){
					const float a = mix(&Field::tunnelA), b = mix(&Field::tunnelB);
					open = a * a + b * b < 0.0068f * amount * (std::max)(cave.mouth, SmoothStep(7.0f, 20.0f, depth));
				}
				if(!open){
					const float a = mix(&Field::crackA), b = mix(&Field::crackB);
					open = a * a + b * b < 0.0024f * amount * SmoothStep(8.0f, 20.0f, depth);
				}
				if(!open && aquifer.level != kDry && !aquifer.wall && cave.river < cave.riverWidth && aquifer.level + 14 < cave.top){
					const float across = cave.river / cave.riverWidth, up = static_cast<float>(y - aquifer.level);
					open = up > 0.0f ? across * across + (up * up) / 42.0f < 1.0f : across * across + (up * up) / 16.0f < 1.0f;
				}
				if(!open && cave.split > 0.4f && y > cave.splitFloor) open = cave.line < cave.split * (0.25f + 0.75f * static_cast<float>(y - cave.splitFloor) / static_cast<float>(cave.top - cave.splitFloor));
				if(!open) continue;
				BlockId fill = kAir;
				if(y < aquifer.level) fill = m_rules.water;
				else if(y <= m_rules.caves.lavaLevel && m_rules.lava) fill = m_rules.lava;
				blocks.Set(x, local, z, fill);
			}
		}
	}

	std::shared_ptr<const Cube> MakeBase(int cx, int cy, int cz) const {
		const int bottom = cy * kChunk, end = bottom + kChunk, floor = BottomLevel();
		if(end <= floor) return std::make_shared<Cube>(m_rules.bedrock);
		const std::shared_ptr<const Columns> columns = ColumnsAt(cx, cz);
		if(bottom >= (std::max)({columns->highest, columns->highestSlab, columns->highestWater})) return std::make_shared<Cube>(kAir);
		const int deepLine = m_rules.terrain.deepLevel;
		const bool full = end <= columns->lowest;
		auto made = std::make_shared<Cube>(!full ? kAir : end <= deepLine - 8 ? m_rules.deepStone : m_rules.stone);
		Cube& blocks = *made;
		if(!m_rules.strata.rocks.empty()){
			const std::shared_ptr<const StrataColumns> strata = StrataOf(cx, cz);
			for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
				const auto n = static_cast<std::size_t>(z * kChunk + x);
				int layer = INT_MIN;
				BlockId rock = kAir;
				for(int y = bottom; y < (std::min)(end, columns->Top(x, z)); ++y){
					if(const int next = LayerAt(y, strata->shift[n]); next != layer) rock = RockOf(layer = next, strata->region[n]);
					blocks.Set(x, y - bottom, z, rock);
				}
			}
		}
		else if(!full || (bottom < deepLine + 8 && end > deepLine - 8)) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const int top = columns->Top(x, z), deep = deepLine + static_cast<int>(7.0f * Noise(Seed(41), (cx * kChunk + x) / 50.0, (cz * kChunk + z) / 50.0));
			for(int y = bottom; y < (std::min)(end, top); ++y) blocks.Set(x, y - bottom, z, y < deep ? m_rules.deepStone : m_rules.stone);
		}
		if(bottom < columns->highest){
			Ores(cx, cy, cz, blocks);
			Carve(cx, cy, cz, blocks);
		}
		if(end > columns->lowest - 72) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			// スラブが載るのは、洞窟の口に抜かれていない所だけ。土台が下の立方体にあれば、そちらを見る。
			const int under = columns->Top(x, z) - 1;
			const bool slab = columns->SlabAt(x, z) != Columns::Slab::None && (under >= end || under < bottom - 1 ||
				m_rules.Opaque(under >= bottom ? blocks.CellAt(x, under - bottom, z) : BaseAt(cx, cy - 1, cz)->CellAt(x, kChunk - 1, z)));
			Surface(cx * kChunk + x, cz * kChunk + z, x, z, bottom, *columns, slab, blocks);
		}
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const int wx = cx * kChunk + x, wz = cz * kChunk + z, top = columns->Top(x, z);
			for(const Layer& layer : m_rules.biomes[static_cast<std::size_t>(columns->BiomeAt(x, z))].layers) if(layer.fill){
				for(int y = (std::max)(layer.minY, bottom); y < (std::min)({layer.maxY + 1, top, end}); ++y) if(m_rules.Of(blocks.Get(x, y - bottom, z)).Opaque() && Unit(Hash(Seed(46), wx, y, wz)) < layer.randomChance) blocks.Set(x, y - bottom, z, layer.block);
			}
			if(bottom > floor + 1) continue;
			for(int y = bottom; y <= floor; ++y) blocks.Set(x, y - bottom, z, m_rules.bedrock);
			if(floor + 1 < end && Unit(Hash(Seed(42), wx, wz)) < 0.5f) blocks.Set(x, floor + 1 - bottom, z, m_rules.bedrock);
		}
		blocks.Compact();
		return made;
	}

	// 地層: 縦の列ごとの、段のずれと土地の番号。
	struct StrataColumns { std::array<float, kChunk * kChunk> shift{}; std::array<std::uint32_t, kChunk * kChunk> region{}; };
	static std::uint32_t Bits(float value) noexcept { return static_cast<std::uint32_t>(static_cast<std::int32_t>(value * 1.0e6f)); }
	std::pair<float, std::uint32_t> StrataAt(double x, double z) const {
		const Strata& s = m_rules.strata;
		const float bend = Noise(Seed(51), x / 190.0, z / 190.0) + 0.3f * Noise(Seed(52), x / 37.0, z / 37.0);
		// 土地の境目は、なめらかな線にならないように揺らす。
		const double jag = 0.12 * Noise(Seed(53), x / 45.0, z / 45.0);
		return {s.bend * bend, Bits(Cellular(Seed(54), x / s.region + jag, z / s.region - jag))};
	}
	std::shared_ptr<const StrataColumns> StrataOf(int cx, int cz) const {
		return m_strata.Get({cx, 0, cz}, [&]{
			auto made = std::make_shared<StrataColumns>();
			for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
				const auto n = static_cast<std::size_t>(z * kChunk + x);
				std::tie(made->shift[n], made->region[n]) = StrataAt(cx * kChunk + x, cz * kChunk + z);
			}
			return made;
		});
	}
	int LayerAt(int y, float shift) const { return static_cast<int>(std::floor((static_cast<float>(y) + shift) / m_rules.strata.thickness)); }
	BlockId RockOf(int layer, std::uint32_t region) const {
		const Strata& s = m_rules.strata;
		const float middle = (static_cast<float>(layer) + 0.5f) * s.thickness;
		const auto here = [&](const Strata::Rock& rock){ return middle >= static_cast<float>(rock.minY) && middle < static_cast<float>(rock.maxY) ? rock.weight : 0.0f; };
		float total = 0.0f;
		for(const Strata::Rock& rock : s.rocks) total += here(rock);
		float pick = Unit(Hash(Seed(55), static_cast<int>(region), layer)) * total;
		for(const Strata::Rock& rock : s.rocks) if((pick -= here(rock)) < 0.0f) return rock.block;
		return middle < static_cast<float>(m_rules.terrain.deepLevel) ? m_rules.deepStone : m_rules.stone;
	}
	// 鉱石と岩のかたまり。縦の列ごとに場所を決めておき、周りの列からはみ出す分も入れる。
	struct OreBlob { float x, y, z, rx, ry, rz; const Ore* ore; };          // x, z は列の角から
	std::shared_ptr<const std::vector<OreBlob>> OresAt(int cx, int cz) const {
		return m_ores.Get({cx, 0, cz}, [&]{
			auto made = std::make_shared<std::vector<OreBlob>>();
			for(std::size_t kind = 0; kind < m_rules.ores.size(); ++kind){
				const Ore& ore = m_rules.ores[kind];
				Random random(Hash(Seed(500 + kind), cx, cz));
				int count = static_cast<int>(ore.perChunk);
				if(random.Chance(ore.perChunk - static_cast<float>(count))) ++count;
				const float radius = std::cbrt(static_cast<float>(ore.size) * 0.24f);
				for(int n = 0; n < count; ++n){
					OreBlob blob;
					blob.x = random.Value() * kChunk;
					blob.z = random.Value() * kChunk;
					blob.y = random.Range(static_cast<float>(ore.minY), static_cast<float>(ore.maxY));
					blob.rx = radius * random.Range(0.7f, 1.5f);
					blob.ry = radius * random.Range(0.6f, 1.1f);
					blob.rz = radius * random.Range(0.7f, 1.5f);
					blob.ore = &ore;
					made->push_back(blob);
				}
			}
			return made;
		});
	}
	void Ores(int cx, int cy, int cz, Cube& blocks) const {
		const int bottom = cy * kChunk;
		const auto from = [](float value){ return (std::max)(static_cast<int>(std::floor(value)), 0); };
		const auto to = [](float value){ return (std::min)(static_cast<int>(std::floor(value)), kChunk - 1); };
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx) for(const OreBlob& blob : *OresAt(cx + dx, cz + dz)){
			const float ox = blob.x + static_cast<float>(dx * kChunk), oy = blob.y - static_cast<float>(bottom), oz = blob.z + static_cast<float>(dz * kChunk);
			for(int y = from(oy - blob.ry); y <= to(oy + blob.ry); ++y) for(int z = from(oz - blob.rz); z <= to(oz + blob.rz); ++z) for(int x = from(ox - blob.rx); x <= to(ox + blob.rx); ++x){
				const float ex = (static_cast<float>(x) + 0.5f - ox) / blob.rx, ey = (static_cast<float>(y) + 0.5f - oy) / blob.ry, ez = (static_cast<float>(z) + 0.5f - oz) / blob.rz;
				if(ex * ex + ey * ey + ez * ez > 1.0f) continue;
				if(const BlockId block = blob.ore->in[blocks.Get(x, y, z)]) blocks.Set(x, y, z, block);
			}
		}
	}

	void Surface(int wx, int wz, int x, int z, int bottom, const Columns& columns, bool slab, Cube& blocks) const {
		const TerrainColumn& land = columns.At(x, z);
		const Biome& biome = m_rules.biomes[static_cast<std::size_t>(columns.BiomeAt(x, z))];
		const int top = columns.Top(x, z), water = columns.Water(x, z), end = bottom + kChunk;
		const auto ground = [&](int y, BlockId block){
			if(block == m_rules.stone) block = StoneAt(wx, y, wz);       // 地層をそのまま見せる
			if(slab && y == top){
				if(y >= bottom && y < end && m_rules.Of(block).Opaque()) blocks.Set(x, y - bottom, z, {block, WithLiquid(kSlab, columns.SlabAt(x, z) == Columns::Slab::Filled ? 1 : 0)});
				return;
			}
			if(y >= bottom && y < end && m_rules.Of(blocks.Get(x, y - bottom, z)).Opaque()) blocks.Set(x, y - bottom, z, block);
		};
		for(int y = (std::max)(top, bottom); y < (std::min)(water, end); ++y) blocks.Set(x, y - bottom, z, {m_rules.water, y == water - 1 ? WaterState(land) : State{0}});
		if(water > top && water - 1 >= bottom && water - 1 < end && Frozen(land, wx, wz)) blocks.Set(x, water - 1 - bottom, z, m_rules.ice);
		const float rough = CliffNoise(wx, wz);
		if(biome.cliff && land.slope + rough > biome.cliffSlope){
			for(int y = top - 1; y >= (std::max)(top - 6 - static_cast<int>(land.slope * 3.0f), bottom); --y) ground(y, biome.cliff);
		}
		else{
			// 上 (最後の層) から順に。削られた斜面では、下の層ほど薄い。
			const float keep = (std::clamp)(1.15f - 0.35f * land.slope + 0.12f * land.soil, 0.25f, 1.6f);
			int y = slab ? top : top - 1;              // スラブがあれば、それが地表の層になる
			for(auto layer = biome.layers.rbegin(); layer != biome.layers.rend(); ++layer){
				if(layer->fill) continue;
				const int thickness = layer == biome.layers.rbegin() ? layer->thickness : (std::max)(1, static_cast<int>(std::lround(static_cast<float>(layer->thickness) * keep)));
				// まばらな層は、塊になって抜ける。
				if(layer->randomChance < 1.0f && 0.5f + 0.75f * Noise(Seed(44) + layer->block, wx / 11.0, wz / 11.0) + 0.3f * (Unit(Hash(Seed(45), wx, wz)) - 0.5f) > layer->randomChance) continue;
				for(int n = 0; n < thickness; ++n) ground(y--, layer->block);
			}
		}
	}

public:
	// その高さの岩。地層が無ければ stone。
	BlockId StoneAt(int x, int y, int z) const {
		if(m_rules.strata.rocks.empty()) return m_rules.stone;
		const std::shared_ptr<const StrataColumns> strata = StrataOf(FloorDiv(x, kChunk), FloorDiv(z, kChunk));
		const auto n = static_cast<std::size_t>((z & 15) * kChunk + (x & 15));
		return RockOf(LayerAt(y, strata->shift[n]), strata->region[n]);
	}
	BlockId StoneFar(double x, double y, double z) const {      // 遠景: 1 点だけ
		if(m_rules.strata.rocks.empty()) return m_rules.stone;
		const auto [shift, region] = StrataAt(x, z);
		return RockOf(LayerAt(static_cast<int>(std::floor(y)), shift), region);
	}
	// 水面が凍っているか。
	// 川は、高さのとおりに水面を下げておく。次の段へ、なだらかに続く。海と湖は満ちている。
	State WaterState(const TerrainColumn& land) const {
		const float level = std::floor(land.water);
		if(land.river <= 0.0f || level <= std::floor(m_rules.terrain.seaLevel)) return 0;
		return static_cast<State>(7 - std::clamp(static_cast<int>((land.water - level) * 8.0f), 0, 7));
	}
	float WaterSurface(const TerrainColumn& land) const { return std::floor(land.water) - 1.0f + LiquidHeight(WaterState(land)); }
	bool Frozen(const TerrainColumn& land, double x, double z) const {
		return land.temperature < -0.4f && m_rules.ice && land.river < 0.5f && Noise(Seed(47), x / 34.0, z / 34.0) < (-0.4f - land.temperature) * 5.0f;
	}

	// 遠景の木: チャンクを作らずに、生える場所と種類だけを求める。近くの本物とほぼ同じ所に立つ。
	template<typename BiomeAt, typename Put>
	void EachTree(int cx, int cz, const std::vector<int>& here, BiomeAt&& biomeAt, Put&& put) const {
		Spread(cx, cz, here, &Biome::trees, &Biome::treeDensity, 71, 3, biomeAt, [&](int x, int z, int pattern, Random& own){
			if(!own.Chance(m_rules.patterns[static_cast<std::size_t>(pattern)].randomChance)) return false;
			put(x, z, pattern);
			return true;
		});
	}

private:
	// ---- 生える物 ----
	std::shared_ptr<const ColumnPlan> MakePlan(int cx, int cz) const {
		const std::shared_ptr<const Columns> columns = ColumnsAt(cx, cz);
		Plan plan;
		std::vector<int> here;
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x) if(const int biome = columns->BiomeAt(x, z); std::find(here.begin(), here.end(), biome) == here.end()) here.push_back(biome);
		std::sort(here.begin(), here.end());
		for(const Site& site : *SitesAt(cx, cz)) Build(site, cx, cz, plan);

		for(const int index : here){
			const Biome& biome = m_rules.biomes[static_cast<std::size_t>(index)];
			for(std::size_t n = 0; n < biome.algorithms.size(); ++n){
				const Algorithms::TerrainFunction* function = Algorithms::Instance().Terrain(biome.algorithms[n].type);
				if(!function) continue;
				const std::uint64_t seed = Hash(Seed(60), index, static_cast<std::int64_t>(n));
				Random random(Hash(seed, cx, cz));
				(*function)({*this, m_rules, *columns, cx, cz, index, seed, random, plan}, biome.algorithms[n].params);
			}
			for(std::size_t n = 0; n < biome.structures.size(); ++n) Structures(cx, cz, index, static_cast<int>(n), *columns, plan);
		}
		Scatter(cx, cz, here, &Biome::trees, &Biome::treeDensity, 71, 3, *columns, plan);
		Scatter(cx, cz, here, &Biome::decorations, &Biome::decorationDensity, 72, 2, *columns, plan);
		// 構造物に片付けられたり、岩に埋まったりしたスラブの上には、草を植えない。
		std::array<bool, kChunk * kChunk> taken = columns->site;
		for(const Edit& edit : plan){
			const int x = edit.x - cx * kChunk, z = edit.z - cz * kChunk;
			if(edit.mode == Edit::Mode::Clear && x >= 0 && z >= 0 && x < kChunk && z < kChunk) taken[static_cast<std::size_t>(z * kChunk + x)] = true;
		}
		Scatter(cx, cz, here, &Biome::plants, &Biome::plantDensity, 73, 0, *columns, plan, &taken);

		auto made = std::make_shared<ColumnPlan>();
		made->top.fill(INT_MIN);
		for(const Edit& edit : plan){
			const int dx = CubeOf(edit.x) - cx, dz = CubeOf(edit.z) - cz;
			if(dx < -1 || dz < -1 || dx > 1 || dz > 1) continue;
			made->cubes[CubeOf(edit.y)].push_back(edit);
			if(edit.block != kAir && edit.mode != Edit::Mode::Clear){ int& top = made->top[static_cast<std::size_t>((dz + 1) * 3 + dx + 1)]; top = (std::max)(top, edit.y + 1); }
		}
		return made;
	}

	int Pick(const std::vector<int>& list, Random& random) const {
		float total = 0.0f;
		for(const int index : list) total += m_rules.patterns[static_cast<std::size_t>(index)].weight;
		float at = random.Value() * total;
		for(const int index : list) if((at -= m_rules.patterns[static_cast<std::size_t>(index)].weight) <= 0.0f) return index;
		return list.empty() ? -1 : list.back();
	}

	void Scatter(int cx, int cz, const std::vector<int>& here, std::vector<int> Biome::* list, float Biome::* density, std::uint64_t kind, int spacing,
		const Columns& columns, Plan& plan, const std::array<bool, kChunk * kChunk>* taken = nullptr) const {
		Spread(cx, cz, here, list, density, kind, spacing, [&](int x, int z){ return columns.BiomeAt(x, z); }, [&](int x, int z, int pattern, Random& own){
			if((taken ? *taken : columns.site)[static_cast<std::size_t>(z * kChunk + x)]) return false;
			return Place(pattern, {}, cx, cz, x, z, m_rules.patterns[static_cast<std::size_t>(pattern)].scaleVariation, own, columns, plan);
		});
	}

	// 1 チャンクの中で、生える場所と種類を決める。put が置けたら true を返す。
	template<typename BiomeAt, typename Put>
	void Spread(int cx, int cz, const std::vector<int>& here, std::vector<int> Biome::* list, float Biome::* density, std::uint64_t kind, int spacing, BiomeAt&& biomeAt, Put&& put) const {
		float most = 0.0f;
		for(const int index : here) most = (std::max)(most, m_rules.biomes[static_cast<std::size_t>(index)].*density);
		if(most <= 0.0f) return;
		Random random(Hash(Seed(kind), cx, cz));
		std::vector<std::pair<int, int>> used;
		const float wanted = most * 1.6f;
		int count = static_cast<int>(wanted);
		if(random.Chance(wanted - static_cast<float>(count))) ++count;
		for(int n = 0; n < count; ++n){
			const int x = random.Int(0, kChunk - 1), z = random.Int(0, kChunk - 1);
			const float roll = random.Value();
			Random own(random.Next());
			const Biome& biome = m_rules.biomes[static_cast<std::size_t>(biomeAt(x, z))];
			// 森と草むらには濃い所と薄い所がある。
			const float clump = Saturate(0.62f + 0.75f * Noise(Seed(kind) + 5, (cx * kChunk + x) / 42.0, (cz * kChunk + z) / 42.0));
			if(roll * most >= biome.*density * clump || (biome.*list).empty()) continue;
			if(std::any_of(used.begin(), used.end(), [&](const auto& at){ return std::abs(at.first - x) < spacing && std::abs(at.second - z) < spacing; })) continue;
			if(const int pattern = Pick(biome.*list, own); pattern >= 0 && put(x, z, pattern, own)) used.push_back({x, z});
		}
	}

	void Structures(int cx, int cz, int biomeIndex, int placementIndex, const Columns& columns, Plan& plan) const {
		const Placement& placement = m_rules.biomes[static_cast<std::size_t>(biomeIndex)].structures[static_cast<std::size_t>(placementIndex)];
		if(placement.ground.Shapes()) return;                    // SitesAt で決まっている
		Candidates(cx, cz, biomeIndex, placementIndex, [&](int wx, int wz, Random& own){
			const int x = wx - cx * kChunk, z = wz - cz * kChunk;
			if(columns.BiomeAt(x, z) == biomeIndex && !columns.site[static_cast<std::size_t>(z * kChunk + x)]) Place(placement.pattern, placement.ground, cx, cz, x, z, ScaleOf(placement), own, columns, plan);
		});
	}

	// 構造物の置き方が選んだ、このチャンクの中の場所。バイオームや地面はまだ見ていない。
	template<typename Visit>
	void Candidates(int cx, int cz, int biomeIndex, int placementIndex, Visit&& visit) const {
		const Placement& placement = m_rules.biomes[static_cast<std::size_t>(biomeIndex)].structures[static_cast<std::size_t>(placementIndex)];
		const std::uint64_t seed = Hash(Seed(80), biomeIndex, placementIndex);
		const auto place = [&](int wx, int wz, Random& own){ if(CubeOf(wx) == cx && CubeOf(wz) == cz) visit(wx, wz, own); };
		if(placement.algorithm == "random_cluster"){
			// 群れの中心は chance の割合のチャンクにできる。よそのチャンクの群れのうち、ここへ入る分だけを置く。
			const int radius = (std::clamp)(placement.params.Int("radius", 16), 1, 96), reach = radius / kChunk + 1, count = (std::clamp)(placement.params.Int("count", 6), 1, 256);
			const float chance = placement.params.Number("chance", 0.02f);
			for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx){
				Random random(Hash(seed, cx + dx, cz + dz));
				if(!random.Chance(chance)) continue;
				const float centreX = static_cast<float>((cx + dx) * kChunk) + random.Value() * kChunk, centreZ = static_cast<float>((cz + dz) * kChunk) + random.Value() * kChunk;
				for(int n = 0; n < count; ++n){
					const float angle = random.Value() * 6.2831853f, distance = std::sqrt(random.Value()) * static_cast<float>(radius);
					Random own(random.Next());
					place(static_cast<int>(std::floor(centreX + std::cos(angle) * distance)), static_cast<int>(std::floor(centreZ + std::sin(angle) * distance)), own);
				}
			}
		}
		else if(placement.algorithm == "grid"){
			const int spacing = (std::max)(placement.params.Int("spacing", 160), kChunk);
			const int gx = FloorDiv(cx * kChunk, spacing), gz = FloorDiv(cz * kChunk, spacing);
			for(int dz = 0; dz <= 1; ++dz) for(int dx = 0; dx <= 1; ++dx){
				Random random(Hash(seed, gx + dx, gz + dz));
				const int x = (gx + dx) * spacing + random.Int(0, spacing - 1), z = (gz + dz) * spacing + random.Int(0, spacing - 1);
				Random own(random.Next());
				if(own.Chance(placement.params.Number("chance", 1.0f))) place(x, z, own);
			}
		}
		else{   // scatter
			Random random(Hash(seed, cx, cz));
			const float wanted = placement.params.Number("count", 0.05f);
			int count = static_cast<int>(wanted);
			if(random.Chance(wanted - static_cast<float>(count))) ++count;
			for(int n = 0; n < count; ++n){
				const int x = cx * kChunk + random.Int(0, kChunk - 1), z = cz * kChunk + random.Int(0, kChunk - 1);
				Random own(random.Next());
				place(x, z, own);
			}
		}
	}

	// 大きさのゆらぎとアルゴリズムを当てた形。pad (台座の領域) も同じだけ伸び縮みさせる。
	Shape MakeShape(const Pattern& pattern, float scaleVariation, Random& random, std::vector<std::uint8_t>* pad = nullptr) const {
		Shape shape{pattern.width, pattern.height, pattern.depth, pattern.cells};
		if(scaleVariation > 0.0f){
			const float scale = 1.0f + random.Range(-scaleVariation, scaleVariation), tall = scale * random.Range(1.0f - scaleVariation * 0.3f, 1.0f + scaleVariation * 0.3f);
			Shape scaled{(std::clamp)(static_cast<int>(std::lround(static_cast<float>(shape.width) * scale)), 1, 32), (std::max)(1, static_cast<int>(std::lround(static_cast<float>(shape.height) * tall))),
				(std::clamp)(static_cast<int>(std::lround(static_cast<float>(shape.depth) * scale)), 1, 32), {}};
			scaled.cells.resize(static_cast<std::size_t>(scaled.width) * scaled.height * scaled.depth);
			const auto from = [](int at, int size, int old){ return (std::min)(static_cast<int>((static_cast<float>(at) + 0.5f) * static_cast<float>(old) / static_cast<float>(size)), old - 1); };
			for(int sy = 0; sy < scaled.height; ++sy) for(int sz = 0; sz < scaled.depth; ++sz) for(int sx = 0; sx < scaled.width; ++sx){
				scaled.cells[scaled.Index(sx, sy, sz)] = shape.At(from(sx, scaled.width, shape.width), from(sy, scaled.height, shape.height), from(sz, scaled.depth, shape.depth));
			}
			if(pad && !pad->empty()){
				std::vector<std::uint8_t> area(static_cast<std::size_t>(scaled.width) * scaled.depth);
				for(int sz = 0; sz < scaled.depth; ++sz) for(int sx = 0; sx < scaled.width; ++sx) area[static_cast<std::size_t>(sz * scaled.width + sx)] = (*pad)[static_cast<std::size_t>(from(sz, scaled.depth, shape.depth) * shape.width + from(sx, scaled.width, shape.width))];
				*pad = std::move(area);
			}
			shape = std::move(scaled);
		}
		for(const Algorithm& algorithm : pattern.algorithms) if(const Algorithms::ShapeFunction* function = Algorithms::Instance().ShapeOf(algorithm.type)) (*function)(shape, algorithm.params, m_rules, random);
		return shape;
	}

	// levelAt(px, pz) は、その列での地面の高さ。INT_MIN ならその列には置かない。
	template<typename LevelAt>
	void PutShape(const Pattern& pattern, const Shape& shape, int turn, int wx, int wz, int cx, int cz, int waterTop, Plan& plan, LevelAt&& levelAt) const {
		for(int sy = 0; sy < shape.height; ++sy) for(int sz = 0; sz < shape.depth; ++sz) for(int sx = 0; sx < shape.width; ++sx){
			Cell block = shape.At(sx, sy, sz);
			if(block == kKeep) continue;
			block.state = TurnState(block.state, turn);
			const auto [dx, dz] = Turned(sx - shape.width / 2, sz - shape.depth / 2, turn);
			const int px = wx + dx, pz = wz + dz;
			if(!Reaches(px, pz, cx, cz)) continue;
			const int level = levelAt(px, pz);
			if(level == INT_MIN) continue;
			const BlockShape kind = m_rules.Of(block).shape;
			if(pattern.positionType == "water" && kind != BlockShape::Cross && level - pattern.sink + sy >= waterTop) continue;   // 珊瑚は水の上へ出ない
			const bool soft = kind == BlockShape::Leaves || (kind == BlockShape::Cross && pattern.positionType != "water");
			plan.push_back({px, level - pattern.sink + sy, pz, block, soft ? Edit::Mode::IntoAir : Edit::Mode::Replace});
		}
	}

	bool Place(int patternIndex, const Ground& ground, int cx, int cz, int x, int z, float scaleVariation, Random& random, const Columns& columns, Plan& plan) const {
		const Pattern& pattern = m_rules.patterns[static_cast<std::size_t>(patternIndex)];
		if(!random.Chance(pattern.randomChance)) return false;
		const bool follow = ground.fit == Ground::Fit::Follow, stilts = ground.fit == Ground::Fit::Stilts;
		const TerrainColumn& land = columns.At(x, z);
		const int top = columns.Top(x, z);
		int y = top;
		const bool wet = land.HasWater() && columns.Water(x, z) > top;
		if(pattern.positionType == "water"){ if(!wet) return false; }
		else if(pattern.positionType == "underground"){ const int low = (std::max)(pattern.minY, BottomLevel() + 4); y = random.Int(low, (std::max)(low, (std::min)(pattern.maxY, top - pattern.height - 8))); }
		else if(wet && !stilts) return false;
		if(y < pattern.minY || y > pattern.maxY) return false;
		const bool little = pattern.width * pattern.depth <= 1;
		if(pattern.positionType != "underground"){
			if(land.slope > (little ? 1.6f : 1.1f)) return false;
			if(!m_rules.Of(BaseAt(cx, CubeOf(top - 1), cz)->Get(x, (top - 1) & 15, z)).Opaque()) return false;   // 洞窟の口の上
			// 草花はスラブの上に立つ (絵は半分下げて描く)。水面から出てしまう水草と、木は、スラブと入れ替わる。
			if(little && columns.SlabAt(x, z) != Columns::Slab::None && m_rules.Of(pattern.cells[0]).shape == BlockShape::Cross && (pattern.positionType != "water" || top + 1 < columns.Water(x, z))) y = top + 1;
		}

		std::vector<std::uint8_t> pad = ground.pad;
		const Shape shape = MakeShape(pattern, scaleVariation, random, &pad);
		const int turn = pattern.rotation ? random.Int(0, 3) : 0;
		const int wx = cx * kChunk + x, wz = cz * kChunk + z;
		// 構造物の真下の列を 1 つずつ見る。
		const auto each = [&](auto&& visit){
			for(int sz = 0; sz < shape.depth; ++sz) for(int sx = 0; sx < shape.width; ++sx){
				const auto [dx, dz] = Turned(sx - shape.width / 2, sz - shape.depth / 2, turn);
				if(Reaches(wx + dx, wz + dz, cx, cz)) visit(sx, sz, wx + dx, wz + dz, *ColumnsAt(CubeOf(wx + dx), CubeOf(wz + dz)));
			}
		};
		if(follow || stilts){
			Levels levels;
			each([&](int sx, int sz, int px, int pz, const Columns& here){
				if(!pad[static_cast<std::size_t>(sz * shape.width + sx)]) return;
				const int bottom = here.Top(px & 15, pz & 15), level = stilts ? (std::max)(bottom, here.Water(px & 15, pz & 15)) : bottom;
				levels.Add(static_cast<float>(level), level);
			});
			if(levels.count == 0 || levels.high - levels.low > ground.maxDifference) return false;
			if(stilts) y = levels.Of(ground, wet ? columns.Water(x, z) : top);
		}
		// 構造物のブロックが地面に着く列では、地形のスラブを片付ける。ほかの列まで片付けると、下の土が見えてしまう。
		if(!little && pattern.positionType == "ground" && (follow || stilts || (!pattern.category.empty() && pattern.category != "tree"))) each([&](int sx, int sz, int px, int pz, const Columns& here){
			bool used = false;
			for(int sy = 0; sy <= (std::min)(pattern.sink + 1, shape.height - 1); ++sy) used |= shape.At(sx, sy, sz) != kKeep;
			if(!used) return;
			if(here.SlabAt(px & 15, pz & 15) != Columns::Slab::None) plan.push_back({px, here.Top(px & 15, pz & 15), pz, kAir, Edit::Mode::Clear});
		});
		// 脚: 台座の領域の一番下のブロックを、地面の中まで伸ばす。
		if(stilts) each([&](int sx, int sz, int px, int pz, const Columns& here){
			if(!pad[static_cast<std::size_t>(sz * shape.width + sx)]) return;
			const BlockId lowest = shape.At(sx, 0, sz).block, leg = ground.footing ? ground.footing : lowest != kKeep && m_rules.Of(lowest).Opaque() ? lowest : m_rules.stone;
			for(int down = y - pattern.sink - 1; down >= here.Top(px & 15, pz & 15) - ground.footingDepth; --down) plan.push_back({px, down, pz, leg});
		});
		PutShape(pattern, shape, turn, wx, wz, cx, cz, columns.Water(x, z), plan, [&](int px, int pz){
			if(!follow) return y;
			const std::shared_ptr<const Columns> here = ColumnsAt(CubeOf(px), CubeOf(pz));
			const int level = here->Top(px & 15, pz & 15);
			return here->Water(px & 15, pz & 15) > level ? INT_MIN : level;
		});
		return true;
	}

	// 洞窟のバイオーム: 床・壁・天井を張り替え、柱やつららや光るキノコを生やす。上下の立方体へ 15 m まではみ出す。
	std::shared_ptr<const Plan> MakeCavePlan(int cx, int cy, int cz) const {
		auto made = std::make_shared<Plan>();
		const int bottom = cy * kChunk;
		if(m_rules.caveBiomes.empty() || bottom + kChunk <= BottomLevel()) return made;
		const std::shared_ptr<const Columns> columns = ColumnsAt(cx, cz);
		if(bottom >= columns->highest - 5) return made;
		const std::shared_ptr<const Cube> middle = BaseAt(cx, cy, cz);
		if(middle->Uniform() && middle->Get(0, 0, 0) != kAir) return made;
		const std::array<std::shared_ptr<const Cube>, 3> cubes{BaseAt(cx, cy - 1, cz), middle, BaseAt(cx, cy + 1, cz)};
		const auto get = [&](int x, int y, int z){ return cubes[static_cast<std::size_t>((y >> 4) + 1)]->Get(x, y & 15, z); };      // y: -16..31
		Random random(Hash(Seed(90), cx, cy, cz));
		std::array<int, 64> biomes;
		biomes.fill(-2);
		const auto find = [&](int x, int y, int z){
			// 4 × 4 × 4 m ごとに決める。
			int& cell = biomes[static_cast<std::size_t>((y / 4 * 4 + z / 4) * 4 + x / 4)];
			if(cell != -2) return cell;
			const TerrainColumn& land = columns->At(x, z);
			const float depth = land.height - static_cast<float>(bottom + y);
			float best = -1.0e9f;
			cell = -1;
			for(std::size_t index = 0; index < m_rules.caveBiomes.size(); ++index){
				const CaveBiome& cave = m_rules.caveBiomes[index];
				if(depth < cave.minDepth || depth > cave.maxDepth) continue;
				const float heat = land.temperature - cave.temperature, wet = land.humidity - cave.humidity;
				const float score = 0.12f * std::log((std::max)(cave.weight, 0.01f)) - 0.5f * heat * heat - 0.5f * wet * wet
					+ 0.8f * Noise(Seed(900 + index), (cx * kChunk + x) / 95.0, (bottom + y) / 45.0, (cz * kChunk + z) / 95.0);
				if(score > best){ best = score; cell = static_cast<int>(index); }
			}
			return cell;
		};
		for(int y = 0; y < kChunk; ++y) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			if(bottom + y >= columns->Top(x, z) - 5 || get(x, y, z) != kAir) continue;
			const bool floor = m_rules.Of(get(x, y - 1, z)).Opaque(), ceiling = m_rules.Of(get(x, y + 1, z)).Opaque();
			const auto wall = [&](int px, int pz){ return px >= 0 && pz >= 0 && px < kChunk && pz < kChunk && m_rules.Of(get(px, y, pz)).Opaque(); };
			if(!floor && !ceiling && !wall(x + 1, z) && !wall(x - 1, z) && !wall(x, z + 1) && !wall(x, z - 1)) continue;
			const int index = find(x, y, z);
			if(index < 0) continue;
			const CaveBiome& cave = m_rules.caveBiomes[static_cast<std::size_t>(index)];
			const auto put = [&](int px, int py, int pz, BlockId block, Edit::Mode mode){ made->push_back({cx * kChunk + px, bottom + py, cz * kChunk + pz, block, mode}); };
			if(floor && cave.floor) put(x, y - 1, z, cave.floor, Edit::Mode::Ground);
			if(ceiling && cave.ceiling) put(x, y + 1, z, cave.ceiling, Edit::Mode::Ground);
			if(cave.wall) for(const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) if(wall(x + dx, z + dz)) put(x + dx, y, z + dz, cave.wall, Edit::Mode::Ground);
			const auto grow = [&](const std::vector<CaveBiome::Growth>& list, int direction){
				for(const CaveBiome::Growth& growth : list){
					if(!random.Chance(growth.chance)) continue;
					const int length = (std::min)(random.Int(growth.minLength, growth.maxLength), kChunk - 1);
					for(int n = 0; n < length; ++n){
						if(get(x, y + n * direction, z) != kAir) break;
						put(x, y + n * direction, z, n + 1 == length ? growth.tip : growth.block, Edit::Mode::IntoAir);
					}
					break;
				}
			};
			if(floor) grow(cave.onFloor, 1);
			if(ceiling) grow(cave.onCeiling, -1);
		}
		return made;
	}

	// 作った物の共有。同時に頼まれたら 1 人だけが作り、ほかは待つ (Cube → Plan → Base → Columns の向きにしか待たない)。古い物から捨てる。
	template<typename T>
	class Cache {
	public:
		explicit Cache(std::size_t limit) : m_limit(limit){}
		template<typename Make>
		std::shared_ptr<const T> Get(const CubeKey& key, Make&& make) const {
			std::shared_ptr<Slot> slot;
			{
				std::scoped_lock lock(m_mutex);
				auto found = m_items.find(key);
				if(found == m_items.end()){
					if(m_items.size() >= m_limit){
						std::vector<std::uint64_t> ages;
						for(const auto& [at, item] : m_items) ages.push_back(item.used);
						std::nth_element(ages.begin(), ages.begin() + static_cast<std::ptrdiff_t>(ages.size() / 4), ages.end());
						const std::uint64_t old = ages[ages.size() / 4];
						std::erase_if(m_items, [&](const auto& item){ return item.second.used <= old; });
					}
					found = m_items.try_emplace(key, Item{std::make_shared<Slot>()}).first;
				}
				found->second.used = ++m_clock;
				slot = found->second.slot;
			}
			std::call_once(slot->once, [&]{ slot->value = make(); });
			return slot->value;
		}
	private:
		struct Slot { std::once_flag once; std::shared_ptr<const T> value; };
		struct Item { std::shared_ptr<Slot> slot; std::uint64_t used = 0; };
		std::size_t m_limit;
		mutable std::mutex m_mutex;
		mutable std::unordered_map<CubeKey, Item, CubeHash> m_items;
		mutable std::uint64_t m_clock = 0;
	};

	Rules m_rules;
	voxel::Terrain m_terrain;
	int m_siteReach = -1;                    // 地形をならす構造物が、何チャンク先まで届くか。無ければ -1
	Cache<std::vector<Site>> m_wantedSites{8192}, m_sites{1024};
	Cache<Columns> m_columns{4096};
	Cache<CaveColumns> m_caveColumns{2048};
	Cache<Aquifers> m_aquifers{2048};
	Cache<std::vector<OreBlob>> m_ores{2048};
	Cache<StrataColumns> m_strata{2048};
	Cache<Cube> m_bases{12000};
	Cache<ColumnPlan> m_plans{3000};
	Cache<Plan> m_cavePlans{12000};
	mutable std::shared_mutex m_changeMutex;
	Changes m_changes;
	Grown m_grown;
	std::map<CubeKey, int> m_changeTops;
	std::unordered_set<CubeKey, CubeHash> m_changeColumns;
	std::uint64_t m_changeCount = 0;
};

// ---- はじめから入っているアルゴリズム ----
inline Algorithms::Algorithms(){
	// 凍った地面の多角形の割れ目。base_radius ごとに 1 つ、割れ目に block が詰まる。
	m_terrain["ice_polygons"] = [](const TerrainContext& c, const Params& p){
		const BlockId block = c.rules.Find(p.Text("block", "ice"));
		const float radius = (std::max)(p.Number("base_radius", 6.0f), 2.0f), jitter = Saturate(0.45f + p.Number("radius_variation", 0.3f));
		const bool deep = p.Number("depth_scaling", 0.0f) > 0.5f;
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			if(!c.Here(x, z) || c.columns.At(x, z).slope > 0.5f) continue;
			const float px = static_cast<float>(c.chunkX * kChunk + x) / (radius * 2.0f), pz = static_cast<float>(c.chunkZ * kChunk + z) / (radius * 2.0f);
			float first = 9.0f, second = 9.0f;
			for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
				const std::int64_t ix = static_cast<std::int64_t>(std::floor(px)) + dx, iz = static_cast<std::int64_t>(std::floor(pz)) + dz;
				Random random(Hash(c.seed, ix, iz));
				const float ox = static_cast<float>(ix) + 0.5f + jitter * (random.Value() - 0.5f) - px, oz = static_cast<float>(iz) + 0.5f + jitter * (random.Value() - 0.5f) - pz;
				const float distance = std::sqrt(ox * ox + oz * oz);
				if(distance < first){ second = first; first = distance; } else second = (std::min)(second, distance);
			}
			const float edge = (second - first) * radius;
			if(edge > 1.3f) continue;
			const int depth = deep ? 1 + static_cast<int>((1.3f - edge) * 3.0f) : 1;
			for(int n = 0; n < depth; ++n) c.Put(x, c.columns.Skin(x, z) - n, z, block, Edit::Mode::Ground);
		}
	};
	// 地表の一部を別のブロックに替える。
	m_terrain["surface_patch"] = [](const TerrainContext& c, const Params& p){
		const BlockId block = c.rules.Find(p.Text("block"));
		const float scale = (std::max)(p.Number("scale", 18.0f), 2.0f), amount = p.Number("amount", 0.3f);
		const int depth = (std::max)(p.Int("depth", 1), 1);
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const int wx = c.chunkX * kChunk + x, wz = c.chunkZ * kChunk + z;
			if(!block || !c.Here(x, z) || c.columns.At(x, z).slope > 1.0f || 0.5f + 0.8f * Fbm(c.seed, wx / scale, wz / scale, 2) > amount) continue;
			for(int n = 0; n < depth; ++n) c.Put(x, c.columns.Skin(x, z) - n, z, block, Edit::Mode::Ground);
		}
	};
	// 色の違う地層の縞。blocks は「名前 名前 …」。
	m_terrain["strata"] = [](const TerrainContext& c, const Params& p){
		std::vector<BlockId> blocks;
		std::istringstream names(p.Text("blocks"));
		for(std::string name; names >> name;) if(const BlockId block = c.rules.Find(name)) blocks.push_back(block);
		if(blocks.empty()) return;
		const int depth = p.Int("depth", 24), skip = p.Int("skip", 0);
		const float bend = p.Number("bend", 3.0f);
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			if(!c.Here(x, z)) continue;
			const int top = c.columns.Top(x, z), shift = static_cast<int>(bend * Noise(c.seed, (c.chunkX * kChunk + x) / 90.0, (c.chunkZ * kChunk + z) / 90.0));
			const int cover = c.columns.At(x, z).slope > 0.9f ? 0 : skip;
			for(int y = c.columns.Skin(x, z) - cover; y > top - depth; --y){
				const std::uint64_t band = Hash(c.seed + 1, (y + shift) / 2, 0);
				c.Put(x, y, z, blocks[static_cast<std::size_t>(band % blocks.size())], Edit::Mode::Ground);
			}
		}
	};
	// 大きな岩。
	m_terrain["boulders"] = [](const TerrainContext& c, const Params& p){
		const BlockId block = c.rules.Find(p.Text("block", "stone")), moss = c.rules.Find(p.Text("moss"));
		if(!c.random.Chance(p.Number("chance", 0.1f))) return;
		const int x = c.random.Int(0, kChunk - 1), z = c.random.Int(0, kChunk - 1);
		if(!block || !c.Here(x, z) || c.columns.At(x, z).HasWater()) return;
		const float radius = c.random.Range(p.Number("min_radius", 1.5f), p.Number("max_radius", 3.5f)), flat = c.random.Range(0.6f, 1.0f);
		const float centre = static_cast<float>(c.columns.Top(x, z)) + radius * 0.15f;
		const int reach = static_cast<int>(radius * 1.3f) + 1;
		for(int dy = reach; dy >= -reach; --dy) for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx){
			const auto solid = [&](int h){
				const float bump = 1.0f + 0.32f * Noise(c.seed, (c.chunkX * kChunk + x + dx) / 2.7, (centre + static_cast<float>(h)) / 2.7, (c.chunkZ * kChunk + z + dz) / 2.7);
				const float ry = static_cast<float>(h) / flat;
				return static_cast<float>(dx * dx + dz * dz) + ry * ry < radius * radius * bump * bump;
			};
			if(solid(dy)) c.Put(x + dx, static_cast<int>(centre) + dy, z + dz, moss && !solid(dy + 1) && c.random.Chance(0.55f) ? moss : block);
		}
	};
	// 細くそびえる岩の柱。
	m_terrain["rock_spires"] = [](const TerrainContext& c, const Params& p){
		const BlockId block = c.rules.Find(p.Text("block", "stone"));
		if(!c.random.Chance(p.Number("chance", 0.08f))) return;
		const int x = c.random.Int(0, kChunk - 1), z = c.random.Int(0, kChunk - 1);
		if(!block || !c.Here(x, z) || c.columns.At(x, z).slope > 1.2f) return;
		const float height = c.random.Range(p.Number("min_height", 10.0f), p.Number("max_height", 34.0f)), radius = c.random.Range(2.0f, 2.0f + height * 0.11f);
		const int bottom = c.columns.Top(x, z) - 5, reach = static_cast<int>(radius * 1.4f) + 1;
		const float leanX = c.random.Range(-0.08f, 0.08f), leanZ = c.random.Range(-0.08f, 0.08f);
		for(int h = 0; h < static_cast<int>(height) + 5; ++h){
			const float t = static_cast<float>(h) / (height + 5.0f), wide = radius * (1.0f - 0.72f * std::pow(t, 1.4f));
			for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx){
				const float ox = static_cast<float>(dx) - leanX * static_cast<float>(h), oz = static_cast<float>(dz) - leanZ * static_cast<float>(h);
				const float bump = 1.0f + 0.35f * Noise(c.seed, (c.chunkX * kChunk + x + dx) / 4.0, (bottom + h) / 3.0, (c.chunkZ * kChunk + z + dz) / 4.0);
				if(ox * ox + oz * oz < wide * wide * bump * bump) c.Put(x + dx, bottom + h, z + dz, block);
			}
		}
	};

	// 中を空にする。minY..maxY の段で、四方を囲まれたブロックを空気に替える。
	m_shape["hollow"] = [](Shape& shape, const Params& p, const Rules&, Random&){
		const Shape old = shape;
		for(int y = (std::max)(p.Int("minY", 0), 0); y <= (std::min)(p.Int("maxY", shape.height - 1), shape.height - 1); ++y) for(int z = 0; z < shape.depth; ++z) for(int x = 0; x < shape.width; ++x){
			if(old.Filled(x, y, z) && old.Filled(x - 1, y, z) && old.Filled(x + 1, y, z) && old.Filled(x, y, z - 1) && old.Filled(x, y, z + 1)) shape.Set(x, y, z, kAir);
		}
	};
	// 張り出した所の下につららを下げる。
	m_shape["add_icicles"] = [](Shape& shape, const Params& p, const Rules& rules, Random& random){
		const BlockId block = rules.Find(p.Text("block", "ice"));
		if(!block) return;
		for(int n = p.Int("count", 3); n > 0; --n){
			if(!random.Chance(p.Number("randomChance", 1.0f))) continue;
			std::vector<std::array<int, 3>> places;
			for(int y = 1; y < shape.height; ++y) for(int z = 0; z < shape.depth; ++z) for(int x = 0; x < shape.width; ++x) if(shape.Filled(x, y, z) && shape.At(x, y - 1, z) == kKeep) places.push_back({x, y - 1, z});
			if(places.empty()) return;
			const auto at = places[static_cast<std::size_t>(random.Int(0, static_cast<int>(places.size()) - 1))];
			for(int length = random.Int(1, p.Int("length", 2)), y = at[1]; length > 0 && y >= 0 && shape.At(at[0], y, at[2]) == kKeep; --length, --y) shape.Set(at[0], y, at[2], block);
		}
	};
	// 古びさせる。上ほど崩れ、moss を渡すとところどころ替わる。
	m_shape["weather"] = [](Shape& shape, const Params& p, const Rules& rules, Random& random){
		const float chance = p.Number("chance", 0.15f), mossChance = p.Number("mossChance", 0.2f);
		const BlockId moss = rules.Find(p.Text("moss"));
		for(int y = 0; y < shape.height; ++y) for(int z = 0; z < shape.depth; ++z) for(int x = 0; x < shape.width; ++x){
			if(!shape.Filled(x, y, z)) continue;
			if(y > 0 && random.Chance(chance * 2.0f * static_cast<float>(y) / static_cast<float>(shape.height))) shape.Set(x, y, z, kKeep);
			else if(moss && random.Chance(mossChance)) shape.Set(x, y, z, {moss, shape.At(x, y, z).state});
		}
	};
}

} // namespace voxel
