// =======================================================================
//
// VoxelStructure.h
//
// 世界の一部を構造物 (Pattern) にし、YAML に書く。エディタの Voxel Structures と、ゲームの中の設計図 (VoxelScriptAPI) が使う。
//
//   Capture        : 世界の箱 → Pattern。人が置いた物だけを拾い、地面の高さから埋める段数 (sink) を決め、部屋の中は「掘る空気」にする
//   WriteStructure : Pattern → YAML。RulesLoader::ReadStructure で読むと、同じ物に戻る
//   ForEachPlaced  : 向きを変えて置いた時の、1 マスずつの場所と中身
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "VoxelForm.h"
#include "VoxelRules.h"

namespace voxel {

struct CaptureOptions {
	enum class Air {
		Keep,       // 空いた所は書かない。置いた所の地形が残る
		Rooms,      // 上下を囲まれた所と、地面より下に掘った所だけを、空気にする
		All         // 箱の中の空いた所を全部、空気にする
	} air = Air::Rooms;
	bool placedOnly = true;         // 人が置いた物だけ。false なら、もとの地形と木も入れる
	std::optional<int> sink;        // 地面に埋める段数。無ければ、箱の縁の地面の高さから決める
};

struct Captured {
	Pattern pattern;                // name は空。category は "building"
	std::array<int, 3> from{};      // 空いた端を落とした後の、小さい方の角
	int blocks = 0, kinds = 0;      // 空気でないマスの数と、中身の種類
	std::string error;              // 空なら成功
	explicit operator bool() const { return error.empty(); }
};

// 名前に使えるのは a-z 0-9 _ だけ (ファイルの名前にもなる)。
inline bool IsStructureName(const std::string& name){
	return !name.empty() && name.size() <= 40 && std::all_of(name.begin(), name.end(), [](char c){ return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

// a と b は箱の向かい合う角 (両方とも含む)。read(x, y, z) → std::optional<Cell>、natural(x, y, z) → 生成されたままか。
template<typename Read, typename Natural>
Captured Capture(const Rules& rules, std::array<int, 3> a, std::array<int, 3> b, const CaptureOptions& options, Read&& read, Natural&& natural){
	Captured out;
	out.pattern.category = "building";
	out.pattern.rotation = true;
	std::array<int, 3> size{};
	for(std::size_t k = 0; k < 3; ++k){ if(a[k] > b[k]) std::swap(a[k], b[k]); size[k] = b[k] - a[k] + 1; }
	// 落とす端があるので、少し大きい箱までは受け取る。
	if(size[0] > 128 || size[1] > 256 || size[2] > 128){ out.error = "the box is larger than 128 x 256 x 128"; return out; }
	struct Spot { Cell cell; bool natural = false, wanted = false, carved = false; };
	std::vector<Spot> spots(static_cast<std::size_t>(size[0]) * size[1] * size[2]);
	const auto at = [&](int x, int y, int z) -> Spot& { return spots[(static_cast<std::size_t>(y) * size[2] + z) * size[0] + x]; };
	for(int y = 0; y < size[1]; ++y) for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x){
		const std::optional<Cell> cell = read(a[0] + x, a[1] + y, a[2] + z);
		if(!cell){ out.error = "part of the box is not loaded; move the camera closer"; return out; }
		Spot& spot = at(x, y, z);
		spot.cell = *cell;
		if(rules.Of(cell->block).shape == BlockShape::Liquid && IsFlowing(cell->state)) spot.cell = {};      // 流れて来た物は、水源からまた流れる
		spot.natural = natural(a[0] + x, a[1] + y, a[2] + z);
		spot.wanted = spot.cell.block != kAir && !(options.placedOnly && spot.natural);
	}
	// 箱の縁の列で、もとからある地面の高さ。その真ん中の値を地面とする。
	std::vector<int> levels;
	for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x){
		if(x > 0 && z > 0 && x + 1 < size[0] && z + 1 < size[2]) continue;
		int level = 0;
		for(int y = size[1] - 1; y >= 0 && !level; --y){
			const Spot& spot = at(x, y, z);
			if(spot.natural && !rules.Of(spot.cell.block).trunk && rules.Opaque(spot.cell)) level = y + 1;
		}
		levels.push_back(level);
	}
	std::nth_element(levels.begin(), levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 2), levels.end());
	const int ground = levels[levels.size() / 2];

	if(options.air != CaptureOptions::Air::Keep) for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x){
		int low = size[1], high = -1;
		for(int y = 0; y < size[1]; ++y) if(at(x, y, z).wanted){ low = (std::min)(low, y); high = y; }
		for(int y = 0; y < size[1]; ++y){
			Spot& spot = at(x, y, z);
			spot.carved = spot.cell.block == kAir && (options.air == CaptureOptions::Air::All || (y > low && y < high) || (y < ground && !spot.natural));
		}
	}
	std::array<int, 3> least{INT_MAX, INT_MAX, INT_MAX}, most{INT_MIN, INT_MIN, INT_MIN};
	for(int y = 0; y < size[1]; ++y) for(int z = 0; z < size[2]; ++z) for(int x = 0; x < size[0]; ++x){
		const Spot& spot = at(x, y, z);
		if(!spot.wanted && !(spot.carved && options.air == CaptureOptions::Air::Rooms)) continue;
		const std::array<int, 3> here{x, y, z};
		for(std::size_t k = 0; k < 3; ++k){ least[k] = (std::min)(least[k], here[k]); most[k] = (std::max)(most[k], here[k]); }
		out.blocks += spot.wanted;
	}
	if(!out.blocks){ out.error = options.placedOnly ? "no placed blocks in the box (turn off \"placed only\" to take natural ones too)" : "the box is empty"; return out; }
	Pattern& pattern = out.pattern;
	pattern.width = most[0] - least[0] + 1;
	pattern.height = most[1] - least[1] + 1;
	pattern.depth = most[2] - least[2] + 1;
	if(pattern.width > kPatternWide || pattern.depth > kPatternWide || pattern.height > kPatternTall){
		out.error = "larger than " + std::to_string(kPatternWide) + " x " + std::to_string(kPatternTall) + " x " + std::to_string(kPatternWide) + " (" + std::to_string(pattern.width) + " x " + std::to_string(pattern.height) + " x " + std::to_string(pattern.depth) + ")";
		return out;
	}
	pattern.sink = options.sink.value_or(ground - least[1]);
	for(std::size_t k = 0; k < 3; ++k) out.from[k] = a[k] + least[k];
	std::map<int, int> kinds;
	for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
		const Spot& spot = at(least[0] + x, least[1] + y, least[2] + z);
		pattern.cells.push_back(spot.wanted ? spot.cell : spot.carved ? Cell{kAir} : Cell{kKeep});
		if(spot.wanted) ++kinds[spot.cell.block << 8 | spot.cell.state];
	}
	out.kinds = static_cast<int>(kinds.size());
	return out;
}

