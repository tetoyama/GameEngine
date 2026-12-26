// =======================================================================
//
// VoxelBody.h
//
// 世界から切り離されて、1 つの物として動くブロックの集まり。描画にも物理にも依存しない。
//
//   FindFallen : ブロックを 1 つ壊した時に、支えを失った木を探す
//   Split      : 物の中のブロックが減った時に、つながっている物どうしへ分ける
//   MassOf     : 材質の密度と形から、質量・重心・慣性
//   SolidBoxes : 当たり判定の箱 (葉は当たらない)
//   MeshBody   : 世界と同じ面 (VoxelMesh.h) を、物だけで作る
//   EncodeBodies / DecodeBodies : 保存
//
// マスの番号は、切り離された時の世界の番号のまま。物が動いても変わらず、動いた分は姿勢 (BodyState) だけが持つ。
//
// 木の決まり:
//   ・幹 (Blocks.yaml の trunk) は斜めでもつながる。真下の地面か、人が置いたブロックに触れていれば立っている
//   ・壊した事で支えを失った時だけ倒れる。初めから浮いている木は、掘っても浮いたまま
//   ・葉は一番近い幹の物。葉は支えにならず、隣の木の葉と触れていても止まらない
//
// =======================================================================
#pragma once

#include <bit>
#include <cmath>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "VoxelMesh.h"

namespace voxel {

using Place = std::array<int, 3>;
struct PlaceHash { std::size_t operator()(const Place& at) const noexcept { return static_cast<std::size_t>(Hash(0x5b0d, at[0], at[1], at[2])); } };
using Placed = std::pair<Place, Cell>;

inline constexpr int kLeafReach = 7;                   // 幹から葉をたどる歩数
inline constexpr std::size_t kMostTrunk = 4096;        // 幹がこれより多ければ、立っている物とみなす

// 物の中のブロック。外は空気。
struct BodyGrid {
	Place low{}, size{};
	std::vector<Cell> cells;

	static BodyGrid Of(const std::vector<Placed>& all){
		BodyGrid grid;
		if(all.empty()) return grid;
		Place high = grid.low = all.front().first;
		for(const auto& [at, cell] : all) for(std::size_t k = 0; k < 3; ++k){ grid.low[k] = (std::min)(grid.low[k], at[k]); high[k] = (std::max)(high[k], at[k]); }
		for(std::size_t k = 0; k < 3; ++k) grid.size[k] = high[k] - grid.low[k] + 1;
		grid.cells.resize(static_cast<std::size_t>(grid.size[0]) * static_cast<std::size_t>(grid.size[1]) * static_cast<std::size_t>(grid.size[2]));
		for(const auto& [at, cell] : all) grid.cells[grid.Index(at)] = cell;
		return grid;
	}
	bool Inside(const Place& at) const noexcept { for(std::size_t k = 0; k < 3; ++k) if(at[k] < low[k] || at[k] >= low[k] + size[k]) return false; return true; }
	Cell At(const Place& at) const noexcept { return Inside(at) ? cells[Index(at)] : Cell{}; }
	void Set(const Place& at, const Cell& cell){ if(Inside(at)) cells[Index(at)] = cell; }
	bool Empty() const noexcept { return std::none_of(cells.begin(), cells.end(), [](const Cell& cell){ return cell.block != kAir; }); }
	// 中身のあるマスを、下の段から順に。
	template<typename Visit>
	void Each(Visit&& visit) const {
		std::size_t n = 0;
		for(int y = 0; y < size[1]; ++y) for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x, ++n) if(cells[n].block != kAir) visit(Place{low[0] + x, low[1] + y, low[2] + z}, cells[n]);
	}
	std::vector<Placed> All() const { std::vector<Placed> all; Each([&](const Place& at, const Cell& cell){ all.emplace_back(at, cell); }); return all; }

private:
	std::size_t Index(const Place& at) const noexcept { return static_cast<std::size_t>(((at[1] - low[1]) * size[2] + at[2] - low[2]) * size[0] + at[0] - low[0]); }
};

