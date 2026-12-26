// =======================================================================
//
// VoxelBrush.h
//
// 世界をまとめて変える道具の計算。どれも「何をどこへ置くか」(CellEdit の並び) を返すだけで、世界は変えない。
// マスを読む read(x, y, z) → std::optional<Cell> と、生成されたままかを答える natural(x, y, z) だけを使う。
//
//   Palette     : 置く物の混ぜ方。1 マスずつ / まだら / 高さで移り変わる
//   Mask        : 変えてよいマスの決まり
//   BrushEdits  : 筆のひと塗り。積む・塗り替える・消す・角を丸める、地面を上げ下げ・ならす・荒らす
//   Extrude     : つながった面を、まとめて押し出す・引っ込める
//   FillBox など : 選んだ箱を埋める・塗り替える・並べる・動かす
//   Mirror      : 対称の軸の反対側にも同じ物を置く
//   BuiltAround : ねらった物につながっている、人が置いた物の全体の箱
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "VoxelForm.h"
#include "VoxelNoise.h"
#include "VoxelRules.h"

namespace voxel {

using Spot = std::array<int, 3>;
struct CellEdit { Spot at{}; Cell cell; bool land = false; };      // land: 人が置いた物ではなく、地形として扱う
struct Box {
	Spot low{}, high{};                          // 両方とも含む
	static Box Of(const Spot& a, const Spot& b){ Box box; for(std::size_t k = 0; k < 3; ++k){ box.low[k] = (std::min)(a[k], b[k]); box.high[k] = (std::max)(a[k], b[k]); } return box; }
	bool Has(const Spot& at) const { for(std::size_t k = 0; k < 3; ++k) if(at[k] < low[k] || at[k] > high[k]) return false; return true; }
	int Size(std::size_t axis) const { return high[axis] - low[axis] + 1; }
	std::int64_t Count() const { return std::int64_t{Size(0)} * Size(1) * Size(2); }
};
inline constexpr std::int64_t kEditLimit = 300000;             // 1 度に変えるマスの数の上限

struct Palette {
	struct Item { Cell cell; float weight = 1.0f; };
	enum class Mix : std::uint8_t { Random, Patches, Height } mix = Mix::Random;
	std::vector<Item> items;
	float patch = 6.0f;                          // Patches: まだらの大きさ (m)
	int low = 0, high = 16;                      // Height: 最初の物が low、最後の物が high の高さ
	std::uint64_t seed = 1;

	Cell Pick(const Spot& at) const {
		if(items.empty()) return {};
		const float dice = static_cast<float>(Hash(seed, at[0], at[1], at[2]) >> 40) / 16777216.0f;      // 0 以上 1 未満
		if(mix == Mix::Height){
			const float along = std::clamp(static_cast<float>(at[1] - low) / static_cast<float>((std::max)(high - low, 1)), 0.0f, 1.0f) * static_cast<float>(items.size() - 1);
			return items[(std::min)(static_cast<std::size_t>(along + dice), items.size() - 1)].cell;
		}
		float total = 0.0f;
		for(const Item& item : items) total += (std::max)(item.weight, 0.0f);
		float place = dice;
		if(mix == Mix::Patches){
			const double size = (std::max)(patch, 1.0f);
			place = std::clamp(0.5f + Noise(seed, at[0] / size, at[1] / size, at[2] / size) * 0.9f, 0.0f, 0.9999f);
		}
		place *= total;
		for(const Item& item : items) if((place -= (std::max)(item.weight, 0.0f)) < 0.0f) return item.cell;
		return items.back().cell;
	}
};

struct Mask {
	std::vector<BlockId> blocks;                 // 空なら、どのブロックでも
	bool except = false;                         // blocks にある物だけを避ける
	bool surface = false;                        // 空気か水に触れているマスだけ
	enum class From : std::uint8_t { Any, Placed, Land } from = From::Any;
	std::optional<Box> inside;
	int low = INT_MIN, high = INT_MAX;

