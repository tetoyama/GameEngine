// VoxelSurvival の、持ち物の画面と、遊んでいる間の表示。
#include "VoxelSurvival.h"

#include "ThirdPersonCharacter.h"

#include "VoxelGame/Typing.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/Component/cameraComponent.h"
#include "Engine/Voxel/VoxelWeather.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/UIComponents.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace craft;

// ---- 変わった時だけ書く
Entity VoxelSurvival::Find(const std::string& name){
	const auto found = m_entities.find(name);
	return found != m_entities.end() ? found->second : m_entities[name] = FindEntity(name.c_str());
}
void VoxelSurvival::SetText(const std::string& name, const std::string& text){
	auto [at, fresh] = m_shown.try_emplace(name, text);
	if(!fresh && at->second == text) return;
	at->second = text;
	UISetText(name.c_str(), text.c_str());
}
void VoxelSurvival::SetVisible(const std::string& name, bool visible){
	auto [at, fresh] = m_visible.try_emplace(name, visible);
	if(!fresh && at->second == visible) return;
	at->second = visible;
	UISetVisible(name.c_str(), visible);
}
void VoxelSurvival::SetPicture(const std::string& name, const std::string& path){
	SetVisible(name, !path.empty());
	auto [at, fresh] = m_shown.try_emplace(name, path);
	if((!fresh && at->second == path) || path.empty()) return;
	at->second = path;
	m_voxel->SetPicture(Find(name), path.c_str());
}
std::string VoxelSurvival::Icon(ItemId item) const { return item ? "Asset/Voxel/Icon/" + m_rules.Of(item).name + ".png" : std::string(); }
std::string VoxelSurvival::NameOf(ItemId item) const {
	const std::string& name = m_rules.Of(item).name, key = "item." + name, text = Text(key);
	if(text != key) return text;
	// 自動でできた石: 岩の名前と細工の名前 ({0} が岩) をつなぐ。
	for(size_t at = name.find('_'); at != std::string::npos; at = name.find('_', at + 1)){
		const std::string stone = "item." + name.substr(0, at), work = "work." + name.substr(at + 1);
		std::string of = Text(work);
		const std::string rock = Text(stone);
		const size_t mark = of.find("{0}");
		if(of != work && rock != stone && mark != std::string::npos) return of.replace(mark, 3, rock);
	}
	return name;
}
std::string VoxelSurvival::SourceOf(ItemId item) const {
	// 決まりから逆に引く: どのブロックが、その物を落とすか。自分を落とすだけの物は書かない。
	std::string sources;
	int count = 0;
	for(size_t id = 1; id < m_blockNames.size() && count < 4; ++id){
		const Mining& mining = m_rules.MiningOf(m_blockNames[id]);
		if(m_rules.Find(m_blockNames[id]) == item || std::none_of(mining.drops.begin(), mining.drops.end(), [&](const craft::Drop& drop){ return drop.item == item; })) continue;
		sources += (count++ ? ", " : "") + NameOf(m_rules.Find(m_blockNames[id]));
	}
	return sources;
}

void VoxelSurvival::ShowStack(const std::string& name, const Stack& stack, bool picture){
	SetPicture(name + " Icon", stack.Empty() || !picture ? std::string() : Icon(stack.item));
	SetText(name + " Count", stack.Empty() || stack.count < 2 ? "" : std::to_string(stack.count));
	const int uses = m_rules.Of(stack.item).uses;
	const bool worn = !stack.Empty() && uses > 0 && stack.wear > 0;
	SetVisible(name + " Wear", worn);
	if(!worn) return;
	const float left = 1.0f - static_cast<float>(stack.wear) / static_cast<float>(uses);
	if(auto* rect = GetComponent<UIRectComponent>(Find(name + " Wear"))) rect->rect.sizeDelta.x = (std::max)(36.0f * left, 2.0f);
	if(auto* image = GetComponent<UIImageComponent>(Find(name + " Wear"))) image->color = {left < 0.5f ? 0.95f : 0.95f * (1.0f - left) * 2.0f, left < 0.5f ? 0.85f * left * 2.0f : 0.85f, 0.15f, 1.0f};
}

// ---------------------------------------------------------------- 持ち物の画面

