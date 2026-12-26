// =======================================================================
//
// Items.h
//
// ブロックの世界で「遊ぶ」ための決まり: アイテム、掘る速さと落とす物、レシピ。Asset/Voxel/Default/Items.yaml から読む。
// Engine にも画面にも依存しない (Tests/VoxelGameSmokeTest.cpp がそのまま使う)。
//
//   ・ブロックは、書かなくても同じ名前のアイテムになる。items に書けば、その項目だけを上書きする。
//   ・"#planks" のように # を付けた名前は、tags に書いた仲間のどれでもよいという意味。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <yaml-cpp/yaml.h>

namespace craft {

using ItemId = std::uint16_t;               // 0 = 無し

inline constexpr std::size_t kWear = 8;      // 身に着ける所の数の上限
struct Item {
	std::string name, icon;                 // icon: 画像の Asset のパス。空なら Asset/Voxel/Icon/<name>.png
	int stack = 64;
	std::string block;                      // 置くと、このブロックになる
	std::string tool;                       // pickaxe / axe / shovel / hoe / sword / shears
	int tier = 0, uses = 0;                 // 強さの段と、壊れるまでの回数 (0 = 壊れない)
	float speed = 1.0f, damage = 1.0f;      // 合うブロックを掘る速さの倍率、たたく強さ
	float food = 0.0f, saturation = 0.0f;   // 戻る空腹と、その後しばらく減らない分
	float fuel = 0.0f;                      // 燃える秒数
	std::string plant;                      // 耕した土に植えると、このブロックになる
	int pack = 0;                           // 背負って物を入れられるマスの数 (0 = 入れ物ではない)
	std::string wear;                       // 身に着ける所 (決まりの wear の名前)
	std::unordered_map<std::string, float> gives;     // 着けている間の効き目。名前の意味は Gifts
};

struct Drop { ItemId item = 0; int low = 1, high = 1; float chance = 1.0f; };

struct Mining {
	std::string root;                       // 同じ鉱脈として扱う元のブロック (like)。空なら自分だけ
	float hardness = 1.0f;                  // 素手で合う道具の要らない物なら、この 1.5 倍の秒数。負 = 壊せない
	std::string tool;                       // 速く掘れる道具
	int tier = 0;                           // これ未満の道具では、壊せても何も落とさない。0 = 素手でよい
	std::vector<Drop> drops;
	bool falls = false;                     // 下が空くと落ちる
	std::string needs;                      // この下のブロック (# も可) の上にだけ立つ。支えを失うと壊れて落ちる
};

// 1 マスに積んだ物。
struct Stack {
	ItemId item = 0;
	int count = 0, wear = 0;                // wear: 道具を使った回数
	std::shared_ptr<std::vector<Stack>> inside;     // 背負う荷物の中身。物が動いても、同じ中身を指し続ける
	bool Empty() const noexcept { return item == 0 || count <= 0; }
	bool Same(const Stack& other) const noexcept { return item == other.item && wear == other.wear && !inside && !other.inside; }
	bool Loaded() const { return inside && std::any_of(inside->begin(), inside->end(), [](const Stack& one){ return !one.Empty(); }); }
	bool operator==(const Stack& other) const { return item == other.item && count == other.count && wear == other.wear && (inside == other.inside || (inside && other.inside && *inside == *other.inside)); }
	Stack Part(int amount) const { Stack some = *this; some.count = amount; return some; }
};

struct Ingredient { std::vector<ItemId> any; bool Accepts(ItemId item) const { return any.empty() ? item == 0 : std::find(any.begin(), any.end(), item) != any.end(); } };

struct Recipe {
	Stack result;
	int width = 0, height = 0;              // 0 = 並べ方は問わない
	std::vector<Ingredient> cells;
	bool Fits(int size) const noexcept { return width ? width <= size && height <= size : cells.size() <= static_cast<std::size_t>(size * size); }
};
struct Smelting { Ingredient from; Stack result; float seconds = 10.0f; };

class ItemRules {
public:
	std::vector<std::string> places;          // 身に着ける所。同じ名前を並べると、その数だけ着けられる
	std::vector<ItemId> finds;                // 影がまれに落とす物
	float findChance = 0.0f;
	std::vector<Item> items{1};
	std::unordered_map<std::string, ItemId> ids;
	std::unordered_map<std::string, std::vector<std::string>> tags;
	std::unordered_map<std::string, Mining> mining;     // ブロックの名前 → 決まり
	std::vector<Recipe> recipes;
	std::vector<Smelting> smelting;
	std::vector<std::string> errors;

