// =======================================================================
//
// Screen.h
//
// 持ち物・作業台・かまど・チェストの画面の中身。画面 (VoxelSurvival) は、押されたマスの番号だけを渡す。
//
//   番号: 0..8 手元の列、9..35 持ち物、36..44 並べる材料、45 できる物、46 焼く物、47 燃料、48 焼けた物、49..75 チェストか背負った荷物の中、76..83 身に着けた物
//
// 便利な操作: まとめて移す、引きずって配る、同じ物を集める、ホイールで 1 つずつ、並べ替え、同じ物をチェストへ、
//             レシピを選ぶと材料が並ぶ (近くのチェストの物も使える)、動かさないマス (lock)
//
// =======================================================================
#pragma once

#include <array>
#include <map>
#include <set>

#include "Living.h"

namespace craft {

inline constexpr int kHotbar = 9, kBag = 36, kGrid = 36, kResult = 45, kSmeltIn = 46, kSmeltFuel = 47, kSmeltOut = 48, kChest = 49, kChestSize = 27, kWorn = kChest + kChestSize, kSlots = kWorn + static_cast<int>(kWear);

class Screen {
public:
	enum class Kind { Closed, Bag, Workbench, Furnace, Chest, Pack };

	explicit Screen(const ItemRules& rules) : bag(kBag), worn(kWear), m_rules(&rules), m_grid(9) {}

	Slots bag;
	Stack cursor;
	Slots worn;                                  // 身に着けた物。並びは決まりの wear
	std::array<bool, kBag> lock{};               // 並べ替えと「まとめて移す」で動かさないマス
	std::vector<Slots*> nearby;                  // レシピに使える、近くのチェスト

	Kind Open() const noexcept { return m_kind; }
	void OpenAs(Kind kind, Furnace* furnace = nullptr, Slots* chest = nullptr, Slots* table = nullptr){
		m_table = table;                         // 作業台の上。閉じても、並べた材料はそこに残る
		if(table){ table->resize(9); m_grid = *table; }
		m_kind = kind; m_furnace = furnace; m_chest = kind == Kind::Pack ? Pack() : chest; }
	// 背負っている入れ物。
	int PackSlot() const { for(std::size_t n = 0; n < worn.size(); ++n) if(!worn[n].Empty() && m_rules->Of(worn[n].item).pack > 0) return static_cast<int>(n); return -1; }
	Slots* Pack(){ const int at = PackSlot(); return at < 0 ? nullptr : &Inside(*m_rules, worn[static_cast<std::size_t>(at)]); }
	std::size_t ChestSize() const noexcept { return m_chest ? m_chest->size() : 0; }
	// 手に入れた物を入れる。持ち物、次に背中の荷物。入らなかった数を返す。
	int Gain(Stack& stack){
		if(Add(*m_rules, bag, stack) > 0 && m_rules->Of(stack.item).pack == 0) if(Slots* pack = Pack()) Add(*m_rules, *pack, stack);
		return stack.count;
	}
	int Room(const Stack& stack){
		const int limit = m_rules->StackSize(stack);
		int room = 0;
		const auto count = [&](const Slots& slots){ for(const Stack& slot : slots) room += slot.Empty() ? limit : slot.Same(stack) ? limit - slot.count : 0; };
		count(bag);
		if(m_rules->Of(stack.item).pack == 0) if(const Slots* pack = Pack()) count(*pack);
		return room;
	}
	int GridSize() const noexcept { return m_kind == Kind::Workbench ? 3 : 2; }
	// 閉じる。カーソルと並べた材料は持ち物へ戻し、入らない物を返す。
	std::vector<Stack> Close(){
		std::vector<Stack> left;
		if(Slots* table = std::exchange(m_table, nullptr)){ *table = m_grid; m_grid.assign(9, {}); }
		m_grid.push_back(std::exchange(cursor, {}));
		for(Stack& stack : m_grid){
			if(!stack.Empty() && Gain(stack) > 0) left.push_back(stack);
			stack = {};
		}
		m_grid.resize(9);
		m_kind = Kind::Closed;
		m_furnace = nullptr;
		m_chest = nullptr;
		return left;
	}