void VoxelSurvival::ScreenInput(float dt){
	m_sinceClick += dt;
	Screen& screen = *m_screen;
	// 言葉を打っている間は、キーを操作として読まない。
	if(m_searching){
		const std::string before = m_query;
		craft::Type(m_query, 20, m_erase, dt, [this](const std::string& action){ return WasPressed(action.c_str()); }, [this](const std::string& action){ return IsHeld(action.c_str()); });
		if(m_query != before) m_page = 0;
		if(WasPressed("UI/Pause")){ m_query.clear(); Search(false); return; }
		if(WasPressed("UI/Submit") || ((WasPressed("Player/Dig") || WasPressed("Player/Place")) && (m_hover >= 0 || m_recipe >= 0))) Search(false);
		else return;
	}
	if(WasPressed("Player/Bag") || WasPressed("UI/Pause")){ CloseScreen(); return; }
	if(InStation()){ const Vector2 move = ReadVector2("Player/Move"); if(std::hypot(move.x, move.y) > 0.5f || WasPressed("Player/Jump")){ CloseScreen(); return; } }     // 歩き出せば離れる
	if(WasPressed("Player/Pack")){ const bool pack = screen.Open() == Screen::Kind::Pack; CloseScreen(); if(!pack) OpenPack(); return; }
	const bool all = WasPressed("Player/Dig"), half = WasPressed("Player/Place"), shift = IsHeld("Player/Walk"), held = IsHeld("Player/Dig") || IsHeld("Player/Place");
	const Press press = IsHeld("Player/Place") || half ? Press::Half : Press::All;
	if(m_hover >= 0 && m_hover < kBag) m_fresh[static_cast<size_t>(m_hover)] = false;
	if(m_recipe >= 0 && all && static_cast<size_t>(m_recipe) < m_listed.size()){
		if(screen.Fill(*m_listed[static_cast<size_t>(m_recipe)], shift)) AudioPlay("UI Sound");
		return;
	}
	// 背中の荷物は、右で開く。
	if(half && m_hover >= kWorn && m_hover - kWorn == screen.PackSlot() && screen.cursor.Empty()){ CloseScreen(); OpenPack(); return; }
	if(m_hover >= 0){
		for(int n = 0; n < kHotbar; ++n) if(WasPressed(("Player/Hot" + std::to_string(n + 1)).c_str())) screen.Swap(m_hover, n);
		if(WasPressed("Player/NextBlock")) screen.Wheel(m_hover, true);
		if(WasPressed("Player/PreviousBlock")) screen.Wheel(m_hover, false);
		if(WasPressed("Player/Lock") && m_hover < kBag) screen.lock[static_cast<size_t>(m_hover)] = !screen.lock[static_cast<size_t>(m_hover)];
		if(WasPressed("Player/Drop") && m_hover < kBag){
			Stack& at = screen.bag[static_cast<size_t>(m_hover)];
			if(!at.Empty()){ Stack one = at; if(!shift) one.count = 1; if((at.count -= one.count) <= 0) at = {}; Drop(one, {m_feet.x, m_feet.y + 1.3f, m_feet.z}, true); }
		}
	}
	if(WasPressed("Player/NextShape")) screen.Sort(m_hover >= kChest && m_hover < kWorn);
	if(WasPressed("Player/Stow") && screen.Stow() > 0) AudioPlay("UI Sound");

	// 押して、離すまでに通ったマスを覚える。1 マスだけなら普通に押した事にし、幾つもなら配る。
	if((all || half) && m_hover >= 0){
		if(shift){
			// 続けて 2 回なら、同じ種類を全部。
			if(all && m_hover == m_lastClick && m_sinceClick < 0.35f && m_lastItem) screen.ShiftAll(m_hover, m_lastItem);
			else{ m_lastItem = screen.At(m_hover).item; m_lastClick = m_hover; m_sinceClick = 0.0f; screen.Shift(m_hover); }
			m_drag = {-1, m_hover};
		}
		else if(screen.cursor.Empty()){ screen.Click(m_hover, press); m_lastClick = m_hover; m_sinceClick = 0.0f; m_drag.clear(); }
		else m_drag = {m_hover};
		return;
	}
	if(held && !m_drag.empty() && m_hover >= 0 && std::find(m_drag.begin(), m_drag.end(), m_hover) == m_drag.end()){
		m_drag.push_back(m_hover);
		if(m_drag.front() == -1) screen.Shift(m_hover);             // Shift を押したまま、なぞった所を次々に移す
	}
	if(held || m_drag.empty()) return;
	const std::vector<int> drag = std::exchange(m_drag, {});
	const Press released = WasReleased("Player/Place") ? Press::Half : Press::All;
	if(drag.front() == -1) return;
	if(drag.size() > 1){ screen.Spread(drag, released); return; }
	if(released == Press::All && drag.front() == m_lastClick && m_sinceClick < 0.4f) screen.Collect();
	else screen.Click(drag.front(), released);
	m_lastClick = -1;
}