namespace detail {

template<typename Visit> void Around26(const Place& at, Visit&& visit){ for(int n = 0; n < 27; ++n) if(n != 13) visit(Place{at[0] + n % 3 - 1, at[1] + n / 9 - 1, at[2] + n / 3 % 3 - 1}); }
inline constexpr int kFaces[6][3] = {{0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}};      // 真下が初め
inline Place Beside(const Place& at, int face){ return {at[0] + kFaces[face][0], at[1] + kFaces[face][1], at[2] + kFaces[face][2]}; }

using Places = std::unordered_set<Place, PlaceHash>;

// trunk から始めて、葉と、葉や幹に付く草花 (つる・ぶら下がる苔) を集める。別の幹の方が近い葉は取らない。
template<typename Read, typename Mine>
void TakeLeaves(const Rules& rules, const std::vector<Place>& trunk, Read&& read, Mine&& mine, std::vector<Placed>& out){
	const Places own(trunk.begin(), trunk.end());
	const auto shape = [&](const Place& at){ const std::optional<Cell> cell = read(at); return cell ? rules.Of(cell->block).shape : BlockShape::Air; };
	Places region, others;
	std::deque<std::pair<Place, int>> queue;
	for(const Place& at : trunk) queue.emplace_back(at, 0);
	while(!queue.empty()){
		const auto [at, step] = queue.front();
		queue.pop_front();
		Around26(at, [&](const Place& next){
			const std::optional<Cell> cell = read(next);
			if(!cell) return;
			if(rules.Of(cell->block).trunk){ if(step > 0 && !own.contains(next)) others.insert(next); return; }
			if(step < kLeafReach && rules.Of(cell->block).shape == BlockShape::Leaves && mine(next) && region.insert(next).second) queue.emplace_back(next, step + 1);
		});
	}
	// 同じ遠さなら、立っている木の物にする。
	std::unordered_map<Place, bool, PlaceHash> owner;
	std::deque<std::pair<Place, bool>> front;
	for(const Place& at : others) front.emplace_back(at, false);
	for(const Place& at : trunk) front.emplace_back(at, true);
	std::vector<Place> leaves;
	while(!front.empty()){
		const auto [at, ours] = front.front();
		front.pop_front();
		Around26(at, [&](const Place& next){
			if(!region.contains(next) || !owner.try_emplace(next, ours).second) return;
			front.emplace_back(next, ours);
			if(ours) leaves.push_back(next);
		});
	}
	std::sort(leaves.begin(), leaves.end());
	const auto add = [&](const Place& at){ const Cell cell = *read(at); out.emplace_back(at, Cell{cell.block, WithLiquid(cell.state, 0)}); };
	for(const Place& at : leaves) add(at);
	Places taken = own;
	taken.insert(leaves.begin(), leaves.end());
	const std::size_t count = out.size();
	for(std::size_t n = 0; n < count; ++n) for(const int way : {-1, 1}){
		Place next = out[n].first;
		for(next[1] += way; shape(next) == BlockShape::Cross && mine(next) && taken.insert(next).second; next[1] += way) add(next);
	}
}

} // namespace detail

