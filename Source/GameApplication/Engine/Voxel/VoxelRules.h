// =======================================================================
//
// VoxelRules.h
//
// 世界の決まりを YAML から読む。1 つのファイルに全部書いても、World.yaml の include で分けてもよい。
//
//   terrain    : 地形の数値 (VoxelTerrain.h の TerrainSettings)
//   blocks     : ブロックの見た目と性質
//   stones     : 岩の仲間。works (細工) と、vein (鉱脈) のある鉱石との組み合わせのブロックを自動で作る
//   strata     : 地層。どの高さにどの岩が出るか
//   biomes     : 生まれる条件・ブロックの層・アルゴリズム・構造物・植物・装飾・レア度
//   caveBiomes : 洞窟のバイオーム
//   structures : 3 次元の配列 + 補助情報 + 生成時のアルゴリズム
//   trees / plants / decorations : 3 次元の配列か 1 ブロック。生成時のアルゴリズムは持たない
//
// 3 次元の配列 (data) は 下の段 → 上の段、段の中は 奥行き (z) → 幅 (x)。数字の並び [0, 1, 0] でも、
// 1 文字 1 ブロックの文字列 "010" (0-9, a-z) でもよい。
//
// 読み間違いは errors に「どのファイルの何が」まで書き、読めた分だけで続ける。
//
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <yaml-cpp/yaml.h>

#include "VoxelForm.h"
#include "VoxelTerrain.h"