	template<typename Read, typename Natural>
	bool Allows(const Rules& rules, const Spot& at, const Cell& cell, Read&& read, Natural&& natural) const {
		if(at[1] < low || at[1] > high || (inside && !inside->Has(at))) return false;
		if(!blocks.empty() && (std::find(blocks.begin(), blocks.end(), cell.block) != blocks.end()) == except) return false;
		if(from != From::Any && natural(at[0], at[1], at[2]) != (from == From::Land)) return false;
		if(!surface) return true;
		for(std::size_t axis = 0; axis < 3; ++axis) for(const int side : {-1, 1}){
			Spot next = at;
			next[axis] += side;
			if(const std::optional<Cell> beside = read(next[0], next[1], next[2]); beside && !rules.Opaque(*beside)) return true;
		}
		return false;
	}
};

// 軸に垂直な鏡に映した時の状態。axis は 0 = x, 1 = y, 2 = z。
inline State MirrorState(State state, int axis) noexcept {
	const State form = FormOf(state);
	if(IsLog(state)){
		Log log = LogOf(state);
		if(log.axis == axis) std::swap(log.low, log.high);
		return MakeLog(log);
	}
	if(form == kSlab || form == kTopSlab) return axis == 1 ? WithLiquid(form == kSlab ? kTopSlab : kSlab, LiquidOf(state)) : state;
	if(!IsStairs(state)) return state;
	Stairs stairs = StairsOf(state);
	if(axis == 1) stairs.top = !stairs.top;
	else{
		if((static_cast<int>(stairs.facing) % 2 == 0) == (axis == 0)) stairs.facing = Turn(stairs.facing, 2);
		constexpr Corner kOther[5] = {Corner::Straight, Corner::OuterB, Corner::OuterA, Corner::InnerB, Corner::InnerA};
		stairs.corner = kOther[static_cast<int>(stairs.corner)];
	}
	return WithLiquid(MakeStairs(stairs), LiquidOf(state));
}
inline Pattern FlipPattern(const Pattern& pattern, int axis){
	Pattern out = pattern;
	for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
		Cell cell = pattern.At(axis == 0 ? pattern.width - 1 - x : x, axis == 1 ? pattern.height - 1 - y : y, axis == 2 ? pattern.depth - 1 - z : z);
		if(cell.block != kKeep) cell.state = MirrorState(cell.state, axis);
		out.cells[static_cast<std::size_t>((y * pattern.depth + z) * pattern.width + x)] = cell;
	}
	return out;
}

struct Symmetry {
	enum class Kind : std::uint8_t { None, X, Z, Both, Turn } kind = Kind::None;      // Turn: 90 度ずつ 4 つ
	int x2 = 0, z2 = 0;                          // 軸の位置の 2 倍。偶数 = マスの真ん中、奇数 = マスの境目 (+0.5)
};
inline std::vector<CellEdit> Mirror(const Rules& rules, std::vector<CellEdit> edits, const Symmetry& symmetry){
	if(symmetry.kind == Symmetry::Kind::None) return edits;
	const std::size_t count = edits.size();
	const auto turnable = [&](const Cell& cell){ return rules.Of(cell.block).shape != BlockShape::Liquid; };
	if(symmetry.kind == Symmetry::Kind::Turn){
		for(int turn = 1; turn < 4; ++turn) for(std::size_t n = 0; n < count; ++n){
			CellEdit edit = edits[n];
			int dx = edit.at[0] * 2 - symmetry.x2, dz = edit.at[2] * 2 - symmetry.z2;
			if((dx + dz) & 1) continue;              // 軸がマスの真ん中と境目にまたがると、4 つに回せない
			for(int k = 0; k < turn; ++k){ const int old = dx; dx = -dz; dz = old; }
			edit.at[0] = (dx + symmetry.x2) / 2; edit.at[2] = (dz + symmetry.z2) / 2;
			if((dx + symmetry.x2) & 1) continue;
			if(turnable(edit.cell)) edit.cell.state = TurnState(edit.cell.state, turn);
			edits.push_back(edit);
		}
		return edits;
	}
	const auto across = [&](int axis){
		const std::size_t now = edits.size();
		for(std::size_t n = 0; n < now; ++n){
			CellEdit edit = edits[n];
			int& along = edit.at[static_cast<std::size_t>(axis)];
			along = (axis == 0 ? symmetry.x2 : symmetry.z2) - along;
			if(turnable(edit.cell)) edit.cell.state = MirrorState(edit.cell.state, axis);
			edits.push_back(edit);
		}
	};
	if(symmetry.kind != Symmetry::Kind::Z) across(0);
	if(symmetry.kind != Symmetry::Kind::X) across(2);
	return edits;
}

