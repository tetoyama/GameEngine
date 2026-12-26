// VoxelSurvival の、持ち物の画面と、遊んでいる間の表示。
#include "VoxelSurvival.h"

#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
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
	return text == key ? name : text;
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

void VoxelSurvival::ShowStack(const std::string& name, const Stack& stack){
	SetPicture(name + " Icon", stack.Empty() ? std::string() : Icon(stack.item));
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
	if(WasPressed("Player/Bag") || WasPressed("UI/Pause")){ CloseScreen(); return; }
	Screen& screen = *m_screen;
	const bool all = WasPressed("Player/Dig"), half = WasPressed("Player/Place"), shift = IsHeld("Player/Walk"), held = IsHeld("Player/Dig") || IsHeld("Player/Place");
	const Press press = IsHeld("Player/Place") || half ? Press::Half : Press::All;
	if(m_hover >= 0 && m_hover < kBag) m_fresh[static_cast<size_t>(m_hover)] = false;
	if(m_recipe >= 0 && all && static_cast<size_t>(m_recipe) < m_listed.size()){
		if(screen.Fill(*m_listed[static_cast<size_t>(m_recipe)], shift)) AudioPlay("UI Sound");
		return;
	}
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
	if(WasPressed("Player/NextShape")) screen.Sort(m_hover >= kChest);
	if(WasPressed("Player/Stow") && screen.Stow() > 0) AudioPlay("UI Sound");

	// 押して、離すまでに通ったマスを覚える。1 マスだけなら普通に押した事にし、幾つもなら配る。
	if((all || half) && m_hover >= 0){
		if(shift){ screen.Shift(m_hover); m_drag = {-1, m_hover}; }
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

void VoxelSurvival::ShowScreen(){
	const Screen::Kind kind = m_screen->Open();
	const bool crafts = kind == Screen::Kind::Bag || kind == Screen::Kind::Workbench;
	SetVisible("Craft Part", crafts);
	SetVisible("Furnace Part", kind == Screen::Kind::Furnace);
	SetVisible("Chest Part", kind == Screen::Kind::Chest);
	SetVisible("Recipe Part", crafts);
	SetText("Bag Heading", Text(kind == Screen::Kind::Workbench ? "item.workbench" : kind == Screen::Kind::Furnace ? "item.furnace" : kind == Screen::Kind::Chest ? "item.chest" : "survival.bag"));
	for(int slot = 0; slot < kSlots; ++slot){
		const std::string name = "Slot " + std::to_string(slot);
		const bool has = m_screen->Has(slot);
		if(slot >= kBag) SetVisible(name, has);
		if(!has) continue;
		ShowStack(name, m_screen->At(slot));
		if(slot >= kBag) continue;
		SetVisible(name + " New", m_fresh[static_cast<size_t>(slot)]);
		SetVisible(name + " Lock", m_screen->lock[static_cast<size_t>(slot)]);
	}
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
	const auto recipes = m_screen->Recipes(m_onlyPossible);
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
		if(const std::string from = SourceOf(stack.item); !from.empty()) add(Text("survival.from") + " " + from);
		if(m_hover < kBag && m_screen->lock[static_cast<size_t>(m_hover)]) add(Text("survival.locked"));
	}
	SetText("Bag Tip", title);
	SetText("Bag Tip Detail", detail);
}

// ---------------------------------------------------------------- 遊んでいる間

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

	// 見ている物。
	std::string name, detail;
	if(m_target.found && !ScreenOpen()){
		const std::string& block = m_target.block;
		name = NameOf(m_rules.Find(block));
		const Mining& mining = m_rules.MiningOf(block);
		if(mining.hardness < 0.0f) detail = Text("survival.unbreakable");
		else if(!mining.tool.empty() && mining.tier > 0) detail = (m_rules.Harvests(block, Held()) ? "\xE2\x97\x8B " : "\xC3\x97 ") + Text("survival.tool_" + mining.tool) + (mining.tier > 1 ? " (" + Text("survival.tier_" + std::to_string(mining.tier)) + ")" : "");
		else if(!mining.tool.empty()) detail = Text("survival.tool_" + mining.tool);
		if(const auto found = m_furnaces.find(m_target.at); found != m_furnaces.end()){
			const Furnace& furnace = found->second;
			const float seconds = furnace.Seconds(m_rules);
			detail = furnace.Burning() && seconds > 0.0f ? NameOf(furnace.input.item) + " " + std::to_string(static_cast<int>(furnace.progress / seconds * 100.0f)) + "%" : furnace.output.Empty() ? Text("survival.idle") : NameOf(furnace.output.item) + " " + std::to_string(furnace.output.count);
		}
		if(const auto found = m_chests.find(m_target.at); found != m_chests.end()){
			std::map<ItemId, int> inside;
			for(const Stack& stack : found->second) if(!stack.Empty()) inside[stack.item] += stack.count;
			std::vector<std::pair<int, ItemId>> most;
			for(const auto& [item, count] : inside) most.push_back({count, item});
			std::sort(most.rbegin(), most.rend());
			detail.clear();
			for(size_t n = 0; n < most.size() && n < 4; ++n) detail += (n ? ", " : "") + NameOf(most[n].second) + " " + std::to_string(most[n].first);
			if(most.size() > 4) detail += " ...";
			if(most.empty()) detail = Text("survival.empty");
		}
		if(block.rfind("wheat_", 0) == 0) detail = block == "wheat_3" ? Text("survival.ripe") : std::to_string((block.back() - '0') * 33) + "%";
	}
	SetVisible("Look", !name.empty() && !m_hideHud);
	SetText("Look Name", name);
	SetText("Look Detail", detail);
	SetPicture("Look Icon", name.empty() ? std::string() : Icon(m_rules.Find(m_target.block == "furnace_lit" ? "furnace" : m_target.block)));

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
