// ブロックの世界で遊ぶ決まり (Script/Script/VoxelGame): アイテム、レシピ、持ち物の操作、かまど、体力、まとめて掘る範囲。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../Script/Script/VoxelGame/Area.h"
#include "../Script/Script/VoxelGame/Creatures.h"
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
	for(const auto& block : blockRules["blocks"]) blocks.push_back(block.first.as<std::string>());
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
	std::printf(g_failed ? "%d failed\n" : "[PASS] voxel game rules\n", g_failed);
	return g_failed ? 1 : 0;
}