// ---------------------------------------------------------------- 筆

struct Brush {
	enum class Action : std::uint8_t { Add, Paint, Erase, Round, Raise, Lower, Smooth, Flatten, Roughen } action = Action::Add;
	enum class Shape : std::uint8_t { Sphere, Cube, Cylinder, Diamond } shape = Shape::Sphere;
	int radius = 4, height = 1;                  // height は Cylinder の高さ
	float strength = 1.0f;                       // 地面を 1 度に変える高さ (m) や、ならす強さ
	float level = 0.0f;                          // Flatten でそろえる高さ
	bool halves = true;                          // 地面の高さをスラブで半分ずつにもする
	std::uint64_t seed = 1;                      // Roughen のでこぼこ
	int step = 0;                                // 引き始めてから何度目か。わずかずつの上げ下げを、段の丸めで失わないため
	bool Land() const { return action >= Action::Raise; }
};
inline constexpr std::array<const char*, 9> kBrushActions{"Add", "Paint", "Erase", "Round off", "Raise land", "Lower land", "Smooth land", "Flatten land", "Roughen land"};
inline constexpr std::array<const char*, 4> kBrushShapes{"Sphere", "Cube", "Cylinder", "Diamond"};

template<typename Visit>
void ForEachInBrush(const Brush& brush, const Spot& centre, Visit&& visit){
	const int r = brush.radius, up = brush.shape == Brush::Shape::Cylinder ? brush.height - 1 : r, down = brush.shape == Brush::Shape::Cylinder ? 0 : r;
	const float round = (static_cast<float>(r) + 0.4f) * (static_cast<float>(r) + 0.4f);
	for(int y = -down; y <= up; ++y) for(int z = -r; z <= r; ++z) for(int x = -r; x <= r; ++x){
		if(brush.shape == Brush::Shape::Sphere && static_cast<float>(x * x + y * y + z * z) > round) continue;
		if(brush.shape == Brush::Shape::Cylinder && static_cast<float>(x * x + z * z) > round) continue;
		if(brush.shape == Brush::Shape::Diamond && std::abs(x) + std::abs(y) + std::abs(z) > r) continue;
		visit(Spot{centre[0] + x, centre[1] + y, centre[2] + z});
	}
}

