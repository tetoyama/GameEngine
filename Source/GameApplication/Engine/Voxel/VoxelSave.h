// =======================================================================
//
// VoxelSave.h
//
// 掘ったり置いたりした変更 (World::Changes) を、1 本のバイト列にする / 戻す。変えたマスだけが入る。
// ブロックと液体は名前で覚えるので、Blocks.yaml に足したり並べ替えたりしても、同じ物に戻る。
//
//   "VXCH"  u16 版  u64 種
//   u16 ブロックの数 { u8 長さ, 名前 }   u8 液体の数 { u8 長さ, 名前 }      (液体は版 2 から)
//   u32 立方体の数 { i32 x, y, z  u16 マスの数 { u16 y << 8 | z << 4 | x, u16 ブロック, u8 状態 } }   (状態は版 2 から)
//   u32 立方体の数 { i32 x, y, z  u16 マスの数 { u16 番号 } }   生えた物 (版 3 から)。この後ろに、ほかの物の保存を続けてよい
//
// 版 1 は形も液体も無い頃の並びで、読むだけ。数はどれもリトルエンディアン。
//
// =======================================================================
#pragma once

#include <string>
#include <string_view>

#include "VoxelWorld.h"

namespace voxel {

inline constexpr std::uint16_t kSaveVersion = 3;

inline std::string EncodeChanges(const Rules& rules, const World::Changes& changes, const World::Grown& grown = {}, std::uint16_t version = kSaveVersion){
	std::string out = "VXCH";
	const auto put = [&](std::uint64_t value, int bytes){ for(int n = 0; n < bytes; ++n) out.push_back(static_cast<char>(value >> (n * 8) & 255)); };
	const auto name = [&](const std::string& text){ const std::size_t length = (std::min)(text.size(), std::size_t{255}); put(length, 1); out.append(text, 0, length); };
	put(version, 2);
	put(rules.terrain.seed, 8);
	put(rules.blocks.size(), 2);
	for(const Block& block : rules.blocks) name(block.name);
	if(version >= 2){
		put(rules.liquids.size() - 1, 1);
		for(std::size_t n = 1; n < rules.liquids.size(); ++n) name(rules.Of(rules.liquids[n]).name);
	}
	put(changes.size(), 4);
	for(const auto& [key, cells] : changes){
		for(const int at : {key.x, key.y, key.z}) put(static_cast<std::uint32_t>(at), 4);
		put(cells.size(), 2);
		for(const auto& [index, cell] : cells){
			put(static_cast<std::uint32_t>(index), 2);
			put(cell.block, 2);
			if(version >= 2) put(cell.state, 1);
		}
	}
	if(version >= 3){
		put(grown.size(), 4);
		for(const auto& [key, cells] : grown){
			for(const int at : {key.x, key.y, key.z}) put(static_cast<std::uint32_t>(at), 4);
			put(cells.size(), 2);
			for(const int index : cells) put(static_cast<std::uint32_t>(index), 2);
		}
	}
	return out;
}

struct SavedChanges {
	World::Changes changes;
	World::Grown grown;                      // 生えた物
	std::string_view rest;                   // 続きに書かれていた物 (倒れた木など)。渡した data の中を指す
	std::string error;                       // 空でなければ読めなかった。changes は空
	std::vector<std::string> missing;        // 今の決まりに無いブロック。そのマスは元の地形のままになる
};

inline SavedChanges DecodeChanges(const Rules& rules, std::string_view data){
	SavedChanges saved;
	bool broken = false;
	const auto get = [&](int bytes) -> std::uint64_t {
		if(broken || data.size() < static_cast<std::size_t>(bytes)){ broken = true; return 0; }
		std::uint64_t value = 0;
		for(int n = 0; n < bytes; ++n) value |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[static_cast<std::size_t>(n)])) << (n * 8);
		data.remove_prefix(static_cast<std::size_t>(bytes));
		return value;
	};
	const auto name = [&]{
		const auto length = static_cast<std::size_t>(get(1));
		if(broken || data.size() < length){ broken = true; return std::string{}; }
		std::string text(data.substr(0, length));
		data.remove_prefix(length);
		return text;
	};
	const auto fail = [&](std::string why){ saved.changes.clear(); saved.grown.clear(); saved.error = std::move(why); return saved; };

	if(!data.starts_with("VXCH")) return fail("not a voxel save");
	data.remove_prefix(4);
	const auto version = static_cast<int>(get(2));
	if(version < 1 || version > kSaveVersion) return fail("unknown version " + std::to_string(version));
	if(const std::uint64_t seed = get(8); !broken && seed != rules.terrain.seed) return fail("made in a world with seed " + std::to_string(seed));

	std::vector<int> blocks(static_cast<std::size_t>(get(2)), -1);      // 保存した時の番号 → 今の番号。-1 = 今は無い
	std::vector<std::string> names(blocks.size());
	for(std::size_t n = 0; n < blocks.size() && !broken; ++n){
		names[n] = name();
		if(const auto found = rules.blockIds.find(names[n]); found != rules.blockIds.end()) blocks[n] = found->second;
	}
	std::array<int, 4> liquids{};
	if(version >= 2) for(int n = static_cast<int>(get(1)), at = 1; at <= n && !broken; ++at){
		const int index = rules.LiquidIndex(rules.Find(name()));
		if(at < 4) liquids[static_cast<std::size_t>(at)] = index;
	}
	std::vector<bool> lost(blocks.size());
	for(std::uint64_t cubes = get(4); cubes > 0 && !broken; --cubes){
		const auto axis = [&]{ return static_cast<int>(static_cast<std::uint32_t>(get(4))); };
		const int x = axis(), y = axis(), z = axis();
		for(std::uint64_t count = get(2); count > 0 && !broken; --count){
			const auto index = static_cast<int>(get(2));
			const auto block = static_cast<std::size_t>(get(2));
			const auto state = static_cast<State>(version >= 2 ? get(1) : 0);
			if(broken || index >= kChunk * kChunk * kChunk || block >= blocks.size()){ broken = true; break; }
			if(blocks[block] < 0){ lost[block] = true; continue; }
			saved.changes[{x, y, z}][index] = rules.Fix({static_cast<BlockId>(blocks[block]), WithLiquid(state, liquids[static_cast<std::size_t>(LiquidOf(state))])});
		}
	}
	if(version >= 3) for(std::uint64_t cubes = get(4); cubes > 0 && !broken; --cubes){
		const auto axis = [&]{ return static_cast<int>(static_cast<std::uint32_t>(get(4))); };
		const int x = axis(), y = axis(), z = axis();
		for(std::uint64_t count = get(2); count > 0 && !broken; --count) saved.grown[{x, y, z}].insert(static_cast<int>(get(2)));
	}
	if(broken) return fail("the data is cut off or damaged");
	saved.rest = data;
	for(std::size_t n = 0; n < lost.size(); ++n) if(lost[n]) saved.missing.push_back(names[n]);
	return saved;
}

} // namespace voxel