// removed: 壊した所。old: そこにあった物、oldNatural: それは自然の物だったか。
// read(place) → std::optional<Cell> は壊した後の世界 (読めない所は nullopt)、natural(place) は、人が触っていないマスか。
// 返り値は倒れる木ごとの、幹・葉・付いている草花。
template<typename Read, typename Natural>
std::vector<std::vector<Placed>> FindFallen(const Rules& rules, const Place& removed, const Cell& old, bool oldNatural, Read&& read, Natural&& natural){
	std::vector<std::vector<Placed>> fallen;
	if(!rules.Of(old.block).Opaque()) return fallen;
	std::unordered_map<Place, std::optional<Cell>, PlaceHash> memory;
	const auto at = [&](const Place& place) -> const std::optional<Cell>& {
		const auto [found, fresh] = memory.try_emplace(place);
		if(fresh) found->second = read(place);
		return found->second;
	};
	const auto trunk = [&](const Place& place){ const std::optional<Cell>& cell = at(place); return cell && rules.Of(cell->block).trunk && natural(place); };
	enum class Hold { No, Yes, Unknown };
	const auto holds = [&](const Cell& cell, bool wild, bool below){ return rules.Of(cell.block).Opaque() && (wild ? below && !rules.Of(cell.block).trunk : true); };
	const auto held = [&](const Place& place){
		for(int face = 0; face < 6; ++face){
			const Place next = detail::Beside(place, face);
			const std::optional<Cell>& cell = at(next);
			if(!cell || holds(*cell, natural(next), face == 0)) return true;
		}
		return false;
	};
	struct Part { std::vector<Place> cells; bool stands = false, stood = false; };
	std::vector<Part> parts;
	detail::Places seen;
	detail::Around26(removed, [&](const Place& start){
		if(!trunk(start) || !seen.insert(start).second) return;
		Part part;
		part.cells.push_back(start);
		for(std::size_t n = 0; n < part.cells.size() && !part.stands; ++n){
			const Place here = part.cells[n];
			part.stands = held(here) || part.cells.size() > kMostTrunk;
			for(int face = 0; face < 6; ++face) if(detail::Beside(here, face) == removed) part.stood |= holds(old, oldNatural, face == 0);
			detail::Around26(here, [&](const Place& next){ if(trunk(next) && seen.insert(next).second) part.cells.push_back(next); });
		}
		parts.push_back(std::move(part));
	});
	// 壊したのが幹なら、それを通して立っていたか。
	if(oldNatural && rules.Of(old.block).trunk && (held(removed) || std::any_of(parts.begin(), parts.end(), [](const Part& part){ return part.stands; }))) for(Part& part : parts) part.stood = true;
	for(const Part& part : parts) if(!part.stands && part.stood){
		std::vector<Placed>& all = fallen.emplace_back();
		for(const Place& place : part.cells) all.emplace_back(place, *at(place));
		detail::TakeLeaves(rules, part.cells, at, natural, all);
	}
	return fallen;
}

struct Pieces { std::vector<BodyGrid> bodies; std::vector<Placed> loose; };      // loose: どの物にも付かない葉
inline Pieces Split(const Rules& rules, const BodyGrid& grid){
	Pieces pieces;
	const auto hard = [&](const Place& at){ return rules.Of(grid.At(at).block).Opaque(); };
	const auto read = [&](const Place& at){ return std::optional<Cell>(grid.At(at)); };
	detail::Places seen;
	grid.Each([&](const Place& start, const Cell&){
		if(!hard(start) || !seen.insert(start).second) return;
		std::vector<Place> part{start};
		for(std::size_t n = 0; n < part.size(); ++n) detail::Around26(Place(part[n]), [&](const Place& next){ if(hard(next) && seen.insert(next).second) part.push_back(next); });
		std::vector<Placed> all;
		for(const Place& at : part) all.emplace_back(at, grid.At(at));
		detail::TakeLeaves(rules, part, read, [](const Place&){ return true; }, all);
		for(const auto& [at, cell] : all) seen.insert(at);
		pieces.bodies.push_back(BodyGrid::Of(all));
	});
	grid.Each([&](const Place& at, const Cell& cell){ if(!seen.contains(at)) pieces.loose.emplace_back(at, cell); });
	return pieces;
}