	// そのマスは、今の画面にあるか。
	bool Has(int slot) const noexcept {
		if(slot < 0 || m_kind == Kind::Closed) return false;
		if(slot < kBag) return true;
		if(slot < kResult) return Crafts() && (slot - kGrid) % 3 < GridSize() && (slot - kGrid) / 3 < GridSize();
		if(slot == kResult) return Crafts();
		if(slot <= kSmeltOut) return m_kind == Kind::Furnace;
		if(slot < kWorn) return Boxed() && static_cast<std::size_t>(slot - kChest) < ChestSize();
		return static_cast<std::size_t>(slot - kWorn) < m_rules->places.size() && !Boxed();
	}
	Stack At(int slot) const {
		if(!Has(slot)) return {};
		if(slot == kResult){ const Recipe* recipe = Current(); return recipe ? recipe->result : Stack{}; }
		return *const_cast<Screen*>(this)->Slot(slot);
	}
	const Recipe* Current() const { return Crafts() ? m_rules->Craft(m_grid, 3) : nullptr; }

	// 押した。
	void Click(int slot, Press press){
		if(!Has(slot)) return;
		if(slot == kResult){ TakeResult(); return; }
		Stack& at = *Slot(slot);
		if(slot == kSmeltOut){
			if(at.Empty() || (!cursor.Empty() && !cursor.Same(at))) return;
			const int moved = (std::min)(at.count, m_rules->StackSize(at) - (cursor.Empty() ? 0 : cursor.count));
			if(moved <= 0) return;
			cursor = at.Part((cursor.Empty() ? 0 : cursor.count) + moved);
			if((at.count -= moved) <= 0) at = {};
			return;
		}
		if(!cursor.Empty() && !Fits(slot, cursor)) return;
		craft::Click(*m_rules, at, cursor, press);
	}
	// まとめて、反対側へ移す。
	void Shift(int slot){
		if(!Has(slot)) return;
		if(slot == kResult){                       // 作れるだけ作って持ち物へ
			while(const Recipe* recipe = Current()){
				Stack made = Made(*recipe);
				Slots trial = bag;
				if(Add(*m_rules, trial, made) > 0) break;
				bag = std::move(trial);
				Use();
			}
			return;
		}
		Stack& at = *Slot(slot);
		if(at.Empty()) return;
		if(slot >= kBag){ Add(*m_rules, bag, at); return; }
		// 身に着ける物は、空いている所へ。
		if(!Boxed() && !m_rules->Of(at.item).wear.empty()) for(std::size_t n = 0; n < m_rules->places.size(); ++n) if(worn[n].Empty() && m_rules->places[n] == m_rules->Of(at.item).wear){ worn[n] = std::exchange(at, {}); return; }
		if(Boxed()){ if(Fits(kChest, at)) Add(*m_rules, *m_chest, at); }
		else if(m_kind == Kind::Furnace && (m_rules->Smelt(at.item) || m_rules->Of(at.item).fuel > 0.0f)){
			// 焼ける物は上へ、燃やすだけの物は下へ。
			Stack& to = m_rules->Smelt(at.item) && (m_furnace->input.Empty() || m_furnace->input.Same(at)) ? m_furnace->input : m_rules->Of(at.item).fuel > 0.0f ? m_furnace->fuel : m_furnace->input;
			Add(*m_rules, std::span(&to, 1), at);
		}
		else if(slot < kHotbar) Add(*m_rules, std::span(bag).subspan(kHotbar), at);
		else Add(*m_rules, std::span(bag).first(kHotbar), at);
	}
	// 同じ種類の山を、全部まとめて反対側へ。
	void ShiftAll(int slot, ItemId item){
		if(!Boxed() || !item) return;
		const int first = slot < kBag ? 0 : kChest, last = slot < kBag ? kBag : kChest + static_cast<int>(ChestSize());
		for(int n = first; n < last; ++n) if(!Locked(n) && Slot(n)->item == item) Shift(n);
	}
	// 箱の中身を全部。手元の列と、固定したマスは動かさない。動いた数を返す。
	int MoveAll(bool in){
		if(!Boxed()) return 0;
		int moved = 0;
		const auto move = [&](int slot){ if(Locked(slot)) return; const int before = Slot(slot)->count; Shift(slot); moved += before - Slot(slot)->count; };
		if(in) for(int n = kHotbar; n < kBag; ++n) move(n);
		else for(int n = 0; n < static_cast<int>(ChestSize()); ++n) move(kChest + n);
		return moved;
	}
	// 数字キー: そのマスと手元の列を入れ替える。
	void Swap(int slot, int hotbar){
		if(!Has(slot) || hotbar < 0 || hotbar >= kHotbar || slot == hotbar) return;
		Stack& mine = bag[static_cast<std::size_t>(hotbar)];
		if(slot == kResult || slot == kSmeltOut){ if(mine.Empty()){ Click(slot, Press::All); std::swap(mine, cursor); } return; }
		if(!mine.Empty() && !Fits(slot, mine)) return;
		std::swap(*Slot(slot), mine);
	}
	// 持っている物を、引きずったマスへ配る。All = 等しく、Half = 1 つずつ。
	void Spread(const std::vector<int>& slots, Press press){
		std::vector<Stack*> into;
		for(const int slot : slots) if(Has(slot) && slot != kResult && slot != kSmeltOut && slot < kWorn && Fits(slot, cursor)){ Stack* at = Slot(slot); if(at->Empty() || at->Same(cursor)) into.push_back(at); }
		if(cursor.Empty() || into.empty()) return;
		const int each = press == Press::Half ? 1 : (std::max)(cursor.count / static_cast<int>(into.size()), 1), limit = m_rules->StackSize(cursor);
		for(Stack* at : into){
			const int have = at->Empty() ? 0 : at->count, moved = (std::min)({each, cursor.count, limit - have});
			if(moved <= 0) continue;
			*at = cursor.Part(have + moved);
			cursor.count -= moved;
		}
		if(cursor.count <= 0) cursor = {};
	}
	// カーソルの物と同じ物を、画面中から 1 山ぶん集める。少ない山から。
	void Collect(){
		if(cursor.Empty()) return;
		const int limit = m_rules->StackSize(cursor);
		std::vector<Stack*> from;
		for(int slot = 0; slot < kSlots; ++slot) if(Has(slot) && slot != kResult) if(Stack* at = Slot(slot); !at->Empty() && at->Same(cursor)) from.push_back(at);
		std::stable_sort(from.begin(), from.end(), [](const Stack* a, const Stack* b){ return a->count < b->count; });
		for(Stack* at : from){
			const int moved = (std::min)(at->count, limit - cursor.count);
			cursor.count += moved;
			if((at->count -= moved) <= 0) *at = {};
		}
	}
	// ホイール: 1 つだけ反対側へ送る (out) か、反対側から 1 つもらう。
	void Wheel(int slot, bool out){
		if(!Has(slot) || slot == kResult || !Boxed()) return;
		const std::span<Stack> mine = slot < kBag ? std::span<Stack>(bag) : std::span<Stack>(*m_chest), other = slot < kBag ? std::span<Stack>(*m_chest) : std::span<Stack>(bag);
		Stack& at = *Slot(slot);
		if(at.Empty()) return;
		if(out){
			Stack one = at.Part(1);
			if((slot >= kBag || Fits(kChest, one)) && Add(*m_rules, other, one) == 0 && --at.count <= 0) at = {};
			return;
		}
		if(at.count >= m_rules->StackSize(at)) return;
		for(Stack& from : other) if(!from.Empty() && from.Same(at)){ ++at.count; if(--from.count <= 0) from = {}; return; }
		(void)mine;
	}