namespace detail {

inline bool IsLand(const Rules& rules, const Cell& cell){ return rules.Of(cell.block).Opaque() && !rules.Of(cell.block).trunk; }

// from の高さに一番近い、地面の上面の高さ。スラブは半分。見つからなければ nullopt。
template<typename Read>
std::optional<float> LandHeight(const Rules& rules, int x, int from, int z, Read&& read){
	constexpr int kReach = 48;
	std::optional<Cell> cell = read(x, from, z);
	if(!cell) return std::nullopt;
	int y = from;
	if(IsLand(rules, *cell)){
		for(;; ++y){
			const std::optional<Cell> above = read(x, y + 1, z);
			if(!above || y - from > kReach) return std::nullopt;
			if(!IsLand(rules, *above)) break;
			cell = above;
		}
	}
	else for(;; ){
		cell = read(x, --y, z);
		if(!cell || from - y > kReach) return std::nullopt;
		if(IsLand(rules, *cell)) break;
	}
	return static_cast<float>(y) + (FormOf(cell->state) == kSlab ? 0.5f : 1.0f);
}

// 1 列の地面を height から target にする。表面と、その下 3 段の重なりは保つ。
template<typename Read>
void MoveLand(const Rules& rules, int x, int z, float height, float target, bool halves, Read&& read, std::vector<CellEdit>& out){
	target = halves ? std::round(target * 2.0f) / 2.0f : std::round(target);
	if(target == height) return;
	const int top = static_cast<int>(std::ceil(height)) - 1, whole = static_cast<int>(std::floor(target));
	const bool half = target > static_cast<float>(whole);
	const std::optional<Cell> on = read(x, top + 1, z);
	if(!on || rules.Of(on->block).trunk) return;                    // 木の根元は動かさない
	std::array<BlockId, 4> layers{};
	for(int n = 0; n < 4; ++n){
		const std::optional<Cell> cell = read(x, top - n, z);
		layers[static_cast<std::size_t>(n)] = cell && IsLand(rules, *cell) ? cell->block : n ? layers[static_cast<std::size_t>(n - 1)] : rules.stone;
	}
	const BlockId liquid = rules.LiquidIn(*on);
	const Cell plant = rules.Of(on->block).shape == BlockShape::Cross ? *on : Cell{};
	const auto put = [&](int y, Cell cell){ if(const std::optional<Cell> old = read(x, y, z); old && !old->Same(cell) && !(rules.Of(old->block).Solid() && y > top)) out.push_back({{x, y, z}, cell, true}); };
	for(int y = (std::min)(top, whole - 1) - 3; y < whole; ++y) put(y, layers[static_cast<std::size_t>((std::min)(whole - 1 - y, 3))]);
	int next = whole;
	if(half) put(next++, rules.Soak({layers[0], kSlab}, Cell{liquid}));
	for(int y = next; y <= top; ++y) put(y, Cell{liquid});
	if(plant.block == kAir) return;
	// 草花は、丸ごとの地面の上へ移す。
	for(int y = top + 1; y < top + 4; ++y) if(const std::optional<Cell> old = read(x, y, z); y >= next && old && rules.Of(old->block).shape == BlockShape::Cross) put(y, Cell{liquid});
	if(!half) put(next, plant);
}

} // namespace detail