	const Item& Of(ItemId id) const { return items[id < items.size() ? id : 0]; }
	ItemId Find(const std::string& name) const { const auto found = ids.find(name); return found == ids.end() ? ItemId{0} : found->second; }
	int StackSize(const Stack& stack) const { return (std::max)(Of(stack.item).stack, 1); }
	const Mining& MiningOf(const std::string& block) const { static const Mining plain; const auto found = mining.find(block); return found == mining.end() ? plain : found->second; }
	// *_名前 は、終わりが _名前 の物の全部。
	static bool Ends(const std::string& name, const std::string& pattern){ return !pattern.empty() && pattern[0] == '*' && name.size() >= pattern.size() && name.ends_with(pattern.substr(1)); }
	bool Is(const std::string& name, const std::string& pattern) const {
		if(pattern.empty() || pattern[0] != '#') return name == pattern || Ends(name, pattern);
		const auto found = tags.find(pattern.substr(1));
		return found != tags.end() && std::any_of(found->second.begin(), found->second.end(), [&](const std::string& one){ return Is(name, one); });
	}

	// blocks: 世界のブロックの名前 (空気を除く)。
	static ItemRules Load(const std::string& text, const std::vector<std::string>& blocks){
		ItemRules rules;
		for(const std::string& name : blocks) rules.items[rules.Add(name)].block = name;
		YAML::Node root;
		try{ root = YAML::Load(text); }
		catch(const YAML::Exception& exception){ rules.errors.push_back(exception.what()); return rules; }
		const auto each = [&](const char* key, auto&& function){
			if(const YAML::Node list = root[key]) for(const auto& entry : list){
				const std::string where = std::string(key) + "/" + (list.IsMap() ? entry.first.as<std::string>(std::string{"?"}) : entry["result"].as<std::string>(std::string{"?"}));
				try{ if(list.IsMap()) function(where, entry.first.as<std::string>(), entry.second); else function(where, std::string{}, static_cast<const YAML::Node&>(entry)); }
				catch(const YAML::Exception& exception){ rules.errors.push_back(where + ": " + exception.what()); }
			}
		};
		if(const YAML::Node places = root["wear"]) rules.places = places.as<std::vector<std::string>>();
		if(rules.places.size() > kWear) rules.places.resize(kWear);
		each("tags", [&](const std::string&, const std::string& name, const YAML::Node& node){ rules.tags[name] = node.as<std::vector<std::string>>(); });
		each("items", [&](const std::string&, const std::string& name, const YAML::Node& node){
			Item& item = rules.items[rules.Add(name)];
			Get(node, "icon", item.icon); Get(node, "stack", item.stack); Get(node, "block", item.block); Get(node, "tool", item.tool); Get(node, "tier", item.tier);
			Get(node, "uses", item.uses); Get(node, "speed", item.speed); Get(node, "damage", item.damage); Get(node, "food", item.food);
			Get(node, "saturation", item.saturation); Get(node, "fuel", item.fuel); Get(node, "plant", item.plant); Get(node, "pack", item.pack); Get(node, "wear", item.wear);
			if(const YAML::Node gives = node["gives"]) for(const auto& one : gives) item.gives[one.first.as<std::string>()] = one.second.as<float>();
			if(item.uses > 0 || item.pack > 0 || !item.wear.empty()) item.stack = 1;
		});
		if(const YAML::Node finds = root["finds"]){
			Get(finds, "chance", rules.findChance);
			for(const std::string& name : rules.Expand(finds["from"].as<std::string>(std::string{}))) if(const ItemId item = rules.Find(name)) rules.finds.push_back(item);
		}
		// 落とす物を書いていないブロックは、自分を落とす。
		for(const std::string& name : blocks) rules.mining[name].drops = {{rules.Find(name)}};
		each("mining", [&](const std::string& where, const std::string& name, const YAML::Node& node){
			for(const std::string& block : rules.Expand(name)){
				if(!rules.mining.contains(block)){ rules.errors.push_back(where + ": unknown block '" + block + "'"); continue; }
				Mining& mine = rules.mining[block];
				// like: 同じ決まりと、同じ鉱脈の仲間。
				if(const YAML::Node like = node["like"]){
					const std::string root = like.as<std::string>();
					if(!rules.mining.contains(root)){ rules.errors.push_back(where + ": unknown block '" + root + "'"); continue; }
					mine = rules.mining[root];
					mine.root = root;
				}
				Get(node, "hardness", mine.hardness); Get(node, "tool", mine.tool); Get(node, "tier", mine.tier); Get(node, "falls", mine.falls); Get(node, "needs", mine.needs);
				if(const YAML::Node drops = node["drops"]){
					mine.drops.clear();
					for(const YAML::Node& entry : drops){
						Drop drop;
						drop.item = rules.Known(where, entry.IsScalar() ? entry.as<std::string>() : entry["item"].as<std::string>());
						if(entry.IsMap()){
							if(const YAML::Node count = entry["count"]){
								drop.low = count.IsSequence() ? count[0].as<int>() : count.as<int>();
								drop.high = count.IsSequence() ? count[1].as<int>() : drop.low;
							}
							Get(entry, "chance", drop.chance);
						}
						if(drop.item) mine.drops.push_back(drop);
					}
				}
			}
		});
		each("fuel", [&](const std::string& where, const std::string& name, const YAML::Node& node){
			for(const ItemId id : rules.Ingredients(where, name).any) rules.items[id].fuel = node.as<float>();
		});
		const auto recipe = [&](const std::string& where, const YAML::Node& node, const std::string& each){
			// each の仲間 1 つごとのレシピでは、{} がその名前になる。
			const auto named = [&](std::string name){ if(const std::size_t at = name.find("{}"); at != std::string::npos) name.replace(at, 2, each); return name; };
			Recipe recipe;
			recipe.result = {rules.Known(where, named(node["result"].as<std::string>())), node["count"].as<int>(1)};
			if(const YAML::Node rows = node["shape"]){
				recipe.height = static_cast<int>(rows.size());
				for(const YAML::Node& row : rows) recipe.width = (std::max)(recipe.width, static_cast<int>(row.as<std::string>().size()));
				for(const YAML::Node& row : rows){
					std::string line = row.as<std::string>();
					line.resize(static_cast<std::size_t>(recipe.width), ' ');
					for(const char mark : line) recipe.cells.push_back(mark == ' ' ? Ingredient{} : rules.Ingredients(where, named(node["key"][std::string(1, mark)].as<std::string>())));
				}
			}
			else for(const YAML::Node& from : node["from"]) recipe.cells.push_back(rules.Ingredients(where, named(from.as<std::string>())));
			if(recipe.result.item && !recipe.cells.empty()) rules.recipes.push_back(std::move(recipe));
		};
		each("recipes", [&](const std::string& where, const std::string&, const YAML::Node& node){
			if(!node["each"]){ recipe(where, node, {}); return; }
			for(const std::string& one : rules.Expand(node["each"].as<std::string>())) recipe(where, node, one);
		});
		each("smelting", [&](const std::string& where, const std::string&, const YAML::Node& node){
			Smelting smelt{rules.Ingredients(where, node["from"].as<std::string>()), {rules.Known(where, node["result"].as<std::string>()), node["count"].as<int>(1)}, node["seconds"].as<float>(10.0f)};
			if(smelt.result.item) rules.smelting.push_back(std::move(smelt));
		});
		return rules;
	}