namespace voxel {

inline constexpr BlockId kAir = 0;
inline constexpr BlockId kKeep = 255;    // 構造物の data で「何もしない」。置いても地面を消さない
inline constexpr std::size_t kMaxBlocks = 254;   // 254 と 255 は、面を作る時の印に使う (VoxelMesh.h)

enum class BlockShape : std::uint8_t { Air, Cube, Leaves, Cross, Liquid };
enum class BlockTint : std::uint8_t { None, Grass, Foliage };

// テクスチャの接続: 隣に仲間 (同じ group のブロック) があるかどうかで、出す絵を選ぶ。
struct Connection {
	enum class Type : std::uint8_t {
		None,
		Column,      // 縦に続く間、根元・途中・先の絵に分ける。草花では、向きと揺れも 1 本につながる
		Frame,       // 仲間のいない側の縁にだけ、枠の絵を出す
		Slope        // 1 段下の手前にも仲間がいれば、横の面にも上面の絵を出す (草の斜面を途切れさせない)
	} type = Type::None;
	std::string bottom, middle, top;        // Column の絵。Frame は middle だけを使う
	float width = 0.12f;                    // Frame の枠の太さ (m)
	bool hang = false;                      // Column: 上から垂れる物 (揺れは先ほど大きい)
	std::string groupName;                  // 空なら自分だけ
	std::uint8_t group = 0;                 // 1 から。0 = 接続なし
};

struct Block {
	std::string name;
	BlockShape shape = BlockShape::Cube;
	BlockTint tint = BlockTint::None;       // 気候で色が変わるか
	std::string top, side, bottom;          // 画像の名前
	std::array<float, 3> color{1.0f, 1.0f, 1.0f};
	float tile = 3.0f, sideTile = 3.0f;     // 画像 1 枚を何ブロックに広げるか (上下 / 横)
	float light = 0.0f;                     // 光る強さ
	float blades = 0.0f;                    // 上の面に生やす草の葉の高さ (m)。0 = 生やさない
	bool fringe = true;                     // leaves: 面からはみ出す葉の房を付けるか (ガラスでは切る)
	bool trunk = false;                     // 木の幹。支えを失うと倒れる (VoxelBody.h)
	float density = 0.0f;                   // 1 m³ の重さ (kg)。書かなければ、形ごとの普通の値
	bool turn = true;                       // 向きを変えた絵を混ぜて繰り返しを隠す。レンガや板のように向きのある絵では切る
	std::array<float, 3> mapColor{0.5f, 0.5f, 0.5f};   // 遠景と地図の色
	Connection connect;
	// はみ出し: 隣り合う面の、rank の低い方の上へ、不ぞろいな縁で少しかぶさる。0 = しない。
	struct Spill { int rank = 0; float width = 0.25f; bool sides = false; } spill;   // width: かぶさる幅 (m)、sides: 横の面でも
	// 液体の広がり方。loss: 1 マス進むごとに下がる水位 (8 段のうち。1 = 7 マス、2 = 3 マス届く)、every: 1 マス進む秒数、
	// refill: 水源に挟まれたマスが水源になるか、soaks: スラブや草花と同じマスに入れるか
	struct Stream { int loss = 1; float every = 0.2f; bool refill = false, soaks = true; } flow;
	std::string vein, veinIn;               // 岩の画像の上に重ねる鉱脈の画像と、その岩。vein の light は、鉱脈の所だけに効く
	bool Opaque() const noexcept { return shape == BlockShape::Cube; }
	bool Solid() const noexcept { return shape == BlockShape::Cube || shape == BlockShape::Leaves; }
};

// 液体が別の液体やブロックに触れた時の反応。kKeep = 変えない。
struct Contact {
	BlockId liquid = kAir, with = kAir;     // liquid が with に触れたら
	BlockId source = kKeep, flowing = kKeep; // 触れた liquid が変わる物 (水源の時 / 流れて来た物の時)。横か上から触れた時だけ
	BlockId under = kKeep;                  // liquid が真上から落ちて来た with の水が変わる物 (with も液体の時)
	BlockId other = kKeep;                  // with が変わる物 (どの向きから触れても)
};

// アルゴリズムへ渡す数値と名前。
class Params {
public:
	std::unordered_map<std::string, std::string> values;
	bool Has(const std::string& key) const { return values.contains(key); }
	float Number(const std::string& key, float fallback) const {
		const auto found = values.find(key);
		if(found == values.end()) return fallback;
		if(found->second == "true") return 1.0f;
		if(found->second == "false") return 0.0f;
		char* end = nullptr;
		const float value = std::strtof(found->second.c_str(), &end);
		return end == found->second.c_str() ? fallback : value;
	}
	int Int(const std::string& key, int fallback) const { return static_cast<int>(Number(key, static_cast<float>(fallback))); }
	std::string Text(const std::string& key, const std::string& fallback = {}) const {
		const auto found = values.find(key);
		return found == values.end() ? fallback : found->second;
	}
};
struct Algorithm { std::string type; Params params; };

// 構造物と、周りの地形の合わせ方。構造物の `ground:` に書き、バイオームの structures の項目ごとに上書きできる。
struct Ground {
	enum class Fit : std::uint8_t {
		None,       // 何もしない。中心の地面の高さに、そのまま置く
		Cut,        // 敷地より高い所を削る (盛らない)
		Raise,      // 敷地より低い所を盛る (削らない)
		Blend,      // 敷地を平らにし、周りの地形をなだらかにつなぐ
		Follow,     // 構造物の縦の列ごとに、その場の地面へ合わせる (柵や道)。地形は変えない
		Stilts      // 敷地の上へ水平に置き、一番下のブロックを地面まで伸ばす。地形は変えない
	} fit = Fit::None;
	enum class Level : std::uint8_t { Auto, Centre, Low, Average, High } level = Level::Auto;   // 敷地の高さ。Auto = 合わせ方ごとの決まり
	std::string area = "base";              // 台座の領域: base (一番下の段) / all (全部の段) / box / circle / mask (areaRows)
	std::vector<std::string> areaRows;
	int margin = 0;                         // 領域を外へ広げる幅 (m)
	int blend = -1;                         // その外で、もとの地形へ戻す幅 (m)。-1 = 合わせ方ごとの決まり
	int maxDifference = 8;                  // 領域の中の高低差がこれを超える所には置かない
	BlockId footing = kAir;                 // 台座のブロック。kAir なら、その土地の地面のまま
	int footingDepth = 3;                   // 台座を地面の下へ埋める深さ
	std::vector<std::uint8_t> pad;          // 領域 [z][x]。読み込みで作る
	bool Shapes() const noexcept { return fit == Fit::Cut || fit == Fit::Raise || fit == Fit::Blend; }     // 地形の高さを変えるか
	int Ring() const noexcept { return blend >= 0 ? blend : fit == Fit::Blend ? 8 : 3; }
};

// 構造物・植物・装飾の形。
// 構造物が自分で名乗る、出る場所。バイオームの structures に書くのと同じ働き。
struct Spawn { std::vector<std::string> biomes; std::string algorithm = "grid"; Params params; };      // biomes が空なら、陸のバイオームの全部

inline constexpr int kPatternWide = 48, kPatternTall = 128;     // 1 つの構造物の大きさの限り
inline constexpr std::string_view kPatternDigits = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";     // data の 1 文字 = blocks の番号
inline constexpr std::array<const char*, 6> kFitNames{"none", "cut", "raise", "blend", "follow", "stilts"};
inline constexpr std::array<const char*, 5> kLevelNames{"auto", "centre", "low", "average", "high"};

struct Pattern {
	std::string section;                    // 書いてあった所: structures / trees / plants / decorations
	std::string name, category;
	int width = 1, height = 1, depth = 1;
	std::vector<Cell> cells;                // [y][z][x]。kKeep = 何もしない
	int sink = 0;                           // 地面に埋める段数
	int minY = -(1 << 20), maxY = 1 << 20;
	float weight = 1.0f;                    // rarity: 大きいほどよく出る
	float randomChance = 1.0f;
	float scaleVariation = 0.0f;
	bool rotation = false;
	std::string positionType = "ground";    // ground / water / ceiling / underground
	std::vector<std::string> biomes;        // 空なら、参照したどのバイオームでも
	std::vector<Algorithm> algorithms;      // 構造物だけ
	std::vector<Spawn> spawn;               // 構造物だけ
	Ground ground;                          // 構造物だけ
	std::vector<std::string> decorations, spawnEntities, lootTables, substructures;
	Cell At(int x, int y, int z) const { return cells[static_cast<std::size_t>((y * depth + z) * width + x)]; }
	bool Allows(const std::string& biome) const { return biomes.empty() || std::find(biomes.begin(), biomes.end(), biome) != biomes.end(); }
};

struct Layer { BlockId block = kAir; int thickness = 1; float randomChance = 1.0f; bool fill = false; int minY = 0, maxY = 0; };
struct Placement { int pattern = -1; std::string algorithm = "scatter"; Params params; Ground ground; };

struct Biome {
	std::string name;
	// 条件
	float minHeight = -1000.0f, maxHeight = 1000.0f;
	float temperature = 0.0f, humidity = 0.5f, downfall = 0.5f;
	float minSlope = 0.0f, maxSlope = 1000.0f, minMountain = 0.0f, maxMountain = 1.0f, minHard = 0.0f;
	enum class Water { No, Yes, Any } water = Water::No;    // 水の底のバイオームか
	// 大きさ
	float average = 200.0f, minSize = 60.0f, maxSize = 500.0f;
	bool cellular = false;                   // distribution: perlin / voronoi
	std::vector<Layer> layers;               // 下 → 上。最後が地表
	BlockId cliff = kAir;                    // 急な斜面に出る岩
	float cliffSlope = 1.15f;
	std::vector<Algorithm> algorithms;
	std::vector<Placement> structures;
	std::vector<int> trees, plants, decorations;
	float treeDensity = 0.0f, plantDensity = 0.0f, decorationDensity = 0.0f;   // 1 チャンク (16 × 16) あたりの数
	std::unordered_map<std::string, std::string> extraProperties;
	float weight = 1.0f;                     // rarity.weight
	float slabs = 1.0f;                      // 地形のスラブの多さ (SlabSettings::amount に掛ける)
};

struct CaveBiome {
	std::string name;
	float temperature = 0.0f, humidity = 0.5f;   // 真上の気候の好み
	float minDepth = 0.0f, maxDepth = 1000.0f;   // 地表からの深さ
	float weight = 1.0f;
	BlockId floor = kAir, wall = kAir, ceiling = kAir;     // kAir = もとの岩のまま
	struct Growth { BlockId block = kAir; float chance = 0.0f; int minLength = 1, maxLength = 1; BlockId tip = kAir; };
	std::vector<Growth> onFloor, onCeiling;
	std::vector<int> decorations;
	float decorationDensity = 0.0f;
};

struct Ore {
	BlockId block = kAir; float perChunk = 4.0f; int size = 8, minY = 0, maxY = 512;
	std::array<BlockId, 256> in{};    // もとの岩 → 置くブロック。kAir = そこには出ない
};

// 地層: 高さを厚みごとに区切り、土地 (region) ごとに、どの段がどの岩かを weight のくじで決める。
struct Strata {
	struct Rock { BlockId block = kAir; float weight = 1.0f; int minY = -(1 << 20), maxY = 1 << 20; };
	float thickness = 20.0f, region = 480.0f, bend = 26.0f;      // 段の厚み、同じ並びの続く広さ、段のうねり (m)
	std::vector<Rock> rocks;
};

struct CaveSettings {
	float amount = 1.0f;              // 0 で洞窟なし
	float water = 1.0f;               // 地下水の多さ
	int lavaLevel = -244;             // これより下の空洞は溶岩
	float ravines = 1.0f;
};

// 自然の斜面の、1 ブロックの段の手前に置く下半分のブロック。
struct SlabSettings {
	float amount = 1.0f;              // 0 で無し。1 で、高さの端数が 0.5 以上の所すべて
	float maxSlope = 0.95f;           // これより急な斜面と崖には置かない
	float reach = 3.0f;               // 段から何ブロック手前まで。大きいほど、なだらかな所にも広がる
};

struct Rules {
	TerrainSettings terrain;
	SlabSettings slabs;
	CaveSettings caves;
	std::unordered_map<std::string, std::string> textures;   // 画像の名前 → Asset のパス
	int texels = 512;                                        // 画像の 1 辺の画素数。64 以下なら、ドットの角を立てて描く (World.yaml の pixels)
	std::vector<Block> blocks;
	std::unordered_map<std::string, BlockId> blockIds;
	std::vector<Pattern> patterns;                       // 構造物・植物・装飾の全部
	std::unordered_map<std::string, int> patternIds;
	std::vector<Biome> biomes;
	std::vector<CaveBiome> caveBiomes;
	std::vector<Ore> ores;
	Strata strata;                                       // 空なら stone と deepslate の 2 段だけ
	std::vector<BlockId> hosts;                          // 岩の仲間 (stones)。鉱石はこの中のどれにも出る
	BlockId stone = kAir, deepStone = kAir, bedrock = kAir, water = kAir, lava = kAir, ice = kAir;
	std::vector<BlockId> liquids{kAir};                  // 状態の液体の番号 (1..3) → ブロック。1 は water
	std::vector<Contact> contacts;
	std::array<bool, 256> reacts{};                      // contacts のどれかに出るブロックか
	std::vector<std::string> errors;