// centre に筆を 1 度当てた結果。
template<typename Read, typename Natural>
std::vector<CellEdit> BrushEdits(const Rules& rules, const Brush& brush, const Spot& centre, const Palette& palette, const Mask& mask, Read&& read, Natural&& natural){
	using Action = Brush::Action;
	std::vector<CellEdit> out;
	if(brush.Land()){
		const int r = brush.radius, edge = brush.action == Action::Smooth ? 2 : 0, wide = (r + edge) * 2 + 1;
		std::vector<std::optional<float>> heights(static_cast<std::size_t>(wide) * wide);
		const auto at = [&](int x, int z) -> std::optional<float>& { return heights[static_cast<std::size_t>((z + r + edge) * wide + x + r + edge)]; };
		for(int z = -r - edge; z <= r + edge; ++z) for(int x = -r - edge; x <= r + edge; ++x) at(x, z) = detail::LandHeight(rules, centre[0] + x, centre[1], centre[2] + z, read);
		for(int z = -r; z <= r; ++z) for(int x = -r; x <= r; ++x){
			const std::optional<float> height = at(x, z);
			const float away = brush.shape == Brush::Shape::Cube ? static_cast<float>((std::max)(std::abs(x), std::abs(z))) : brush.shape == Brush::Shape::Diamond ? static_cast<float>(std::abs(x) + std::abs(z)) : std::sqrt(static_cast<float>(x * x + z * z));
			const float near_ = 1.0f - away / (static_cast<float>(r) + 0.5f);
			if(!height || near_ <= 0.0f) continue;
			const Spot top{centre[0] + x, static_cast<int>(std::ceil(*height)) - 1, centre[2] + z};
			if(const std::optional<Cell> cell = read(top[0], top[1], top[2]); !cell || !mask.Allows(rules, top, *cell, read, natural)) continue;
			const float weight = near_ * near_ * (3.0f - 2.0f * near_);      // 縁へなだらかに
			float target = *height;
			switch(brush.action){
			case Action::Raise: case Action::Lower:{
				const float unit = brush.halves ? 2.0f : 1.0f, once = brush.strength * weight * unit;
				const float now = (std::floor(once * static_cast<float>(brush.step + 1) + 0.5f) - std::floor(once * static_cast<float>(brush.step) + 0.5f)) / unit;
				target += brush.action == Action::Raise ? now : -now;
				break;
			}
			case Action::Flatten: target += (brush.level - target) * std::clamp(weight * 2.0f * brush.strength, 0.0f, 1.0f); break;
			case Action::Roughen: target += Noise(brush.seed, top[0] / 5.0, top[2] / 5.0) * 2.0f * brush.strength * weight; break;
			default:{
				float sum = 0.0f, count = 0.0f;
				for(int dz = -2; dz <= 2; ++dz) for(int dx = -2; dx <= 2; ++dx) if(const std::optional<float> beside = at(x + dx, z + dz)){
					const float part = 1.0f / static_cast<float>(1 + dx * dx + dz * dz);
					sum += *beside * part; count += part;
				}
				target += (sum / count - target) * std::clamp(weight * 2.0f * brush.strength, 0.0f, 1.0f);
				break;
			}
			}
			detail::MoveLand(rules, top[0], top[2], *height, target, brush.halves, read, out);
		}
		return out;
	}
	ForEachInBrush(brush, centre, [&](const Spot& at){
		const std::optional<Cell> old = read(at[0], at[1], at[2]);
		if(!old || !mask.Allows(rules, at, *old, read, natural)) return;
		const Block& block = rules.Of(old->block);
		Cell next = *old;
		if(brush.action == Action::Add){ if(!block.Solid()) next = rules.Soak(palette.Pick(at), *old); }
		else if(brush.action == Action::Paint){
			if(!block.Opaque()) return;
			next = palette.Pick(at);
			if(FormOf(next.state) == kFull && old->Partial() && rules.Of(next.block).Opaque()) next.state = old->state;      // スラブや階段の形は残す
		}
		else if(brush.action == Action::Erase){ if(block.shape != BlockShape::Liquid) next = rules.Drained(*old); }
		else{
			// 周りの 27 マスの、多い方に合わせる。
			std::map<BlockId, int> kinds;
			int solid = 0;
			for(int n = 0; n < 27; ++n) if(const std::optional<Cell> beside = read(at[0] + n % 3 - 1, at[1] + n / 9 - 1, at[2] + n / 3 % 3 - 1); beside && rules.Of(beside->block).Solid()){ ++solid; if(rules.Opaque(*beside)) ++kinds[beside->block]; }
			if(block.Solid() ? solid >= 13 : solid < 15 || kinds.empty()) return;
			next = block.Solid() ? rules.Drained(*old) : Cell{std::max_element(kinds.begin(), kinds.end(), [](const auto& a, const auto& b){ return a.second < b.second; })->first};
		}
		if(!next.Same(*old)) out.push_back({at, next, false});
	});
	return out;
}

// ---------------------------------------------------------------- 面

