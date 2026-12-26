// =======================================================================
//
// VoxelWorldSmokeTest.cpp
//
// ブロックの世界 (Engine/Voxel): 付属の決まりが読めること、生成が順番やスレッドによらないこと、
// 立方体の継ぎ目 (上下も) で光と面がつながること、置く・掘る・高空・奈落の扱い。
// スラブ・階段・水に浸かったブロック・テクスチャの接続: 面、光、視線、設置、保存、自然の斜面と岸辺。
//
// =======================================================================
// smoke: sources Source/GameApplication/Engine/Voxel/VoxelStreamer.cpp
// smoke: timeout 900
// smoke: memory 3072
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>

#include "Engine/Voxel/VoxelWeather.h"
#include "Engine/Voxel/VoxelSave.h"
#include "Engine/Voxel/VoxelStart.h"
#include "Engine/Voxel/VoxelStreamer.h"

using namespace voxel;

namespace {

std::atomic<int> g_failed = 0;                                // 重い調べ物は同時に走らせる

void Check(bool ok, const char* what){
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	std::fflush(stdout);
	g_failed += !ok;
}

std::string RulesPath(){
	std::filesystem::path root = std::filesystem::current_path();
	for(; !std::filesystem::exists(root / "Asset/Voxel/Default/World.yaml") && root.has_relative_path(); root = root.parent_path()){}
	return (root / "Asset/Voxel/Default/World.yaml").string();
}

bool Same(const Cube& a, const Cube& b){
	for(int y = 0; y < kChunk; ++y) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x) if(!a.CellAt(x, y, z).Same(b.CellAt(x, y, z))) return false;
	return true;
}
bool Same(const std::vector<Quad>& a, const std::vector<Quad>& b){
	return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Quad& p, const Quad& q){ return p.a == q.a && p.b == q.b && p.c == q.c; });
}

// 変更を入れた世界を、初めから作り直した時の面。
class Reference {
public:
	Reference(const Rules& rules, World::Changes changes) : m_world(rules), m_mesher(m_world.GetRules()){ m_world.SetChanges(std::move(changes)); }
	ChunkMesh Mesh(const CubeKey& key){
		Mesher::Neighbours cubes;
		for(int n = 0; n < 27; ++n) cubes[static_cast<std::size_t>(n)] = CubeAt({key.x + n % 3 - 1, key.y + n / 9 - 1, key.z + n / 3 % 3 - 1});
		if(m_mesher.Hidden(cubes)) return {};
		Mesher::Skies skies;
		for(int n = 0; n < 9; ++n){
			const int x = key.x + n % 3 - 1, z = key.z + n / 3 - 1;
			std::shared_ptr<const SkyColumn>& sky = m_skies[{x, 0, z}];
			if(!sky) sky = std::make_shared<SkyColumn>(MakeSkyColumn(m_world.GetRules(), m_world.Highest(x, z), [&](int cy){ return CubeAt({x, cy, z}); }));
			skies[static_cast<std::size_t>(n)] = sky;
		}
		return m_mesher.Build(cubes, skies, key.y);
	}
private:
	std::shared_ptr<const Cube> CubeAt(const CubeKey& key){
		std::shared_ptr<const Cube>& cube = m_cubes[key];
		if(!cube) cube = m_world.MakeCube(key.x, key.y, key.z);
		return cube;
	}
	World m_world;
	Mesher m_mesher;
	std::map<CubeKey, std::shared_ptr<const Cube>> m_cubes;
	std::map<CubeKey, std::shared_ptr<const SkyColumn>> m_skies;
};

using Meshes = std::map<CubeKey, std::shared_ptr<const ChunkMesh>>;

void Receive(Streamer& streamer, Meshes& meshes, std::set<ColumnKey>& ready){
	streamer.Wait(false);
	StreamResults results = streamer.Take();
	for(const CubeKey& key : results.removed) meshes.erase(key);
	for(const ColumnKey& key : results.removedColumns) ready.erase(key);
	for(const CubeResult& result : results.cubes) if(result.mesh) meshes[result.key] = result.mesh; else ready.insert({result.key.x, result.key.z});
}

int Different(const Rules& rules, const Streamer& streamer, const Meshes& meshes){
	Reference reference(rules, streamer.GetWorld().AllChanges());
	int wrong = 0;
	for(const auto& [key, mesh] : meshes){
		const ChunkMesh want = reference.Mesh(key);
		if(Same(want.opaque, mesh->opaque) && Same(want.dark, mesh->dark) && Same(want.leaves, mesh->leaves) && Same(want.cards, mesh->cards) && Same(want.water, mesh->water)) continue;
		if(!wrong++) std::printf("     first difference at cube %d %d %d\n", key.x, key.y, key.z);
	}
	return wrong;
}

// ---- 形・液体・接続 ----

bool Same(const World::Changes& a, const World::Changes& b){
	return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& p, const auto& q){
		return p.first == q.first && std::equal(p.second.begin(), p.second.end(), q.second.begin(), q.second.end(), [](const auto& c, const auto& d){ return c.first == d.first && c.second.Same(d.second); });
	});
}

// 手で並べた小さな場所。真ん中の立方体が (0, 0, 0)。
struct Yard {
	std::array<std::shared_ptr<Cube>, 27> cubes;
	Yard(){ for(auto& cube : cubes) cube = std::make_shared<Cube>(); }
	static std::size_t Index(int x, int y, int z){ return static_cast<std::size_t>(((CubeOf(y) + 1) * 3 + CubeOf(z) + 1) * 3 + CubeOf(x) + 1); }
	void Set(int x, int y, int z, const Cell& cell){ cubes[Index(x, y, z)]->Set(x & 15, y & 15, z & 15, cell); }
	Cell At(int x, int y, int z) const { return cubes[Index(x, y, z)]->CellAt(x & 15, y & 15, z & 15); }
	ChunkMesh Mesh(const Rules& rules) const {
		Mesher mesher(rules);
		Mesher::Neighbours around;
		std::copy(cubes.begin(), cubes.end(), around.begin());
		Mesher::Skies skies;
		for(int n = 0; n < 9; ++n) skies[static_cast<std::size_t>(n)] = std::make_shared<SkyColumn>(MakeSkyColumn(rules, 2 * kChunk, [&](int cy) -> std::shared_ptr<const Cube> {
			return cy < -1 ? std::make_shared<Cube>(rules.bedrock) : cubes[static_cast<std::size_t>((cy + 1) * 9 + n)];
		}));
		return mesher.Build(around, skies, 0);
	}
};