	BlockId Find(const std::string& name) const { const auto found = blockIds.find(name); return found == blockIds.end() ? kAir : found->second; }
	const Block& Of(BlockId id) const { return blocks[id < blocks.size() ? id : 0]; }
	// 向こう側を完全に隠すマスか。
	bool Opaque(const Cell& cell) const { return !cell.Partial() && Of(cell.block).Opaque(); }
	// そのマスにある液体。丸ごとの水でも、形や草花の隙間の水でもよい。無ければ kAir。
	BlockId LiquidIn(const Cell& cell) const {
		if(Of(cell.block).shape == BlockShape::Liquid) return cell.block;
		const auto n = static_cast<std::size_t>(LiquidOf(cell.state));
		return n < liquids.size() ? liquids[n] : kAir;
	}
	int LiquidIndex(BlockId liquid) const {
		for(std::size_t n = 1; n < liquids.size(); ++n) if(liquids[n] == liquid) return static_cast<int>(n);
		return 0;
	}
	// 階段か。液体の状態は同じ bit を水面の低さに使うので、番号だけでは決められない。
	bool Steps(const Cell& cell) const { return IsStairs(cell.state) && Of(cell.block).shape == BlockShape::Cube; }
	// 使えない組み合わせを直す: 形があるのは cube だけ、液体が同居できるのは丸ごとでない形と草花だけ。
	Cell Fix(Cell cell) const {
		const BlockShape shape = Of(cell.block).shape;
		if(shape == BlockShape::Liquid){ cell.state &= kLiquidMask; return cell; }
		if(shape != BlockShape::Cube || FormOf(cell.state) >= kStates || (IsLog(cell.state) && !Of(cell.block).trunk)) cell.state = WithLiquid(kFull, LiquidOf(cell.state));
		if((!cell.Partial() && shape != BlockShape::Cross) || static_cast<std::size_t>(LiquidOf(cell.state)) >= liquids.size()) cell.state = WithLiquid(cell.state, 0);
		return cell;
	}
	// old のあった所へ next を置いた結果。隙間のある物は、そこにあった液体に浸かる。
	Cell Soak(Cell next, const Cell& old) const {
		next = Fix(next);
		if(!next.Partial() && Of(next.block).shape != BlockShape::Cross) return next;
		if(Of(old.block).shape == BlockShape::Liquid && IsFlowing(old.state)) return next;      // 流れて来ただけの水は、置いた物が押しのける
		if(const int liquid = LiquidIndex(LiquidIn(old))) next.state = WithLiquid(next.state, liquid);
		return next;
	}
	// 取り除いた後に残る物: 中に液体があればその液体、無ければ空気。
	Cell Drained(const Cell& cell) const { return Of(cell.block).shape == BlockShape::Liquid ? Cell{} : Cell{LiquidIn(cell)}; }
};

class RulesLoader {
public:
	// 読む手段。Engine からは Asset の探し方を渡す。
	using Reader = std::function<bool(const std::string& path, std::string& text)>;

	// folder の中の .yaml を、名前の順に 1 行ずつ text へ足す。include の "フォルダ/*" を読む物が使う。
	static void ListFolder(const std::filesystem::path& root, const std::string& pattern, std::string& text){
		const std::string folder = pattern.substr(0, pattern.size() - 2);
		std::set<std::string> names;
		std::error_code error;
		for(std::filesystem::directory_iterator it(root / folder, error), end; !error && it != end; it.increment(error)) if(it->path().extension() == ".yaml"){
			const std::u8string name = it->path().filename().u8string();
			names.insert(std::string(name.begin(), name.end()));
		}
		for(const std::string& name : names) if(("\n" + text).find("\n" + folder + "/" + name + "\n") == std::string::npos) text += folder + "/" + name + "\n";
	}
	static bool IsFolder(const std::string& path){ return path.size() > 2 && path.ends_with("/*"); }

	// 1 つの構造物だけの文章 (WriteStructure の結果) を読む。ブロックの名前は rules の物。読めなければ nullopt。
	static std::optional<Pattern> ReadStructure(const Rules& rules, const std::string& text, std::vector<std::string>* errors = nullptr){
		RulesLoader loader;
		loader.m_rules = rules;
		loader.m_rules.errors.clear(); loader.m_rules.patterns.clear(); loader.m_rules.patternIds.clear();
		loader.Read("structure", [&](const std::string&, std::string& into){ into = text; return true; }, 4);
		loader.ReadPatterns();
		if(errors) *errors = loader.m_rules.errors;
		if(!loader.m_rules.errors.empty() || loader.m_rules.patterns.empty()) return std::nullopt;
		return std::move(loader.m_rules.patterns.front());
	}

	static Rules LoadFile(const std::filesystem::path& path){
		// "Asset/..." は、そのファイル自身の Asset フォルダから探す。
		std::filesystem::path root = std::filesystem::absolute(path).parent_path();
		while(root.has_relative_path() && root.filename() != "Asset") root = root.parent_path();
		root = root.parent_path();
		return Load(std::filesystem::absolute(path).string(), [root](const std::string& name, std::string& text){
			if(IsFolder(name)){ ListFolder(root, name, text); return true; }
			std::ifstream file(root / name, std::ios::binary);
			if(!file) return false;
			std::stringstream stream;
			stream << file.rdbuf();
			text = stream.str();
			return true;
		});
	}

	static Rules Load(const std::string& path, const Reader& reader){
		RulesLoader loader;
		loader.m_rules.blocks.push_back({"air", BlockShape::Air});
		loader.m_rules.blockIds["air"] = kAir;
		loader.Read(path, reader, 0);
		loader.Build();
		return std::move(loader.m_rules);
	}

private:
	struct Source { std::string file; YAML::Node node; };
	Rules m_rules;
	std::vector<Source> m_sources;
	std::string m_where;
	std::unordered_map<std::string, std::uint8_t> m_groups;      // 接続の仲間
	bool m_oneBlock = false;                                     // どの画像も 1 ブロックに 1 枚

	void Error(const std::string& message){ if(m_rules.errors.size() < 64) m_rules.errors.push_back(m_where + ": " + message); }

	void Read(const std::string& path, const Reader& reader, int depth){
		m_where = path;
		std::string text;
		if(IsFolder(path)){                      // フォルダの中の全部。無いフォルダは空と同じ
			reader(path, text);
			for(std::size_t from = 0, to; (to = text.find('\n', from)) != std::string::npos; from = to + 1) Read(text.substr(from, to - from), reader, depth);
			return;
		}
		if(!reader(path, text)){ Error("cannot be read"); return; }
		YAML::Node node;
		try{ node = YAML::Load(text); }
		catch(const YAML::Exception& exception){ Error(exception.what()); return; }
		if(!node.IsMap()){ Error("must be a map"); return; }
		m_sources.push_back({path, node});
		if(node["include"] && depth < 4) for(const YAML::Node& child : node["include"]) Read(child.as<std::string>(std::string{}), reader, depth + 1);
	}