// cell の normal 側の面につながっている、同じブロックの見えている面の全部 (same が false なら、ブロックが違ってもよい)。
template<typename Read, typename Natural>
std::vector<Spot> FaceOf(const Rules& rules, const Spot& cell, const Spot& normal, bool same, const Mask& mask, std::size_t limit, Read&& read, Natural&& natural){
	std::vector<Spot> face;
	const std::optional<Cell> first = read(cell[0], cell[1], cell[2]);
	const std::size_t axis = normal[0] ? 0 : normal[1] ? 1 : 2;
	if(!first || normal == Spot{}) return face;
	std::set<Spot> seen{cell};
	std::vector<Spot> open{cell};
	for(std::size_t n = 0; n < open.size() && face.size() < limit; ++n){
		const Spot at = open[n];
		const std::optional<Cell> here = read(at[0], at[1], at[2]), out = read(at[0] + normal[0], at[1] + normal[1], at[2] + normal[2]);
		if(!here || !out || !rules.Of(here->block).Solid() || rules.Of(out->block).Solid() || (same && here->block != first->block) || !mask.Allows(rules, at, *here, read, natural)) continue;
		face.push_back(at);
		for(std::size_t k = 0; k < 3; ++k) if(k != axis) for(const int side : {-1, 1}){
			Spot next = at;
			next[k] += side;
			if(seen.insert(next).second) open.push_back(next);
		}
	}
	return face;
}

// 面を count マスだけ押し出す。負なら引っ込める (掘る)。
template<typename Read>
std::vector<CellEdit> Extrude(const Rules& rules, const std::vector<Spot>& face, const Spot& normal, int count, Read&& read){
	std::vector<CellEdit> out;
	for(const Spot& at : face){
		const std::optional<Cell> source = read(at[0], at[1], at[2]);
		if(!source) continue;
		for(int n = count > 0 ? 1 : 0; count > 0 ? n <= count : n > count; count > 0 ? ++n : --n){
			const Spot to{at[0] + normal[0] * n, at[1] + normal[1] * n, at[2] + normal[2] * n};
			const std::optional<Cell> old = read(to[0], to[1], to[2]);
			if(!old || (count > 0 && rules.Of(old->block).Solid())) break;
			out.push_back({to, count > 0 ? rules.Soak(*source, *old) : rules.Drained(*old), false});
		}
	}
	return out;
}

// ---------------------------------------------------------------- 選んだ箱

enum class FillKind : std::uint8_t { Solid, Walls, Shell, Clear };      // Walls: 横の 4 面だけ、Shell: 6 面、Clear: 空気に
template<typename Read, typename Natural>
std::vector<CellEdit> FillBox(const Rules& rules, const Box& box, FillKind kind, const Palette& palette, const Mask& mask, Read&& read, Natural&& natural){
	std::vector<CellEdit> out;
	if(box.Count() > kEditLimit) return out;
	for(int y = box.low[1]; y <= box.high[1]; ++y) for(int z = box.low[2]; z <= box.high[2]; ++z) for(int x = box.low[0]; x <= box.high[0]; ++x){
		const bool side = x == box.low[0] || x == box.high[0] || z == box.low[2] || z == box.high[2];
		if((kind == FillKind::Walls && !side) || (kind == FillKind::Shell && !side && y != box.low[1] && y != box.high[1])) continue;
		const std::optional<Cell> old = read(x, y, z);
		if(!old || !mask.Allows(rules, {x, y, z}, *old, read, natural)) continue;
		if(const Cell next = kind == FillKind::Clear ? Cell{} : palette.Pick({x, y, z}); !next.Same(*old)) out.push_back({{x, y, z}, next, false});
	}
	return out;
}
// 中身のあるマスだけを塗り替える。スラブや階段の形は残る。
template<typename Read, typename Natural>
std::vector<CellEdit> ReplaceBox(const Rules& rules, const Box& box, const Palette& palette, const Mask& mask, Read&& read, Natural&& natural){
	std::vector<CellEdit> out;
	if(box.Count() > kEditLimit) return out;
	for(int y = box.low[1]; y <= box.high[1]; ++y) for(int z = box.low[2]; z <= box.high[2]; ++z) for(int x = box.low[0]; x <= box.high[0]; ++x){
		const std::optional<Cell> old = read(x, y, z);
		if(!old || old->block == kAir || !mask.Allows(rules, {x, y, z}, *old, read, natural)) continue;
		Cell next = palette.Pick({x, y, z});
		if(FormOf(next.state) == kFull && old->Partial() && rules.Of(old->block).Opaque() && rules.Of(next.block).Opaque()) next.state = old->state;
		if(!next.Same(*old)) out.push_back({{x, y, z}, next, false});
	}
	return out;
}