struct BodyMass {
	float mass = 0.0f;                              // kg
	std::array<float, 3> centre{};                  // 重心。マスの番号と同じ座標 (m)
	std::array<float, 6> inertia{};                 // 重心の周り: xx yy zz xy xz yz
};
inline BodyMass MassOf(const Rules& rules, const BodyGrid& grid){
	double mass = 0.0;
	std::array<double, 3> sum{};
	struct Lump { std::array<double, 3> at; double mass, side; };
	std::vector<Lump> lumps;
	grid.Each([&](const Place& at, const Cell& cell){
		const Block& block = rules.Of(cell.block);
		if(!cell.Partial()){ lumps.push_back({{at[0] + 0.5, at[1] + 0.5, at[2] + 0.5}, block.density, 1.0}); return; }
		for(int n = 0; n < 8; ++n) if(Octants(cell.state) >> n & 1) lumps.push_back({{at[0] + 0.25 + 0.5 * (n & 1), at[1] + 0.25 + 0.5 * (n >> 2), at[2] + 0.25 + 0.5 * (n >> 1 & 1)}, block.density * 0.125, 0.5});
	});
	for(const Lump& lump : lumps){ mass += lump.mass; for(std::size_t k = 0; k < 3; ++k) sum[k] += lump.at[k] * lump.mass; }
	BodyMass out;
	if(mass <= 0.0) return out;
	std::array<double, 3> centre;
	for(std::size_t k = 0; k < 3; ++k) out.centre[k] = static_cast<float>(centre[k] = sum[k] / mass);
	std::array<double, 6> inertia{};
	for(const Lump& lump : lumps){
		const double x = lump.at[0] - centre[0], y = lump.at[1] - centre[1], z = lump.at[2] - centre[2], own = lump.side * lump.side / 6.0;     // 立方体そのものの分
		inertia[0] += lump.mass * (y * y + z * z + own);
		inertia[1] += lump.mass * (x * x + z * z + own);
		inertia[2] += lump.mass * (x * x + y * y + own);
		inertia[3] -= lump.mass * x * y;
		inertia[4] -= lump.mass * x * z;
		inertia[5] -= lump.mass * y * z;
	}
	out.mass = static_cast<float>(mass);
	for(std::size_t k = 0; k < 6; ++k) out.inertia[k] = static_cast<float>(inertia[k]);
	return out;
}

struct BodyBox { std::array<float, 3> low{}, high{}; };
inline std::vector<BodyBox> SolidBoxes(const Rules& rules, const BodyGrid& grid){
	std::vector<BodyBox> boxes;
	detail::Places used;
	const auto upright = [&](const Cell& cell){ return !rules.Of(cell.block).trunk || LogOf(cell.state).axis == 1; };
	int stem = 0, all_ = 0;
	grid.Each([&](const Place&, const Cell& cell){ if(rules.Of(cell.block).Opaque()){ ++all_; stem += upright(cell); } });
	// 横へ張り出した枝は、当たらない。幹が枝につっかえて浮かずに、地面へ寝るように。枝ばかりの物は、全部が当たる。
	const bool bare = stem * 4 < all_;
	const auto free = [&](const Place& at){ const Cell cell = grid.At(at); return rules.Of(cell.block).Opaque() && !cell.Partial() && (bare || upright(cell)) && !used.contains(at); };
	grid.Each([&](const Place& at, const Cell& cell){
		if(!rules.Of(cell.block).Opaque()) return;
		if(cell.Partial()){
			for(int n = 0; n < 8; ++n) if(Octants(cell.state) >> n & 1){
				BodyBox box;
				const Place bit{n & 1, n >> 2, n >> 1 & 1};
				for(std::size_t k = 0; k < 3; ++k) box.high[k] = (box.low[k] = static_cast<float>(at[k]) + 0.5f * static_cast<float>(bit[k])) + 0.5f;
				boxes.push_back(box);
			}
			return;
		}
		if(!free(at)) return;
		// 幹は縦に長いので、上、横、奥の順に伸ばす。
		Place size{1, 1, 1};
		for(const std::size_t axis : {std::size_t{1}, std::size_t{0}, std::size_t{2}}) for(;;){
			Place step{}, wide = size;
			step[axis] = size[axis];
			wide[axis] = 1;
			bool all = true;
			for(int y = 0; y < wide[1] && all; ++y) for(int z = 0; z < wide[2] && all; ++z) for(int x = 0; x < wide[0] && all; ++x) all = free({at[0] + step[0] + x, at[1] + step[1] + y, at[2] + step[2] + z});
			if(!all) break;
			++size[axis];
		}
		for(int y = 0; y < size[1]; ++y) for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x) used.insert({at[0] + x, at[1] + y, at[2] + z});
		BodyBox box;
		for(std::size_t k = 0; k < 3; ++k) box.high[k] = (box.low[k] = static_cast<float>(at[k])) + static_cast<float>(size[k]);
		boxes.push_back(box);
	});
	return boxes;
}