	template<typename Function>
	void Each(const char* key, Function&& function){
		for(const Source& source : m_sources){
			const YAML::Node list = source.node[key];
			if(!list) continue;
			// 名前をキーにした表でも、name を持つ並びでもよい。
			const auto run = [&](const std::string& name, const YAML::Node& item){
				m_where = source.file + " " + key + "/" + name;
				try{ function(name, item); }
				catch(const YAML::Exception& exception){ Error(exception.what()); }
			};
			if(list.IsMap()) for(const auto& item : list) run(item.first.as<std::string>(), item.second);
			else for(const YAML::Node& item : list) run(item["name"].as<std::string>(std::string{"?"}), item);
		}
	}

	template<typename T> static void Get(const YAML::Node& node, const char* key, T& value){ if(node && node[key]) value = node[key].as<T>(); }
	static std::vector<std::string> Names(const YAML::Node& node){
		std::vector<std::string> names;
		if(node && node.IsSequence()) for(const YAML::Node& item : node) if(item.IsScalar()) names.push_back(item.as<std::string>());
		return names;
	}

	BlockId BlockOf(const YAML::Node& node, const char* key, BlockId fallback = kAir){
		if(!node || !node[key]) return fallback;
		const std::string name = node[key].as<std::string>();
		if(name == "keep") return kKeep;
		const auto found = m_rules.blockIds.find(name);
		if(found != m_rules.blockIds.end()) return found->second;
		Error("unknown block '" + name + "'");
		return fallback;
	}

	static Params ReadParams(const YAML::Node& node){
		Params params;
		if(node && node.IsMap()) for(const auto& item : node) if(item.second.IsScalar()) params.values[item.first.as<std::string>()] = item.second.as<std::string>();
		return params;
	}
	static std::vector<Algorithm> ReadAlgorithms(const YAML::Node& node){
		std::vector<Algorithm> algorithms;
		if(node && node.IsSequence()) for(const YAML::Node& item : node) algorithms.push_back({item["type"].as<std::string>(std::string{}), ReadParams(item["params"])});
		return algorithms;
	}

	void Build(){
		for(const Source& source : m_sources){
			m_where = source.file;
			try{
				if(const YAML::Node t = source.node["terrain"]){
					TerrainSettings& s = m_rules.terrain;
					Get(t, "seed", s.seed); Get(t, "seaLevel", s.seaLevel); Get(t, "topLevel", s.topLevel); Get(t, "bottomLevel", s.bottomLevel); Get(t, "deepLevel", s.deepLevel);
					Get(t, "continentScale", s.continentScale); Get(t, "landAmount", s.landAmount);
					Get(t, "poleDistance", s.poleDistance); Get(t, "originLatitude", s.originLatitude);
					Get(t, "plateScale", s.plateScale); Get(t, "mountainHeight", s.mountainHeight); Get(t, "hillHeight", s.hillHeight);
					Get(t, "erosion", s.erosion); Get(t, "riverSpacing", s.riverSpacing); Get(t, "riverWidth", s.riverWidth);
					Get(t, "climateScale", s.climateScale); Get(t, "temperature", s.temperature); Get(t, "humidity", s.humidity);
				}
				if(const YAML::Node c = source.node["caves"]){
					CaveSettings& s = m_rules.caves;
					Get(c, "amount", s.amount); Get(c, "water", s.water); Get(c, "lavaLevel", s.lavaLevel); Get(c, "ravines", s.ravines);
				}
				if(const YAML::Node c = source.node["slabs"]){
					SlabSettings& s = m_rules.slabs;
					Get(c, "amount", s.amount); Get(c, "maxSlope", s.maxSlope); Get(c, "reach", s.reach);
				}
			}
			catch(const YAML::Exception& exception){ Error(exception.what()); }
		}
		for(const Source& source : m_sources) if(const YAML::Node textures = source.node["textures"]; textures && textures.IsMap()){
			for(const auto& item : textures) m_rules.textures[item.first.as<std::string>()] = item.second.as<std::string>(std::string{});
		}
		for(const Source& source : m_sources) if(const YAML::Node pixels = source.node["pixels"]){
			// 同じ名前の小さな画像に替える。1 枚 = 1 ブロック。
			m_where = source.file + " pixels";
			m_rules.texels = pixels["size"].as<int>(16);
			const std::string folder = pixels["folder"].as<std::string>(std::string{});
			if(m_rules.texels < 4 || m_rules.texels > 1024 || (m_rules.texels & (m_rules.texels - 1))){ Error("size must be a power of two (4 .. 1024)"); m_rules.texels = 16; }
			if(!folder.empty()) for(auto& [name, path] : m_rules.textures) path = folder + "/" + name + ".png";
			m_oneBlock = true;
		}
		Each("blocks", [&](const std::string& name, const YAML::Node& node){ ReadBlock(name, node); });
		MakeFamilies();
		const auto known = [&](const char* name){
			const BlockId id = m_rules.Find(name);
			if(id == kAir){ m_where = "blocks"; Error(std::string("'") + name + "' is required"); }
			return id;
		};
		m_rules.stone = known("stone");
		m_rules.water = known("water");
		m_rules.deepStone = m_rules.Find("deepslate") ? m_rules.Find("deepslate") : m_rules.stone;
		m_rules.bedrock = m_rules.Find("bedrock") ? m_rules.Find("bedrock") : m_rules.stone;
		m_rules.lava = m_rules.Find("lava");
		m_rules.ice = m_rules.Find("ice");
		m_rules.liquids.push_back(m_rules.water);
		for(std::size_t id = 0; id < m_rules.blocks.size(); ++id) if(m_rules.blocks[id].shape == BlockShape::Liquid && m_rules.blocks[id].flow.soaks && id != m_rules.water){
			if(m_rules.liquids.size() < 4) m_rules.liquids.push_back(static_cast<BlockId>(id));
			else{ m_where = "blocks"; Error("'" + m_rules.blocks[id].name + "' cannot share a cell with other blocks (max 3 liquids)"); }
		}
		for(const Source& source : m_sources) if(const YAML::Node list = source.node["contacts"]){
			m_where = source.file + " contacts";
			try{ for(const YAML::Node& item : list) ReadContact(item); }
			catch(const YAML::Exception& exception){ Error(exception.what()); }
		}
		ReadPatterns();
		Each("biomes", [&](const std::string& name, const YAML::Node& node){ ReadBiome(name, node); });
		for(std::size_t n = 0; n < m_rules.patterns.size(); ++n) for(const Spawn& spawn : m_rules.patterns[n].spawn){
			m_where = "structures/" + m_rules.patterns[n].name + " spawn";
			for(const std::string& name : spawn.biomes) if(std::none_of(m_rules.biomes.begin(), m_rules.biomes.end(), [&](const Biome& biome){ return biome.name == name; })) Error("unknown biome '" + name + "'");
			for(Biome& biome : m_rules.biomes) if(spawn.biomes.empty() ? biome.water == Biome::Water::No : std::find(spawn.biomes.begin(), spawn.biomes.end(), biome.name) != spawn.biomes.end())
				AddPlacement(biome, static_cast<int>(n), spawn.algorithm, spawn.params, {});
		}
		Each("caveBiomes", [&](const std::string& name, const YAML::Node& node){ ReadCaveBiome(name, node); });
		Each("ores", [&](const std::string&, const YAML::Node& node){
			Ore ore;
			ore.block = BlockOf(node, "block");
			Get(node, "perChunk", ore.perChunk); Get(node, "size", ore.size); Get(node, "minY", ore.minY); Get(node, "maxY", ore.maxY);
			if(!ore.block) return;
			const Block& block = m_rules.Of(ore.block);
			for(const BlockId host : m_rules.hosts) ore.in[host] = block.vein.empty() || m_rules.Of(host).name == block.veinIn ? ore.block : m_rules.Find(m_rules.Of(host).name + "_" + block.name);
			m_rules.ores.push_back(ore);
		});
		for(const Source& source : m_sources) if(const YAML::Node node = source.node["strata"]){
			m_where = source.file + " strata";
			try{
				Strata& s = m_rules.strata;
				Get(node, "thickness", s.thickness); Get(node, "region", s.region); Get(node, "bend", s.bend);
				s.thickness = (std::max)(s.thickness, 2.0f); s.region = (std::max)(s.region, 32.0f);
				if(node["rocks"]) for(const YAML::Node& item : node["rocks"]){
					Strata::Rock rock;
					rock.block = BlockOf(item, "block");
					Get(item, "weight", rock.weight); Get(item, "minY", rock.minY); Get(item, "maxY", rock.maxY);
					if(!rock.block) continue;
					if(std::find(m_rules.hosts.begin(), m_rules.hosts.end(), rock.block) == m_rules.hosts.end()) Error("'" + m_rules.Of(rock.block).name + "' is not in stones; no ore will appear in it");
					s.rocks.push_back(rock);
				}
			}
			catch(const YAML::Exception& exception){ Error(exception.what()); }
		}
		m_where = "biomes";
		if(m_rules.biomes.empty()) Error("at least one biome is required");
	}