	// 山をまとめて並べ替える。種類の並びは、道具・食べ物・ブロック・その他、その中では規則の順。
	void Sort(bool chest){
		if(chest && m_chest) Sort(std::span<Stack>(*m_chest), {});
		else if(!chest) Sort(std::span<Stack>(bag).subspan(kHotbar), std::span<const bool>(lock).subspan(kHotbar));
	}
	// チェストに既にある種類だけを、手元の列を除いて移す。動いた数を返す。
	int Stow(Slots& chest){
		int moved = 0;
		std::set<ItemId> kinds;
		for(const Stack& stack : chest) if(!stack.Empty()) kinds.insert(stack.item);
		for(int n = kHotbar; n < kBag; ++n){
			Stack& stack = bag[static_cast<std::size_t>(n)];
			if(lock[static_cast<std::size_t>(n)] || stack.Empty() || !kinds.contains(stack.item)) continue;
			const int before = stack.count;
			moved += before - Add(*m_rules, chest, stack);
		}
		// 背中の荷物からも。
		if(Slots* pack = Pack(); pack && pack != &chest) for(Stack& stack : *pack) if(!stack.Empty() && kinds.contains(stack.item)){ const int before = stack.count; moved += before - Add(*m_rules, chest, stack); }
		return moved;
	}
	int Stow(){ return m_chest ? Stow(*m_chest) : 0; }