void VoxelSurvival::Search(bool on){
	m_searching = on;
	EnableActionMap("Type", on);
}
// アイテムの名前 (今の言語) と、決まりの中の英語の名前の、どちらかに含まれていれば合う。日本語の画面でも iron で鉄が見つかる。
bool VoxelSurvival::Matches(ItemId item) const {
	if(m_query.empty()) return true;
	const auto flat = [](std::string text){ for(char& c : text) c = c == '_' ? ' ' : static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); return text; };
	const std::string query = flat(m_query);
	return flat(m_rules.Of(item).name).find(query) != std::string::npos || flat(NameOf(item)).find(query) != std::string::npos;
}

void VoxelSurvival::ShowScreen(){
	const Screen::Kind kind = m_screen->Open();
	const bool crafts = kind == Screen::Kind::Bag || kind == Screen::Kind::Workbench;
	SetVisible("Craft Part", crafts);
	SetVisible("Furnace Part", kind == Screen::Kind::Furnace);
	SetVisible("Chest Part", m_screen->Boxed());
	SetVisible("Back Part", !m_screen->Boxed() && !InStation());
	SetVisible("Bag View", stationView && (kind == Screen::Kind::Workbench || kind == Screen::Kind::Furnace));
	SetText("Bag View Label", Text(InStation() ? "survival.view_screen" : "survival.view_station"));
	if(!m_screen->Boxed()) for(size_t n = 0; n < kWear; ++n) SetText("Place " + std::to_string(n + 1), n < m_rules.places.size() && m_screen->worn[n].Empty() ? Text("wear." + m_rules.places[n]) : "");
	SetText("Bag Search Label", m_searching ? m_query + "_" : m_query.empty() ? Text("survival.search") : m_query);
	SetVisible("Recipe Part", crafts);
	SetText("Bag Heading", Text(kind == Screen::Kind::Workbench ? "item.workbench" : kind == Screen::Kind::Furnace ? "item.furnace" : kind == Screen::Kind::Chest ? "item.chest" : kind == Screen::Kind::Pack ? "item." + m_rules.Of(m_screen->worn[static_cast<size_t>((std::max)(m_screen->PackSlot(), 0))].item).name : "survival.bag"));
	for(int slot = 0; slot < kSlots; ++slot){
		const std::string name = "Slot " + std::to_string(slot);
		const bool has = m_screen->Has(slot);
		if(slot >= kBag) SetVisible(name, has);
		if(!has) continue;
		const Stack stack = m_screen->At(slot);
		const bool inWorld = InStation() && slot >= kGrid && slot < kChest;
		ShowStack(name, stack, !inWorld);
		if(auto* icon = stack.Empty() ? nullptr : GetComponent<UIImageComponent>(Find(name + " Icon"))) icon->color.a = Matches(stack.item) ? 1.0f : 0.15f;
		if(slot >= kBag) continue;
		SetVisible(name + " New", m_fresh[static_cast<size_t>(slot)]);
		SetVisible(name + " Lock", m_screen->lock[static_cast<size_t>(slot)]);
	}
	if(InStation()) ShowStation();
	// 持った物は、指しているマスの上に浮かせる。
	ShowStack("Cursor", m_screen->cursor);
	SetVisible("Cursor", !m_screen->cursor.Empty());
	if(!m_screen->cursor.Empty() && m_hover >= 0){
		const auto* slot = GetComponent<UIRectComponent>(Find("Slot " + std::to_string(m_hover)));
		auto* cursor = GetComponent<UIRectComponent>(Find("Cursor"));
		if(slot && cursor){ cursor->rect.anchoredPosition = slot->rect.anchoredPosition; cursor->rect.anchoredPosition.x += 14.0f; cursor->rect.anchoredPosition.y -= 14.0f; }
	}
	if(kind == Screen::Kind::Furnace) if(const auto found = m_furnaces.find(m_openAt); found != m_furnaces.end()){
		const Furnace& furnace = found->second;
		const float seconds = furnace.Seconds(m_rules);
		if(auto* rect = GetComponent<UIRectComponent>(Find("Furnace Arrow Fill"))) rect->rect.sizeDelta.x = 60.0f * (seconds > 0.0f ? std::clamp(furnace.progress / seconds, 0.0f, 1.0f) : 0.0f);
		if(auto* image = GetComponent<UIImageComponent>(Find("Furnace Flame"))) image->color.a = furnace.Burning() ? 0.35f + 0.65f * furnace.burn / (std::max)(furnace.burnFull, 0.1f) : 0.12f;
	}
	if(crafts) ShowRecipes();
	ShowTip();
}

