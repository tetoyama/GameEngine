// ブロックの世界で遊ぶ決まり (Script/Script/VoxelGame): アイテム、レシピ、持ち物の操作、かまど、体力、まとめて掘る範囲。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../Script/Script/VoxelGame/Area.h"
#include "../Script/Script/VoxelGame/Creatures.h"
#include "../Script/Script/VoxelGame/Effects.h"
#include "Engine/Voxel/VoxelRules.h"
#include "../Script/Script/VoxelGame/Screen.h"
#include "../Script/Script/VoxelGame/Sky.h"

namespace {
int g_failed = 0;
void Check(bool ok, const char* what){ if(!ok){ ++g_failed; std::printf("[FAIL] %s\n", what); } }
std::string ReadAll(const std::filesystem::path& path){ std::ifstream file(path, std::ios::binary); std::stringstream out; out << file.rdbuf(); return out.str(); }
}

int main(){
	using namespace craft;
	std::filesystem::path root = std::filesystem::current_path();
	while(!std::filesystem::exists(root / "Asset/Voxel/Default/Items.yaml") && root.has_relative_path()) root = root.parent_path();
	std::vector<std::string> blocks;
	const YAML::Node blockRules = YAML::Load(ReadAll(root / "Asset/Voxel/Default/Blocks.yaml"));
	const voxel::Rules world = voxel::RulesLoader::LoadFile(root / "Asset/Voxel/Default/World.yaml");       // 自動でできる石と鉱石も入る
	for(std::size_t n = 1; n < world.blocks.size(); ++n) blocks.push_back(world.blocks[n].name);
	const std::string text = ReadAll(root / "Asset/Voxel/Default/Items.yaml");
	const ItemRules rules = ItemRules::Load(text, blocks);
	for(const std::string& error : rules.errors) std::printf("  %s\n", error.c_str());
	Check(rules.errors.empty(), "Items.yaml has no mistakes");
	// 絵の名前は textures にあり、ファイルもある。
	const YAML::Node pictures = YAML::Load(text)["textures"];
	for(const Item& item : rules.items) if(!item.icon.empty()) Check(static_cast<bool>(pictures[item.icon]), ("picture of " + item.name).c_str());
	for(const auto& picture : pictures) Check(std::filesystem::exists(root / picture.second.as<std::string>()), picture.second.as<std::string>().c_str());
	for(const auto& picture : blockRules["textures"]) Check(std::filesystem::exists(root / "Asset/Voxel/Pixel" / (picture.first.as<std::string>() + ".png")), ("16 x 16 picture " + picture.first.as<std::string>()).c_str());

	const auto id = [&](const char* name){ const ItemId found = rules.Find(name); if(!found) std::printf("no item %s\n", name); return found; };
	const ItemId planks = id("planks"), stick = id("stick"), cobble = id("cobble"), log = id("oak_log"), birch = id("birch_log"), iron = id("iron"), coal = id("coal"), pick = id("wood_pickaxe");
	{	// 掘る
		const Stack none, wood{pick, 1}, stone{id("stone_pickaxe"), 1}, shovel{id("wood_shovel"), 1};
		const auto zero = []{ return 0.0f; };
		Check(rules.Drops("stone", none, zero).empty() && rules.Drops("stone", wood, zero) == std::vector<Stack>{{cobble, 1}}, "stone needs a pickaxe");
		Check(rules.Drops("iron_ore", wood, zero).empty() && !rules.Drops("iron_ore", stone, zero).empty(), "iron needs a stone pickaxe");
		Check(std::abs(rules.MiningSeconds("stone", none) - 7.5f) < 0.01f && std::abs(rules.MiningSeconds("stone", wood) - 1.125f) < 0.01f, "mining time");
		Check(rules.MiningSeconds("dirt", shovel) < rules.MiningSeconds("dirt", none) && rules.MiningSeconds("bedrock", stone) < 0.0f, "shovels and bedrock");
		Check(rules.Drops("oak_leaves", none, []{ return 0.99f; }).empty(), "leaves drop by chance");
		Check(rules.MiningOf("sand").falls && !rules.MiningOf("stone").falls && rules.Is("oak_log", "#logs") && rules.Is("grass", "#ground") && !rules.Is("water", "#ground"), "tags");
	}
	{	// 岩の種類によらず、同じ鉱石は同じ物を落とし、一緒に掘れる
		const Stack best{id("crystal_pickaxe"), 1};
		const auto zero = []{ return 0.0f; };
		for(const voxel::BlockId host : world.hosts){
			const std::string rock = world.Of(host).name;
			for(const char* ore : {"coal_ore", "iron_ore", "gold_ore", "crystal_ore"}){
				const std::string name = rock == "stone" ? ore : rock + "_" + ore;
				Check(rules.Find(name) && rules.Drops(name, best, zero) == rules.Drops(ore, best, zero) && rules.Kin(name, ore) && rules.Is(name, "#ores"), (name + " gives what " + ore + " gives").c_str());
			}
			for(const char* work : {"polished", "bricks", "tiles", "pillar"}){
				const ItemId made = rules.Find(rock + "_" + work);
				Check(made && std::any_of(rules.recipes.begin(), rules.recipes.end(), [&](const Recipe& recipe){ return recipe.result.item == made; }) && rules.MiningOf(rock + "_" + work).tier == 1, (rock + "_" + work + " can be made and needs a pickaxe").c_str());
			}
		}
		Check(world.hosts.size() >= 8 && !rules.Kin("coal_ore", "iron_ore"), "eight kinds of rock");
	}
	{	// レシピ
		Slots grid(9);
		grid[4] = {birch, 1};
		Check(rules.Craft(grid, 3) && rules.Craft(grid, 3)->result == Stack{planks, 4}, "any log makes planks");
		grid[5] = {planks, 1};
		Check(!rules.Craft(grid, 3), "extra items spoil a recipe");
		grid = Slots(9);
		grid[1] = grid[2] = grid[4] = {planks, 1}; grid[5] = grid[8] = {stick, 1};
		Check(rules.Craft(grid, 3) && rules.Craft(grid, 3)->result.item == id("wood_axe"), "axe");
		grid = Slots(9);
		grid[0] = grid[1] = grid[4] = {planks, 1}; grid[3] = grid[6] = {stick, 1};
		Check(rules.Craft(grid, 3) && rules.Craft(grid, 3)->result.item == id("wood_axe"), "axe mirrored");
		for(const Recipe& recipe : rules.recipes) Check(recipe.Fits(3), "every recipe fits a workbench");
	}
	{	// 持ち物の操作
		Screen screen(rules);
		screen.OpenAs(Screen::Kind::Bag);
		screen.bag[9] = {log, 10};
		screen.Click(9, Press::Half);
		Check(screen.cursor.count == 5 && screen.bag[9].count == 5, "right click takes half");
		screen.Click(kGrid, Press::All);
		Check(screen.At(kResult) == Stack{planks, 4}, "result");
		screen.Click(kResult, Press::All);
		screen.Click(kResult, Press::All);
		Check(screen.cursor == Stack{planks, 8} && screen.At(kGrid).count == 3, "taking the result uses the ingredients");
		screen.Spread({10, 11, 12}, Press::All);
		Check(screen.bag[10].count == 2 && screen.bag[12].count == 2 && screen.cursor.count == 2, "dragging spreads evenly");
		screen.Collect();
		Check(screen.cursor.count == 8 && screen.bag[10].Empty(), "double click collects");
		screen.Click(kResult + 4, Press::All);
		Check(screen.cursor.count == 8, "slots of other screens do nothing");
		screen.Shift(kResult);
		Check(Count(screen.bag, planks) == 12 && screen.At(kGrid).Empty(), "shift makes all");
		Check(screen.Close().empty() && Count(screen.bag, planks) == 20 && Count(screen.bag, log) == 5, "closing puts everything back");

		Slots chest(kChestSize);
		chest[3] = {cobble, 60};
		screen.bag[20] = {cobble, 30};
		screen.bag[21] = {stick, 3};
		screen.OpenAs(Screen::Kind::Chest, nullptr, &chest);
		Check(screen.Stow() == 30 && chest[3].count == 64 && Count(chest, cobble) == 90 && screen.bag[21].count == 3, "only the same kinds go into the chest");
		screen.Wheel(21, true);
		Check(screen.bag[21].count == 2 && Count(chest, stick) == 1, "the wheel sends one");
		screen.Wheel(21, false);
		Check(screen.bag[21].count == 3 && Count(chest, stick) == 0, "the wheel brings one back");
		chest[20] = {stick, 1};
		chest[25] = {pick, 1, 7};
		screen.Sort(true);
		Check(chest[0].item == pick && chest[0].wear == 7 && Count(chest, cobble) == 90 && chest[1].count == 64 && chest[4].Empty(), "sorting");
		screen.lock[21] = true;
		screen.Sort(false);
		Check(screen.bag[21].item == stick && Count(screen.bag, planks) == 20, "locked slots stay");
		screen.Swap(21, 2);
		Check(screen.bag[2].item == stick && screen.bag[21].Empty(), "number keys swap");
		screen.Close();

		// 近くのチェストも使って、材料を並べる。
		screen.OpenAs(Screen::Kind::Workbench);
		screen.nearby = {&chest};
		const auto list = screen.Recipes(true);
		const auto furnace = std::find_if(list.begin(), list.end(), [&](const auto& one){ return one.recipe->result.item == id("furnace"); });
		Check(furnace != list.end() && furnace->times == 11, "recipes from a chest nearby");
		Check(furnace != list.end() && screen.Fill(*furnace->recipe) && screen.At(kResult).item == id("furnace") && Count(chest, cobble) == 82, "one click fills the grid");
		const auto axe = std::find_if(rules.recipes.begin(), rules.recipes.end(), [&](const Recipe& one){ return one.result.item == id("iron_axe"); });
		Check(!screen.Fill(*axe) && screen.Missing(*axe).at("iron") == 3, "missing materials are named");
		screen.Close();
		Check(Count(screen.bag, cobble) == 8, "cobble comes back to the bag");

		screen.bag.assign(kBag, {});
		screen.bag[14] = {id("iron_pickaxe"), 1, 3};
		screen.bag[15] = {pick, 1};
		Check(screen.Refill(0, {pick, 1}) && screen.bag[0].item == pick, "the same tool is taken first");
		screen.bag[0] = {};
		Check(screen.Refill(0, {pick, 1}) && screen.bag[0].item == id("iron_pickaxe"), "then a tool of the same kind");
		Check(!screen.Refill(1, {coal, 1}), "nothing to refill with");
		Stack tool{pick, 1, 59};
		Check(Wear(rules, tool) && tool.Empty(), "tools break");
		// セーブ
		const YAML::Node saved = YAML::Load(YAML::Dump(Encode(rules, screen.bag)));
		Slots loaded(kBag);
		Decode(rules, saved, loaded);
		Check(loaded == screen.bag, "save and load");
	}
	{	// 背負う荷物と、箱の便利な操作
		Screen screen(rules);
		const ItemId small = id("backpack"), large = id("iron_backpack"), wool = id("wool");
		const int back = kWorn + static_cast<int>(std::find(rules.places.begin(), rules.places.end(), "back") - rules.places.begin());
		const auto worn = [&]() -> Stack& { return screen.worn[static_cast<std::size_t>(back - kWorn)]; };
		Check(rules.Of(small).pack == 9 && rules.Of(large).pack == 18 && rules.Of(id("crystal_backpack")).pack == 27 && rules.Of(small).stack == 1, "backpacks");
		screen.OpenAs(Screen::Kind::Bag);
		Check(!screen.Pack() && screen.Has(back) && !screen.Has(kWorn + static_cast<int>(rules.places.size())), "nothing on the back yet");
		screen.bag[9] = {small, 1};
		screen.Shift(9);
		Check(worn().item == small && screen.bag[9].Empty() && screen.Pack()->size() == 9, "shift puts it on");
		screen.Close();
		screen.OpenAs(Screen::Kind::Pack);
		Check(screen.Has(kChest + 8) && !screen.Has(kChest + 9) && !screen.Has(back), "the pack opens like a chest");
		screen.bag[10] = {cobble, 40};
		screen.bag[11] = {small, 1};
		screen.Shift(10);
		screen.Shift(11);
		screen.Swap(kChest + 3, 5);
		screen.bag[5] = {small, 1};
		screen.Swap(kChest + 3, 5);
		screen.Wheel(11, true);
		Check(Count(*screen.Pack(), cobble) == 40 && Count(*screen.Pack(), small) == 0 && screen.bag[11].item == small && screen.bag[5].item == small, "no pack inside a pack");
		screen.bag[5] = screen.bag[11] = {};
		screen.Close();

		// あふれた物は荷物へ。
		for(Stack& slot : screen.bag) slot = {stick, 64};
		Stack found{cobble, 100};
		Check(screen.Room(found) == 24 + 8 * 64 && screen.Gain(found) == 0 && Count(*screen.Pack(), cobble) == 140, "what does not fit goes on the back");
		Stack more{coal, 1000};
		Check(screen.Gain(more) == 1000 - 6 * 64, "a full pack takes no more");
		screen.bag.assign(kBag, {});

		// 中身ごと作り替える。
		screen.OpenAs(Screen::Kind::Workbench);
		screen.Shift(back);
		Check(worn().Empty() && screen.bag[0].Loaded(), "it comes off with its contents");
		screen.bag[1] = {id("iron"), 8};
		const auto better = std::find_if(rules.recipes.begin(), rules.recipes.end(), [&](const Recipe& one){ return one.result.item == large; });
		Check(better != rules.recipes.end() && screen.Fill(*better) && Count(screen.bag, small) == 0, "a pack as an ingredient");
		screen.Click(kResult, Press::All);
		Check(screen.cursor.item == large && screen.cursor.inside && screen.cursor.inside->size() == 18 && Count(*screen.cursor.inside, cobble) == 140, "the better pack keeps everything");
		screen.Click(back, Press::All);
		Check(screen.cursor.Empty() && worn().item == large, "worn");
		screen.cursor = {stick, 3};
		screen.Click(kWorn, Press::All);
		screen.Click(back, Press::All);
		Check(screen.cursor.count == 3 && screen.worn[static_cast<std::size_t>(back - kWorn)].item == large, "only things to wear go there");
		screen.cursor = {};
		// 背中の物も材料になる。
		const auto stove = std::find_if(rules.recipes.begin(), rules.recipes.end(), [&](const Recipe& one){ return one.result.item == id("furnace"); });
		Check(screen.Fill(*stove) && Count(*screen.Pack(), cobble) == 132, "crafting from the back");
		screen.Close();
		// 1 マスのセーブ。
		Slots one{worn()}, saved(1);
		Decode(rules, YAML::Load(YAML::Dump(Encode(rules, one))), saved);
		Check(saved == one && saved[0].inside != one[0].inside, "a pack is saved with its contents");

		// 使い切った時も背中から。
		screen.bag.assign(kBag, {});
		Check(screen.Refill(2, {cobble, 1}) && screen.bag[2].item == cobble, "refilled from the back");
		// 箱: 全部・同じ種類・補充。
		Slots chest(kChestSize);
		chest[0] = {planks, 64}; chest[1] = {planks, 10}; chest[2] = {stick, 5}; chest[3] = {coal, 9};
		screen.bag.assign(kBag, {});
		screen.bag[0] = {planks, 1};
		Check(screen.Restock(chest) == 63 && screen.bag[0].count == 64 && Count(chest, planks) == 11 && Count(chest, coal) == 9, "restocking the hotbar");
		screen.OpenAs(Screen::Kind::Chest, nullptr, &chest);
		screen.ShiftAll(kChest, planks);
		Check(Count(chest, planks) == 0 && Count(screen.bag, planks) == 75 && Count(chest, stick) == 5, "all of one kind");
		screen.MoveAll(false);
		Check(Count(chest, stick) + Count(chest, coal) == 0 && Count(screen.bag, coal) == 9, "take all");
		screen.bag[30] = {wool, 2};
		screen.lock[30] = true;
		screen.MoveAll(true);
		Check(screen.bag[0].count == 64 && screen.bag[30].count == 2 && Count(chest, wool) == 0, "put all keeps the hotbar and locked slots");
		screen.lock[30] = false;
		screen.Close();
		// 見ている物を手に取る、道具を選ぶ。
		screen.bag.assign(kBag, {});
		screen.bag[0] = {stick, 1};
		screen.bag[30] = {wool, 2};
		Check(screen.Pick(wool, 0) == 1 && screen.bag[1].item == wool && screen.Pick(stick, 1) == 0 && screen.Pick(id("wheat"), 0) == -1, "pick");
		screen.bag[4] = {pick, 1};
		screen.bag[5] = {id("iron_pickaxe"), 1};
		screen.bag[6] = {id("iron_axe"), 1};
		Check(screen.BestTool("stone", 0) == 5 && screen.BestTool("oak_log", 0) == 6 && screen.BestTool("poppy", 3) == 3 && screen.BestTool("bedrock", 2) == 2, "the best tool");
	}
	{	// 身に着ける物
		Screen screen(rules);
		Check(rules.places.size() == 8 && std::count(rules.places.begin(), rules.places.end(), "ring") == 2, "places to wear things");
		int kinds = 0;
		for(const Item& item : rules.items) if(!item.wear.empty()){ ++kinds; Check(std::find(rules.places.begin(), rules.places.end(), item.wear) != rules.places.end() && item.stack == 1 && (item.pack > 0 || !item.gives.empty()), ("wearable: " + item.name).c_str()); }
		Check(rules.finds.size() == 12 && rules.findChance > 0.0f, "things to find");
		Slots table;
		screen.OpenAs(Screen::Kind::Workbench, nullptr, nullptr, &table);
		screen.cursor = {planks, 5};
		screen.Click(kGrid + 4, Press::Half);
		Check(screen.Close().empty() && table[4].count == 1 && Count(screen.bag, planks) == 4, "what lies on the workbench stays there");
		screen.OpenAs(Screen::Kind::Workbench, nullptr, nullptr, &table);
		Check(screen.At(kGrid + 4).count == 1, "and is still there");
		screen.Shift(kGrid + 4);
		screen.Close();
		Check(table[4].Empty(), "until it is taken");
		screen.bag.assign(kBag, {});
		Check(kinds >= 14, "kinds of things to wear");
		screen.OpenAs(Screen::Kind::Bag);
		for(int n = 0; n < 3; ++n) screen.bag[static_cast<std::size_t>(n)] = {id("magnet_ring"), 1};
		for(int n = 0; n < 3; ++n) screen.Shift(n);
		Check(Count(screen.worn, id("magnet_ring")) == 2 && Count(screen.bag, id("magnet_ring")) == 1, "two rings");
		screen.bag[20] = {id("feather_cloak"), 1};
		screen.Shift(20);
		screen.bag[21] = {id("backpack"), 1};
		screen.Shift(21);
		Check(!screen.Pack() && Count(screen.worn, id("feather_cloak")) == 1 && Count(screen.bag, id("backpack")) == 1, "a cloak or a backpack, not both");
		const Gifts gifts = GiftsOf(rules, screen.worn);
		Check(gifts["magnet"] == 2.0f * rules.Of(id("magnet_ring")).gives.at("magnet") && gifts["glide"] == 1.0f && gifts["speed"] == 0.0f && gifts.Less("guard") == 1.0f, "effects add up");
		Life life;
		life.Fall(13.0f);
		Life soft;
		soft.Fall(13.0f, 0.5f);
		Check(life.health == 10.0f && soft.health == 15.0f, "softer falls");
	}
	{	// かまど: 細かく進めても、まとめて進めても同じ
		Furnace a{{id("raw_iron"), 10}, {coal, 1}, {}}, b = a;
		for(int n = 0; n < 2000; ++n) a.Tick(rules, 0.05f);
		b.Tick(rules, 100.0f);
		Check(a.output == Stack{iron, 8} && b.output == Stack{iron, 8} && a.fuel.Empty() && b.input.count == 2 && !b.Burning(), "one coal smelts eight");
	}
	{	// 体力
		Life life;
		life.Fall(3.0f);
		Check(life.health == 20.0f, "three metres do not hurt");
		life.Fall(10.0f);
		Check(life.health == 13.0f, "ten metres hurt");
		life.Hurt(2.0f);
		Check(life.health == 13.0f, "no damage right after damage");
		life.hunger = 19.0f;
		for(int n = 0; n < 400; ++n) life.Tick(0.05f, {});
		Check(life.health >= 16.0f && life.hunger <= 19.0f, "a full stomach heals");
		life.Tick(0.05f, {.ran = 200.0f});
		Check(life.hunger < 18.0f, "running makes hungry");
		life.hunger = 0.0f; life.saturation = 0.0f;
		for(int n = 0; n < 4000; ++n) life.Tick(0.05f, {});
		Check(life.health == 1.0f && !life.Dead(), "hunger alone does not kill");
		Life wet;
		for(int n = 0; n < 20 * 40; ++n) wet.Tick(0.05f, {.underWater = true});
		Check(wet.Dead(), "drowning kills");
		Clock clock;
		clock.days = 3.8;
		Check(clock.Night() && clock.Day() == 4, "night");
		clock.SkipToMorning();
		Check(!clock.Night() && clock.Day() == 5, "morning after sleeping");
	}
	{	// 範囲
		std::set<Place> ore{{0, 0, 0}, {1, 1, 0}, {2, 1, 0}, {5, 0, 0}};
		Check(Vein({0, 0, 0}, 64, [&](const Place& at){ return ore.contains(at); }).size() == 3, "a vein is what touches");
		Check(Vein({0, 0, 0}, 10, [](const Place&){ return true; }).size() == 10, "with a limit");
		const auto floor = [](const Place& at){ return at[1] == 0 && at[0] >= 0 && at[0] < 3 && at[2] >= 0 && at[2] < 3; };
		Check(Layer({1, 1, 1}, {0, 1, 0}, 64, 4, floor, [](const Place& at){ return at[1] == 1; }).size() == 9, "a layer covers the face");
		const auto bridge = Bridge({0.5f, 2.6f, 0.5f}, {0.6f, -0.8f, 0.0f}, 0.0f, 6.0f, [](const Place& at){ return at[1] == 0 && at[0] <= 0; });
		Check(bridge && *bridge == Place{1, 0, 0}, "bridging");
	}
	{	// 葉と明かり
		// 幹 (0, 0..3, 0) のまわりの葉。幹が無ければ、全部が離れた葉になる。
		std::vector<Around> leaves;
		for(int x = -2; x <= 2; ++x) for(int z = -2; z <= 2; ++z) if(x || z) leaves.push_back({{x, 3, z}, 0});
		Check(Loose(leaves, 6, [](const Place& at){ return !at[0] && !at[2] && at[1] >= 0 && at[1] < 4; }).empty(), "leaves on a trunk stay");
		Check(Loose(leaves, 6, [](const Place&){ return false; }).size() == leaves.size(), "leaves without a trunk fall");
		LightField light;
		light.Build({0, 0, 0}, 8, 3, [](const Place& at){ return at == Place{0, 0, 0} ? 12 : 0; }, [](const Place& at){ return at[0] != 2; });
		Check(light.At({1, 0, 0}) == 11 && light.At({-4, 0, 1}) == 7 && light.At({3, 0, 0}) == 0 && light.At({100, 0, 0}) == 0, "light spreads and stops at walls");
	}
	{	// 空
		const SkyLook noon = LookOf(0.25f, 0), evening = LookOf(0.48f, 0), night = LookOf(0.75f, 0), wet = LookOf(0.25f, 1);
		Check(noon.sun[0] > 0.6f && noon.direction[1] < -0.8f, "noon is bright");
		Check(evening.sun[0] > evening.sun[2] * 1.8f && evening.fog > noon.fog, "evening is red and hazy");
		Check(night.sun[2] > night.sun[0] && night.sun[2] < 0.12f && night.disc == 0 && night.sky < 0.06f, "moonlight is dim and blue");
		Check(wet.sun[0] < 0.2f && wet.fog > noon.fog * 5, "rain hides the sun");
		float jump = 0;
		for(int n = 0; n < 2000; ++n){      // どの時刻でも、急に変わらない
			const SkyLook a = LookOf(static_cast<float>(n) / 2000, 0), b = LookOf(std::fmod(static_cast<float>(n + 1) / 2000, 1.0f), 0);
			jump = (std::max)({jump, std::abs(a.sun[0] - b.sun[0]), std::abs(a.ambient[1] - b.ambient[1]), std::abs(a.sky - b.sky), std::abs(a.fog - b.fog) * 0.3f});
			Check(a.direction[1] < 0, "light always comes from above");
		}
		Check(jump < 0.05f, "the sky changes smoothly");
		Rain rain;
		for(int n = 0; n < 40000; ++n){ rain.Tick(0.05f, []{ return 0.5f; }); Check(rain.amount >= 0 && rain.amount <= 1 && rain.wet >= 0 && rain.wet <= 1, "rain stays between 0 and 1"); }
	}
	{	// 生き物: 1 m の段を跳んで、人へ着く
		const auto solid = [](const Place& at){ return at[1] < (at[0] >= 5 ? 1 : 0); };
		const auto half = []{ return 0.5f; };
		Creature shade = Born(Beast::Shade, {0.5f, 0, 0.5f}), sheep = Born(Beast::Sheep, {0.5f, 6, 8.5f});
		float hits = 0;
		for(int n = 0; n < 400; ++n){ hits += Live(shade, 0.02f, {9.5f, 1, 0.5f}, true, solid, half); Live(sheep, 0.02f, {40, 0, 0}, true, solid, half); }
		Check(hits >= 3 && std::abs(shade.at[1] - 1) < 0.05f && shade.at[0] > 7.5f, "shades climb a step and hit");
		Check(sheep.grounded && std::abs(sheep.at[1]) < 0.05f, "animals land on the ground");
		sheep.flee = 2;
		const float before = sheep.at[0];
		for(int n = 0; n < 100; ++n) Live(sheep, 0.02f, {before + 3, 0, sheep.at[2]}, false, solid, half);
		Check(sheep.at[0] < before - 3, "a hit animal runs away");
		Check(PartsOf(shade).size() == 8 && PartsOf(sheep).size() == 7, "bodies");
	}
	{	// 粒: 床で弾んで止まり、時間が来たら消える
		const auto solid = [](float, float y, float){ return y < 0.0f; };
		Particles all;
		unsigned seed = 1;
		const auto random = [&]{ seed = seed * 1103515245u + 12345u; return static_cast<float>(seed >> 16 & 32767) / 32768.0f; };
		for(int n = 0; n < 2000; ++n) all.Add(Chip(3, {0, 1, 0}, {0, 1, 0}, 2.0f, random));
		Check(all.All().size() == Particles::kMost, "particles are limited");
		bool above = true;
		int resting = 0;
		for(int n = 0; n < 55; ++n){ all.Step(0.02f, solid); for(const Particle& one : all.All()) above &= one.at[1] >= 0.0f; }
		for(const Particle& one : all.All()) resting += one.resting;
		Check(above && resting > 20, "chips bounce and come to rest on the ground");
		for(int n = 0; n < 100; ++n) all.Step(0.02f, solid);
		Check(all.All().empty(), "particles disappear");
	}
	{	// 手: 振り向くと遅れて、止まれば戻る。1 回の振りで、当たるのは 1 度
		const Feel axe = FeelOf("axe", false), light = FeelOf("", false);
		Check(axe.seconds > light.seconds && FeelOf("", true).kind == Swing::Fist, "heavy tools swing slowly");
		HandMotion hand;
		float yaw = 3.0f, most = 0;
		for(int n = 0; n < 60; ++n){ yaw += 0.04f; hand.Tick(0.016f, yaw > 3.14159f ? yaw - 6.28319f : yaw, 0, 0, 0, 0, true, 1, axe); most = (std::max)(most, std::abs(hand.Now(axe).x)); }
		Check(hand.Now(axe).x < -0.03f && most < 0.2f, "the hand lags behind a turn");
		for(int n = 0; n < 120; ++n) hand.Tick(0.016f, yaw - 6.28319f, 0, 0, 0, 0, true, 1, axe);
		Check(std::abs(hand.Now(axe).x) < 0.005f && std::abs(hand.Now(axe).pitch) < 0.01f, "the hand comes back");
		int struck = 0;
		float low = 0, high = 0;
		hand.Begin();
		for(int n = 0; n < 60; ++n){ hand.Tick(0.016f, yaw - 6.28319f, 0, 0, 0, 0, true, 1, axe); if(hand.Struck()){ ++struck; hand.Stop(0.05f, 1.0f); } low = (std::min)(low, hand.Now(axe).pitch); high = (std::max)(high, hand.Now(axe).pitch); }
		Check(struck == 1 && !hand.Swinging() && low < -0.3f && high > 0.8f, "a swing draws back and strikes once");
		hand.Tick(0.016f, yaw - 6.28319f, 0, 0, 0, 9.0f, false, 1, axe);
		float dip = 0;
		for(int n = 0; n < 40; ++n){ hand.Tick(0.016f, yaw - 6.28319f, 0, 0, 0, 0, true, 1, axe); dip = (std::min)(dip, hand.Now(axe).y); }
		Check(dip < -0.04f, "landing pushes the hand down");
	}
	std::printf(g_failed ? "%d failed\n" : "[PASS] voxel game rules\n", g_failed);
	return g_failed ? 1 : 0;
}