namespace detail {

inline std::string Plain(float value){
	char text[32];
	std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
	return text;
}
inline std::string Quoted(const std::string& text){
	const bool plain = !text.empty() && std::all_of(text.begin(), text.end(), [](char c){ return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'; });
	if(plain && text.front() != '-') return text;
	if(char* end = nullptr; plain && (std::strtof(text.c_str(), &end), !*end)) return text;      // 負の数
	std::string out = "\"";
	for(const char c : text){ if(c == '"' || c == '\\') out += '\\'; out += c == '\n' || c == '\r' ? ' ' : c; }
	return out + '"';
}
inline std::string List(const std::vector<std::string>& names){
	std::string out = "[";
	for(const std::string& name : names) out += (out.size() > 1 ? ", " : "") + Quoted(name);
	return out + "]";
}
inline std::string Map(const Params& params){
	const std::map<std::string, std::string> sorted(params.values.begin(), params.values.end());
	std::string out = "{";
	for(const auto& [key, value] : sorted) out += (out.size() > 1 ? ", " : "") + Quoted(key) + ": " + Quoted(value);
	return out + "}";
}

} // namespace detail

// 1 つの構造物だけのファイルの中身。replace: 同じ名前の物が前に読まれていたら、置き換える。
inline std::string WriteStructure(const Rules& rules, const Pattern& pattern, bool replace = false){
	using detail::List, detail::Map, detail::Plain, detail::Quoted;
	const Pattern base;
	std::string out = "# Voxel Structures で書いた。手で直してもよい (書き方は Docs/Voxel_World.md)。\n# data は下の段から。1 つの文字列が 1 列で、左が西 (-x)、上の行が南 (-z)。. は何もしない所。\n";
	out += (pattern.section.empty() ? "structures" : pattern.section) + ":\n  - name: " + pattern.name + "\n";
	const auto line = [&](const std::string& key, const std::string& value){ out += "    " + key + ": " + value + "\n"; };
	if(replace) line("replace", "true");
	if(!pattern.category.empty()) line("category", Quoted(pattern.category));
	if(pattern.sink != base.sink) line("sink", std::to_string(pattern.sink));
	if(pattern.minY != base.minY) line("minY", std::to_string(pattern.minY));
	if(pattern.maxY != base.maxY) line("maxY", std::to_string(pattern.maxY));
	if(pattern.weight != base.weight) line("rarity", Plain(pattern.weight));
	if(pattern.randomChance != base.randomChance) line("randomChance", Plain(pattern.randomChance));
	if(pattern.scaleVariation != base.scaleVariation) line("scaleVariation", Plain(pattern.scaleVariation));
	if(pattern.rotation) line("rotation", "true");
	if(pattern.positionType != base.positionType) line("positionType", Quoted(pattern.positionType));
	if(!pattern.biomes.empty()) line("biomeConstraints", List(pattern.biomes));
	if(!pattern.decorations.empty()) line("decorations", List(pattern.decorations));
	if(!pattern.spawnEntities.empty()) line("spawnEntities", List(pattern.spawnEntities));
	if(!pattern.lootTables.empty()) line("lootTables", List(pattern.lootTables));
	if(!pattern.substructures.empty()) line("substructures", List(pattern.substructures));
	if(const Ground& g = pattern.ground; g.fit != Ground::Fit::None){
		std::string text = std::string("{fit: ") + kFitNames[static_cast<std::size_t>(g.fit)];
		if(g.level != base.ground.level) text += std::string(", level: ") + kLevelNames[static_cast<std::size_t>(g.level)];
		if(g.area == "mask") text += ", area: " + [&]{ std::string rows = "["; for(const std::string& row : g.areaRows) rows += (rows.size() > 1 ? ", \"" : "\"") + row + "\""; return rows + "]"; }();
		else if(g.area != base.ground.area) text += ", area: " + g.area;
		if(g.margin != base.ground.margin) text += ", margin: " + std::to_string(g.margin);
		if(g.blend != base.ground.blend) text += ", blend: " + std::to_string(g.blend);
		text += ", maxDifference: " + std::to_string(g.maxDifference);
		if(g.footing) text += ", footing: " + Quoted(rules.Of(g.footing).name) + ", footingDepth: " + std::to_string(g.footingDepth);
		line("ground", text + "}");
	}
	const auto list = [&](const char* key, const auto& items, auto&& text){
		if(items.empty()) return;
		out += std::string("    ") + key + ":\n";
		for(const auto& item : items) out += "      - {" + text(item) + "}\n";
	};
	list("algorithms", pattern.algorithms, [](const Algorithm& item){ return "type: " + Quoted(item.type) + ", params: " + Map(item.params); });
	list("spawn", pattern.spawn, [](const Spawn& item){ return "biomes: " + List(item.biomes) + ", algorithm: " + Quoted(item.algorithm) + ", params: " + Map(item.params); });

	// 中身の表。よく出る物ほど小さい番号にする。
	std::map<int, int> count;
	const auto key = [](const Cell& cell){ return cell.block << 8 | cell.state; };
	for(const Cell& cell : pattern.cells) if(cell.block != kKeep) ++count[key(cell)];
	std::vector<std::pair<int, int>> order;
	for(const auto& [cell, times] : count) order.push_back({-times, cell});
	std::sort(order.begin(), order.end());
	std::map<int, int> ids;
	bool carve = false;
	for(const auto& [times, cell] : order) if(cell >> 8 == kAir){ ids[cell] = 0; carve = true; }      // 掘る空気は 0
	for(const auto& [times, cell] : order) if(cell >> 8 != kAir) ids[cell] = static_cast<int>(ids.size()) + (carve ? 0 : 1);
	if(carve) line("carve", "true");
	std::vector<std::pair<int, int>> table;
	for(const auto& [cell, id] : ids) table.push_back({id, cell});
	std::sort(table.begin(), table.end());
	out += "    blocks:\n";
	for(const auto& [id, packed] : table){
		const Cell cell{static_cast<BlockId>(packed >> 8), static_cast<State>(packed & 255)};
		out += "      - {id: " + std::to_string(id) + ", block: " + Quoted(rules.Of(cell.block).name);
		if(FormOf(cell.state) != kFull && rules.Of(cell.block).Opaque()) out += ", form: " + FormName(cell.state);
		if(rules.Of(cell.block).shape == BlockShape::Liquid ? 0 : LiquidOf(cell.state)) out += ", liquid: " + rules.Of(rules.LiquidIn(cell)).name;
		out += "}\n";
	}
	const bool letters = table.empty() || table.back().first < static_cast<int>(kPatternDigits.size());
	out += "    data:\n";
	for(int y = 0; y < pattern.height; ++y){
		out += letters ? "      - [" : "      -\n";
		for(int z = 0; z < pattern.depth; ++z){
			std::string row;
			for(int x = 0; x < pattern.width; ++x){
				const Cell cell = pattern.At(x, y, z);
				const int id = cell.block == kKeep ? -1 : ids[key(cell)];
				if(letters) row += id < 0 ? '.' : kPatternDigits[static_cast<std::size_t>(id)];
				else row += (x ? ", " : "") + std::to_string(id);
			}
			out += letters ? (z ? ", \"" : "\"") + row + "\"" : "        - [" + row + "]\n";
		}
		if(letters) out += "]\n";
	}
	return out;
}

// 向きを turn (90 度ごと) だけ変え、at (地面のすぐ上のマス) に置いた時の、何かがあるマスの全部。場所と中身を visit へ渡す。
// 生成と同じ置き方。ただし ground (地形の合わせ方) と algorithms は働かない。
template<typename Visit>
void ForEachPlaced(const Pattern& pattern, const std::array<int, 3>& at, int turn, Visit&& visit){
	for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
		Cell cell = pattern.At(x, y, z);
		if(cell.block == kKeep) continue;
		cell.state = TurnState(cell.state, turn);
		int dx = x - pattern.width / 2, dz = z - pattern.depth / 2;
		for(int n = 0; n < (turn & 3); ++n){ const int old = dx; dx = -dz; dz = old; }
		visit(std::array<int, 3>{at[0] + dx, at[1] - pattern.sink + y, at[2] + dz}, cell);
	}
}

} // namespace voxel
