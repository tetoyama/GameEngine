// 持ち物の並びと、その動かし方。画面は「どのマスを、どう押したか」だけをここへ渡す。
#pragma once

#include <span>

#include "Items.h"

namespace craft {

using Slots = std::vector<Stack>;
enum class Press { All, Half };                  // 左 = 全部、右 = 半分 / 1 つ

// into へ入るだけ入れ、入らなかった数を返す。先に同じ物のあるマス、次に空いているマス。
inline int Add(const ItemRules& rules, std::span<Stack> into, Stack& stack){
	const int limit = rules.StackSize(stack);
	for(const bool empty : {false, true}) for(Stack& slot : into){
		if(stack.Empty()) return 0;
		if(slot.Empty() != empty || (!empty && !slot.Same(stack))) continue;
		const int room = limit - (empty ? 0 : slot.count), moved = (std::min)(room, stack.count);
		if(moved <= 0) continue;
		if(empty) slot = {stack.item, 0, stack.wear};
		slot.count += moved;
		stack.count -= moved;
	}
	if(stack.count <= 0) stack = {};
	return stack.count;
}

inline int Count(std::span<const Stack> slots, ItemId item){
	int count = 0;
	for(const Stack& slot : slots) if(slot.item == item) count += slot.count;
	return count;
}

inline bool Take(std::span<Stack> slots, ItemId item, int count){
	if(Count(slots, item) < count) return false;
	for(Stack& slot : slots) if(slot.item == item && count > 0){
		const int taken = (std::min)(slot.count, count);
		count -= taken;
		if((slot.count -= taken) <= 0) slot = {};
	}
	return true;
}

// カーソルに持った物とマスの間で動かす。
inline void Click(const ItemRules& rules, Stack& slot, Stack& cursor, Press press){
	if(cursor.Empty()){
		if(slot.Empty()) return;
		const int taken = press == Press::All ? slot.count : (slot.count + 1) / 2;
		cursor = {slot.item, taken, slot.wear};
		if((slot.count -= taken) <= 0) slot = {};
		return;
	}
	if(!slot.Empty() && !slot.Same(cursor)){ if(press == Press::All) std::swap(slot, cursor); return; }
	const int room = rules.StackSize(cursor) - (slot.Empty() ? 0 : slot.count), moved = (std::min)(press == Press::All ? cursor.count : 1, room);
	if(moved <= 0) return;
	slot = {cursor.item, (slot.Empty() ? 0 : slot.count) + moved, cursor.wear};
	if((cursor.count -= moved) <= 0) cursor = {};
}

// 道具を 1 回使う。壊れたら true。
inline bool Wear(const ItemRules& rules, Stack& stack, int times = 1){
	const int uses = rules.Of(stack.item).uses;
	if(stack.Empty() || uses <= 0) return false;
	stack.wear += times;
	if(stack.wear < uses) return false;
	stack = {};
	return true;
}

// 並べた材料を 1 つずつ使う。
inline void Consume(Slots& grid){ for(Stack& slot : grid) if(!slot.Empty() && --slot.count <= 0) slot = {}; }

// ---- セーブ。番号は決まりを直すと変わるので、名前で覚える。空いたマスは [] になる。
inline YAML::Node Encode(const ItemRules& rules, std::span<const Stack> slots){
	YAML::Node list(YAML::NodeType::Sequence);
	list.SetStyle(YAML::EmitterStyle::Flow);
	for(const Stack& slot : slots){
		YAML::Node one(YAML::NodeType::Sequence);
		if(!slot.Empty()){
			one.push_back(rules.Of(slot.item).name);
			one.push_back(slot.count);
			if(slot.wear) one.push_back(slot.wear);
		}
		list.push_back(one);
	}
	return list;
}
// 無くなったアイテムのマスは空く。
inline void Decode(const ItemRules& rules, const YAML::Node& list, std::span<Stack> slots){
	for(std::size_t n = 0; n < slots.size(); ++n){
		slots[n] = {};
		if(!list || !list.IsSequence() || n >= list.size() || !list[n].IsSequence() || list[n].size() < 2) continue;
		const ItemId item = rules.Find(list[n][0].as<std::string>(std::string{}));
		const int count = list[n][1].as<int>(0);
		if(item && count > 0) slots[n] = {item, (std::min)(count, rules.Of(item).stack), list[n].size() > 2 ? list[n][2].as<int>(0) : 0};
	}
}

} // namespace craft