	// 岩の仲間 (stones) と細工 (works) から、組み合わせのブロックを作る。<岩>_<細工> と、鉱脈 (vein) のあるブロックの <岩>_<鉱石>。
	// 岩を 1 つ足せば、その細工も、その岩の中の鉱石も増える。
	void MakeFamilies(){
		struct Work { std::string name; YAML::Node node; };
		std::vector<Work> works;
		Each("works", [&](const std::string& name, const YAML::Node& node){ works.push_back({name, node}); });
		std::vector<Block> ores;
		for(const Block& block : m_rules.blocks) if(!block.vein.empty()) ores.push_back(block);
		const auto add = [&](Block block){
			if(m_rules.blocks.size() >= kMaxBlocks){ Error("too many blocks (max 253)"); return; }
			if(m_rules.blockIds.contains(block.name)) return;          // 手で書いた物を優先する
			for(const std::string* image : {&block.top, &block.side, &block.bottom, &block.vein}) if(!image->empty() && !m_rules.textures.contains(*image)) Error("unknown texture '" + *image + "'");
			m_rules.blockIds[block.name] = static_cast<BlockId>(m_rules.blocks.size());
			m_rules.blocks.push_back(std::move(block));
		};
		Each("stones", [&](const std::string& name, const YAML::Node& node){
			const BlockId host = m_rules.Find(name);
			if(!host || !m_rules.Of(host).Opaque()){ Error("must be the name of a cube block"); return; }
			m_rules.hosts.push_back(host);
			const Block stone = m_rules.Of(host);
			for(const Block& ore : ores) if(ore.veinIn != name){
				Block block = stone;
				block.name = name + "_" + ore.name;
				block.vein = ore.vein; block.veinIn = name; block.light = ore.light;
				block.spill = {}; block.connect = {};
				add(std::move(block));
			}
			// 細工の絵は明るさ 0.4 の灰色。何も書かなければ、岩の色 (mapColor) になるように掛ける。
			std::array<float, 3> color;
			for(std::size_t n = 0; n < 3; ++n) color[n] = stone.mapColor[n] * 2.5f;
			if(node["color"]) for(std::size_t n = 0; n < 3; ++n) color[n] = node["color"][n].as<float>();
			for(const Work& work : works){
				Block block;
				block.name = name + "_" + work.name;
				if(node["names"] && node["names"][work.name]){             // 別の名前で既にある物
					if(!m_rules.Find(node["names"][work.name].as<std::string>())) Error("unknown block '" + node["names"][work.name].as<std::string>() + "'");
					continue;
				}
				block.top = block.side = block.bottom = work.node["texture"].as<std::string>(std::string{});
				Get(work.node, "top", block.top); Get(work.node, "side", block.side);
				block.bottom = block.top;
				block.color = color;
				block.mapColor = stone.mapColor;
				block.turn = work.node["turn"].as<bool>(false);
				block.tile = block.sideTile = 1.0f;
				add(std::move(block));
			}
		});
		if(m_rules.hosts.empty()) for(const char* name : {"stone", "deepslate"}) if(const BlockId id = m_rules.Find(name)) m_rules.hosts.push_back(id);
	}

	void ReadBlock(const std::string& name, const YAML::Node& node){
		if(m_rules.blocks.size() >= kMaxBlocks){ Error("too many blocks (max 253)"); return; }
		if(m_rules.blockIds.contains(name)){ Error("defined twice"); return; }
		Block block;
		block.name = name;
		const std::string shape = node["shape"].as<std::string>("cube"), tint = node["tint"].as<std::string>("none");
		block.shape = shape == "leaves" ? BlockShape::Leaves : shape == "cross" ? BlockShape::Cross : shape == "liquid" ? BlockShape::Liquid : BlockShape::Cube;
		if(block.shape == BlockShape::Cube && shape != "cube") Error("unknown shape '" + shape + "'");
		block.tint = tint == "grass" ? BlockTint::Grass : tint == "foliage" ? BlockTint::Foliage : BlockTint::None;
		block.top = block.side = block.bottom = node["texture"].as<std::string>(std::string{});
		Get(node, "top", block.top); Get(node, "side", block.side); Get(node, "bottom", block.bottom); Get(node, "light", block.light); Get(node, "blades", block.blades); Get(node, "turn", block.turn); Get(node, "fringe", block.fringe); Get(node, "trunk", block.trunk);
		block.density = node["density"].as<float>(block.trunk ? 600.0f : block.shape == BlockShape::Leaves ? 20.0f : block.shape == BlockShape::Cross ? 2.0f : block.shape == BlockShape::Liquid ? 1000.0f : 2000.0f);
		if(!(block.density > 0.0f)){ Error("density must be positive"); block.density = 1.0f; }
		if(block.trunk && block.shape != BlockShape::Cube){ Error("trunk needs a cube"); block.trunk = false; }
		Get(node, "tile", block.tile); Get(node, "sideTile", block.sideTile);
		Get(node, "vein", block.vein);
		if(!block.vein.empty()) block.veinIn = node["in"].as<std::string>("stone");
		block.tile = (std::max)(block.tile, 0.25f);
		block.sideTile = (std::max)(block.sideTile, 0.25f);
		if(m_oneBlock) block.tile = block.sideTile = 1.0f;
		const YAML::Node flow = node["flow"];
		if(flow && block.shape != BlockShape::Liquid) Error("flow needs a liquid");
		block.flow.refill = name == "water";
		Get(flow, "loss", block.flow.loss); Get(flow, "every", block.flow.every); Get(flow, "refill", block.flow.refill); Get(flow, "soaks", block.flow.soaks);
		block.flow.loss = (std::clamp)(block.flow.loss, 1, 7);
		block.flow.every = (std::clamp)(block.flow.every, 0.2f, 10.0f);
		if(const YAML::Node connect = node["connect"]) ReadConnection(connect, block);
		if(const YAML::Node spill = node["spill"]){
			if(spill.IsScalar()) block.spill.rank = spill.as<int>();
			else{ Get(spill, "rank", block.spill.rank); Get(spill, "width", block.spill.width); Get(spill, "sides", block.spill.sides); }
			block.spill.width = (std::clamp)(block.spill.width, 0.0625f, 0.5f);
			if(block.shape != BlockShape::Cube){ Error("spill needs a cube"); block.spill = {}; }
		}
		for(const std::string* image : {&block.top, &block.side, &block.bottom, &block.connect.top, &block.connect.middle, &block.connect.bottom, &block.vein}) if(!image->empty() && !m_rules.textures.contains(*image)) Error("unknown texture '" + *image + "'");
		const auto color = [&](const char* key, std::array<float, 3>& value){
			if(node[key] && node[key].IsSequence() && node[key].size() == 3) for(int i = 0; i < 3; ++i) value[static_cast<std::size_t>(i)] = node[key][i].as<float>();
		};
		color("color", block.color);
		block.mapColor = block.color;
		color("mapColor", block.mapColor);
		m_rules.blockIds[name] = static_cast<BlockId>(m_rules.blocks.size());
		m_rules.blocks.push_back(std::move(block));
	}