struct PasteOptions {
	bool air = false;                            // 空いた所も写す
	bool keep = false;                           // もとからある固い物は残す
};
// 箱の中身を step ずつずらして count 個並べる。move なら、もとの所を空にして 1 つだけ動かす。
template<typename Read, typename Natural>
std::vector<CellEdit> StackBox(const Rules& rules, const Box& box, const Spot& step, int count, bool move, const PasteOptions& options, Read&& read, Natural&& natural){
	std::vector<CellEdit> out;
	if(box.Count() * (std::max)(count, 1) > kEditLimit || step == Spot{}) return out;
	std::vector<CellEdit> source;
	std::map<Spot, Cell> emptied;
	for(int y = box.low[1]; y <= box.high[1]; ++y) for(int z = box.low[2]; z <= box.high[2]; ++z) for(int x = box.low[0]; x <= box.high[0]; ++x){
		const std::optional<Cell> cell = read(x, y, z);
		if(!cell) return {};
		if(cell->block != kAir || options.air) source.push_back({{x, y, z}, *cell, natural(x, y, z)});
		if(move && cell->block != kAir) emptied[{x, y, z}] = Cell{};
	}
	std::map<Spot, CellEdit> made;
	for(const auto& [at, cell] : emptied) made[at] = {at, cell, false};
	for(int n = 1; n <= (move ? 1 : count); ++n) for(const CellEdit& from : source){
		const Spot to{from.at[0] + step[0] * n, from.at[1] + step[1] * n, from.at[2] + step[2] * n};
		if(options.keep && !emptied.contains(to)) if(const std::optional<Cell> old = read(to[0], to[1], to[2]); !old || rules.Of(old->block).Solid()) continue;
		made[to] = {to, from.cell, from.land};
	}
	for(const auto& [at, edit] : made) if(const std::optional<Cell> old = read(at[0], at[1], at[2]); old && !old->Same(edit.cell)) out.push_back(edit);
	return out;
}

// start から、人が置いた物を伝って行ける所の全部を囲む箱。家を 1 つ選ぶのに使う。start が人の置いた物でなければ nullopt。
template<typename Read, typename Natural>
std::optional<Box> BuiltAround(const Spot& start, Read&& read, Natural&& natural, int reach = 64){
	const auto built = [&](const Spot& at){ const std::optional<Cell> cell = read(at[0], at[1], at[2]); return cell && cell->block != kAir && !natural(at[0], at[1], at[2]); };
	if(!built(start)) return std::nullopt;
	Box box{start, start};
	std::set<Spot> seen{start};
	std::vector<Spot> open{start};
	for(std::size_t n = 0; n < open.size() && open.size() < 200000; ++n){
		const Spot at = open[n];
		for(std::size_t k = 0; k < 3; ++k){ box.low[k] = (std::min)(box.low[k], at[k]); box.high[k] = (std::max)(box.high[k], at[k]); }
		for(int k = 0; k < 27; ++k){
			const Spot next{at[0] + k % 3 - 1, at[1] + k / 9 - 1, at[2] + k / 3 % 3 - 1};
			if(std::abs(next[0] - start[0]) >= reach || std::abs(next[1] - start[1]) >= reach || std::abs(next[2] - start[2]) >= reach) continue;
			if(!seen.contains(next) && built(next)){ seen.insert(next); open.push_back(next); }
		}
	}
	return box;
}

} // namespace voxel