	// 手元の列の、減っている山を、箱の中の同じ物で満たす。動いた数を返す。
	int Restock(Slots& from){
		int moved = 0;
		for(Stack& hand : std::span(bag).first(kHotbar)) for(Stack& stack : from){
			if(hand.Empty() || stack.Empty() || !hand.Same(stack)) continue;
			const int some = (std::min)(m_rules->StackSize(hand) - hand.count, stack.count);
			hand.count += some;
			moved += some;
			if((stack.count -= some) <= 0) stack = {};
		}
		return moved;
	}
	// 見ている物を手に取る: 手元の列にあればその番号、奥にあれば手元へ出して番号を返す。無ければ -1。
	int Pick(ItemId item, int hotbar){
		if(!item) return -1;
		for(int n = 0; n < kHotbar; ++n) if(!bag[static_cast<std::size_t>(n)].Empty() && bag[static_cast<std::size_t>(n)].item == item) return n;
		int to = hotbar;
		if(!bag[static_cast<std::size_t>(to)].Empty()) for(int n = 0; n < kHotbar; ++n) if(bag[static_cast<std::size_t>(n)].Empty()){ to = n; break; }
		Stack& hand = bag[static_cast<std::size_t>(to)];
		for(int n = kHotbar; n < kBag; ++n) if(Stack& stack = bag[static_cast<std::size_t>(n)]; !Locked(n) && !stack.Empty() && stack.item == item){ std::swap(hand, stack); return to; }
		if(Slots* pack = Pack(); pack && m_rules->Of(hand.item).pack == 0) for(Stack& stack : *pack) if(!stack.Empty() && stack.item == item){ std::swap(hand, stack); return to; }
		return -1;
	}
	// そのブロックをいちばん速く掘れる、手元の列の番号。今の物で変わらなければ今のまま。
	int BestTool(const std::string& block, int hotbar) const {
		int best = hotbar;
		float least = m_rules->MiningSeconds(block, bag[static_cast<std::size_t>(hotbar)]);
		if(least <= 0.0f) return hotbar;
		for(int n = 0; n < kHotbar; ++n) if(const float seconds = m_rules->MiningSeconds(block, bag[static_cast<std::size_t>(n)]); seconds < least - 0.01f){ least = seconds; best = n; }
		return best;
	}

	// 手元の物を使い切ったら、同じ物 (道具なら同じ種類の、強い物) を持ち物から補う。
	bool Refill(int hotbar, const Stack& used){
		Stack& hand = bag[static_cast<std::size_t>(hotbar)];
		if(!hand.Empty() || used.item == 0) return false;
		Stack* best = nullptr;
		std::vector<Stack*> all;
		for(int n = kHotbar; n < kBag; ++n) if(!Locked(n)) all.push_back(&bag[static_cast<std::size_t>(n)]);
		if(Slots* pack = Pack()) for(Stack& stack : *pack) all.push_back(&stack);
		for(Stack* one : all){
			const Stack& stack = *one;
			if(stack.Empty()) continue;
			const Item& item = m_rules->Of(stack.item), & old = m_rules->Of(used.item);
			if(stack.item != used.item && (item.tool.empty() || item.tool != old.tool)) continue;
			if(!best){ best = one; continue; }
			const Stack& now = *best;
			const auto rank = [&](const Stack& one){ return std::tuple(one.item == used.item, m_rules->Of(one.item).tier, -one.count); };     // 半端な山から使う
			if(rank(stack) > rank(now)) best = one;
		}
		if(!best) return false;
		std::swap(hand, *best);
		return true;
	}