void VoxelSurvival::ShowRecipes(){
	auto recipes = m_screen->Recipes(m_onlyPossible);
	std::erase_if(recipes, [this](const Screen::Craftable& one){ return !Matches(one.recipe->result.item); });
	const int pages = (std::max)((static_cast<int>(recipes.size()) + 23) / 24, 1);
	m_page = std::clamp(m_page, 0, pages - 1);
	m_listed.clear();
	for(int n = 0; n < 24; ++n){
		const std::string name = "Recipe " + std::to_string(n + 1);
		const size_t at = static_cast<size_t>(m_page * 24 + n);
		SetVisible(name, at < recipes.size());
		if(at >= recipes.size()) continue;
		m_listed.push_back(recipes[at].recipe);
		SetPicture(name + " Icon", Icon(recipes[at].recipe->result.item));
		SetText(name + " Count", recipes[at].times > 0 ? std::to_string(recipes[at].times * recipes[at].recipe->result.count) : "");
		if(auto* image = GetComponent<UIImageComponent>(Find(name + " Icon"))) image->color.a = recipes[at].times > 0 ? 1.0f : 0.3f;
	}
	SetText("Recipe Page", std::to_string(m_page + 1) + " / " + std::to_string(pages));
	SetText("Recipe Only Label", Text(m_onlyPossible ? "survival.possible" : "survival.all_recipes"));
}

void VoxelSurvival::ShowTip(){
	std::string title, detail;
	const auto add = [&](const std::string& text){ if(!text.empty()) detail += (detail.empty() ? "" : "   ") + text; };
	char number[64];
	if(m_recipe >= 0 && static_cast<size_t>(m_recipe) < m_listed.size()){
		const Recipe& recipe = *m_listed[static_cast<size_t>(m_recipe)];
		title = NameOf(recipe.result.item) + (recipe.result.count > 1 ? " x" + std::to_string(recipe.result.count) : "");
		std::map<ItemId, int> need;
		for(const Ingredient& one : recipe.cells) if(!one.any.empty()) ++need[one.any.front()];
		std::string list;
		for(const auto& [item, count] : need) list += (list.empty() ? "" : ", ") + NameOf(item) + " " + std::to_string(count);
		add(list);
		std::string missing;
		for(const auto& [name, count] : m_screen->Missing(recipe)) missing += (missing.empty() ? "" : ", ") + NameOf(m_rules.Find(name)) + " " + std::to_string(count);
		if(!missing.empty()) add(Text("survival.missing") + " " + missing);
	}
	else if(const Stack stack = m_hover >= 0 ? m_screen->At(m_hover) : Stack{}; !stack.Empty()){
		const Item& item = m_rules.Of(stack.item);
		title = NameOf(stack.item);
		if(item.uses > 0) add(Text("survival.uses") + " " + std::to_string(item.uses - stack.wear) + " / " + std::to_string(item.uses));
		if(!item.tool.empty() && item.speed > 1.0f){ std::snprintf(number, sizeof(number), " x%.0f", item.speed); add(Text("survival.speed") + number); }
		if(item.damage > 1.0f){ std::snprintf(number, sizeof(number), " %.1f", item.damage * 0.5f); add(Text("survival.damage") + number); }
		if(item.food > 0.0f){ std::snprintf(number, sizeof(number), " %.1f", item.food * 0.5f); add(Text("survival.food") + number); }
		if(item.fuel > 0.0f){ std::snprintf(number, sizeof(number), " %.0f s", item.fuel); add(Text("survival.fuel") + number); }
		if(item.pack > 0){
			std::string inside;
			int kinds = 0;
			if(stack.inside) for(const Stack& one : *stack.inside) if(!one.Empty() && ++kinds <= 5) inside += (inside.empty() ? "" : ", ") + NameOf(one.item) + " " + std::to_string(one.count);
			add(Text("survival.pack_size") + " " + std::to_string(kinds) + " / " + std::to_string(item.pack));
			add(kinds > 5 ? inside + " ..." : inside);
			if(m_hover >= kWorn) add(Text("survival.pack_open"));
		}
		// 身に着ける物: 着ける所と、効き目。
		if(!item.wear.empty()) add(Text("wear." + item.wear));
		std::map<std::string, float> gives(item.gives.begin(), item.gives.end());
		for(const auto& [name, value] : gives){
			const bool metres = name == "reach" || name == "magnet", count = name == "air", plain = name == "glide" || name == "smelt";
			std::snprintf(number, sizeof(number), plain ? "" : metres ? " +%.1f m" : count ? " +%.0f" : name == "fall" || name == "guard" ? " -%.0f%%" : " +%.0f%%", metres || count ? value : value * 100.0f);
			add(Text("gift." + name) + number);
		}
		int total = 0;
		for(int slot = 0; slot < kSlots; ++slot) if(slot != kResult && m_screen->Has(slot)) if(const Stack one = m_screen->At(slot); !one.Empty() && one.item == stack.item) total += one.count;
		if(total > stack.count) add(Text("survival.total") + " " + std::to_string(total));
		if(const std::string from = SourceOf(stack.item); !from.empty()) add(Text("survival.from") + " " + from);
		if(m_hover < kBag && m_screen->lock[static_cast<size_t>(m_hover)]) add(Text("survival.locked"));
	}
	else if(m_hover >= kWorn && m_screen->Has(m_hover)){ title = Text("wear." + m_rules.places[static_cast<size_t>(m_hover - kWorn)]); add(Text("survival.wear_here")); }
	SetText("Bag Tip", title);
	SetText("Bag Tip Detail", detail);
}