// 面を半マスの区画に分けて数える。{面の向き, 半マス単位の位置}
using Patches = std::map<std::array<int, 4>, int>;
void Count(Patches& patches, const Rules& rules, const std::vector<Quad>& quads){
	for(const Quad& quad : quads){
		const int face = quad.a >> 20 & 7, axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
		const Connection::Type type = rules.Of(static_cast<BlockId>(quad.b & 255)).connect.type;
		const bool single = type == Connection::Type::Column || type == Connection::Type::Frame;
		int p[3] = {static_cast<int>(quad.a & 31) * 2, static_cast<int>(quad.a >> 5 & 1023) * 2, static_cast<int>(quad.a >> 15 & 31) * 2};
		p[axis] += quad.b & kQuadMiddle ? 1 : face % 2 ? 0 : 2;
		p[u] += quad.b & kQuadHalfU ? 1 : 0;
		p[v] += quad.b & kQuadHalfV ? 1 : 0;
		const int w = (single ? 1 : static_cast<int>(quad.a >> 23 & 15) + 1) * 2 - (quad.b & kQuadThinU ? 1 : 0), h = (single ? 1 : static_cast<int>(quad.a >> 27 & 15) + 1) * 2 - (quad.b & kQuadThinV ? 1 : 0);
		for(int j = 0; j < h; ++j) for(int i = 0; i < w; ++i){
			std::array<int, 4> at{face, p[0], p[1], p[2]};
			at[static_cast<std::size_t>(u + 1)] += i;
			at[static_cast<std::size_t>(v + 1)] += j;
			++patches[at];
		}
	}
}
// 真ん中の立方体にある、本当に外から見える半マスの面の全部。
Patches Exposed(const Rules& rules, const Yard& yard){
	const auto solid = [&](int x, int y, int z){      // 半マス単位
		const Cell cell = yard.At(x >> 1, y >> 1, z >> 1);
		return rules.Of(cell.block).Opaque() && (Octants(cell.state) >> ((x & 1) + (z & 1) * 2 + (y & 1) * 4) & 1);
	};
	Patches patches;
	constexpr int kStep[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	for(int y = 0; y < 32; ++y) for(int z = 0; z < 32; ++z) for(int x = 0; x < 32; ++x) if(solid(x, y, z)) for(int face = 0; face < 6; ++face){
		if(solid(x + kStep[face][0], y + kStep[face][1], z + kStep[face][2])) continue;
		std::array<int, 4> at{face, x, y, z};
		at[static_cast<std::size_t>(face / 2 + 1)] += face % 2 ? 0 : 1;
		++patches[at];
	}
	return patches;
}

void TestForms(const Rules& rules){
	const BlockId stone = rules.Find("stone"), water = rules.Find("water"), planks = rules.Find("planks"), brick = rules.Find("framed_brick"), seaweed = rules.Find("seaweed"), grass = rules.Find("grass"), vine = rules.Find("vine");
	const State east = MakeStairs({Facing::East});
	Check(Octants(kSlab) == 0x0f && Octants(kTopSlab) == 0xf0 && Octants(east) == 0xaf && Octants(MakeStairs({Facing::East, true})) == 0xfa, "slabs and stairs cover the right halves");
	{
		bool turned = true;
		for(int form = 0; form < kForms; ++form) turned &= TurnState(TurnState(static_cast<State>(form), 1), 3) == form && std::popcount(Octants(TurnState(static_cast<State>(form), 1))) == std::popcount(Octants(static_cast<State>(form)));
		Check(turned && StairsOf(TurnState(east, 1)).facing == Facing::North, "forms turn with a structure");
	}

	// でたらめに並べた形の面を、1 区画ずつ数えた物と比べる。余分な面も、足りない面も、重なりも無いこと。
	{
		Random random(7);
		bool same = true, dark = false;
		for(int round = 0; round < 6 && same; ++round){
			Yard yard;
			const float fill = 0.15f + 0.15f * static_cast<float>(round);
			for(int y = -2; y < 18; ++y) for(int z = -2; z < 18; ++z) for(int x = -2; x < 18; ++x){
				if(random.Value() > fill) continue;
				const BlockId block = random.Value() < 0.3f ? brick : random.Value() < 0.5f ? planks : random.Value() < 0.5f ? grass : stone;
				yard.Set(x, y, z, rules.Soak({block, random.Value() < 0.4f ? State{0} : static_cast<State>(random.Value() * 42.99f)}, random.Value() < 0.3f ? Cell{water} : Cell{}));
			}
			const ChunkMesh mesh = yard.Mesh(rules);
			Patches found;
			Count(found, rules, mesh.opaque);
			Count(found, rules, mesh.dark);
			dark |= !mesh.dark.empty();
			same = found == Exposed(rules, yard);
			if(!same){
				int extra = 0, less = 0;
				const Patches want = Exposed(rules, yard);
				const auto show = [&](const char* what, const std::array<int, 4>& at, int& count){ if(!count++) std::printf("     %s: face %d at %d %d %d (half blocks), round %d\n", what, at[0], at[1], at[2], at[3], round); };
				for(const auto& [at, count] : found) if(const auto it = want.find(at); it == want.end() || it->second != count) show("extra", at, extra);
				for(const auto& [at, count] : want) if(!found.contains(at)) show("missing", at, less);
				std::printf("     %d extra, %d missing of %d\n", extra, less, static_cast<int>(want.size()));
			}
		}
		Check(same && dark, "random slabs and stairs show every uncovered half face exactly once");
	}
	// 水面は、水と、浸かったスラブで続く。スラブと水の間に面は無い。
	{
		Yard yard;
		for(int z = -4; z < 20; ++z) for(int x = -4; x < 20; ++x){ yard.Set(x, 3, z, stone); yard.Set(x, 4, z, x < 8 ? Cell{water} : rules.Soak({stone, kSlab}, water)); }
		const ChunkMesh mesh = yard.Mesh(rules);
		Patches surface;
		Count(surface, rules, mesh.water);
		Check(surface.size() == 32 * 32 && std::all_of(surface.begin(), surface.end(), [](const auto& item){ return item.first[0] == 2 && item.second == 1; }), "the water surface runs on over a filled slab without a wall between them");
	}
	// 段差のある水面: 高い側の側面は、低い側の水面 (マスの上端より少し下) まで延びる。底の岩に面する側面は延びない。
	{
		Yard yard;
		for(int z = -4; z < 20; ++z) for(int x = -4; x < 20; ++x){
			yard.Set(x, 3, z, stone);
			if(x < 12) yard.Set(x, 4, z, x < 8 && z >= 8 ? rules.Soak({stone, kSlab}, water) : Cell{water}); else yard.Set(x, 4, z, stone);
			if(x < 8 || x >= 12) yard.Set(x, 5, z, water);
		}
		int long_ = 0, short_ = 0;
		for(const Quad& quad : yard.Mesh(rules).water) if((quad.a >> 20 & 7) / 2 == 0){
			const int width = static_cast<int>(quad.a >> 23 & 15) + 1;
			(quad.a >> 31 ? long_ : short_) += width;
		}
		Check(long_ == 32 && short_ == 0, "the side of a higher water level reaches down to the lower one");
	}
	// 光: スラブの上の隙間は明るいまま、下には日が差さない。
	{
		std::uint8_t inside = 0;
		Check(SkyThrough(15, rules, {stone, kSlab}, inside) == 0 && inside == 15 && SkyThrough(15, rules, {stone, kTopSlab}, inside) == 0 && inside == 0, "daylight reaches the open half of a slab and stops there");
	}
	// 接続: 海草の根元・途中・先は、立方体の境目をまたいでも正しい。
	{
		Yard yard;
		for(int y = 13; y < 19; ++y) yard.Set(5, y, 5, rules.Soak(seaweed, water));
		yard.Set(9, 4, 9, seaweed);
		const ChunkMesh mesh = yard.Mesh(rules);
		std::map<int, std::pair<int, int>> parts;
		for(const Quad& quad : mesh.cards) if((quad.b >> 24 & 3) == static_cast<std::uint32_t>(QuadKind::Plant)) parts[static_cast<int>(quad.a >> 5 & 1023)] = {static_cast<int>(quad.a >> 23 & 15), static_cast<int>(quad.a >> 27 & 15)};
		Check(parts.size() == 4 && parts[13] == std::pair{1, 8 | 2} && parts[14] == std::pair{2, 8 | 3} && parts[15] == std::pair{3, 8 | 3} && parts[4] == std::pair{0, 0}, "stacked plants know their place in the stack across cubes");
	}
	// 水面を越える草は、越えた後の段がどれも同じ所で揺れを引き継ぐ。垂れる物は上から数える。
	{
		const auto media = [&](Cell wet, BlockId dry, bool wetTop){
			Yard yard;
			for(int y = 5; y < 11; ++y) yard.Set(5, y, 5, (y < 8) != wetTop ? wet : Cell{dry});
			std::map<int, std::uint32_t> parts;
			for(const Quad& quad : yard.Mesh(rules).cards) if((quad.b >> 24 & 3) == static_cast<std::uint32_t>(QuadKind::Plant)) parts[static_cast<int>(quad.a >> 5 & 1023)] = quad.b >> 8 & 255;
			return parts;
		};
		const auto up = media(rules.Soak(seaweed, water), seaweed, false), down = media(rules.Soak(vine, water), vine, false);
		Check(up == std::map<int, std::uint32_t>{{5, 16}, {6, 16}, {7, 16}, {8, 16 | 3}, {9, 16 | 3}, {10, 16 | 3}}, "plants that leave the water carry their sway on from the surface");
		Check(down == std::map<int, std::uint32_t>{{10, 0}, {9, 0}, {8, 0}, {7, 3}, {6, 3}, {5, 3}}, "plants that hang into the water carry their sway on from the surface");
	}
	// 隣へはみ出す縁: 順の高い方から低い方へだけ、同じ高さの隣へ。
	{
		const BlockId grass = rules.Find("grass"), stone_ = rules.Find("stone"), dirt = rules.Find("dirt");
		const auto spills = [&](std::initializer_list<std::pair<std::array<int, 3>, BlockId>> cells){
			Yard yard;
			for(const auto& [at, id] : cells) yard.Set(at[0], at[1], at[2], id);
			int count = 0;
			for(const Quad& quad : yard.Mesh(rules).leaves) count += (quad.b >> 24 & 3) == static_cast<std::uint32_t>(QuadKind::Plant) && (quad.a >> 20 & 7) == 2;
			return count;
		};
		Check(rules.Of(grass).spill.rank > rules.Of(dirt).spill.rank, "grass spills over dirt");
		Check(spills({{{5, 5, 5}, grass}, {{6, 5, 5}, stone_}}) == 1 && spills({{{5, 5, 5}, grass}, {{6, 5, 5}, dirt}}) == 1, "a higher block spills onto its neighbour once");
		Check(spills({{{5, 5, 5}, grass}, {{6, 5, 5}, grass}}) == 0 && spills({{{5, 5, 5}, stone_}, {{6, 5, 5}, stone_}}) == 0, "equal blocks do not spill");
		Check(spills({{{5, 6, 5}, grass}, {{6, 5, 5}, stone_}}) == 0, "blocks on another height do not spill");
	}
	// 接続: 3 × 3 の枠付きレンガの上面。真ん中は周り全部、角は 2 辺と 1 つの角。
	{
		Yard yard;
		for(int z = -1; z <= 1; ++z) for(int x = -1; x <= 1; ++x) yard.Set(x, 5, z, brick);
		const ChunkMesh mesh = yard.Mesh(rules);
		std::map<std::pair<int, int>, int> tops;
		for(const Quad& quad : mesh.opaque) if((quad.a >> 20 & 7) == 2) tops[{static_cast<int>(quad.a & 31), static_cast<int>(quad.a >> 15 & 31)}] = static_cast<int>(quad.a >> 23 & 255);
		// bit 0..3 = -x +x -z +z、4..7 = 角 (-- +- -+ ++)
		Check(tops.size() == 4 && tops[{0, 0}] == 255 && tops[{1, 1}] == (1 | 4 | 16) && tops[{1, 0}] == (1 | 4 | 8 | 16 | 64), "framed blocks see the same neighbours across cubes");
	}
	// 接続: 1 段下が草なら、横の面も草になる。
	{
		Yard yard;
		for(int x = 0; x < 8; ++x) for(int z = 0; z < 4; ++z) for(int y = 0; y < (x < 4 ? 5 : 4); ++y) yard.Set(x, y, z, y == (x < 4 ? 4 : 3) ? grass : rules.Find("dirt"));
		const ChunkMesh mesh = yard.Mesh(rules);
		bool step = false, cliff = true;
		for(const Quad& quad : mesh.opaque) if((quad.b & 255) == grass && (quad.a >> 20 & 7) < 2) ((quad.a >> 20 & 7) == 0 && (quad.a & 31) == 3 ? step : cliff) = quad.a >> 31;
		Check(step && !cliff, "grass covers the side of a step but not of a cliff");
	}
}

void TestAim(const Rules& rules){
	const BlockId stone = rules.Find("stone"), planks = rules.Find("planks"), water = rules.Find("water");
	Yard yard;
	const auto at = [&](int x, int y, int z) -> std::optional<Cell> { return x < -16 || y < -16 || z < -16 || x > 31 || y > 31 || z > 31 ? std::nullopt : std::optional(yard.At(x, y, z)); };
	const auto close = [](float a, float b){ return std::abs(a - b) < 1.0e-4f; };
	yard.Set(3, 3, 3, {stone, kSlab});
	yard.Set(5, 3, 3, stone);
	const auto down = CastRay(rules, {3.4f, 8.0f, 3.4f}, {0, -1, 0}, 20.0f, at), over = CastRay(rules, {0.5f, 3.75f, 3.5f}, {1, 0, 0}, 20.0f, at), side = CastRay(rules, {0.5f, 3.25f, 3.5f}, {1, 0, 0}, 20.0f, at);
	Check(down && close(down->distance, 4.5f) && down->normal[1] == 1 && down->cell == std::array{3, 3, 3}, "a ray from above stops at half height on a slab");
	Check(over && over->cell == std::array{5, 3, 3} && side && side->cell == std::array{3, 3, 3} && close(side->distance, 2.5f), "a ray passes over a slab and hits its side");
	const auto twice = Aim(rules, *down, stone, Build::Slab, 1, 0, at), other = Aim(rules, *down, planks, Build::Slab, 1, 0, at);
	Check(twice && twice->cell == std::array{3, 3, 3} && twice->block.Same(stone) && other && other->cell == std::array{3, 4, 3} && FormOf(other->block.state) == kSlab, "two slabs of one block make a full block");
	const auto high = CastRay(rules, {0.5f, 3.75f, 3.5f}, {1, 0, 0}, 20.0f, at);
	const auto upper = Aim(rules, *high, planks, Build::Slab, 1, 0, at), stairs = Aim(rules, *high, planks, Build::Stairs, -0.2f, 0.9f, at);
	Check(upper && upper->cell == std::array{4, 3, 3} && FormOf(upper->block.state) == kTopSlab && stairs && FormOf(stairs->block.state) == MakeStairs({Facing::North, true}), "the height of the hit and the view direction choose the form");
	yard.Set(4, 3, 3, water);
	const auto wet = Aim(rules, *high, planks, Build::Stairs, 1, 0, at);
	Check(wet && rules.LiquidIn(wet->block) == water && IsStairs(wet->block.state) && rules.LiquidIn(Aim(rules, *high, planks, Build::Block, 1, 0, at)->block) == kAir, "stairs placed into water are filled, full blocks are not");
	const Cell filled{stone, WithLiquid(kSlab, rules.LiquidIndex(water))};
	Check(LiquidAt(rules, filled, {}, 0.5f, 0.7f, 0.5f) == water && LiquidAt(rules, filled, {}, 0.5f, 0.3f, 0.5f) == kAir && LiquidAt(rules, filled, {}, 0.5f, 0.95f, 0.5f) == kAir && LiquidAt(rules, filled, water, 0.5f, 0.95f, 0.5f) == water, "a point above a filled slab is under water");
	Check(rules.Drained(filled).Same(water) && rules.Drained({stone, kSlab}).Same(kAir), "breaking a filled block leaves its water");
	// 向かい合わない階段が隣り合うと、角になる。
	const auto beside = [&](int bx, int bz, Facing facing){ return [=](int dx, int dz){ return dx == bx && dz == bz ? Cell{1, MakeStairs({facing})} : Cell{}; }; };
	Check(StairsOf(SettleStairs(MakeStairs({Facing::East}), beside(1, 0, Facing::North))).corner == Corner::OuterA && StairsOf(SettleStairs(MakeStairs({Facing::East}), beside(-1, 0, Facing::South))).corner == Corner::InnerB
		&& StairsOf(SettleStairs(MakeStairs({Facing::East}), beside(1, 0, Facing::East))).corner == Corner::Straight, "neighbouring stairs settle into corners");
}

void TestSave(const Rules& rules){
	const BlockId stone = rules.Find("stone"), planks = rules.Find("planks");
	World::Changes changes;
	changes[{-3, 7, 2}] = {{0, stone}, {17, {planks, kSlab}}, {4095, {stone, WithLiquid(MakeStairs({Facing::South, true}), 1)}}};
	changes[{100000, -9, -100000}] = {{5, kAir}};
	const std::string data = EncodeChanges(rules, changes);
	Check(Same(DecodeChanges(rules, data).changes, changes), "forms and liquids survive saving");
	World::Changes plain = changes;
	for(auto& [key, cells] : plain) for(auto& [index, cell] : cells) cell.state = 0;
	const SavedChanges old = DecodeChanges(rules, EncodeChanges(rules, changes, 1));
	Check(old.error.empty() && Same(old.changes, plain), "saves from before forms existed still load");
	Rules other = rules;
	std::swap(other.blocks[stone], other.blocks[planks]);
	other.blockIds["stone"] = planks;
	other.blockIds["planks"] = stone;
	Check(DecodeChanges(other, data).changes[{-3, 7, 2}][0].block == planks, "blocks are remembered by name");
	other.blockIds.erase("planks");
	const SavedChanges lost = DecodeChanges(other, data);
	Check(lost.missing == std::vector<std::string>{"planks"} && lost.changes.at({-3, 7, 2}).size() == 2, "a block that no longer exists is reported and skipped");
	bool refused = !DecodeChanges(rules, "hello").error.empty();
	for(std::size_t size = 0; size < data.size(); size += 7) refused &= !DecodeChanges(rules, std::string_view(data).substr(0, size)).error.empty();
	other = rules;
	other.terrain.seed = 99;
	Check(refused && !DecodeChanges(other, data).error.empty(), "damaged saves and saves of another world are refused");
}

// 自然の斜面と岸辺のスラブ。cx, cz から 6 × 6 列。
// 種から世界を始める。どの種でも、乾いた平らな陸に、頭の上を空けて立てる。
void TestStart(const Rules& rules){
	Check(SeedOf("12345") == 12345 && SeedOf(" -7 ") == -7 && SeedOf("0") != 0 && SeedOf("") != 0, "a number is used as the seed itself");
	Check(SeedOf("hello") == SeedOf("hello") && SeedOf("hello") != SeedOf("Hello") && SeedOf("99999999999") != SeedOf("99999999998"), "any other text always gives the same seed");
	std::vector<std::future<bool>> found;
	for(const char* text : {"1", "2", "hello", "-300", "GameEngine", "777777"}) found.push_back(std::async(std::launch::async, [&rules, seed = SeedOf(text)]{
		Rules own = rules;
		own.terrain.seed = static_cast<std::uint32_t>(seed);
		const World world(own);
		const auto began = std::chrono::steady_clock::now();
		const StartPlace place = FindStart(world, 0, 0);
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
		const auto cell = [&](int y){ return world.MakeCube(CubeOf(place.x), CubeOf(y), CubeOf(place.z))->CellAt(place.x & 15, y & 15, place.z & 15); };
		const int feet = static_cast<int>(std::ceil(place.y));
		const std::string biome = own.biomes[static_cast<std::size_t>(world.ColumnsAt(CubeOf(place.x), CubeOf(place.z))->BiomeAt(place.x & 15, place.z & 15))].name;
		std::printf("     seed %d starts at %d %.1f %d in %s (%.2f s)\n", seed, place.x, place.y, place.z, biome.c_str(), seconds);
		return place.land && place.y > own.terrain.seaLevel && own.Of(cell(feet - 1).block).Solid() && !own.Of(cell(feet).block).Solid() && !own.Of(cell(feet + 1).block).Solid() && cell(feet).block != own.Find("water");
	}));
	bool all = true;
	for(auto& each : found) all &= each.get();
	Check(all, "every seed has a dry open place to start from");
}

void TestSlabs(const Rules& rules, int cx, int cz, const char* where){
	const World world(rules);
	Rules without = rules;
	without.slabs.amount = 0.0f;
	const World bare(without);
	constexpr int wide = 6 * kChunk;
	std::map<CubeKey, std::shared_ptr<const Cube>> cubes;
	const auto cell = [&](int x, int y, int z){
		const CubeKey key{CubeOf(x), CubeOf(y), CubeOf(z)};
		auto& cube = cubes[key];
		if(!cube) cube = world.MakeCube(key.x, key.y, key.z);
		return cube->CellAt(x & 15, y & 15, z & 15);
	};
	int slabs = 0, filled = 0, floating = 0, pockets = 0, crowded = 0, unmatched = 0, border = 0, ground = 0, walls = 0;
	for(int z = 0; z < wide; ++z) for(int x = 0; x < wide; ++x){
		const int wx = cx * kChunk + x, wz = cz * kChunk + z;
		const std::shared_ptr<const Columns> columns = world.ColumnsAt(CubeOf(wx), CubeOf(wz));
		const int top = columns->Top(wx & 15, wz & 15);
		ground += bare.ColumnsAt(CubeOf(wx), CubeOf(wz))->SlabAt(wx & 15, wz & 15) != Columns::Slab::None || top != bare.ColumnsAt(CubeOf(wx), CubeOf(wz))->Top(wx & 15, wz & 15);
		// 水面の横に、それより低い乾いた地面が無いこと。
		if(const int water = columns->Water(wx & 15, wz & 15); water > top) for(const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}){
			const std::shared_ptr<const Columns> next = world.ColumnsAt(CubeOf(wx + dx), CubeOf(wz + dz));
			walls += (std::max)(next->Water((wx + dx) & 15, (wz + dz) & 15), next->Top((wx + dx) & 15, (wz + dz) & 15)) < water;
		}
		if(columns->SlabAt(wx & 15, wz & 15) == Columns::Slab::None) continue;
		const Cell at = cell(wx, top, wz);
		if(FormOf(at.state) != kSlab) continue;                // 木や構造物の下では取り除かれる
		++slabs;
		const bool wet = rules.LiquidIn(at) != kAir;
		filled += wet;
		border += (wx & 15) == 0 || (wx & 15) == 15 || (wz & 15) == 0 || (wz & 15) == 15;
		floating += !rules.Opaque(cell(wx, top - 1, wz));
		const Cell above = cell(wx, top + 1, wz);
		crowded += rules.Of(above.block).Opaque();
		bool higher = false;
		for(const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}){
			const Cell next = cell(wx + dx, top, wz + dz);
			pockets += !wet && rules.LiquidIn(next) != kAir;
			higher |= rules.Of(next.block).Solid();
		}
		unmatched += !higher;
	}
	std::printf("     %s: %d slabs, %d filled, %d on cube borders; %d floating, %d crowded, %d without a step, %d open water sides\n", where, slabs, filled, border, floating, crowded, unmatched, walls);
	Check(slabs > 100 && border > slabs / 8, "natural slopes get slabs, also along cube borders");
	Check(floating == 0 && crowded <= slabs / 200 && unmatched <= slabs / 50, "natural slabs lie on the ground beside a step, and only overhanging boulders cover them");
	Check(pockets == 0, "no dry slab stands beside water");
	Check(walls == 0, "no water stands higher than the ground beside it");
	Check(ground == 0, "slabs do not move the ground and can be turned off");
}

