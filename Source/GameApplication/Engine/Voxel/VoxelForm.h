// =======================================================================
//
// VoxelForm.h
//
// 1 つのマスの中身。何のブロックか (BlockId) と、状態 (形 + 液体) の 2 バイト。
//
//   状態の bit 0..5 : 形。0 = 丸ごと、1 = 下半分、2 = 上半分、3..42 = 階段 (向き 4 × 上下 2 × 角 5)
//   状態の bit 6..7 : 同じマスに入っている液体。0 = なし、1..3 = Rules::liquids の番号 (1 は water)
//
// 形はどれも、マスを 2 × 2 × 2 に分けた小さな箱の集まり (octants)。面・光・当たり判定・視線は、この 8 bit だけを見るので、
// 形を足す時は Octants へ 1 行書けばよい。箱の番号は x + z * 2 + y * 4。
//
// 水そのもののマスは BlockId が水で状態 0。液体の bit が付くのは、丸ごとでない形と草花だけ。
// 保存したデータにこの番号が入るので、並びは変えずに後ろへ足すこと。
//
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace voxel {

using BlockId = std::uint8_t;
using State = std::uint8_t;

// 水平の向き。+Z が北。
enum class Facing : std::uint8_t { East, North, West, South };      // +x, +z, -x, -z
inline constexpr std::array<std::array<int, 2>, 4> kFacingStep{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
inline constexpr Facing Turn(Facing facing, int quarters) noexcept { return static_cast<Facing>((static_cast<int>(facing) + quarters) & 3); }

inline constexpr State kFormMask = 63;
inline constexpr State kFull = 0, kSlab = 1, kTopSlab = 2, kFirstStairs = 3, kForms = 43;
inline constexpr int kLiquidShift = 6;

// 階段の角。Outer = 出っ張った角 (高い所が 1/4)、Inner = へこんだ角 (3/4)。A は向きの Turn(+1) 側、B は Turn(-1) 側。
enum class Corner : std::uint8_t { Straight, OuterA, OuterB, InnerA, InnerB };

struct Stairs {
	Facing facing = Facing::East;            // 高い方。この向きへ歩くと上る
	bool top = false;                        // 上下さかさま
	Corner corner = Corner::Straight;
};
inline constexpr State MakeStairs(const Stairs& stairs) noexcept {
	return static_cast<State>(kFirstStairs + static_cast<int>(stairs.corner) * 8 + (stairs.top ? 4 : 0) + static_cast<int>(stairs.facing));
}
inline constexpr State FormOf(State state) noexcept { return static_cast<State>(state & kFormMask); }
inline constexpr bool IsStairs(State state) noexcept { return FormOf(state) >= kFirstStairs && FormOf(state) < kForms; }
inline constexpr Stairs StairsOf(State state) noexcept {
	const int n = FormOf(state) - kFirstStairs;
	return {static_cast<Facing>(n & 3), (n & 4) != 0, static_cast<Corner>(n / 8)};
}
inline constexpr int LiquidOf(State state) noexcept { return state >> kLiquidShift; }
inline constexpr State WithLiquid(State state, int liquid) noexcept { return static_cast<State>((state & kFormMask) | liquid << kLiquidShift); }

// 1 マス。BlockId だけを渡せば、丸ごとのブロックになる。
struct Cell {
	BlockId block = 0;
	State state = 0;
	constexpr Cell() = default;
	constexpr Cell(BlockId id, State with = 0) noexcept : block(id), state(with){}
	constexpr operator BlockId() const noexcept { return block; }
	constexpr bool Partial() const noexcept { return FormOf(state) != kFull; }
	constexpr bool Same(const Cell& other) const noexcept { return block == other.block && state == other.state; }
};

namespace detail {

constexpr std::uint8_t SideOctants(Facing facing) noexcept {      // その向き半分の箱 (上下とも)
	switch(facing){
	case Facing::East: return 0xaa;
	case Facing::North: return 0xcc;
	case Facing::West: return 0x55;
	default: return 0x33;
	}
}

constexpr std::uint8_t MakeOctants(State form) noexcept {
	if(form == kSlab) return 0x0f;
	if(form == kTopSlab) return 0xf0;
	if(!IsStairs(form)) return 0xff;
	const Stairs stairs = StairsOf(form);
	const std::uint8_t ahead = SideOctants(stairs.facing), a = SideOctants(Turn(stairs.facing, 1)), b = SideOctants(Turn(stairs.facing, 3));
	std::uint8_t tall = ahead;
	if(stairs.corner == Corner::OuterA) tall = static_cast<std::uint8_t>(ahead & a);
	else if(stairs.corner == Corner::OuterB) tall = static_cast<std::uint8_t>(ahead & b);
	else if(stairs.corner == Corner::InnerA) tall = static_cast<std::uint8_t>(ahead | a);
	else if(stairs.corner == Corner::InnerB) tall = static_cast<std::uint8_t>(ahead | b);
	const std::uint8_t base = stairs.top ? 0xf0 : 0x0f;
	return static_cast<std::uint8_t>(base | (tall & ~base));
}

// 面の番号は VoxelMesh.h と同じ (+x -x +y -y +z -z)。面の上の 4 つの区画は u + v * 2 (u は x か z、v は y か z)。
struct FormSides { std::array<std::uint8_t, 6> outer{}, inner{}; };     // outer: マスの境目にある面。inner: マスの真ん中にある面
constexpr FormSides MakeSides(std::uint8_t octants) noexcept {
	FormSides sides;
	for(int face = 0; face < 6; ++face){
		const int axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
		for(int quarter = 0; quarter < 4; ++quarter){
			int p[3]{};
			p[u] = quarter & 1;
			p[v] = quarter >> 1;
			p[axis] = face % 2 ? 0 : 1;
			const bool outside = octants >> (p[0] + p[2] * 2 + p[1] * 4) & 1;
			p[axis] ^= 1;
			const bool inside = octants >> (p[0] + p[2] * 2 + p[1] * 4) & 1;
			if(outside) sides.outer[static_cast<std::size_t>(face)] |= static_cast<std::uint8_t>(1 << quarter);
			else if(inside) sides.inner[static_cast<std::size_t>(face)] |= static_cast<std::uint8_t>(1 << quarter);
		}
	}
	return sides;
}

inline constexpr auto kOctants = []{ std::array<std::uint8_t, 64> all{}; for(int n = 0; n < 64; ++n) all[static_cast<std::size_t>(n)] = MakeOctants(static_cast<State>(n)); return all; }();
inline constexpr auto kSides = []{ std::array<FormSides, 64> all{}; for(std::size_t n = 0; n < 64; ++n) all[n] = MakeSides(kOctants[n]); return all; }();

} // namespace detail

inline constexpr std::uint8_t Octants(State state) noexcept { return detail::kOctants[state & kFormMask]; }
inline constexpr const detail::FormSides& SidesOf(State state) noexcept { return detail::kSides[state & kFormMask]; }

// 縦の軸で 90 度ずつ回す ((x, z) → (-z, x))。
inline constexpr State TurnState(State state, int quarters) noexcept {
	if(!IsStairs(state)) return state;
	Stairs stairs = StairsOf(state);
	stairs.facing = Turn(stairs.facing, quarters);
	return WithLiquid(MakeStairs(stairs), LiquidOf(state));
}

// 隣の階段に合わせて、角の形を決める。at(dx, dz) は隣のマス。
template<typename At>
State SettleStairs(State state, At&& at){
	Stairs stairs = StairsOf(state);
	stairs.corner = Corner::Straight;
	const auto beside = [&](Facing facing) -> std::optional<Stairs> {
		const Cell cell = at(kFacingStep[static_cast<std::size_t>(facing)][0], kFacingStep[static_cast<std::size_t>(facing)][1]);
		if(!IsStairs(cell.state)) return std::nullopt;
		const Stairs other = StairsOf(cell.state);
		return other.top == stairs.top ? std::optional(other) : std::nullopt;
	};
	// 同じ向きの階段が続いている側には、角を作らない。
	const auto free = [&](Facing facing){ const auto other = beside(facing); return !other || other->facing != stairs.facing; };
	const auto across = [&](const std::optional<Stairs>& other){ return other && (static_cast<int>(other->facing) + static_cast<int>(stairs.facing)) % 2 != 0; };
	if(const auto ahead = beside(stairs.facing); across(ahead) && free(Turn(ahead->facing, 2))) stairs.corner = ahead->facing == Turn(stairs.facing, 1) ? Corner::OuterA : Corner::OuterB;
	else if(const auto behind = beside(Turn(stairs.facing, 2)); across(behind) && free(behind->facing)) stairs.corner = behind->facing == Turn(stairs.facing, 1) ? Corner::InnerA : Corner::InnerB;
	return WithLiquid(MakeStairs(stairs), LiquidOf(state));
}

// YAML とスクリプトでの名前: full / slab / top_slab / stairs_east (north, west, south) / top_stairs_east …
inline std::optional<State> FormByName(std::string_view name){
	if(name == "full") return kFull;
	if(name == "slab") return kSlab;
	if(name == "top_slab") return kTopSlab;
	Stairs stairs;
	if(name.starts_with("top_")){ stairs.top = true; name.remove_prefix(4); }
	if(!name.starts_with("stairs_")) return std::nullopt;
	name.remove_prefix(7);
	constexpr std::string_view kNames[4] = {"east", "north", "west", "south"};
	for(int n = 0; n < 4; ++n) if(name == kNames[n]){ stairs.facing = static_cast<Facing>(n); return MakeStairs(stairs); }
	return std::nullopt;
}

} // namespace voxel