// ---------------------------------------------------------------- 遊んでいる間

// 見ている物を調べる: 近い順に、生き物、落ちている物、ブロック、液体。
VoxelSurvival::Seen VoxelSurvival::See() const {
	Seen seen;
	char text[96];
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!lens) return seen;
	const Point eye = Eye();
	Point to{lens->Target.x - eye[0], lens->Target.y - eye[1], lens->Target.z - eye[2]};
	const float back = (std::max)(std::hypot(to[0], to[1], to[2]), 1.0e-4f);
	for(float& one : to) one /= back;
	const float wall = m_target.hit ? m_target.hit.distance : 1.0e9f;
	// 視線に沿った距離。外れていれば負。
	const auto along = [&](const Point& middle, float wide, float high){
		const Point off{middle[0] - eye[0], middle[1] - eye[1], middle[2] - eye[2]};
		const float t = off[0] * to[0] + off[1] * to[1] + off[2] * to[2];
		return t > 0.0f && std::hypot(off[0] - to[0] * t, off[2] - to[2] * t) < wide && std::abs(off[1] - to[1] * t) < high ? t : -1.0f;
	};
	const Creature* beast = nullptr;
	float nearest = (std::min)(wall, back + 14.0f);
	for(const Creature& one : m_beasts) if(const float t = along({one.at[0], one.at[1] + one.Height() * 0.5f, one.at[2]}, one.Width() + 0.25f, one.Height() * 0.5f + 0.2f); t > 0.0f && t < nearest){ nearest = t; beast = &one; }
	if(beast){
		static const char* const names[] = {"sheep", "boar", "shade"};
		const float full = Born(beast->kind, {}).health;
		seen.name = Text(std::string("beast.") + names[static_cast<int>(beast->kind)]);
		std::snprintf(text, sizeof(text), "%.0f / %.0f", std::ceil(beast->health), full);
		seen.detail = Text("survival.health") + " " + text + "   " + Text(beast->Hostile() ? "survival.hostile" : "survival.gentle");
		seen.bar = std::clamp(beast->health / full, 0.0f, 1.0f);
		seen.color = beast->Hostile() ? std::array{0.8f, 0.2f, 0.75f} : std::array{0.9f, 0.2f, 0.15f};
		if(!beast->Hostile()) seen.icon = Icon(m_rules.Find(beast->kind == Beast::Sheep ? "wool" : "meat"));
		return seen;
	}
	const Dropped* drop = nullptr;
	nearest = (std::min)(wall, back + 8.0f);
	for(const Dropped& one : m_drops) if(const float t = along(one.at, 0.3f, 0.3f); t > 0.0f && t < nearest){ nearest = t; drop = &one; }
	if(drop){
		seen.name = NameOf(drop->stack.item) + (drop->stack.count > 1 ? " x" + std::to_string(drop->stack.count) : "");
		seen.icon = Icon(drop->stack.item);
		seen.detail = Text("survival.dropped");
		return seen;
	}
	if(!m_target.found){
		// 水や溶岩の面。
		const float end = (std::min)(wall, back + Reach());
		for(float t = back; t < end; t += 0.15f) if(const uint32_t liquid = m_voxel->LiquidAt({eye[0] + to[0] * t, eye[1] + to[1] * t, eye[2] + to[2] * t})){
			const std::string& name = m_blockNames[liquid];
			const ItemId bucket = m_rules.Find(name == "lava" ? "lava_bucket" : "water_bucket");
			seen.name = NameOf(m_rules.Find(name));
			seen.icon = Icon(bucket);
			if(const auto flow = m_voxel->FlowAt({eye[0] + to[0] * t, eye[1] + to[1] * t, eye[2] + to[2] * t}); !flow || flow->source) seen.detail = Text("survival.scoop");
			break;
		}
		return seen;
	}
	const std::string& block = m_target.block;
	seen.name = NameOf(m_rules.Find(block));
	seen.icon = Icon(m_rules.Find(block == "furnace_lit" ? "furnace" : block));
	const auto add = [&](const std::string& more){ if(!more.empty()) seen.detail += (seen.detail.empty() ? "" : "   ") + more; };
	// 掘るのに要る物と、今の手での秒数。
	const Mining& mining = m_rules.MiningOf(block);
	if(!mining.tool.empty()){
		static const char* const tiers[] = {"wood_", "wood_", "stone_", "iron_", "crystal_"};
		seen.tool = m_rules.Find(tiers[std::clamp(mining.tier, 0, 4)] + mining.tool);
		seen.right = mining.tier > 0 ? m_rules.Harvests(block, Held()) : m_rules.Of(Held().item).tool == mining.tool;
	}
	if(mining.hardness < 0.0f) add(Text("survival.unbreakable"));
	else if(const float seconds = DigSeconds(block); seconds > 0.0f){ std::snprintf(text, sizeof(text), " %.1f", seconds); add(Text("survival.seconds") + text); if(mining.tier > 0 && !seen.right) add(Text("survival.no_drop")); }
	const auto gather = [&](const Slots& slots){
		std::map<ItemId, int> inside;
		size_t used = 0;
		for(const Stack& stack : slots) if(!stack.Empty()){ inside[stack.item] += stack.count; ++used; }
		std::vector<Stack> most;
		for(const auto& [item, count] : inside) most.push_back({item, count});
		std::stable_sort(most.begin(), most.end(), [](const Stack& a, const Stack& b){ return a.count > b.count; });
		seen.detail = std::to_string(used) + " / " + std::to_string(slots.size()) + (most.size() > 9 ? "   +" + std::to_string(most.size() - 9) : "");
		if(most.empty()) seen.detail = Text("survival.empty");
		if(most.size() > 9) most.resize(9);
		seen.items = std::move(most);
	};
	if(const auto found = m_chests.find(m_target.at); found != m_chests.end()) gather(found->second);
	if(const auto found = m_tables.find(m_target.at); found != m_tables.end()) gather(found->second);
	if(const auto found = m_furnaces.find(m_target.at); found != m_furnaces.end()){
		const Furnace& furnace = found->second;
		const float seconds = furnace.Seconds(m_rules);
		seen.detail = furnace.Burning() && seconds > 0.0f ? NameOf(furnace.input.item) + " " + std::to_string(static_cast<int>(furnace.progress / seconds * 100.0f)) + "%" : Text("survival.idle");
		if(furnace.Burning()){
			std::snprintf(text, sizeof(text), " %.0f", furnace.burn);
			add(Text("survival.fuel_left") + text);
			if(seconds > 0.0f){ seen.bar = std::clamp(furnace.progress / seconds, 0.0f, 1.0f); seen.color = {1.0f, 0.5f, 0.15f}; }
		}
		for(const Stack& stack : {furnace.input, furnace.fuel, furnace.output}) if(!stack.Empty()) seen.items.push_back(stack);
	}
	if(block.rfind("wheat_", 0) == 0){
		seen.detail = block == "wheat_3" ? Text("survival.ripe") : Text("survival.growing") + " " + std::to_string((block.back() - '0') * 33) + "%";
		if(block != "wheat_3"){ seen.bar = static_cast<float>(block.back() - '0') / 3.0f; seen.color = {0.4f, 0.85f, 0.3f}; }
	}
	if(block == "sapling" || block.rfind("wheat_", 0) == 0){ if(m_warmth < -0.05f && block != "wheat_3") add(Text("survival.too_cold")); }
	if(block == "bed") add(Text(m_bed && *m_bed == m_target.at ? "survival.my_bed" : "survival.use_bed"));
	if(const float glow = m_voxel->GlowOf(BlockId(block)); glow > 0.0f) add(Text("survival.light") + " " + std::to_string(std::clamp(static_cast<int>(std::lround(glow * 3.0f)), 0, 14)));
	return seen;
}