	void ReadContact(const YAML::Node& node){
		Contact contact;
		contact.liquid = BlockOf(node, "liquid");
		if(m_rules.Of(contact.liquid).shape != BlockShape::Liquid){ Error("'liquid' must name a liquid"); return; }
		contact.source = BlockOf(node, "source", kKeep);
		contact.flowing = BlockOf(node, "flowing", kKeep);
		contact.under = BlockOf(node, "under", kKeep);
		contact.other = BlockOf(node, "other", kKeep);
		if(!node["with"]){ Error("'with' is missing"); return; }
		const std::vector<std::string> names = node["with"].IsScalar() ? std::vector<std::string>{node["with"].as<std::string>()} : Names(node["with"]);
		for(const std::string& name : names){
			contact.with = m_rules.Find(name);
			if(!contact.with || contact.with == contact.liquid){ Error("unknown block '" + name + "' in 'with'"); continue; }
			if(contact.source == contact.liquid || contact.flowing == contact.liquid || contact.under == contact.with || contact.other == contact.with){ Error("a contact must change the block"); continue; }
			m_rules.contacts.push_back(contact);
			m_rules.reacts[contact.liquid] = m_rules.reacts[contact.with] = true;
		}
	}

	void ReadConnection(const YAML::Node& node, Block& block){
		Connection& c = block.connect;
		const std::string type = node["type"].as<std::string>(std::string{});
		if(type == "column"){
			c.type = Connection::Type::Column;
			c.bottom = c.middle = c.top = block.side;
			Get(node, "bottom", c.bottom); Get(node, "middle", c.middle); Get(node, "top", c.top);
		}
		else if(type == "frame"){
			c.type = Connection::Type::Frame;
			Get(node, "texture", c.middle);
			if(c.middle.empty()) Error("connect: frame needs 'texture'");
		}
		else if(type == "slope") c.type = Connection::Type::Slope;
		else{ Error("unknown connect type '" + type + "'"); return; }
		const bool fits = block.shape == BlockShape::Cube || (block.shape == BlockShape::Cross && c.type == Connection::Type::Column) || (block.shape == BlockShape::Leaves && c.type == Connection::Type::Frame);
		if(!fits){ Error("connect: " + type + " does not work with this shape"); c = {}; return; }
		Get(node, "width", c.width); Get(node, "hang", c.hang); Get(node, "group", c.groupName);
		c.width = (std::clamp)(c.width, 0.01f, 0.5f);
		const std::string group = c.groupName.empty() ? "block:" + block.name : c.groupName;
		c.group = m_groups.try_emplace(group, static_cast<std::uint8_t>(m_groups.size() + 1)).first->second;
	}