// 構造物と地形の合わせ方。すべてのバイオームに 1 種類だけを 48 m おきに置いて、敷地と周りを調べる。
void TestGround(const Rules& rules){
	const Placement* tower = nullptr;
	for(const Biome& biome : rules.biomes) for(const Placement& placement : biome.structures) if(rules.patterns[static_cast<std::size_t>(placement.pattern)].name == "ruined_tower") tower = &placement;
	Check(tower && tower->ground.fit == Ground::Fit::Blend && std::count(tower->ground.pad.begin(), tower->ground.pad.end(), std::uint8_t{1}) == 45, "a structure reads its ground options and its area");
	if(!tower) return;
	constexpr int px = -110, pz = 75, wide = 9;                 // slope と同じ斜面
	Rules bare = rules;
	for(Biome& biome : bare.biomes){ biome.structures.clear(); biome.trees.clear(); biome.decorations.clear(); biome.plants.clear(); biome.algorithms.clear(); }
	const World nature(bare);
	const char* names[] = {"none", "cut", "raise", "blend", "follow", "stilts"};
	std::vector<std::future<void>> fits;
	for(int fit = 0; fit < 6; ++fit) fits.push_back(std::async(std::launch::async, [&, fit]{
		Rules changed = bare;
		// 台座のブロックは、世界のほかの所に無い物にする。形は崩さない。
		const BlockId mark = rules.Find("brick"), foot = rules.Find("framed_brick");
		Pattern& pattern = changed.patterns[static_cast<std::size_t>(tower->pattern)];
		pattern.algorithms.clear();
		pattern.sink = 0;                                      // 埋めないので、合わせなければ下が空く
		for(Cell& cell : pattern.cells) if(cell.block != kKeep && cell.block != kAir) cell.block = mark;
		for(Biome& biome : changed.biomes){
			biome.structures = {*tower};
			biome.structures[0].params.values = {{"spacing", "48"}, {"chance", "1"}};
			Ground& ground = biome.structures[0].ground;
			ground.fit = static_cast<Ground::Fit>(fit);
			ground.level = Ground::Level::Auto;
			ground.footing = foot;
			ground.blend = 8;
		}
		const World world(changed), again(changed);
		std::map<CubeKey, std::shared_ptr<const Cube>> cubes;
		const auto cell = [&](int x, int y, int z){
			auto& cube = cubes[{CubeOf(x), CubeOf(y), CubeOf(z)}];
			if(!cube) cube = world.MakeCube(CubeOf(x), CubeOf(y), CubeOf(z));
			return cube->CellAt(x & 15, y & 15, z & 15);
		};
		int moved = 0, lowered = 0, raised = 0, steep = 0, slabs = 0, sites = 0, uneven = 0, gaps = 0, buried = 0, seams = 0, columnsOf = 0;
		for(int cz = pz; cz < pz + wide; ++cz) for(int cx = px; cx < px + wide; ++cx){
			const std::shared_ptr<const Columns> here = world.ColumnsAt(cx, cz), old = nature.ColumnsAt(cx, cz), east = world.ColumnsAt(cx + 1, cz), south = world.ColumnsAt(cx, cz + 1);
			for(int n = 0; n < kChunk; ++n) seams += here->At(kChunk, n).height != east->At(0, n).height || here->At(n, kChunk).height != south->At(n, 0).height || here->At(kChunk, n).slope != east->At(0, n).slope;
			for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
				const float a = here->At(x, z).height, b = old->At(x, z).height;
				moved += a != b; lowered += here->Top(x, z) < old->Top(x, z); raised += here->Top(x, z) > old->Top(x, z);
				if(!here->site[static_cast<std::size_t>(z * kChunk + x)] && a != b){
					const float dx = here->At(x + 1, z).height - a, dz = here->At(x, z + 1).height - a;
					const float ox = old->At(x + 1, z).height - b, oz = old->At(x, z + 1).height - b;
					steep += (std::max)(std::abs(dx), std::abs(dz)) > (std::max)(std::abs(ox), std::abs(oz)) + 1.6f;
					slabs += here->SlabAt(x, z) != Columns::Slab::None;
				}
				if(here->site[static_cast<std::size_t>(z * kChunk + x)]) for(const auto& [dx, dz] : {std::pair{1, 0}, {0, 1}}) if(x + dx < kChunk && z + dz < kChunk && here->site[static_cast<std::size_t>((z + dz) * kChunk + x + dx)]) uneven += here->Top(x, z) != here->Top(x + dx, z + dz);
				// 構造物の一番下と、その下の地面。
				const int wx = cx * kChunk + x, wz = cz * kChunk + z, top = here->Top(x, z);
				int lowest = INT_MAX;
				for(int y = top - 12; y < top + 14; ++y) if(cell(wx, y, wz).block == mark){ lowest = y; break; }
				if(lowest == INT_MAX) continue;
				++columnsOf;
				if(cell(wx, lowest - 1, wz) == kAir) ++gaps;
				buried += lowest + 8 < top;
			}
			sites += static_cast<int>(world.SitesFor(cx, cz));
		}
		bool same = true;
		for(auto it = cubes.rbegin(); it != cubes.rend() && same; ++it) if(it->first.x % 3 == 0) same = Same(*it->second, *again.MakeCube(it->first.x, it->first.y, it->first.z));
		std::printf("     ground %s: %d sites, %d columns of structures, %d moved (%d down, %d up), %d uneven, %d gaps under, %d buried, %d steep edges, %d slabs in the skirt, %d seams\n", names[fit], sites, columnsOf, moved, lowered, raised, uneven, gaps, buried, steep, slabs, seams);
		const std::string name = std::string("ground ") + names[fit] + ": ";
		const bool shapes = fit >= 1 && fit <= 3;
		Check(columnsOf > 60 && (sites > 2) == shapes && (moved > 0) == shapes, (name + "structures appear, and only cut, raise and blend move the land").c_str());
		Check(seams == 0 && same, (name + "no seams, and the same in any order").c_str());
		if(fit == 1) Check(raised == 0 && lowered > 50, "cut only takes land away");
		if(fit == 2) Check(lowered == 0 && raised > 50, "raise only adds land");
		if(fit == 3) Check(raised > 20 && lowered > 50 && slabs > 20 && steep == 0, "blend does both, and its skirt is smooth and gets slabs");
		if(shapes) Check(uneven == 0 && buried == 0, (name + "the site is level").c_str());
		if(fit == 0) Check(gaps > 0, "without fitting, the same structures do hang in the air");
		if(fit) Check(gaps == 0, (name + "nothing hangs in the air").c_str());
		if(fit == 5){
			// 立石: ブロックの無い列の草は、そのまま残る。
			Rules ring = bare;
			for(Biome& biome : ring.biomes) for(const Biome& from : rules.biomes) for(const Placement& placement : from.structures) if(biome.structures.empty() && rules.patterns[static_cast<std::size_t>(placement.pattern)].name == "stone_circle"){ biome.structures = {placement}; biome.structures[0].params.values = {{"spacing", "32"}, {"chance", "1"}}; }
			const World stones(ring);
			int missing = 0, stone = 0;
			for(int cz = pz; cz < pz + 6; ++cz) for(int cx = px; cx < px + 6; ++cx){
				const std::shared_ptr<const Columns> here = stones.ColumnsAt(cx, cz);
				for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
					const int top = here->Top(x, z);
					const auto at = [&](const World& of, int y){ return of.MakeCube(cx, CubeOf(y), cz)->CellAt(x, y & 15, z); };
					if(here->SlabAt(x, z) == Columns::Slab::None) continue;
					const Cell now = at(stones, top), then = at(nature, top);
					stone += !now.Same(then) && now != kAir;
					missing += then != kAir && now == kAir;
				}
			}
			std::printf("     stone circles: %d slabs gave way to stones, %d missing\n", stone, missing);
			Check(stone > 0 && missing == 0, "only the slabs under a structure are cleared");
		}
		if(fit == 3) TestSlabs(changed, -156, 82, "shore with levelled sites");
	}));
	for(std::future<void>& each : fits) each.get();
	// 書き間違いは、読み込みで知らせる。
	{
		const std::filesystem::path root = std::filesystem::path(RulesPath()).parent_path().parent_path().parent_path().parent_path();
		const Rules broken = RulesLoader::Load(RulesPath(), [&](const std::string& name, std::string& text){
			std::ifstream file(root / name, std::ios::binary);
			if(!file) return false;
			text.assign(std::istreambuf_iterator<char>(file), {});
			if(name.ends_with("Structures.yaml")) text += "\n  - name: wrong\n    block: stone\n    ground: {fit: melt, area: heart, margn: 2, footing: water}\n";
			return true;
		});
		int told = 0;
		for(const std::string& error : broken.errors) std::printf("     %s\n", error.c_str());
		for(const std::string& error : broken.errors) for(const char* word : {"'melt'", "'heart'", "'margn'", "footing must"}) told += error.find(word) != std::string::npos;
		Check(told == 4 && broken.errors.size() == 4, "wrong ground options are reported by name");
	}
}