	// 一緒に掘る仲間か。岩が違っても、同じ鉱石なら仲間。
	bool Kin(const std::string& a, const std::string& b) const {
		const std::string& ra = MiningOf(a).root, & rb = MiningOf(b).root;
		return a == b || (ra.empty() ? a : ra) == (rb.empty() ? b : rb);
	}

	// 掘り終わるまでの秒数。負 = 壊せない。
	float MiningSeconds(const std::string& block, const Stack& held) const {
		const Mining& mine = MiningOf(block);
		if(mine.hardness < 0.0f) return -1.0f;
		const Item& tool = Of(held.item);
		const bool right = !mine.tool.empty() && tool.tool == mine.tool;
		return mine.hardness * (Harvests(block, held) ? 1.5f : 5.0f) / (right ? (std::max)(tool.speed, 0.1f) : 1.0f);
	}
	bool Harvests(const std::string& block, const Stack& held) const {
		const Mining& mine = MiningOf(block);
		return mine.tier <= 0 || (Of(held.item).tool == mine.tool && Of(held.item).tier >= mine.tier);
	}
	// random() は 0 以上 1 未満。
	template<typename Random>
	std::vector<Stack> Drops(const std::string& block, const Stack& held, Random&& random) const {
		std::vector<Stack> out;
		if(!Harvests(block, held)) return out;
		for(const Drop& drop : MiningOf(block).drops){
			if(drop.chance < 1.0f && random() >= drop.chance) continue;
			const int count = drop.low + static_cast<int>(random() * static_cast<float>(drop.high - drop.low + 1));
			if(count > 0) out.push_back({drop.item, (std::min)(count, drop.high)});
		}
		return out;
	}