	void ReadPatterns(){
		for(const char* key : {"structures", "trees", "plants", "decorations"}) Each(key, [&](const std::string& name, const YAML::Node& node){ ReadPattern(key, name, node); });
	}
	void ReadPattern(const char* section, const std::string& name, const YAML::Node& node){
		if(m_rules.patternIds.contains(name) && !node["replace"].as<bool>(false)){ Error("defined twice ('replace: true' takes the place of the earlier one)"); return; }
		Pattern pattern;
		pattern.section = section;
		pattern.name = name;
		Get(node, "category", pattern.category);
		Get(node, "sink", pattern.sink); Get(node, "minY", pattern.minY); Get(node, "maxY", pattern.maxY);
		if(node["rarity"] && node["rarity"].IsScalar()) pattern.weight = node["rarity"].as<float>();
		Get(node, "randomChance", pattern.randomChance); Get(node, "scaleVariation", pattern.scaleVariation);
		Get(node, "rotation", pattern.rotation); Get(node, "positionType", pattern.positionType);
		pattern.biomes = Names(node["biomeConstraints"]);
		pattern.decorations = Names(node["decorations"]);
		pattern.spawnEntities = Names(node["spawnEntities"]);
		pattern.lootTables = Names(node["lootTables"]);
		pattern.substructures = Names(node["substructures"]);
		pattern.algorithms = ReadAlgorithms(node["algorithms"]);
		pattern.ground = ReadGround(node["ground"], {});
		if(node["spawn"]) for(const YAML::Node& item : node["spawn"]){
			Spawn spawn;
			spawn.biomes = item["biomes"] && item["biomes"].IsScalar() ? std::vector<std::string>{item["biomes"].as<std::string>()} : Names(item["biomes"]);
			Get(item, "algorithm", spawn.algorithm);
			spawn.params = ReadParams(item["params"]);
			pattern.spawn.push_back(std::move(spawn));
		}

		std::array<Cell, 256> palette;
		palette.fill(kKeep);
		if(node["blocks"]) for(const YAML::Node& item : node["blocks"]){
			const int id = item["id"].as<int>();
			if(id < 0 || id >= static_cast<int>(palette.size())){ Error("block id must be 0..255"); continue; }
			const BlockId block = BlockOf(item, "block");
			Cell cell = block == kAir && item["block"].as<std::string>() == "air" && !node["carve"].as<bool>(false) ? kKeep : block;
			if(item["form"]) cell.state = ReadForm(item, block);
			if(item["liquid"]){
				const BlockId liquid = BlockOf(item, "liquid");
				if(const int index = m_rules.LiquidIndex(liquid); index && block != kKeep) cell.state = WithLiquid(cell.state, index);
				else Error("'" + m_rules.Of(liquid).name + "' cannot share a cell with other blocks");
			}
			palette[static_cast<std::size_t>(id)] = cell;
		}
		if(node["block"]){   // 単一ブロック
			pattern.cells = {BlockOf(node, "block")};
			if(node["form"]) pattern.cells[0].state = ReadForm(node, pattern.cells[0].block);
			Finish(std::move(pattern));
			return;
		}
		const YAML::Node data = node["data"];
		if(!data || !data.IsSequence() || data.size() == 0){ Error("needs 'block' or 'data'"); return; }
		// 大きさは data から決める。size が書いてあれば食い違いを知らせる。
		constexpr int kNothing = -2;             // . か -1 = 何もしない
		std::vector<std::vector<std::vector<int>>> cells;
		std::size_t depth = 0, width = 0;
		for(const YAML::Node& level : data){
			auto& rows = cells.emplace_back();
			for(const YAML::Node& row : level){
				auto& line = rows.emplace_back();
				if(row.IsScalar()) for(const char c : row.Scalar()){ const std::size_t id = kPatternDigits.find(c); line.push_back(c == '.' ? kNothing : id == std::string_view::npos ? -1 : static_cast<int>(id)); }
				else for(const YAML::Node& cell : row) { const int id = cell.as<int>(); line.push_back(id == -1 ? kNothing : id); }
				width = (std::max)(width, line.size());
			}
			depth = (std::max)(depth, rows.size());
		}
		pattern.width = static_cast<int>(width);
		pattern.height = static_cast<int>(cells.size());
		pattern.depth = static_cast<int>(depth);
		if(pattern.width > kPatternWide || pattern.depth > kPatternWide || pattern.height > kPatternTall){ Error("is larger than 48 x 128 x 48"); return; }
		if(const YAML::Node size = node["size"]; size && (size["width"].as<int>(pattern.width) != pattern.width || size["depth"].as<int>(pattern.depth) != pattern.depth || size["height"].as<int>(pattern.height) != pattern.height)){
			Error("'size' does not match 'data' (" + std::to_string(pattern.width) + " x " + std::to_string(pattern.height) + " x " + std::to_string(pattern.depth) + "); data is used");
		}
		pattern.cells.assign(width * depth * cells.size(), kKeep);
		for(std::size_t y = 0; y < cells.size(); ++y) for(std::size_t z = 0; z < cells[y].size(); ++z) for(std::size_t x = 0; x < cells[y][z].size(); ++x){
			const int id = cells[y][z][x];
			if(id == kNothing) continue;
			if(id < 0 || id >= static_cast<int>(palette.size())){ Error("unknown block id in data"); return; }
			pattern.cells[(y * depth + z) * width + x] = palette[static_cast<std::size_t>(id)];
		}
		// 並んだ階段の角をつなぐ。
		const std::vector<Cell> placed = pattern.cells;
		for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
			const auto index = [&](int px, int pz){ return static_cast<std::size_t>((y * pattern.depth + pz) * pattern.width + px); };
			Cell& cell = pattern.cells[index(x, z)];
			if(m_rules.Steps(cell)) cell.state = SettleStairs(cell.state, [&](int dx, int dz){
				const Cell other = x + dx < 0 || z + dz < 0 || x + dx >= pattern.width || z + dz >= pattern.depth ? Cell{} : placed[index(x + dx, z + dz)];
				return m_rules.Steps(other) ? other : Cell{};
			});
			// 木の幹と枝は、つながっている向きへ樹皮を通す。
			else if(pattern.category == "tree" && cell.block != kKeep && m_rules.Of(cell.block).trunk && cell.state == kFull) cell.state = GrowLog([&](int dx, int dy, int dz){
				if(x + dx < 0 || y + dy < 0 || z + dz < 0 || x + dx >= pattern.width || y + dy >= pattern.height || z + dz >= pattern.depth) return false;
				const Cell& other = placed[static_cast<std::size_t>(((y + dy) * pattern.depth + z + dz) * pattern.width + x + dx)];
				return other.block != kKeep && m_rules.Of(other.block).trunk;
			});
		}
		Finish(std::move(pattern));
	}
	State ReadForm(const YAML::Node& node, BlockId block){
		const std::string name = node["form"].as<std::string>();
		const std::optional<State> form = FormByName(name);
		if(!form) Error("unknown form '" + name + "'");
		else if(*form != kFull && (block == kKeep || !m_rules.Of(block).Opaque())) Error("form '" + name + "' needs a cube block");
		else if(IsLog(*form) && !m_rules.Of(block).trunk) Error("form '" + name + "' needs a trunk block");
		else return *form;
		return kFull;
	}
	// `ground: blend` のように合わせ方だけでも、{fit: blend, ...} でもよい。書いていない物は base のまま。
	Ground ReadGround(const YAML::Node& node, Ground base){
		if(!node || node.IsNull()) return base;
		const auto pick = [&](const std::string& text, const char* what, const auto& names, auto& value){
			int index = 0;
			for(const char* name : names){
				if(text == name){ value = static_cast<std::remove_reference_t<decltype(value)>>(index); return; }
				++index;
			}
			Error(std::string("ground: unknown ") + what + " '" + text + "'");
		};
		const auto fit = [&](const std::string& text){ pick(text, "fit", kFitNames, base.fit); };
		if(node.IsScalar()){ fit(node.Scalar()); return base; }
		if(!node.IsMap()){ Error("ground: needs a name or a map"); return base; }
		for(const auto& item : node){
			static const std::array<const char*, 8> known{"fit", "level", "area", "margin", "blend", "maxDifference", "footing", "footingDepth"};
			if(std::find(known.begin(), known.end(), item.first.Scalar()) == known.end()) Error("ground: unknown key '" + item.first.Scalar() + "'");
		}
		if(node["fit"]) fit(node["fit"].as<std::string>());
		if(node["level"]) pick(node["level"].as<std::string>(), "level", kLevelNames, base.level);
		if(const YAML::Node area = node["area"]){
			base.areaRows.clear();
			if(area.IsSequence()){ base.area = "mask"; for(const YAML::Node& row : area) base.areaRows.push_back(row.Scalar()); }
			else{
				base.area = area.Scalar();
				if(base.area != "base" && base.area != "all" && base.area != "box" && base.area != "circle"){ Error("ground: unknown area '" + base.area + "'"); base.area = "base"; }
			}
		}
		Get(node, "margin", base.margin); Get(node, "blend", base.blend); Get(node, "maxDifference", base.maxDifference); Get(node, "footingDepth", base.footingDepth);
		if(node["footing"]){
			base.footing = BlockOf(node, "footing");
			if(base.footing && !m_rules.Of(base.footing).Opaque()){ Error("ground: footing must be a cube block"); base.footing = kAir; }
		}
		base.margin = (std::clamp)(base.margin, 0, 8);
		base.blend = (std::clamp)(base.blend, -1, 24);
		base.footingDepth = (std::clamp)(base.footingDepth, 0, 32);
		return base;
	}
	// 領域を、構造物の上から見た升目に直す。
	void MakePad(Ground& ground, const Pattern& pattern){
		ground.pad.assign(static_cast<std::size_t>(pattern.width) * pattern.depth, 0);
		if(ground.area == "mask" && (static_cast<int>(ground.areaRows.size()) != pattern.depth || std::any_of(ground.areaRows.begin(), ground.areaRows.end(), [&](const std::string& row){ return static_cast<int>(row.size()) != pattern.width; }))){
			Error("ground: area must be " + std::to_string(pattern.depth) + " rows of " + std::to_string(pattern.width) + " characters");
			ground.area = "base";
		}
		// base = 何かが置いてある一番下の段。掘るだけの段 (床の無い地下室など) は数えない。
		const auto filled = [](const Cell& cell){ return cell.block != kKeep && cell.block != kAir; };
		const auto first = std::find_if(pattern.cells.begin(), pattern.cells.end(), filled);
		const int bottom = first == pattern.cells.end() ? 0 : static_cast<int>(first - pattern.cells.begin()) / (pattern.width * pattern.depth);
		bool any = false;
		for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
			bool in = ground.area == "box";
			if(ground.area == "mask") in = ground.areaRows[static_cast<std::size_t>(z)][static_cast<std::size_t>(x)] != '0';
			else if(ground.area == "circle"){
				const float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(pattern.width) * 2.0f - 1.0f, dz = (static_cast<float>(z) + 0.5f) / static_cast<float>(pattern.depth) * 2.0f - 1.0f;
				in = dx * dx + dz * dz <= 1.0f;
			}
			else if(ground.area != "box") for(int y = ground.area == "all" ? 0 : bottom; y < (ground.area == "all" ? pattern.height : bottom + 1); ++y){
				const Cell cell = pattern.At(x, y, z);
				in |= cell.block != kKeep && cell.block != kAir;
			}
			ground.pad[static_cast<std::size_t>(z * pattern.width + x)] = in;
			any |= in;
		}
		if(!any && (ground.fit != Ground::Fit::None)){ Error("ground: the area is empty"); ground.fit = Ground::Fit::None; }
	}
	void Finish(Pattern&& pattern){
		if(const auto old = m_rules.patternIds.find(pattern.name); old != m_rules.patternIds.end()){ m_rules.patterns[static_cast<std::size_t>(old->second)] = std::move(pattern); return; }
		m_rules.patternIds[pattern.name] = static_cast<int>(m_rules.patterns.size());
		m_rules.patterns.push_back(std::move(pattern));
	}

	std::vector<int> PatternsOf(const YAML::Node& node, const std::string& biome){
		std::vector<int> found;
		for(const std::string& name : Names(node)){
			const auto at = m_rules.patternIds.find(name);
			if(at == m_rules.patternIds.end()){ Error("unknown '" + name + "'"); continue; }
			if(m_rules.patterns[static_cast<std::size_t>(at->second)].Allows(biome)) found.push_back(at->second);
			else Error("'" + name + "' does not allow this biome (biomeConstraints)");
		}
		return found;
	}

	void AddPlacement(Biome& biome, int index, const std::string& algorithm, const Params& params, const YAML::Node& ground){
		const Pattern& pattern = m_rules.patterns[static_cast<std::size_t>(index)];
		Placement placement;
		placement.pattern = index;
		placement.algorithm = algorithm;
		placement.params = params;
		placement.ground = ReadGround(ground, pattern.ground);
		if(algorithm != "scatter" && algorithm != "grid" && algorithm != "random_cluster") Error("'" + pattern.name + "': unknown algorithm '" + algorithm + "'");
		MakePad(placement.ground, pattern);
		if(placement.ground.fit != Ground::Fit::None && pattern.positionType != "ground"){ Error("ground: '" + pattern.name + "' is not placed on the ground"); placement.ground.fit = Ground::Fit::None; }
		biome.structures.push_back(std::move(placement));
	}

	void ReadBiome(const std::string& name, const YAML::Node& node){
		Biome biome;
		biome.name = name;
		const YAML::Node c = node["conditions"];
		Get(c, "minHeight", biome.minHeight); Get(c, "maxHeight", biome.maxHeight);
		Get(c, "temperature", biome.temperature); Get(c, "humidity", biome.humidity);
		biome.downfall = biome.humidity;
		Get(c, "downfall", biome.downfall);
		Get(c, "minSlope", biome.minSlope); Get(c, "maxSlope", biome.maxSlope);
		Get(c, "minMountain", biome.minMountain); Get(c, "maxMountain", biome.maxMountain); Get(c, "minHard", biome.minHard);
		if(c && c["water"]){
			const std::string water = c["water"].as<std::string>();
			biome.water = water == "any" ? Biome::Water::Any : water == "true" ? Biome::Water::Yes : Biome::Water::No;
		}
		if(const YAML::Node size = node["size"]){
			Get(size, "average", biome.average); Get(size, "min", biome.minSize); Get(size, "max", biome.maxSize);
			const std::string distribution = size["distribution"].as<std::string>("perlin");
			biome.cellular = distribution == "voronoi";
			if(!biome.cellular && distribution != "perlin") Error("unknown distribution '" + distribution + "'");
			biome.average = (std::clamp)(biome.average, (std::max)(biome.minSize, 4.0f), (std::max)(biome.maxSize, 4.0f));
		}
		if(const YAML::Node blocks = node["blocks"]){
			if(blocks["layers"]) for(const YAML::Node& item : blocks["layers"]){
				Layer layer;
				layer.block = BlockOf(item, "block");
				Get(item, "thickness", layer.thickness); Get(item, "randomChance", layer.randomChance);
				if(const YAML::Node fill = item["fill"]){ layer.fill = true; Get(fill, "minY", layer.minY); Get(fill, "maxY", layer.maxY); }
				if(layer.block != kAir) biome.layers.push_back(layer);
			}
			if(const YAML::Node cliff = blocks["cliff"]){ biome.cliff = BlockOf(cliff, "block"); Get(cliff, "slope", biome.cliffSlope); }
		}
		if(biome.layers.empty()) Error("needs blocks/layers");
		biome.algorithms = ReadAlgorithms(node["algorithms"]);
		if(node["structures"]) for(const YAML::Node& item : node["structures"]){
			const std::string structure = item["structureName"].as<std::string>(std::string{});
			const auto found = m_rules.patternIds.find(structure);
			if(found == m_rules.patternIds.end()){ Error("unknown structure '" + structure + "'"); continue; }
			AddPlacement(biome, found->second, item["algorithm"].as<std::string>("scatter"), ReadParams(item["params"]), item["ground"]);
		}
		biome.trees = PatternsOf(node["trees"], name);
		biome.plants = PatternsOf(node["plants"], name);
		biome.decorations = PatternsOf(node["decorations"], name);
		biome.treeDensity = biome.trees.empty() ? 0.0f : 2.0f;
		biome.plantDensity = biome.plants.empty() ? 0.0f : 12.0f;
		biome.decorationDensity = biome.decorations.empty() ? 0.0f : 0.4f;
		if(const YAML::Node density = node["density"]){ Get(density, "trees", biome.treeDensity); Get(density, "plants", biome.plantDensity); Get(density, "decorations", biome.decorationDensity); }
		if(const YAML::Node extra = node["extraProperties"]) biome.extraProperties = ReadParams(extra).values;
		Get(node, "slabs", biome.slabs);
		if(node["rarity"]) Get(node["rarity"], "weight", biome.weight);
		m_rules.biomes.push_back(std::move(biome));
	}

	void ReadCaveBiome(const std::string& name, const YAML::Node& node){
		CaveBiome cave;
		cave.name = name;
		const YAML::Node c = node["conditions"];
		Get(c, "temperature", cave.temperature); Get(c, "humidity", cave.humidity); Get(c, "minDepth", cave.minDepth); Get(c, "maxDepth", cave.maxDepth);
		if(node["rarity"]) Get(node["rarity"], "weight", cave.weight);
		cave.floor = BlockOf(node, "floor"); cave.wall = BlockOf(node, "wall"); cave.ceiling = BlockOf(node, "ceiling");
		const auto growth = [&](const char* key, std::vector<CaveBiome::Growth>& list){
			if(node[key]) for(const YAML::Node& item : node[key]){
				CaveBiome::Growth g;
				g.block = BlockOf(item, "block"); g.tip = BlockOf(item, "tip", g.block);
				Get(item, "chance", g.chance); Get(item, "minLength", g.minLength); Get(item, "maxLength", g.maxLength);
				if(g.block) list.push_back(g);
			}
		};
		growth("onFloor", cave.onFloor);
		growth("onCeiling", cave.onCeiling);
		cave.decorations = PatternsOf(node["decorations"], name);
		cave.decorationDensity = node["density"].as<float>(cave.decorations.empty() ? 0.0f : 1.0f);
		m_rules.caveBiomes.push_back(std::move(cave));
	}
};

} // namespace voxel