// ディスクに取っておいた地形: 読んだ物が作った物と同じで、変更した所には使われず、壊れていても作り直せる。
void TestCache(const Rules& rules){
	const std::filesystem::path root = std::filesystem::temp_directory_path() / ("voxel-cache-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const std::string name = TerrainCache::KeyOf("rules", rules.terrain.seed, 1);
	Check(name != TerrainCache::KeyOf("rulez", rules.terrain.seed, 1) && name != TerrainCache::KeyOf("rules", rules.terrain.seed + 1, 1) && name != TerrainCache::KeyOf("rules", rules.terrain.seed, 2),
		"a cached world is used only for the same rules, seed and build");
	const StreamView view{8.0, 70.0, 8.0, 4, 700.0f};
	const auto same = [](const std::vector<Quad>& a, const std::vector<Quad>& b){ return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Quad)) == 0); };
	const auto compare = [&](const StreamResults& a, const StreamResults& b){
		std::map<CubeKey, const CubeResult*> meshes;
		std::map<FarKey, const FarResult*> tiles;
		std::size_t cubes = 0;
		for(const CubeResult& cube : a.cubes) if(cube.mesh) meshes[cube.key] = &cube;
		for(const FarResult& tile : a.tiles) tiles[tile.key] = &tile;
		for(const CubeResult& cube : b.cubes) if(cube.mesh){
			const auto at = meshes.find(cube.key);
			++cubes;
			if(at == meshes.end()) return false;
			const ChunkMesh &x = *at->second->mesh, &y = *cube.mesh;
			if(!same(x.opaque, y.opaque) || !same(x.dark, y.dark) || !same(x.leaves, y.leaves) || !same(x.cards, y.cards) || !same(x.water, y.water) || x.low != y.low || x.high != y.high ||
				at->second->grass != cube.grass || at->second->foliage != cube.foliage || at->second->climate != cube.climate) return false;
		}
		for(const FarResult& tile : b.tiles){
			const auto at = tiles.find(tile.key);
			if(at == tiles.end() || at->second->points.size() != tile.points.size() || std::memcmp(at->second->points.data(), tile.points.data(), tile.points.size() * sizeof(FarVertex)) != 0 ||
				at->second->trees.size() != tile.trees.size() || at->second->low != tile.low || at->second->high != tile.high || at->second->water != tile.water) return false;
		}
		return cubes == meshes.size() && b.tiles.size() == tiles.size() && cubes > 100 && !tiles.empty();
	};
	const auto open = [&]{ return std::make_unique<Streamer>(rules, 4, std::make_unique<TerrainCache>(root / name)); };
	const auto all = [&](Streamer& streamer){ streamer.SetView(0, view); streamer.Wait(false); return streamer.Take(); };
	const auto began = std::chrono::steady_clock::now();
	const auto elapsed = [&]{ return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()); };

	Streamer plain(rules, 4);
	const StreamResults made = all(plain);
	std::uint64_t bytes = 0;
	{
		const std::unique_ptr<Streamer> first = open();
		Check(compare(made, all(*first)) && first->GetCache()->Hits() == 0, "filling the terrain cache does not change the terrain");
		bytes = first->GetCache()->Bytes();
		Check(bytes > 100000, "the terrain is written to the cache");
		// 同じ世界を 2 つ目が開いても、読める。
		const std::unique_ptr<Streamer> second = open();
		Check(compare(made, all(*second)), "the same world can be open twice");
	}
	const int filled = elapsed();
	const int x = 9, z = 7;
	int y = 0;
	Cell dug;
	{
		const std::unique_ptr<Streamer> again = open();
		const StreamResults read = all(*again);
		std::printf("     cache: %.1f MB, made in %d ms (three times), read in %d ms\n", static_cast<double>(bytes) / 1048576.0, filled, elapsed() - filled);
		Check(compare(made, read) && again->GetCache()->Hits() >= made.tiles.size() + 100 && again->GetCache()->Bytes() == bytes, "a world read from the cache is the same");
		// 中身は、頼まれてから作る。
		bool equal = again->SurfaceHeight(x, z) == plain.SurfaceHeight(x, z);
		y = static_cast<int>(std::floor(plain.SurfaceHeight(x, z) - 0.25f));
		for(int up = y - 20; up <= y + 40; ++up) for(const int far : {0, 40}){
			const std::optional<Cell> a = plain.GetCell(x + far, up, z), b = again->GetCell(x + far, up, z);
			equal &= !a || (b && a->Same(*b));
		}
		Check(equal, "blocks below a cached mesh can be read");
		// 掘った所は作り直し、取っておいた物は変えない。
		dug = *plain.GetCell(x, y, z);
		Check(plain.Break(x, y, z) && again->Break(x, y, z), "a cached world can be dug");
		plain.Wait(false);
		again->Wait(false);
		const StreamResults a = plain.Take(), b = again->Take();
		std::map<CubeKey, const CubeResult*> last;
		for(const CubeResult& cube : a.cubes) if(cube.mesh) last[cube.key] = &cube;
		bool changed = !last.empty();
		std::size_t found = 0;
		for(const CubeResult& cube : b.cubes) if(cube.mesh) if(const auto at = last.find(cube.key); at != last.end()){ ++found; changed &= same(at->second->mesh->opaque, cube.mesh->opaque); }
		Check(changed && found >= last.size() && again->GetCache()->Bytes() == bytes, "digging rebuilds the mesh and leaves the cache alone");
	}
	{
		const std::unique_ptr<Streamer> back = open();
		const bool clean = compare(made, all(*back));
		Check(clean && back->GetCell(x, y, z) && back->GetCell(x, y, z)->Same(dug), "the cache never holds what a player dug");
	}
	// 途中で切れたファイルと、書き換わったファイル。
	int harmed = 0;
	for(const auto& file : std::filesystem::directory_iterator(root / name)) if(const auto size = file.file_size(); file.path().extension() == ".pack" && size > 4000){
		if(harmed++ % 2) std::filesystem::resize_file(file.path(), size - 1000);
		else{
			std::fstream stream(file.path(), std::ios::in | std::ios::out | std::ios::binary);
			stream.seekp(static_cast<std::streamoff>(size / 2));
			stream.write("broken!", 7);
		}
	}
	{
		const std::unique_ptr<Streamer> mended = open();
		Check(harmed > 1 && compare(made, all(*mended)), "damaged cache files are made again");
	}
	// 古い世界から捨てる。自分の物でないフォルダーは残す。
	std::error_code error;
	std::filesystem::create_directories(root / "0123456789abcdef", error);
	std::ofstream(root / "0123456789abcdef" / "used").put('1');
	std::filesystem::create_directories(root / "keep me", error);
	TerrainCache::Prune(root, "0123456789abcdef", 1000);
	Check(!std::filesystem::exists(root / name) && std::filesystem::exists(root / "0123456789abcdef") && std::filesystem::exists(root / "keep me"), "old cached worlds are removed, and nothing else");
	std::filesystem::remove_all(root, error);
}