	// size × size のマスに並べた物からできる物。無ければ nullptr。置いた場所と左右の向きは問わない。
	const Recipe* Craft(const std::vector<Stack>& grid, int size) const {
		int left = size, right = -1, top = size, bottom = -1, count = 0;
		for(int y = 0; y < size; ++y) for(int x = 0; x < size; ++x) if(!grid[static_cast<std::size_t>(y * size + x)].Empty()){
			left = (std::min)(left, x); right = (std::max)(right, x); top = (std::min)(top, y); bottom = (std::max)(bottom, y);
			++count;
		}
		if(!count) return nullptr;
		const auto at = [&](int x, int y){ return grid[static_cast<std::size_t>((top + y) * size + left + x)].item; };
		for(const Recipe& recipe : recipes){
			if(!recipe.width){ if(recipe.cells.size() == static_cast<std::size_t>(count) && Loose(recipe, grid)) return &recipe; continue; }
			if(recipe.width != right - left + 1 || recipe.height != bottom - top + 1) continue;
			for(const bool mirror : {false, true}){
				bool ok = true;
				for(int y = 0; ok && y < recipe.height; ++y) for(int x = 0; ok && x < recipe.width; ++x)
					ok = recipe.cells[static_cast<std::size_t>(y * recipe.width + (mirror ? recipe.width - 1 - x : x))].Accepts(at(x, y));
				if(ok) return &recipe;
			}
		}
		return nullptr;
	}
	const Smelting* Smelt(ItemId item) const {
		for(const Smelting& smelt : smelting) if(item && smelt.from.Accepts(item)) return &smelt;
		return nullptr;
	}

private:
	template<typename T> static void Get(const YAML::Node& node, const char* key, T& value){ if(node[key]) value = node[key].as<T>(); }
	ItemId Add(const std::string& name){
		const auto [at, fresh] = ids.try_emplace(name, static_cast<ItemId>(items.size()));
		if(fresh){ items.emplace_back(); items.back().name = name; }
		return at->second;
	}
	ItemId Known(const std::string& where, const std::string& name){
		const ItemId id = Find(name);
		if(!id) errors.push_back(where + ": unknown item '" + name + "'");
		return id;
	}
	std::vector<std::string> Expand(const std::string& name, int depth = 0) const {
		std::vector<std::string> out;
		if(!name.empty() && name[0] == '*'){ for(const Item& item : items) if(Ends(item.name, name)) out.push_back(item.name); return out; }
		if(name.empty() || name[0] != '#') return {name};
		if(const auto found = tags.find(name.substr(1)); found != tags.end() && depth < 4) for(const std::string& one : found->second) for(std::string& each : Expand(one, depth + 1)) out.push_back(std::move(each));
		return out;
	}
	Ingredient Ingredients(const std::string& where, const std::string& name){
		Ingredient out;
		for(const std::string& one : Expand(name)) if(const ItemId id = Known(where, one)) out.any.push_back(id);
		if(out.any.empty()){ errors.push_back(where + ": nothing matches '" + name + "'"); out.any.push_back(static_cast<ItemId>(0xffff)); }
		return out;
	}
	// 並べ方を問わないレシピ。材料を 1 つずつ、使えるマスに割り当てる (仲間どうしが重なる場合もあるので、戻って試す)。
	static bool Loose(const Recipe& recipe, const std::vector<Stack>& grid){
		std::vector<ItemId> have;
		for(const Stack& stack : grid) if(!stack.Empty()) have.push_back(stack.item);
		std::vector<bool> used(have.size(), false);
		const auto place = [&](auto&& self, std::size_t n) -> bool {
			if(n == recipe.cells.size()) return true;
			for(std::size_t i = 0; i < have.size(); ++i){
				if(used[i] || !recipe.cells[n].Accepts(have[i])) continue;
				used[i] = true;
				if(self(self, n + 1)) return true;
				used[i] = false;
			}
			return false;
		};
		return place(place, 0);
	}
};

} // namespace craft