void VoxelSurvival::ShowCompass(){
	const ThirdPersonCharacter* player = Player();
	if(!player) return;
	const float yaw = player->GetPose().yaw;
	const auto mark = [&](const char* name, bool shown, float angle){
		const float off = std::remainder(angle - yaw, 6.2831853f);
		shown = shown && std::abs(off) < 1.3f;
		SetVisible(name, shown);
		if(auto* rect = shown ? GetComponent<UIRectComponent>(Find(name)) : nullptr) rect->rect.anchoredPosition.x = off / 1.3f * 190.0f;
	};
	const auto to = [&](const Vector3& at){ return std::atan2(at.x - m_feet.x, at.z - m_feet.z); };
	mark("Compass N", true, 0.0f);
	mark("Compass E", true, 1.5707963f);
	mark("Compass S", true, 3.1415926f);
	mark("Compass W", true, -1.5707963f);
	const bool pack = !m_graves.empty();
	const Vector3 last = pack ? Centre(m_graves.back().at) : m_home;
	mark("Compass Pack", pack, to(last));
	mark("Compass Home", !pack || std::abs(std::remainder(to(m_home) - to(last), 6.2831853f)) > 0.7f, to(m_home));     // 字が重なるなら荷物だけ
	if(pack) SetText("Compass Pack", Text("survival.pack") + " " + std::to_string(static_cast<int>(std::hypot(last.x - m_feet.x, last.z - m_feet.z))) + " m");
}