// 地層と、岩ごとの鉱石: 離れた土地の地下を作り、どの鉱石も 5 種類以上の岩の中にあって、周りの岩と合っていること。
// 天気と季節が、土地の気温と湿度 (= バイオーム) で変わる事。
void TestWeather(){
	using namespace voxel::weather;
	const auto rainy = [](float temperature, float humidity, float year, float storm){
		int wet = 0;
		for(int z = 0; z < 100; ++z) for(int x = 0; x < 100; ++x) wet += RainAt(Field(static_cast<float>(x) * 97.0f, static_cast<float>(z) * 97.0f, {0, 0, storm}), storm, Moisture(humidity, temperature, year)) > 0.1f;
		return static_cast<float>(wet) / 10000.0f;
	};
	const float summer = 0.375f, winter = 0.875f;
	Check(rainy(0.25f, 0.42f, summer, 0) == 0.0f, "no rain without storms");
	Check(rainy(0.62f, 0.08f, summer, 1) == 0.0f, "no rain in the desert");
	Check(rainy(0.42f, 0.86f, summer, 0.6f) > rainy(0.25f, 0.42f, summer, 0.6f) + 0.1f, "more rain in the swamp than on the plains");
	Check(rainy(0.88f, 0.88f, summer, 0.6f) > rainy(0.88f, 0.88f, winter, 0.6f) + 0.2f, "the jungle has a wet and a dry season");
	Check(rainy(0.25f, 0.42f, summer, 0.6f) == rainy(0.25f, 0.42f, winter, 0.6f), "mild lands have the same rain all year");
	Check(Temperature(-0.8f, summer) < kSnowBelow && Temperature(0.25f, winter) < kSnowBelow && Temperature(0.25f, summer) > kSnowBelow && Temperature(0.88f, winter) > kSnowBelow, "snow by land and season");
	std::printf("rain at storm 0.6: plains %.2f swamp %.2f jungle %.2f / %.2f savanna %.2f / %.2f\n", rainy(0.25f, 0.42f, summer, 0.6f), rainy(0.42f, 0.86f, summer, 0.6f), rainy(0.88f, 0.88f, summer, 0.6f), rainy(0.88f, 0.88f, winter, 0.6f), rainy(0.68f, 0.36f, summer, 0.6f), rainy(0.68f, 0.36f, winter, 0.6f));
}