// 面のある立方体だけ。光は、物が空の下に立っている時の物。
inline std::vector<std::pair<CubeKey, std::shared_ptr<const ChunkMesh>>> MeshBody(Mesher& mesher, const Rules& rules, const BodyGrid& grid){
	std::vector<std::pair<CubeKey, std::shared_ptr<const ChunkMesh>>> out;
	if(grid.cells.empty()) return out;
	static const auto air = std::make_shared<const Cube>();
	std::map<CubeKey, std::shared_ptr<Cube>> cubes;
	grid.Each([&](const Place& at, const Cell& cell){
		std::shared_ptr<Cube>& cube = cubes[{CubeOf(at[0]), CubeOf(at[1]), CubeOf(at[2])}];
		if(!cube) cube = std::make_shared<Cube>();
		cube->Set(at[0] & 15, at[1] & 15, at[2] & 15, cell);
	});
	const auto cubeAt = [&](const CubeKey& key) -> std::shared_ptr<const Cube> { const auto found = cubes.find(key); return found == cubes.end() ? air : found->second; };
	std::map<CubeKey, std::shared_ptr<const SkyColumn>> skies;
	const int lowest = CubeOf(grid.low[1]) - 1, highest = grid.low[1] + grid.size[1];
	for(const auto& [key, cube] : cubes){
		Mesher::Neighbours beside;
		Mesher::Skies above;
		for(int n = 0; n < 27; ++n) beside[static_cast<std::size_t>(n)] = cubeAt({key.x + n % 3 - 1, key.y + n / 9 - 1, key.z + n / 3 % 3 - 1});
		for(int n = 0; n < 9; ++n){
			const int x = key.x + n % 3 - 1, z = key.z + n / 3 - 1;
			std::shared_ptr<const SkyColumn>& sky = skies[{x, 0, z}];
			if(!sky) sky = std::make_shared<SkyColumn>(MakeSkyColumn(rules, highest, [&](int cy){ return cubeAt({x, cy, z}); }, lowest));
			above[static_cast<std::size_t>(n)] = sky;
		}
		auto mesh = std::make_shared<const ChunkMesh>(mesher.Build(beside, above, key.y));
		if(!mesh->Empty()) out.emplace_back(key, std::move(mesh));
	}
	return out;
}

// ---- 保存 ----
//   "VXBD"  u16 版  u16 ブロックの数 { u8 長さ, 名前 }
//   u16 物の数 { f32 位置 x3  f32 向き x4  f32 速さ x3  f32 回る速さ x3  i32 low x3  u16 size x3  { u16 続く数, u16 ブロック, u8 状態 } ... }

struct BodyState {
	BodyGrid grid;
	std::array<float, 3> position{}, velocity{}, spin{};     // position: 重心の、世界の座標での位置
	std::array<float, 4> turn{0.0f, 0.0f, 0.0f, 1.0f};       // x y z w
};