void VoxelSurvival::ShowHud(float dt){
	const bool hud = !m_hideHud && !ScreenOpen();
	SetVisible("Survival HUD", hud);
	SetVisible("Crosshair", hud);
	SetVisible("Help", hud);
	// 手元の列。変わったマスは、少しの間だけ跳ねる。
	for(int n = 0; n < kBag; ++n){
		const Stack& now = m_screen->bag[static_cast<size_t>(n)], & before = m_before[static_cast<size_t>(n)];
		if(!now.Empty() && !ScreenOpen() && (now.item != before.item || now.count > before.count)) m_fresh[static_cast<size_t>(n)] = true;
	}
	if(!ScreenOpen()) m_before = m_screen->bag;
	for(int n = 0; n < kHotbar; ++n){
		const std::string name = "Hot " + std::to_string(n + 1);
		ShowStack(name, m_screen->bag[static_cast<size_t>(n)]);
		SetVisible(name + " Mark", n == m_hot);
	}
	SetText("Held Name", Held().Empty() ? (m_carried ? NameOf(m_rules.Find(m_carried->block)) : "") : NameOf(Held().item) + (m_layer ? "  [" + Text("survival.layer") + " " + std::to_string(m_preview.size()) + "]" : ""));

	// 体力と空腹。食べ物を持つと、食べた後の姿が点滅する。
	const Item& food = m_rules.Of(Held().item);
	const bool preview = food.food > 0.0f && m_life.Hungry() && std::fmod(m_time, 0.9f) < 0.45f;
	const float hunger = preview ? (std::min)(m_life.hunger + food.food, Life::kFull) : m_life.hunger;
	const auto row = [&](const std::string& name, const std::string& icon, float value){
		for(int n = 0; n < 10; ++n){
			const float left = value - static_cast<float>(n) * 2.0f;
			SetPicture(name + " " + std::to_string(n + 1), "Asset/Voxel/Icon/" + icon + (left >= 1.5f ? "" : left >= 0.5f ? "Half" : "Empty") + ".png");
		}
	};
	row("Heart", "UiHeart", std::ceil(m_life.health));
	row("Food", "UiFood", std::ceil(hunger));
	const bool under = m_life.air < Life::kAir - 0.05f;
	for(int n = 0; n < 10; ++n) SetVisible("Air " + std::to_string(n + 1), under && m_life.air / Life::kAir * 10.0f > static_cast<float>(n));

	// 見ている物。中身を調べ直すのは、少し間を置く。
	if((m_seenAge += dt) > 0.1f){ m_seenAge = 0.0f; m_seen = ScreenOpen() ? Seen{} : See(); }
	if(m_mining && m_needed > 0.0f && m_progress > 0.0f){ m_seen.bar = std::clamp(m_progress / m_needed, 0.0f, 1.0f); m_seen.color = {0.95f, 0.75f, 0.25f}; }
	SetVisible("Look", !m_seen.name.empty() && hud);
	if(!m_seen.name.empty()){
		SetText("Look Name", m_seen.name);
		SetText("Look Detail", m_seen.detail);
		SetPicture("Look Icon", m_seen.icon);
		SetPicture("Look Tool", Icon(m_seen.tool));
		SetText("Look Tool Mark", !m_seen.tool ? "" : m_seen.right ? "\xE2\x97\x8B" : "\xC3\x97");
		if(auto* mark = GetComponent<UITextComponent>(Find("Look Tool Mark"))) mark->color = m_seen.right ? decltype(mark->color){0.45f, 0.95f, 0.4f, 1.0f} : decltype(mark->color){1.0f, 0.35f, 0.25f, 1.0f};
		SetVisible("Look Bar", m_seen.bar >= 0.0f);
		if(auto* rect = GetComponent<UIRectComponent>(Find("Look Bar"))) rect->rect.sizeDelta.x = 360.0f * (std::max)(m_seen.bar, 0.0f);
		if(auto* image = GetComponent<UIImageComponent>(Find("Look Bar"))) image->color = {m_seen.color[0], m_seen.color[1], m_seen.color[2], 1.0f};
		for(size_t n = 0; n < 9; ++n){
			const std::string cell = "Look Item " + std::to_string(n + 1);
			SetVisible(cell, n < m_seen.items.size());
			if(n < m_seen.items.size()) ShowStack(cell, m_seen.items[n]);
		}
		if(auto* rect = GetComponent<UIRectComponent>(Find("Look"))) rect->rect.sizeDelta.y = m_seen.items.empty() ? 56.0f : 98.0f;
	}

	// 拾った物。
	for(size_t n = 0; n < m_notes.size();){ if((m_notes[n].left -= dt) <= 0.0f) m_notes.erase(m_notes.begin() + static_cast<std::ptrdiff_t>(n)); else ++n; }
	for(size_t n = 0; n < 5; ++n){
		const std::string line = "Log " + std::to_string(n + 1);
		SetPicture(line + " Icon", n < m_notes.size() ? Icon(m_notes[n].item) : std::string());
		SetText(line, n < m_notes.size() ? "+" + std::to_string(m_notes[n].count) + "  " + NameOf(m_notes[n].item) : "");
	}
	if((m_messageLeft -= dt) <= 0.0f) m_message.clear();
	SetText("Message", m_message);

	// 一日と時刻。朝 6 時から。
	const int minutes = static_cast<int>(m_clock.Time() * 1440.0f + 360.0f) % 1440;
	char text[96];
	std::string day = Text("survival.day");
	if(const size_t mark = day.find("{0}"); mark != std::string::npos) day.replace(mark, 3, std::to_string(m_clock.Day()));
	std::snprintf(text, sizeof(text), "%s   %02d:%02d", day.c_str(), minutes / 60, minutes / 10 % 6 * 10);
	SetText("Clock", text);
	const Place at = PlaceOf(m_feet);
	std::snprintf(text, sizeof(text), "%d, %d, %d", at[0], at[1], at[2]);
	SetText("Place Text", text);
	// 季節と、今いる所の天気と気温。
	static const char* const seasons[] = {"spring", "summer", "autumn", "winter"};
	const float year = Year();
	const char* const sky = m_rain.here > 0.15f ? (m_rain.snow ? "snow" : m_rain.here > 0.7f ? "heavy_rain" : "rain") : m_rain.cloud > 0.55f ? "cloudy" : "clear";
	std::snprintf(text, sizeof(text), "   %d\xC2\xB0", static_cast<int>(std::lround((m_warmth - voxel::weather::kSnowBelow) * 28.0f)));
	SetText("Air Text", Text(std::string("season.") + seasons[static_cast<int>(year * 4.0f) & 3]) + "   " + Text(std::string("sky.") + sky) + text);
	ShowCompass();

	// 土地の名前。最近通った 5 つは出さず、続けても出さない。
	m_title -= dt;
	m_biomeWait -= dt;
	if(const std::string biome = m_voxel->Biome(m_feet.x, m_feet.z); biome != m_biome){
		m_biome = biome;
		if(m_biomeWait <= 0.0f && std::find(m_biomes.begin(), m_biomes.end(), biome) == m_biomes.end()){
			m_title = 3.5f;
			m_biomeWait = 8.0f;
			SetText("Biome Title", Text("biome." + biome));
			m_biomes.push_back(biome);
			if(m_biomes.size() > 5) m_biomes.pop_front();
		}
	}
	SetVisible("Biome", false);
	SetVisible("Biome Title", m_title > 0.0f && !m_dimmed && !m_hideHud);
	if(auto* title = GetComponent<UITextComponent>(Find("Biome Title"))) title->color.a = std::clamp((std::min)(m_title, 3.5f - m_title) * 2.0f, 0.0f, 1.0f);

	// 痛み: 画面の縁の色と、来た向き。当たった印。
	m_hurtShown -= dt;
	m_hitShown -= dt;
	SetVisible("Hurt", m_hurtShown > 0.0f);
	if(auto* image = GetComponent<UIImageComponent>(Find("Hurt"))) image->color.a = std::clamp(m_hurtShown, 0.0f, 0.5f) * 0.5f;
	SetVisible("Hurt Mark", m_hurtShown > 0.0f && m_hurtFrom != 0.0f);
	if(m_hurtShown <= 0.0f) m_hurtFrom = 0.0f;
	else if(auto* rect = GetComponent<UIRectComponent>(Find("Hurt Mark"))) if(const ThirdPersonCharacter* player = Player()){
		const float angle = m_hurtFrom - player->GetPose().yaw;
		rect->rect.anchoredPosition = {std::sin(angle) * 120.0f, -std::cos(angle) * 120.0f};
	}
	SetVisible("Hit Mark", m_hitShown > 0.0f);
	if(m_dimmed){
		SetVisible("Sleep", m_title > 0.0f);
		if(auto* image = GetComponent<UIImageComponent>(Find("Sleep"))) image->color.a = std::clamp(m_title / 1.2f, 0.0f, 1.0f);
		if(m_title <= 0.0f) m_dimmed = false;
	}
}