	// ---- レシピの一覧
	struct Craftable { const Recipe* recipe = nullptr; int times = 0; };     // times: 今ある材料で作れる回数
	std::vector<Craftable> Recipes(bool onlyPossible) const {
		std::vector<Craftable> out;
		if(!Crafts()) return out;
		const auto have = Have();
		for(const Recipe& recipe : m_rules->recipes){
			if(!recipe.Fits(GridSize())) continue;
			const int times = Times(recipe, have);
			if(times > 0 || !onlyPossible) out.push_back({&recipe, times});
		}
		std::stable_sort(out.begin(), out.end(), [](const Craftable& a, const Craftable& b){ return (a.times > 0) > (b.times > 0); });
		return out;
	}
	// 材料を並べる。並べてあった物は先に戻す。足りない分は近くのチェストから。足りなければ何もしない。
	bool Fill(const Recipe& recipe, bool all = false){
		if(!Crafts() || !recipe.Fits(GridSize())) return false;
		Slots before = bag;
		for(Stack stack : m_grid) if(!stack.Empty() && Add(*m_rules, before, stack) > 0) return false;
		bag = std::move(before);
		std::fill(m_grid.begin(), m_grid.end(), Stack{});
		std::vector<ItemId> chosen;
		const auto have = Have();
		if(!Assign(recipe, have, chosen)) return false;
		int times = 1;
		if(all){
			times = 64;
			std::map<ItemId, int> need;
			for(const ItemId item : chosen) if(item){ ++need[item]; times = (std::min)(times, m_rules->Of(item).stack); }
			for(const auto& [item, count] : need) times = (std::min)(times, have.at(item) / count);
		}
		const int side = recipe.width ? recipe.width : GridSize();
		for(std::size_t n = 0; n < chosen.size(); ++n) if(const ItemId item = chosen[n]){
			Stack& cell = m_grid[static_cast<std::size_t>(static_cast<int>(n) / side * 3 + static_cast<int>(n) % side)];
			// 荷物は中身ごと並べる。
			if(m_rules->Of(item).pack > 0){ for(Slots* from : Near(true)) if(const auto at = std::find_if(from->begin(), from->end(), [&](const Stack& one){ return !one.Empty() && one.item == item; }); at != from->end()){ cell = std::exchange(*at, {}); break; } continue; }
			for(int k = 0; k < times; ++k) for(Slots* from : Near(true)) if(Take(*from, item, 1)) break;
			cell = {item, times};
		}
		return true;
	}
	// 作るのに足りない物。
	std::map<std::string, int> Missing(const Recipe& recipe) const {
		auto have = Have();
		std::map<std::string, int> missing;
		for(const Ingredient& need : recipe.cells){
			if(need.any.empty()) continue;
			const auto found = std::find_if(need.any.begin(), need.any.end(), [&](ItemId item){ const auto at = have.find(item); return at != have.end() && at->second > 0; });
			if(found != need.any.end()) --have[*found];
			else ++missing[m_rules->Of(need.any.front()).name];
		}
		return missing;
	}

	Slots& Grid(){ return m_grid; }
	bool OnTable() const noexcept { return m_table != nullptr; }