void TestStones(const Rules& rules){
	const World world(rules);
	std::map<std::string, std::set<BlockId>> in;
	std::set<BlockId> rocks;
	int apart = 0, veins = 0;
	for(int place = 0; place < 14; ++place) for(int cy = -9; cy < 7; ++cy){
		const Cube cube = *world.MakeCube(place * 41 - 200, cy, place * 67 - 300);
		for(int y = 0; y < kChunk; ++y) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const BlockId id = cube.Get(x, y, z);
			const Block& block = rules.Of(id);
			if(std::find(rules.hosts.begin(), rules.hosts.end(), id) != rules.hosts.end()) rocks.insert(id);
			if(block.vein.empty()) continue;
			const BlockId host = rules.Find(block.veinIn);
			in[block.vein].insert(host);
			// 横のとなりが岩なら、だいたい同じ岩 (段の境目だけ違う)。
			if(x + 1 < kChunk) if(const BlockId next = cube.Get(x + 1, y, z); rules.Of(next).vein.empty() && rocks.contains(next)){ ++veins; apart += next != host; }
		}
	}
	for(const auto& [vein, hosts] : in) std::printf("     %s in %d kinds of rock\n", vein.c_str(), static_cast<int>(hosts.size()));
	std::printf("     %d kinds of rock, %d of %d ore blocks beside another rock, %d blocks\n", static_cast<int>(rocks.size()), apart, veins, static_cast<int>(rules.blocks.size()));
	Check(in.size() == 4 && std::all_of(in.begin(), in.end(), [](const auto& one){ return one.second.size() >= 4; }), "every ore appears in many kinds of rock");
	Check(rocks.size() >= 7 && veins > 200 && apart * 8 < veins, "ores take the look of the rock around them");
}
} // namespace