inline std::string EncodeBodies(const Rules& rules, const std::vector<BodyState>& bodies){
	std::string out = "VXBD";
	const auto put = [&](std::uint64_t value, int bytes){ for(int n = 0; n < bytes; ++n) out.push_back(static_cast<char>(value >> (n * 8) & 255)); };
	const auto real = [&](const auto& values){ for(const float value : values) put(std::bit_cast<std::uint32_t>(value), 4); };
	put(1, 2);
	put(rules.blocks.size(), 2);
	for(const Block& block : rules.blocks){ const std::size_t length = (std::min)(block.name.size(), std::size_t{255}); put(length, 1); out.append(block.name, 0, length); }
	put(bodies.size(), 2);
	for(const BodyState& body : bodies){
		real(body.position); real(body.turn); real(body.velocity); real(body.spin);
		for(const int at : body.grid.low) put(static_cast<std::uint32_t>(at), 4);
		for(const int size : body.grid.size) put(static_cast<std::uint32_t>(size), 2);
		const std::vector<Cell>& cells = body.grid.cells;
		for(std::size_t n = 0, run = 0; n < cells.size(); n += run){
			for(run = 1; n + run < cells.size() && run < 65535 && cells[n + run].Same(cells[n]);) ++run;
			put(run, 2); put(cells[n].block, 2); put(cells[n].state, 1);
		}
	}
	return out;
}

// 壊れていたら nullopt。今の決まりに無いブロックは空気になる。
inline std::optional<std::vector<BodyState>> DecodeBodies(const Rules& rules, std::string_view data){
	bool broken = false;
	const auto get = [&](int bytes) -> std::uint64_t {
		if(broken || data.size() < static_cast<std::size_t>(bytes)){ broken = true; return 0; }
		std::uint64_t value = 0;
		for(int n = 0; n < bytes; ++n) value |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[static_cast<std::size_t>(n)])) << (n * 8);
		data.remove_prefix(static_cast<std::size_t>(bytes));
		return value;
	};
	const auto real = [&](auto& values){ for(float& value : values){ value = std::bit_cast<float>(static_cast<std::uint32_t>(get(4))); broken |= !std::isfinite(value); } };
	if(!data.starts_with("VXBD")) return std::nullopt;
	data.remove_prefix(4);
	if(get(2) != 1) return std::nullopt;
	std::vector<BlockId> blocks(static_cast<std::size_t>(get(2)), kAir);
	for(BlockId& block : blocks){
		const auto length = static_cast<std::size_t>(get(1));
		if(broken || data.size() < length) return std::nullopt;
		if(const auto found = rules.blockIds.find(std::string(data.substr(0, length))); found != rules.blockIds.end()) block = found->second;
		data.remove_prefix(length);
	}
	std::vector<BodyState> bodies;
	for(auto count = get(2); count > 0 && !broken; --count){
		BodyState body;
		real(body.position); real(body.turn); real(body.velocity); real(body.spin);
		for(int& at : body.grid.low) at = static_cast<int>(static_cast<std::uint32_t>(get(4)));
		std::uint64_t volume = 1;
		for(int& size : body.grid.size) volume *= static_cast<std::uint64_t>(size = static_cast<int>(get(2)));
		if(broken || volume == 0 || volume > 4'000'000) return std::nullopt;
		body.grid.cells.reserve(static_cast<std::size_t>(volume));
		while(body.grid.cells.size() < volume && !broken){
			const auto run = static_cast<std::size_t>(get(2)), block = static_cast<std::size_t>(get(2));
			const auto state = static_cast<State>(get(1));
			if(broken || run == 0 || run > volume - body.grid.cells.size() || block >= blocks.size()) return std::nullopt;
			body.grid.cells.insert(body.grid.cells.end(), run, blocks[block] == kAir ? Cell{} : rules.Fix({blocks[block], state}));
		}
		if(!body.grid.Empty()) bodies.push_back(std::move(body));
	}
	return broken ? std::nullopt : std::optional(std::move(bodies));
}

} // namespace voxel
