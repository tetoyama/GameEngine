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

#include "Engine/Voxel/VoxelBody.h"
#include "Engine/Voxel/VoxelFlow.h"
#include "Engine/Voxel/VoxelWeather.h"
#include "Engine/Voxel/VoxelSave.h"
#include "Engine/Voxel/VoxelBrush.h"
#include "Engine/Voxel/VoxelStructure.h"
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
	// 段差のある水面: 高い側の水面は縁で自分のマスの底まで下り、低い側の水面はマスの上の面まで上がって、壁を作らずにつながる。
	{
		Yard yard;
		for(int z = -4; z < 20; ++z) for(int x = -4; x < 20; ++x){
			yard.Set(x, 3, z, stone);
			if(x < 12) yard.Set(x, 4, z, x < 8 && z >= 8 ? rules.Soak({stone, kSlab}, water) : Cell{water}); else yard.Set(x, 4, z, stone);
			if(x < 8 || x >= 12) yard.Set(x, 5, z, water);
		}
		int sides = 0, joined = 0, edge = 0;
		for(const Quad& quad : yard.Mesh(rules).water){
			const int face = quad.a >> 20 & 7, x = quad.a & 31, y = quad.a >> 5 & 1023, wide = (quad.a >> 23 & 15) + 1, deep = (quad.a >> 27 & 15) + 1;
			const auto code = [&](int corner){ return quad.c >> (16 + corner * 4) & 15; };
			if(face / 2 != 1) sides += wide;
			if(face == 2 && y == 4 && x == 8 && code(0) == 15 && code(2) == 15) joined += deep;
			if(face == 2 && y == 5 && x + wide == 8 && code(1) == 0 && code(3) == 0) edge += deep;
		}
		Check(sides == 0 && joined == 16 && edge == 16, "two water levels meet without a wall between them");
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
	const SavedChanges old = DecodeChanges(rules, EncodeChanges(rules, changes, {}, 1));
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

// 切り離された木: 倒れる・倒れないの決まり、葉の持ち主、質量、分割、箱、面、保存。
void TestFlow(const Rules& rules){
	const BlockId stone = rules.Find("stone"), water = rules.water;
	std::map<std::array<int, 3>, Cell> land;
	for(int x = -14; x <= 14; ++x) for(int z = -14; z <= 14; ++z) land[{x, 0, z}] = stone;
	const auto read = [&](int x, int y, int z) -> std::optional<Cell> { const auto at = land.find({x, y, z}); return at == land.end() ? Cell{} : at->second; };
	Flow flow;
	const auto put = [&](int x, int y, int z, Cell cell){ land[{x, y, z}] = cell; flow.Wake({x, y, z}); return true; };
	const auto run = [&]{ int steps = 0; for(; !flow.Empty() && steps < 400; ++steps) flow.Step(rules, read, put); return steps; };
	const auto count = [&]{ int found = 0; for(const auto& [at, cell] : land) found += cell.block == water; return found; };
	put(0, 1, 0, water);
	const int steps = run();
	bool rings = true;
	for(int x = -9; x <= 9; ++x) for(int z = -9; z <= 9; ++z){
		const int away = std::abs(x) + std::abs(z);
		const Cell cell = *read(x, 1, z);
		rings &= away > 7 ? cell == kAir : cell == water && DropOf(cell.state) == away && IsFlowing(cell.state) == (away > 0);
	}
	Check(steps < 400 && rings && count() == 113, "water spreads seven cells from its source and gets lower");
	put(0, 1, 0, kAir);
	run();
	Check(count() == 0, "water dries up without its source");
	land.erase({3, 0, 0});                                       // 近くの穴へだけ流れる
	put(0, 1, 0, water);
	flow.Step(rules, read, put);
	for(int n = 0; n < 12; ++n) flow.Step(rules, read, put);
	Check(read(2, 1, 0)->block == water && read(3, -4, 0)->block == water && read(-1, 1, 0)->block == kAir && read(0, 1, 2)->block == kAir, "water runs towards a hole nearby and falls");
	put(0, 1, 0, kAir);
	for(int n = 0; n < 40; ++n) flow.Step(rules, read, put);
	flow.Clear();
	std::erase_if(land, [&](const auto& one){ return one.second.block == water; });
	put(3, 0, 0, stone);
	put(-1, 1, 0, water);
	put(1, 1, 0, water);
	run();
	Check(read(0, 1, 0)->Same(water), "a cell between two sources becomes a source");
	const auto speed = CurrentAt(rules, {3, 1, 0}, read);
	// 段の上の 1 つの水源は、下へ落ちて広がり、終わる。水源は増えない。
	{
		std::map<std::array<int, 3>, Cell> steps_;
		const auto look = [&](int x, int y, int z) -> std::optional<Cell> { if(y <= 0) return Cell{stone}; const auto at = steps_.find({x, y, z}); return at == steps_.end() ? Cell{} : at->second; };
		Flow fall;
		const auto set = [&](int x, int y, int z, Cell cell){ steps_[{x, y, z}] = cell; fall.Wake({x, y, z}); return true; };
		for(int z = -6; z <= 6; ++z) for(int x = -5; x <= 5; ++x) for(int y = 1; y < (x < -2 ? 1 : x < 1 ? 3 : 5); ++y) set(x, y, z, stone);
		set(3, 5, 0, water);
		int turns = 0, sources = 0, wet = 0, far_ = 0;
		for(; !fall.Empty() && turns < 600; ++turns) fall.Step(rules, look, set);
		for(const auto& [at, cell] : steps_) if(cell.block == water){ ++wet; sources += !IsFlowing(cell.state); far_ = (std::max)({far_, std::abs(at[0]), std::abs(at[2])}); }
		Check(turns < 600 && sources == 1 && far_ < 24, "one source on a step falls, spreads and comes to rest");
	}
	Check(speed[0] > 0.2f && std::abs(speed[2]) < 0.01f, "the current runs away from the source");
	// 水面は、隣どうしの角で同じ高さになる。
	Yard yard;
	for(int x = 0; x < 6; ++x) for(int z = 0; z < 3; ++z){ yard.Set(x, 2, z, stone); yard.Set(x, 3, z, {water, static_cast<State>(x)}); }
	const ChunkMesh mesh = yard.Mesh(rules);
	std::map<int, std::set<std::uint32_t>> corners;
	for(const Quad& quad : mesh.water) if((quad.a >> 20 & 7) == 2 && (quad.a >> 15 & 31) == 1){ corners[static_cast<int>(quad.a & 31)].insert(quad.c >> 16 & 15); corners[static_cast<int>(quad.a & 31) + 1].insert(quad.c >> 20 & 15); }
	bool joined = corners.size() == 7;
	for(int x = 1; x < 6; ++x) joined &= corners[x].size() == 1 && *corners[x].begin() < 14 && (x == 1 || *corners[x].begin() < *corners[x - 1].begin());
	Check(joined, "the water surface slopes without gaps between cells");
	Check(rules.Fix({water, 13}).state == 13 && LiquidAt(rules, {water, 4}, {}, 0.5f, 0.3f, 0.5f) == water && LiquidAt(rules, {water, 4}, {}, 0.5f, 0.6f, 0.5f) == kAir && !IsFlowing(rules.Soak({stone, kSlab}, {water, 9}).state) && rules.LiquidIn(rules.Soak({stone, kSlab}, {water, 9})) == kAir, "lowered water keeps its level");
}

// 世界をまとめて変える道具 (VoxelBrush.h)。平らな地面と、その上の小さな物で確かめる。
void TestBrush(const Rules& rules){
	const BlockId brick = rules.Find("brick"), planks = rules.Find("planks"), grass = rules.Find("grass"), dirt = rules.Find("dirt"), flower = rules.Find("poppy"), log = rules.Find("oak_log");
	std::map<Spot, Cell> placed;
	const auto base = [&](int y){ return Cell{y > 9 ? kAir : y == 9 ? grass : y > 6 ? dirt : rules.stone}; };
	const auto read = [&](int x, int y, int z) -> std::optional<Cell> { const auto found = placed.find({x, y, z}); return found != placed.end() ? found->second : base(y); };
	std::set<Spot> land;
	const auto natural = [&](int x, int y, int z){ return !placed.contains({x, y, z}) || land.contains({x, y, z}); };
	const auto apply = [&](const std::vector<CellEdit>& edits){ for(const CellEdit& edit : edits){ placed[edit.at] = edit.cell; if(edit.land) land.insert(edit.at); else land.erase(edit.at); } return static_cast<int>(edits.size()); };
	const auto reset = [&]{ placed.clear(); land.clear(); };
	const Palette one{.items = {{brick}}};
	const auto dab = [&](const Brush& brush, const Spot& at, const Palette& palette = Palette{}, const Mask& mask = Mask{}){ return apply(BrushEdits(rules, brush, at, palette, mask, read, natural)); };

	// 形と、盛る・塗る・消す。
	const int ball = dab({.radius = 3}, {0, 20, 0}, one), cube = dab({.shape = Brush::Shape::Cube, .radius = 1}, {20, 20, 0}, one), tube = dab({.shape = Brush::Shape::Cylinder, .radius = 0, .height = 5}, {30, 20, 0}, one), gem = dab({.shape = Brush::Shape::Diamond, .radius = 2}, {40, 20, 0}, one);
	Check(ball > 100 && ball < 200 && cube == 27 && tube == 5 && gem == 25 && read(3, 20, 0)->block == brick && read(3, 20, 3)->block == kAir, "the brush has four shapes");
	placed[{0, 20, 0}] = {planks, kSlab};
	Check(dab({.action = Brush::Action::Paint, .shape = Brush::Shape::Cube, .radius = 1}, {0, 20, 0}, one) == 1 && read(0, 20, 0)->Same({brick, kSlab}), "painting keeps slabs as slabs");
	Check(dab({.action = Brush::Action::Erase, .radius = 3}, {0, 20, 0}) == ball && read(0, 20, 0)->block == kAir, "erasing takes back what was added");
	const Mask surface{.surface = true}, notBrick{.blocks = {brick}, .except = true};
	Check(dab({.action = Brush::Action::Paint, .shape = Brush::Shape::Cube, .radius = 1}, {5, 8, 5}, one, {.surface = true}) == 9 && read(5, 9, 5)->block == brick && read(5, 8, 5)->block == dirt, "a mask can keep the brush on the surface");
	Check(dab({.action = Brush::Action::Paint, .shape = Brush::Shape::Cube, .radius = 1}, {5, 9, 5}, Palette{.items = {{planks}}}, notBrick) == 9 && read(5, 9, 5)->block == brick, "a mask can spare a block");
	reset();

	// 地面。
	placed[{0, 10, 0}] = flower;
	placed[{4, 10, 0}] = {log, MakeLog({1, false, false})};
	for(int n = 0; n < 6; ++n) dab({.action = Brush::Action::Raise, .radius = 6, .strength = 1.0f, .step = n}, {0, 9, 0});
	const auto height = [&](int x, int z){ return detail::LandHeight(rules, x, 9, z, read).value_or(-1.0f); };
	int steps = 0;
	bool even = true;
	for(int x = -8; x < 8; ++x){ if(x == 3 || x == 4) continue; const float a = height(x, 0), b = height(x + 1, 0); even &= std::abs(a - b) <= 2.0f; steps += std::abs(a - std::floor(a)) > 0.1f; }
	Check(height(0, 0) >= 15.0f && height(9, 0) == 10.0f && even && steps > 0, "raising makes a smooth hill with half steps");
	const int peak = static_cast<int>(height(0, 0));
	Check(read(0, peak, 0)->block == flower && read(0, 10, 0)->block != flower && read(0, peak - 1, 0)->block == grass && read(0, peak - 2, 0)->block == dirt, "the hill keeps its grass, soil and flowers");
	Check(height(4, 0) == 10.0f && read(4, 10, 0)->block == log && land.contains({0, 11, 0}), "trees stay where they are, and the hill counts as land");
	for(int n = 0; n < 40; ++n) dab({.action = Brush::Action::Flatten, .radius = 9, .strength = 1.0f, .level = 10.0f}, {0, 12, 0});
	Check(height(0, 0) == 10.0f && height(-3, 2) == 10.0f && read(0, 9, 0)->block == grass, "flattening takes the hill away again");
	for(int x = -2; x <= 2; ++x) for(int z = -2; z <= 2; ++z) for(int y = 10; y < 15; ++y) placed[{x - 30, y, z}] = y == 14 ? grass : dirt;
	const auto rough = [&]{ float sum = 0.0f; for(int x = -36; x < -24; ++x) sum = (std::max)(sum, std::abs(height(x, 0) - height(x + 1, 0))); return sum; };
	const float cliff = rough();
	for(int n = 0; n < 12; ++n) dab({.action = Brush::Action::Smooth, .radius = 7, .strength = 1.0f}, {-30, 12, 0});
	Check(cliff == 5.0f && rough() <= 1.5f, "smoothing turns a cliff into a slope");
	Check(dab({.action = Brush::Action::Roughen, .radius = 7, .strength = 2.0f}, {60, 9, 0}) > 20, "roughening makes bumps");
	reset();

	// 面の押し出しと引っ込め。
	for(int x = 0; x < 4; ++x) for(int y = 10; y < 13; ++y) placed[{x, y, 0}] = x == 3 ? planks : brick;
	const auto face = [&](const Spot& at, const Spot& normal, bool same){ return FaceOf(rules, at, normal, same, {}, 4096, read, natural); };
	Check(face({0, 10, 0}, {0, 0, 1}, true).size() == 9 && face({0, 10, 0}, {0, 0, 1}, false).size() == 12 && apply(Extrude(rules, face({0, 10, 0}, {0, 0, 1}, true), {0, 0, 1}, 2, read)) == 18 && read(1, 11, 2)->block == brick && read(3, 11, 1)->block == kAir, "a face is pulled out");
	Check(apply(Extrude(rules, face({0, 10, 2}, {0, 0, 1}, true), {0, 0, 1}, -3, read)) == 27 && read(1, 11, 0)->block == kAir && read(3, 11, 0)->block == planks, "and pushed in");
	reset();

	// 箱。
	const Box box{{0, 10, 0}, {4, 13, 4}};
	const auto fill = [&](FillKind kind){ reset(); return apply(FillBox(rules, box, kind, one, {}, read, natural)); };
	Check(fill(FillKind::Solid) == 100 && fill(FillKind::Walls) == 64 && fill(FillKind::Shell) == 82, "a box is filled, walled or shelled");
	placed[{0, 10, 0}] = {brick, MakeStairs({Facing::North})};
	Check(apply(StackBox(rules, box, {5, 0, 0}, 2, false, {}, read, natural)) == 164 && read(14, 13, 4)->block == brick && read(12, 11, 2)->block == kAir && read(10, 10, 0)->state == MakeStairs({Facing::North}), "a box is repeated");
	const int before = static_cast<int>(std::count_if(placed.begin(), placed.end(), [&](const auto& item){ return item.second.block == brick; }));
	apply(StackBox(rules, Box{{0, 10, 0}, {14, 13, 4}}, {1, 0, 0}, 1, true, {}, read, natural));
	Check(before == static_cast<int>(std::count_if(placed.begin(), placed.end(), [&](const auto& item){ return item.second.block == brick; })) && read(0, 12, 0)->block == kAir && read(15, 13, 4)->block == brick, "a box is moved onto itself without losing anything");
	Check(apply(ReplaceBox(rules, Box{{0, 9, 0}, {15, 13, 4}}, Palette{.items = {{planks}}}, Mask{.blocks = {brick}}, read, natural)) == before && read(1, 10, 0)->Same({planks, MakeStairs({Facing::North})}) && read(3, 9, 3)->block == grass, "one block is replaced by another, keeping its form");
	const std::optional<Box> house = BuiltAround({1, 10, 0}, read, natural);
	Check(house && house->low == Spot{1, 10, 0} && house->high == Spot{15, 13, 4} && !BuiltAround({1, 9, 0}, read, natural), "a building is found from one of its blocks");
	reset();

	// 混ぜ方と対称。
	Palette mixed{.items = {{brick, 3.0f}, {planks, 1.0f}}};
	const auto share = [&](const Box& in){ int bricks = 0, all = 0; for(int y = in.low[1]; y <= in.high[1]; ++y) for(int z = in.low[2]; z <= in.high[2]; ++z) for(int x = in.low[0]; x <= in.high[0]; ++x){ ++all; bricks += mixed.Pick({x, y, z}).block == brick; } return static_cast<float>(bricks) / static_cast<float>(all); };
	Check(std::abs(share({{0, 0, 0}, {19, 19, 19}}) - 0.75f) < 0.03f, "blocks are mixed by weight");
	mixed.mix = Palette::Mix::Height; mixed.low = 0; mixed.high = 10;
	Check(share({{0, 0, 0}, {19, 0, 19}}) == 1.0f && share({{0, 10, 0}, {19, 10, 19}}) == 0.0f && std::abs(share({{0, 5, 0}, {19, 5, 19}}) - 0.5f) < 0.1f, "one block fades into the other with height");
	const Cell stair{brick, MakeStairs({Facing::East})};
	std::vector<CellEdit> both = Mirror(rules, {{{3, 0, 2}, stair, false}}, {Symmetry::Kind::Both, 0, 1});
	const auto has = [&](const std::vector<CellEdit>& all, const Spot& at, Facing facing){ return std::any_of(all.begin(), all.end(), [&](const CellEdit& edit){ return edit.at == at && StairsOf(edit.cell.state).facing == facing; }); };
	Check(both.size() == 4 && has(both, {-3, 0, 2}, Facing::West) && has(both, {3, 0, -1}, Facing::East) && has(both, {-3, 0, -1}, Facing::West), "stairs are mirrored across both axes");
	const std::vector<CellEdit> turned = Mirror(rules, {{{3, 0, 1}, stair, false}}, {Symmetry::Kind::Turn, 0, 0});
	Check(turned.size() == 4 && has(turned, {-1, 0, 3}, Facing::North) && has(turned, {-3, 0, -1}, Facing::West) && has(turned, {1, 0, -3}, Facing::South), "and turned around one");
	bool twice = true;
	for(int state = 0; state < kStates; ++state) for(int axis = 0; axis < 3; ++axis) if(!IsLog(static_cast<State>(state)) || MakeLog(LogOf(static_cast<State>(state))) == state) twice &= MirrorState(MirrorState(static_cast<State>(state), axis), axis) == state;
	// 鏡に映した形は、箱の並びでも鏡に映っている。
	bool shapes = true;
	for(int state = 0; state < kForms; ++state) for(int axis = 0; axis < 3; ++axis){
		const std::uint8_t from = Octants(static_cast<State>(state)), to = Octants(MirrorState(static_cast<State>(state), axis));
		const int bit = axis == 0 ? 1 : axis == 1 ? 4 : 2;
		for(int n = 0; n < 8; ++n) shapes &= (from >> n & 1) == (to >> (n ^ bit) & 1);
	}
	Check(twice && shapes, "every form has its mirror image");
}

// 世界の一部を構造物にして書き、読み直し、置く。
void TestStructures(const Rules& rules){
	const BlockId brick = rules.Find("brick"), planks = rules.Find("planks"), water = rules.water, lamp = rules.Find("lamp"), log = rules.Find("oak_log"), grass = rules.Find("grass");
	std::map<std::array<int, 3>, Cell> placed;
	const auto read = [&](int x, int y, int z) -> std::optional<Cell> { const auto found = placed.find({x, y, z}); return found != placed.end() ? found->second : Cell{y < 10 ? (y == 9 ? grass : rules.stone) : kAir}; };
	const auto natural = [&](int x, int y, int z){ return !placed.contains({x, y, z}); };
	// 地下室のある、扉の開いた小屋。
	for(int y = 9; y <= 13; ++y) for(int z = 0; z < 6; ++z) for(int x = 0; x < 7; ++x){
		const bool wall = x == 0 || z == 0 || x == 6 || z == 5;
		if(y == 9 || y == 13) placed[{x, y, z}] = planks;
		else if(wall && !(z == 0 && x == 3 && y < 12)) placed[{x, y, z}] = brick;
	}
	placed[{7, 10, 2}] = {brick, MakeStairs({Facing::West})};
	placed[{2, 9, 2}] = {brick, WithLiquid(kSlab, rules.LiquidIndex(water))};
	placed[{4, 10, 4}] = {log, MakeLog({0, true, false})};
	placed[{5, 10, 4}] = lamp;
	placed[{1, 10, 4}] = water;
	placed[{2, 10, 4}] = {water, static_cast<State>(kFlowing | 2)};
	placed[{4, 9, 3}] = kAir;
	for(int y = 7; y < 9; ++y) placed[{4, y, 3}] = kAir;
	Captured made = Capture(rules, {12, 20, 9}, {-3, 4, -3}, {}, read, natural);
	const Pattern& p = made.pattern;
	Check(made && p.width == 8 && p.height == 7 && p.depth == 6 && p.sink == 3 && made.from == std::array<int, 3>{0, 7, 0}, "a box around a hut becomes just the hut, sunk as deep as its cellar");
	Check(p.At(4, 0, 3).block == kAir && p.At(3, 0, 3).block == kKeep && p.At(3, 4, 2).block == kAir && p.At(7, 5, 2).block == kKeep && p.At(2, 3, 4).block == kAir, "rooms and cellars are carved, the outside is left alone, running water is not taken");
	Check(!Capture(rules, {20, 0, 20}, {25, 12, 25}, {}, read, natural) && Capture(rules, {20, 5, 20}, {25, 12, 25}, {.placedOnly = false}, read, natural).pattern.height == 5, "natural ground is taken only when asked for");
	Check(!Capture(rules, {0, 0, 0}, {200, 5, 5}, {}, read, natural).error.empty() && !Capture(rules, {0, 0, 0}, {2, 2, 2}, {}, [](int, int, int){ return std::optional<Cell>{}; }, natural).error.empty(), "boxes that are too large or not loaded are refused");
	Check(Capture(rules, {-3, 4, -3}, {12, 20, 9}, {.air = CaptureOptions::Air::Keep, .sink = 0}, read, natural).pattern.sink == 0, "the depth can be set by hand");

	made.pattern.name = "hut";
	made.pattern.ground.fit = Ground::Fit::Blend; made.pattern.ground.margin = 1; made.pattern.ground.footing = rules.Find("cobble");
	made.pattern.algorithms = {{"weather", {{{"chance", "0.1"}, {"moss", "mossy_stone"}}}}};
	made.pattern.spawn = {{{"plains", "savanna"}, "grid", {{{"spacing", "64"}, {"chance", "1"}}}}};
	const std::string text = WriteStructure(rules, made.pattern);
	std::vector<std::string> errors;
	const std::optional<Pattern> again = RulesLoader::ReadStructure(rules, text, &errors);
	for(const std::string& error : errors) std::printf("     %s\n", error.c_str());
	const auto same = [](const Pattern& a, const Pattern& b){ return a.width == b.width && a.height == b.height && a.depth == b.depth && std::equal(a.cells.begin(), a.cells.end(), b.cells.begin(), b.cells.end(), [](const Cell& x, const Cell& y){ return x.Same(y); }); };
	Check(again && same(*again, made.pattern) && again->sink == 3 && again->rotation && again->ground.fit == Ground::Fit::Blend && again->ground.margin == 1 && again->ground.footing == rules.Find("cobble") && again->algorithms.size() == 1
		&& again->spawn.size() == 1 && again->spawn[0].biomes.size() == 2 && WriteStructure(rules, *again) == text, "a written structure reads back the same");
	bool all = true;
	for(const Pattern& pattern : rules.patterns){
		const std::optional<Pattern> copy = RulesLoader::ReadStructure(rules, WriteStructure(rules, pattern), &errors);
		const bool good = copy && same(*copy, pattern) && copy->section == pattern.section && copy->weight == pattern.weight && copy->positionType == pattern.positionType && copy->ground.maxDifference == pattern.ground.maxDifference;
		if(!good) std::printf("     %s %s\n", pattern.name.c_str(), errors.empty() ? "" : errors[0].c_str());
		all &= good;
	}
	Check(all, "every structure, tree and plant can be written and read back");
	// 62 種類を超えると、数の並びで書く。
	Pattern many;
	many.name = "many"; many.section = "structures"; many.width = 48; many.depth = 2;
	for(int n = 0; n < 96; ++n) many.cells.push_back(n % 7 == 6 ? Cell{kKeep} : Cell{n % 2 ? brick : planks, static_cast<State>(kFirstStairs + n / 2 % 8)});
	for(int n = 0; n < 90; ++n) if(const BlockId id = static_cast<BlockId>(n + 1); id < rules.blocks.size() && rules.Of(id).Opaque()) many.cells[static_cast<std::size_t>(n)] = id;
	const std::optional<Pattern> wide = RulesLoader::ReadStructure(rules, WriteStructure(rules, many), &errors);
	Check(wide && wide->cells.size() == many.cells.size() && std::equal(many.cells.begin(), many.cells.end(), wide->cells.begin(), [](const Cell& a, const Cell& b){ return a.block == b.block; }), "structures with many kinds of blocks");
	Check(!RulesLoader::ReadStructure(rules, "structures:\n  - {name: x, blocks: [{id: 1, block: nothing}], data: [[\"1\"]]}\n", &errors) && !errors.empty() && IsStructureName("old_hut_2") && !IsStructureName("Old Hut") && !IsStructureName("../x") && !IsStructureName(""), "wrong structures and names are refused");

	int turned = 0, stairs = 0;
	ForEachPlaced(*again, {100, 50, 100}, 1, [&](const std::array<int, 3>& at, const Cell& cell){
		++turned;
		if(IsStairs(cell.state)) stairs += StairsOf(cell.state).facing == Facing::South && at == std::array<int, 3>{100 - (2 - 3), 50, 100 + (7 - 4)};
	});
	Check(turned > 100 && stairs == 1, "a structure can be turned and placed");

	// 世界の規則に足すと、名乗ったバイオームに出る。
	const std::filesystem::path root = std::filesystem::path(RulesPath()).parent_path().parent_path().parent_path().parent_path();
	const auto load = [&](const std::string& extra){
		return RulesLoader::Load(RulesPath(), [&](const std::string& name, std::string& into){
			if(RulesLoader::IsFolder(name)){ into = "extra.yaml\n"; return true; }
			if(name == "extra.yaml"){ into = extra; return true; }
			std::ifstream file(root / name, std::ios::binary);
			std::stringstream stream;
			stream << file.rdbuf();
			into = stream.str();
			return static_cast<bool>(file);
		});
	};
	Rules more = load(text);
	for(const std::string& error : more.errors) std::printf("     %s\n", error.c_str());
	const auto uses = [](const Rules& from, const std::string& biome, const std::string& name){
		int found = 0;
		for(const Biome& one : from.biomes) if(one.name == biome) for(const Placement& placement : one.structures) found += from.patterns[static_cast<std::size_t>(placement.pattern)].name == name;
		return found;
	};
	Check(more.errors.empty() && uses(more, "plains", "hut") == 1 && uses(more, "savanna", "hut") == 1 && uses(more, "desert", "hut") == 0, "a structure names the biomes it appears in");
	Pattern tower = rules.patterns[static_cast<std::size_t>(rules.patternIds.at("ruined_tower"))];
	tower.sink = 5;
	const Rules changed = load(WriteStructure(rules, tower, true)), twice = load(WriteStructure(rules, tower));
	Check(changed.errors.empty() && changed.patterns.size() == rules.patterns.size() && changed.patterns[static_cast<std::size_t>(changed.patternIds.at("ruined_tower"))].sink == 5 && uses(changed, "plains", "ruined_tower") == 1 && !twice.errors.empty(), "replace: true takes the place of a structure");
	int huts = 0;
	World world(more);
	const BlockId mark = lamp;
	for(int cz = -19; cz < -6; ++cz) for(int cx = -13; cx < 1; ++cx){
		const int height = world.ColumnsAt(cx, cz)->Top(8, 8);
		for(int cy = FloorDiv(height - 12, kChunk); cy <= FloorDiv(height + 16, kChunk); ++cy){
			const std::shared_ptr<const Cube> cube = world.MakeCube(cx, cy, cz);
			for(int n = 0; n < 4096; ++n) huts += cube->Get(n & 15, n >> 8, n >> 4 & 15) == mark;
		}
	}
	std::printf("     %d huts\n", huts);
	Check(huts > 0, "the hut appears in the world");
}

// 溶岩の広がり方と、液体が触れた時の反応。
void TestLava(const Rules& rules){
	const BlockId stone = rules.stone, water = rules.water, lava = rules.lava, obsidian = rules.Find("obsidian"), cobble = rules.Find("cobble"), ice = rules.Find("ice"), grass = rules.Find("grass"), dirt = rules.Find("dirt"), snow = rules.Find("snow");
	Check(lava && rules.Of(lava).shape == BlockShape::Liquid && rules.Of(lava).flow.loss == 2 && !rules.Of(lava).flow.refill && rules.Of(water).flow.refill && !rules.LiquidIndex(lava) && LiquidOf(rules.Soak({stone, kSlab}, {lava}).state) == 0, "lava is a liquid that slabs do not hold");
	std::map<Flow::Place, Cell> land;
	Flow flow;
	const auto read = [&](int x, int y, int z) -> std::optional<Cell> { const auto at = land.find({x, y, z}); return at != land.end() ? at->second : Cell{y <= 0 ? stone : kAir}; };
	const auto put = [&](int x, int y, int z, Cell cell){ land[{x, y, z}] = cell; flow.Wake({x, y, z}); return true; };
	const auto run = [&]{ int steps = 0; for(; !flow.Empty() && steps < 600; ++steps) flow.Step(rules, read, put); return steps; };
	const auto count = [&](BlockId block){ int found = 0; for(const auto& [at, cell] : land) found += cell.block == block; return found; };
	const auto clear = [&]{ land.clear(); flow.Clear(); flow.TakeMet(); };
	put(0, 1, 0, lava);
	const int slow = run();
	Check(slow >= 12 && slow < 40 && count(lava) == 25 && read(3, 1, 0)->Same({lava, static_cast<State>(kFlowing | 6)}) && read(4, 1, 0)->block == kAir, "lava creeps three cells from its source");
	put(0, 1, 0, kAir);
	run();
	Check(count(lava) == 0, "lava drains without its source");
	put(-1, 1, 0, lava); put(1, 1, 0, lava);
	run();
	Check(IsFlowing(read(0, 1, 0)->state), "lava between two sources is not a source");
	clear();
	put(0, 1, 0, lava); run();
	put(5, 1, 0, water);
	Check(run() < 600 && read(3, 1, 0)->block == cobble && read(0, 1, 0)->Same(lava) && count(obsidian) == 0 && !flow.TakeMet().empty() && flow.TakeMet().empty(), "flowing lava becomes cobblestone where water reaches it");
	clear();
	put(0, 1, 0, lava); put(1, 1, 0, water); run();
	Check(read(0, 1, 0)->Same(obsidian), "a lava source becomes obsidian");
	clear();
	for(int x = -2; x <= 2; ++x) for(int z = -2; z <= 2; ++z) land[{x, 1, z}] = water;
	put(0, 4, 0, lava);
	Check(run() < 600 && read(0, 1, 0)->Same(stone) && count(water) >= 8, "lava falling on water makes stone");
	clear();
	land[{1, 1, 0}] = {water, 0};
	land[{2, 1, 0}] = {stone, WithLiquid(kSlab, 1)};
	put(3, 1, 0, lava); run();
	Check(read(3, 1, 0)->Same(obsidian) && read(2, 1, 0)->Same({stone, WithLiquid(kSlab, 1)}), "water inside a slab cools lava too");
	clear();
	land[{1, 1, 0}] = snow; land[{-1, 1, 0}] = {grass, kSlab}; land[{0, 1, 1}] = ice;
	put(0, 1, 0, lava); run();
	Check(read(1, 1, 0)->block != snow && read(-1, 1, 0)->Same({dirt, kSlab}) && read(0, 1, 1)->Same(water) && read(0, 1, 0)->Same(obsidian), "lava melts snow and ice, and burns grass");
	clear();
	land[{5, 1, 0}] = lava; land[{6, 1, 0}] = water;             // もとからある物は、触っていなければそのまま
	put(-9, 1, 0, stone); run();
	Check(read(5, 1, 0)->Same(lava), "untouched places do not react");
	// 溶岩と水の境の面が作られる。
	Yard yard;
	yard.Set(5, 5, 5, lava); yard.Set(6, 5, 5, water);
	int sides = 0;
	for(const Quad& quad : yard.Mesh(rules).water) sides += (quad.a >> 20 & 7) == 0 && (quad.b & 255) == lava;
	Check(sides == 1, "lava can be seen from inside the water");
}

// 丸太の向きと切り口。
void TestLogs(const Rules& rules){
	const BlockId log = rules.Find("oak_log"), stone = rules.Find("stone"), water = rules.water;
	bool turned = true;
	for(int form = 0; form < kStates; ++form) turned &= TurnState(TurnState(static_cast<State>(form), 1), 3) == form || !IsStairs(static_cast<State>(form));
	const State east = MakeLog({0, false, true});
	Check(turned && LogOf(TurnState(east, 1)).axis == 2 && LogOf(TurnState(east, 1)).high && LogOf(TurnState(east, 2)).axis == 0 && LogOf(TurnState(east, 2)).low && TurnState(TurnState(east, 1), 3) == east, "logs turn with a structure");
	Check(!rules.Steps({water, 11}) && rules.Fix({stone, east}).state == kFull && rules.Fix({log, east}).state == east && !Cell(log, east).Partial() && rules.Opaque({log, east}), "only trunks have a direction, and running water is not a stair");
	// 立つ幹 (y 0..4) と、2 段目から東へ伸びる枝。
	const std::set<std::array<int, 3>> wood{{0, 0, 0}, {0, 1, 0}, {0, 2, 0}, {0, 3, 0}, {0, 4, 0}, {1, 2, 0}, {2, 2, 0}, {3, 2, 0}};
	Yard yard;
	std::map<std::array<int, 3>, Cell> tree;
	for(const auto& [x, y, z] : wood) tree[{x, y, z}] = Cell{log, GrowLog([&](int dx, int dy, int dz){ return wood.contains({x + dx, y + dy, z + dz}); })};
	bool grown = true;
	for(const auto& [at, cell] : tree) grown &= LogOf(cell.state).axis == (at[0] ? 0 : 1) && !LogOf(cell.state).low && !LogOf(cell.state).high;
	Check(grown, "bark runs along the trunk and the branches");
	const auto rings = [&]{
		Yard yard_;
		for(const auto& [at, cell] : tree) yard_.Set(at[0] + 4, at[1] + 4, at[2] + 4, cell);
		int ends = 0, lying = 0;
		for(const Quad& quad : yard_.Mesh(rules).opaque) if((quad.b & 255) == log){ const int size = static_cast<int>(((quad.a >> 23 & 15) + 1) * ((quad.a >> 27 & 15) + 1)); if((quad.b >> 24 & 3) != 3) ends += 100; else if((quad.b >> 26 & 3) == 0) ends += size; else if((quad.b >> 26 & 3) == 2) lying += size; }
		return std::pair{ends, lying};
	};
	const auto whole = rings();
	const auto dig = [&](const std::array<int, 3>& at){
		tree.erase(at);
		CutLogs(rules, at, [&](const std::array<int, 3>& to){ const auto found = tree.find(to); return std::optional<Cell>(found == tree.end() ? Cell{} : found->second); }, [&](const std::array<int, 3>& to, const Cell& cell){ tree[to] = cell; });
	};
	dig({2, 2, 0});
	const auto branch = rings();
	dig({0, 1, 0});
	const auto trunk = rings();
	Check(whole == std::pair{0, 12} && branch.first == 2 && trunk.first == 4, "rings show only where the wood was cut");
	RayHit hit;
	hit.cell = {0, 0, 0}; hit.before = {1, 0, 0}; hit.normal = {1, 0, 0}; hit.point = {1.0f, 0.5f, 0.5f}; hit.block = Cell{stone};
	const auto placed = Aim(rules, hit, log, Build::Block, 1.0f, 0.0f, [](int, int, int){ return std::optional<Cell>(Cell{}); });
	Check(placed && placed->block.state == MakeLog({0}) && FormByName("log_x") == MakeLog({0}) && FormByName("bark_z") == MakeLog({2, false, false}) && FormByName("log_y") == kFull, "a log is placed along the face it was put on");
	int trees = 0, stiff = 0;
	for(const Pattern& pattern : rules.patterns) if(pattern.category == "tree") for(const Cell& cell : pattern.cells) if(cell.block != kKeep && rules.Of(cell.block).trunk){ ++trees; stiff += cell.state == kFull; }
	Check(trees > 100 && stiff == 0, "every tree of the default world has bark all around");
}

void TestBodies(const Rules& rules){
	const BlockId stone = rules.Find("stone"), dirt = rules.Find("dirt"), log = rules.Find("oak_log"), leaves = rules.Find("oak_leaves"), planks = rules.Find("planks"), vine = rules.Find("vine");
	std::map<Place, Cell> land;
	std::set<Place> placed;
	const auto read = [&](const Place& at){ const auto found = land.find(at); return std::optional<Cell>(found != land.end() ? found->second : at[1] < 0 ? Cell{dirt} : Cell{}); };
	const auto natural = [&](const Place& at){ return !placed.contains(at); };
	const auto cut = [&](const Place& at){
		const Cell old = *read(at);
		const bool wild = natural(at);
		land[at] = {};
		placed.insert(at);
		return FindFallen(rules, at, old, wild, read, natural);
	};
	const auto count = [&](const std::vector<Placed>& all, BlockId block){ return std::count_if(all.begin(), all.end(), [&](const Placed& one){ return one.second.block == block; }); };
	// 高さ 6 の幹と、上の葉。x に立つ。
	const auto tree = [&](int x, int y = 0){
		for(int n = 0; n < 6; ++n) land[{x, y + n, 0}] = log;
		for(int h = 4; h < 8; ++h) for(int dz = -2; dz <= 2; ++dz) for(int dx = -2; dx <= 2; ++dx) if(dx || dz || h > 5) land.try_emplace({x + dx, y + h, dz}, leaves);
	};
	const auto start = [&]{ land.clear(); placed.clear(); };

	tree(0);
	Check(cut({1, 5, 0}).empty() && cut({0, -5, 0}).empty(), "digging leaves or far below a tree does not fell it");
	auto fallen = cut({0, 1, 0});
	Check(fallen.size() == 1 && count(fallen[0], log) == 4 && count(fallen[0], leaves) == 97 && fallen[0].size() == 101, "cutting the trunk drops everything above it");
	start();
	tree(0);
	land[{0, 0, 1}] = dirt;
	land[{0, 1, 1}] = dirt;
	land[{0, 2, 1}] = dirt;
	Check(cut({0, 1, 0}).size() == 1, "natural ground beside the trunk does not hold it");
	start();
	tree(0);
	land[{0, 3, 1}] = planks;
	placed.insert({0, 3, 1});
	Check(cut({0, 1, 0}).empty() && cut({0, 3, 1}).size() == 1, "a placed block holds the tree until it is removed");
	start();
	tree(0, 20);
	Check(cut({0, 21, 0}).empty() && cut({0, 23, 0}).empty(), "a tree that floated from the start stays");
	start();
	tree(0);
	Check(cut({0, -1, 0}).size() == 1, "digging the ground from under a tree fells it");
	start();
	tree(0);
	for(int n = 0; n < 6; ++n) placed.insert({0, n, 0});
	Check(cut({0, 1, 0}).empty(), "a trunk built by hand does not fall");
	start();
	tree(0);
	tree(4);
	fallen = cut({0, 0, 0});
	Check(fallen.size() == 1 && count(fallen[0], log) == 5 && std::all_of(fallen[0].begin(), fallen[0].end(), [](const Placed& one){ return one.first[0] < 2; }), "a neighbour keeps its own leaves and does not hold the tree");
	start();
	tree(0);
	if(vine != kAir) for(int n = 1; n <= 3; ++n) land[{2, 4 - n, 0}] = vine;
	fallen = cut({0, 0, 0});
	Check(vine != kAir && count(fallen[0], vine) == 3, "hanging vines go with the leaves");

	// 付属のどの木も、根元を切れば丸ごと倒れる。
	int trees = 0, whole = 0;
	for(const Pattern& pattern : rules.patterns){
		if(pattern.category != "tree") continue;
		start();
		std::vector<Place> foot;
		int logs = 0;
		for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
			const Cell cell = pattern.At(x, y, z);
			if(cell.block == kKeep || cell.block == kAir) continue;
			const int h = y - pattern.sink;
			land[{x, h, z}] = cell;
			if(rules.Of(cell.block).trunk && h >= 0) ++logs;
			if(rules.Of(cell.block).trunk && h == 0) foot.push_back({x, h, z});
		}
		if(foot.empty()) continue;
		++trees;
		std::size_t gone = 0;
		for(const Place& at : foot){
			++gone;
			for(const auto& one : cut(at)){
				for(const Placed& each : one) land[each.first] = {};
				gone += static_cast<std::size_t>(std::count_if(one.begin(), one.end(), [&](const Placed& each){ return rules.Of(each.second.block).trunk; }));
			}
		}
		if(static_cast<int>(gone) == logs) ++whole;
		else std::printf("     %s: %d of %d logs\n", pattern.name.c_str(), static_cast<int>(gone), logs);
	}
	std::printf("     %d kinds of tree\n", trees);
	Check(trees > 5 && whole == trees, "every kind of tree falls whole when its foot is cut");

	// 質量: 幹 4 本分の重さと、式で分かる棒の慣性。
	const auto near = [](float a, float b){ return std::abs(a - b) <= 1.0e-3f * (std::max)(1.0f, std::abs(b)); };
	std::vector<Placed> pole;
	for(int n = 0; n < 4; ++n) pole.push_back({{10, 5 + n, -3}, log});
	const BodyMass mass = MassOf(rules, BodyGrid::Of(pole));
	const float each = rules.Of(log).density;
	Check(near(mass.mass, each * 4.0f) && near(mass.centre[0], 10.5f) && near(mass.centre[1], 7.0f) && near(mass.centre[2], -2.5f), "mass and its centre follow the blocks");
	Check(near(mass.inertia[0], each * 4.0f * (16.0f + 1.0f) / 12.0f) && near(mass.inertia[1], each * 4.0f / 6.0f) && near(mass.inertia[3], 0.0f), "the inertia is that of a solid bar");
	pole[3].second = {stone, kSlab};
	const BodyMass uneven = MassOf(rules, BodyGrid::Of(pole));
	Check(near(uneven.mass, each * 3.0f + rules.Of(stone).density * 0.5f) && uneven.centre[1] > 7.0f, "a slab weighs half and pulls the centre towards it");
	pole[3].second = log;
	Check(rules.Of(log).density < 1000.0f && rules.Of(stone).density > 2000.0f && rules.Of(leaves).density < 100.0f, "wood floats, stone sinks, leaves are light");

	// 分割。
	start();
	tree(0);
	BodyGrid grid = BodyGrid::Of(cut({0, 0, 0})[0]);
	const auto total = grid.All().size();
	Check(SolidBoxes(rules, grid).size() == 1, "a straight trunk collides as one box");
	grid.Set({0, 2, 0}, {});
	const Pieces pieces = Split(rules, grid);
	Check(pieces.bodies.size() == 2 && pieces.loose.empty() && pieces.bodies[0].All().size() + pieces.bodies[1].All().size() == total - 1, "cutting a lying trunk makes two bodies");
	for(int n = 0; n < 6; ++n) grid.Set({0, n, 0}, {});
	Check(Split(rules, grid).bodies.empty() && Split(rules, grid).loose.size() == total - 5, "leaves without a trunk come loose");

	// 面: 世界に立っていた時と同じ形で、切り口が足される。
	Mesher mesher(rules);
	grid = BodyGrid::Of(pole);
	std::size_t area = 0;
	for(const auto& [key, mesh] : MeshBody(mesher, rules, grid)) for(const Quad& quad : mesh->opaque) area += static_cast<std::size_t>(((quad.a >> 23 & 15) + 1) * ((quad.a >> 27 & 15) + 1));
	Check(area == 18, "a body has all of its faces");

	BodyState state;
	start();
	tree(0);
	state.grid = BodyGrid::Of(cut({0, 0, 0})[0]);
	state.position = {1.5f, -2.0f, 1.0e5f};
	state.turn = {0.0f, 0.6f, 0.0f, 0.8f};
	state.velocity = {0.0f, -3.0f, 0.0f};
	const std::string data = EncodeBodies(rules, {state, state});
	const auto back = DecodeBodies(rules, data);
	Check(back && back->size() == 2 && (*back)[1].position == state.position && (*back)[1].turn == state.turn && (*back)[1].velocity == state.velocity && (*back)[1].grid.low == state.grid.low &&
		std::equal(state.grid.cells.begin(), state.grid.cells.end(), (*back)[1].grid.cells.begin(), (*back)[1].grid.cells.end(), [](const Cell& a, const Cell& b){ return a.Same(b); }), "bodies survive saving");
	bool refused = true;
	for(std::size_t size = 0; size < data.size(); size += 7) refused &= !DecodeBodies(rules, std::string_view(data).substr(0, size));
	Check(refused, "damaged bodies are refused");

	// 生えた木は自然の物で、そこを人が変えると違ってくる。保存にも残り、後ろに物を続けられる。
	World world(rules);
	Check(world.Natural(3, 4, 5), "an untouched cell is natural");
	world.Change(3, 4, 5, log);
	const bool made = world.Natural(3, 4, 5);
	world.MarkGrown(3, 4, 5);
	const std::string saved = EncodeChanges(rules, world.AllChanges(), world.AllGrown()) + data;
	const SavedChanges loaded = DecodeChanges(rules, saved);
	const bool grown = world.Natural(3, 4, 5);
	world.Change(3, 4, 5, stone);
	Check(!made && grown && !world.Natural(3, 4, 5) && loaded.grown.size() == 1 && loaded.rest == data, "grown trees count as natural and are saved with the bodies");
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

int main(int argc, char** argv){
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
	TestFlow(rules);
	TestLava(rules);
	TestBrush(rules);
	TestStructures(rules);
	TestLogs(rules);
	TestBodies(rules);
	if(argc > 1 && std::string_view(argv[1]) == "quick") return g_failed ? 1 : 0;       // 作っている間の、短い確かめ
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