int main(){
	const Rules rules = RulesLoader::LoadFile(RulesPath());
	for(const std::string& error : rules.errors) std::printf("     %s\n", error.c_str());
	Check(rules.errors.empty() && rules.biomes.size() > 5, "the default rules load without errors");

	TestForms(rules);
	TestAim(rules);
	TestSave(rules);
	TestStart(rules);
	TestWeather();
	TestStones(rules);
	// 残りの確かめと同時に走らせ、最後に待つ。
	std::vector<std::future<void>> apart;
	apart.push_back(std::async(std::launch::async, [&]{ TestCache(rules); }));
	apart.push_back(std::async(std::launch::async, [&]{ TestSlabs(rules, -156, 82, "shore"); }));
	apart.push_back(std::async(std::launch::async, [&]{ TestSlabs(rules, -110, 75, "slope"); }));
	apart.push_back(std::async(std::launch::async, [&]{ TestGround(rules); }));
	{
		// 川の岸を高くする決まりが、海の底に土手を作らないこと (1.5 km 四方を 48 m おきに)。
		Rules dry = rules;
		dry.terrain.riverWidth = 0.001f;
		const World with(rules), without(dry);
		int raised = 0, deep = 0;
		for(int z = 3248; z < 4748; z += 48) for(int x = -4400; x < -2900; x += 48){
			const std::shared_ptr<const Columns> a = with.ColumnsAt(CubeOf(x), CubeOf(z)), b = without.ColumnsAt(CubeOf(x), CubeOf(z));
			if(b->At(0, 0).height > rules.terrain.seaLevel - 8.0f) continue;
			++deep;
			raised += a->At(0, 0).height > b->At(0, 0).height + 2.0f;
		}
		std::printf("     %d places in deep sea, %d raised\n", deep, raised);
		Check(deep > 100 && raised == 0, "rivers do not raise banks on the sea floor");
	}

	// 順番: 下から順に作った世界と、上から逆順に作った世界。
	{
		constexpr int px = -8, pz = 3;
		const World up(rules), down(rules);
		std::map<CubeKey, std::shared_ptr<const Cube>> cubes;
		for(int y = -3; y < 12; ++y) for(int z = 0; z < 2; ++z) for(int x = 0; x < 2; ++x) cubes[{px + x, y, pz + z}] = up.MakeCube(px + x, y, pz + z);
		bool same = true;
		for(auto it = cubes.rbegin(); it != cubes.rend(); ++it) same &= Same(*it->second, *down.MakeCube(it->first.x, it->first.y, it->first.z));
		Check(same, "cubes do not depend on the order they are made in");
		Check(up.MakeCube(px, 500, pz)->Uniform() && up.MakeCube(px, 500, pz)->Get(0, 0, 0) == kAir, "the sky at 8000 m is empty");
		Check(up.MakeCube(px, -100, pz)->Get(3, 3, 3) == rules.bedrock, "below the bottom level is bedrock");
		const World other = [&]{ Rules changed = rules; changed.terrain.seed = 99; return World(std::move(changed)); }();
		bool differs = false;
		for(int y = 0; y < 12; ++y) differs |= !Same(*up.MakeCube(px, y, pz), *other.MakeCube(px, y, pz));
		Check(differs, "another seed makes another world");
	}

	Streamer streamer(rules, 4);
	const int ground = static_cast<int>(std::floor(streamer.SurfaceHeight(-120, 56)));
	StreamView view;
	view.x = -120.0; view.y = ground + 2.0; view.z = 56.0; view.radius = 3;
	streamer.SetView(0, view);
	Meshes meshes;
	std::set<ColumnKey> ready;
	Receive(streamer, meshes, ready);
	Check(ready.size() == 29, "every column in the radius reports that it is complete");
	Check(!meshes.empty() && Different(rules, streamer, meshes) == 0, "streamed meshes equal meshes made one by one");

	// 地面を縦に深く掘る: 下の立方体まで日が差す。
	const int x = -120, z = 56, top = static_cast<int>(std::floor(streamer.SurfaceHeight(x, z)));
	bool all = true;
	for(int y = top; y > top - 40; --y) all &= streamer.SetBlock(x, y, z, kAir);
	Check(all && streamer.GetBlock(x, top - 30, z) == kAir, "blocks can be dug and read back at once");
	Receive(streamer, meshes, ready);
	Check(Different(rules, streamer, meshes) == 0, "meshes and light are right after digging a 40 m shaft");
	Check(streamer.SurfaceHeight(x, z) <= static_cast<float>(top - 39), "the surface height follows the shaft");

	// 高い空に屋根を置くと、下が暗くなる。
	const BlockId stone = rules.Find("stone");
	all = true;
	for(int dz = -2; dz <= 2; ++dz) for(int dx = -2; dx <= 2; ++dx) all &= streamer.SetBlock(x + dx, 3000, z + dz, stone);
	Check(all && streamer.GetBlock(x, 3000, z) == stone && streamer.GetBlock(x + 8, 2500, z) == kAir, "blocks can be placed at 3000 m");
	Receive(streamer, meshes, ready);
	Check(meshes.contains({CubeOf(x), CubeOf(3000), CubeOf(z)}) && Different(rules, streamer, meshes) == 0, "meshes and light are right under a roof at 3000 m");
	Check(!streamer.SetBlock(x, rules.terrain.bottomLevel, z, kAir), "the bottom of the world cannot be dug");

	// 立方体の角のまわりに、階段・スラブ・水を置く。階段の角は、後から隣に置いた物に合わせて直る。
	{
		const int cx = CubeOf(x) * kChunk, cy = CubeOf(3000) * kChunk + kChunk * 2, cz = CubeOf(z) * kChunk;
		const BlockId water = rules.Find("water");
		all = streamer.SetCell(cx, cy, cz, {stone, MakeStairs({Facing::East})}) && streamer.SetCell(cx - 1, cy, cz, {stone, MakeStairs({Facing::South})});
		Check(all && StairsOf(streamer.GetCell(cx, cy, cz)->state).corner == Corner::InnerB, "placing stairs settles the corner of the stairs beside them, across cubes");
		streamer.SetCell(cx, cy + 1, cz - 1, {stone, WithLiquid(kSlab, rules.LiquidIndex(water))});
		streamer.SetCell(cx - 1, cy + 1, cz - 1, water);
		Check(streamer.LiquidAt({cx, cy + 1, cz - 1}, 0.5f, 0.7f, 0.5f) == water && streamer.SurfaceHeight(cx, cz - 1) == static_cast<float>(cy) + 1.5f, "a filled slab can be stood on at half height and is wet above");
		Receive(streamer, meshes, ready);
		Check(Different(rules, streamer, meshes) == 0, "meshes and light are right around slabs, stairs and water on a cube corner");
		Check(streamer.Break(cx, cy + 1, cz - 1) && *streamer.GetBlock(cx, cy + 1, cz - 1) == water, "a broken filled slab leaves water behind");
	}

	// 当たり判定: 箱を 1 つ浮かべると、三角形 12 枚。
	std::atomic<int> triangles{0};
	streamer.SetCook([&](const std::vector<float>&, const std::vector<std::uint32_t>& indices){ triangles += static_cast<int>(indices.size() / 3); return std::shared_ptr<void>(std::make_shared<int>(1)); });
	const CubeKey sky{CubeOf(x), CubeOf(1000), CubeOf(z)};
	streamer.SetBlock(sky.x * kChunk + 5, sky.y * kChunk + 5, sky.z * kChunk + 5, stone);
	streamer.RequestBodies({sky});
	streamer.Wait(true);
	const std::vector<BodyResult> bodies = streamer.TakeBodies();
	Check(bodies.size() == 1 && bodies[0].shape && triangles == 12, "one floating block collides as a box");
	streamer.RequestBodies({});
	{
		std::vector<float> points;
		triangles = 0;
		streamer.SetCook([&](const std::vector<float>& vertices, const std::vector<std::uint32_t>& indices){ points = vertices; triangles += static_cast<int>(indices.size() / 3); return std::shared_ptr<void>(std::make_shared<int>(1)); });
		streamer.SetCell(sky.x * kChunk + 5, sky.y * kChunk + 5, sky.z * kChunk + 5, {stone, kSlab});
		streamer.RequestBodies({sky});
		streamer.Wait(true);
		float height = 0.0f;
		for(std::size_t n = 1; n < points.size(); n += 3) height = (std::max)(height, points[n]);
		Check(streamer.TakeBodies().size() == 1 && triangles == 12 && height == 5.5f, "a slab collides as a half-height box");
		streamer.RequestBodies({});
	}

	// 地下深くへ移ると、その高さの立方体が来る。戻ると捨てられる。
	view.y = -100.0;
	streamer.SetView(0, view);
	Receive(streamer, meshes, ready);
	const auto deep = [&]{ return std::count_if(meshes.begin(), meshes.end(), [](const auto& item){ return item.first.y < -4; }); };
	Check(deep() > 100 && Different(rules, streamer, meshes) == 0, "cubes 100 m below zero are loaded around a deep view");
	view.y = ground + 2.0;
	streamer.SetView(0, view);
	Receive(streamer, meshes, ready);
	Check(deep() == 0, "deep cubes are dropped after going back up");

	// 保存を読み戻した直後 (範囲を調べ直している間) も、中身と立てる高さをすぐ答える。
	{
		const auto place = [&]{ return std::pair{streamer.GetCell(x, 3000, z), streamer.GetCell(x, top - 30, z)}; };
		const auto before = place();
		const float height = streamer.SurfaceHeight(x, z);
		all = before.first && before.second && before.first->block == stone;
		for(int n = 0; n < 20; ++n){
			streamer.SetChanges(streamer.GetWorld().AllChanges());
			const auto after = place();
			all &= after.first && after.second && after.first->Same(*before.first) && after.second->Same(*before.second) && streamer.SurfaceHeight(x, z) == height;
		}
		Check(all, "blocks can be read right after a save is loaded");
	}

	streamer.ClearChanges();
	Receive(streamer, meshes, ready);
	Check(std::floor(streamer.SurfaceHeight(x, z)) == static_cast<float>(top) && Different(rules, streamer, meshes) == 0, "clearing the changes restores the world");

	view.x += 4000.0;
	streamer.SetView(0, view);
	Receive(streamer, meshes, ready);
	Check(ready.size() == 29 && std::all_of(meshes.begin(), meshes.end(), [&](const auto& item){ return item.first.x > 200; }), "moving far away replaces everything");

	for(std::future<void>& each : apart) each.get();
	std::printf("%d failed\n", g_failed.load());
	return g_failed ? 1 : 0;
}