	bool Boxed() const noexcept { return m_kind == Kind::Chest || m_kind == Kind::Pack; }

private:
	bool Locked(int slot) const { return slot < kBag && lock[static_cast<std::size_t>(slot)]; }
	// 材料を探す所。背中の荷物は、近くのチェストより先。
	std::vector<Slots*> Near(bool mine){
		std::vector<Slots*> all;
		if(mine) all.push_back(&bag);
		if(Slots* pack = Pack()) all.push_back(pack);
		all.insert(all.end(), nearby.begin(), nearby.end());
		return all;
	}
	// できる物。荷物を材料にした時は、中身を引き継ぐ。
	Stack Made(const Recipe& recipe) const {
		Stack made = recipe.result;
		if(m_rules->Of(made.item).pack > 0) for(const Stack& one : m_grid) if(one.inside){ made.inside = std::make_shared<Slots>(*one.inside); Inside(*m_rules, made); }
		return made;
	}
	bool Crafts() const noexcept { return m_kind == Kind::Bag || m_kind == Kind::Workbench; }
	Stack* Slot(int slot){
		if(slot < kBag) return &bag[static_cast<std::size_t>(slot)];
		if(slot < kResult) return &m_grid[static_cast<std::size_t>(slot - kGrid)];
		if(slot == kSmeltIn) return &m_furnace->input;
		if(slot == kSmeltFuel) return &m_furnace->fuel;
		if(slot == kSmeltOut) return &m_furnace->output;
		if(slot >= kWorn) return &worn[static_cast<std::size_t>(slot - kWorn)];
		return &(*m_chest)[static_cast<std::size_t>(slot - kChest)];
	}
	bool Fits(int slot, const Stack& stack) const {
		if(stack.Empty()) return true;
		const bool pack = m_rules->Of(stack.item).pack > 0;
		if(slot >= kWorn) return m_rules->places[static_cast<std::size_t>(slot - kWorn)] == m_rules->Of(stack.item).wear;
		if(m_kind == Kind::Pack && slot >= kChest && slot < kWorn && pack) return false;     // 荷物の中に荷物は入らない
		return slot != kResult && slot != kSmeltOut && (slot != kSmeltFuel || m_rules->Of(stack.item).fuel > 0.0f);
	}
	// 1 回ぶん使う。バケツは空になって残る。
	void Use(){
		const ItemId empty = m_rules->Find("bucket");
		for(Stack& slot : m_grid){
			const std::string& name = m_rules->Of(slot.item).name;
			const bool bucket = !slot.Empty() && (name == "water_bucket" || name == "lava_bucket");
			if(!slot.Empty() && --slot.count <= 0) slot = bucket ? Stack{empty, 1} : Stack{};
		}
	}
	void TakeResult(){
		const Recipe* recipe = Current();
		if(!recipe) return;
		const Stack made = Made(*recipe);
		if(!cursor.Empty() && (!cursor.Same(made) || cursor.count + made.count > m_rules->StackSize(made))) return;
		cursor = made.Part((cursor.Empty() ? 0 : cursor.count) + made.count);
		Use();
	}
	void Sort(std::span<Stack> slots, std::span<const bool> locked) const {
		Slots loose;
		const auto free = [&](std::size_t n){ return locked.empty() || !locked[n]; };
		for(std::size_t n = 0; n < slots.size(); ++n) if(free(n) && !slots[n].Empty()) loose.push_back(std::exchange(slots[n], {}));
		Slots merged(slots.size());
		for(Stack& stack : loose) Add(*m_rules, merged, stack);
		const auto group = [&](const Stack& stack){ const Item& item = m_rules->Of(stack.item); return !item.tool.empty() ? 0 : item.food > 0.0f ? 1 : !item.block.empty() ? 2 : 3; };
		std::stable_sort(merged.begin(), merged.end(), [&](const Stack& a, const Stack& b){
			if(a.Empty() || b.Empty()) return !a.Empty() && b.Empty();
			return std::tuple(group(a), a.item, -a.count, a.wear) < std::tuple(group(b), b.item, -b.count, b.wear);
		});
		std::size_t next = 0;
		for(std::size_t n = 0; n < slots.size() && next < merged.size(); ++n) if(free(n)) slots[n] = merged[next++];
	}
	std::map<ItemId, int> Have() const {
		std::map<ItemId, int> have;
		const auto count = [&](const Slots& slots){ for(const Stack& stack : slots) if(!stack.Empty()) have[stack.item] += stack.count; };
		count(bag);
		count(m_grid);
		for(const Slots* chest : const_cast<Screen*>(this)->Near(false)) count(*chest);
		return have;
	}
	// 材料の割り当て。選べる物の少ないマスから決め、詰まったら戻る。
	bool Assign(const Recipe& recipe, std::map<ItemId, int> have, std::vector<ItemId>& chosen) const {
		std::vector<std::size_t> order;
		for(std::size_t n = 0; n < recipe.cells.size(); ++n) if(!recipe.cells[n].any.empty()) order.push_back(n);
		std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b){ return recipe.cells[a].any.size() < recipe.cells[b].any.size(); });
		chosen.assign(recipe.cells.size(), 0);
		const auto place = [&](auto&& self, std::size_t n) -> bool {
			if(n == order.size()) return true;
			// たくさん持っている物から。
			std::vector<ItemId> options;
			for(const ItemId item : recipe.cells[order[n]].any) if(const auto at = have.find(item); at != have.end() && at->second > 0) options.push_back(item);
			std::stable_sort(options.begin(), options.end(), [&](ItemId a, ItemId b){ return have[a] > have[b]; });
			for(const ItemId item : options){
				--have[item];
				chosen[order[n]] = item;
				if(self(self, n + 1)) return true;
				++have[item];
			}
			return false;
		};
		return place(place, 0);
	}
	int Times(const Recipe& recipe, std::map<ItemId, int> have) const {
		int times = 0;
		std::vector<ItemId> chosen;
		while(times < 64 && Assign(recipe, have, chosen)){ for(const ItemId item : chosen) if(item) --have[item]; ++times; }
		return times;
	}

	const ItemRules* m_rules;
	Slots m_grid;
	Kind m_kind = Kind::Closed;
	Furnace* m_furnace = nullptr;
	Slots* m_chest = nullptr;
	Slots* m_table = nullptr;
};

} // namespace craft
