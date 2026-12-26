// 体力・空腹・息、かまど、1 日の時間。どれも秒で進み、Engine に依存しない。
#pragma once

#include "Inventory.h"

namespace craft {

struct Life {
	static constexpr float kFull = 20.0f, kAir = 12.0f;
	float health = kFull, hunger = kFull, saturation = 5.0f, tired = 0.0f, air = kAir;
	float sinceHurt = 10.0f, heal = 0.0f, starve = 0.0f, drown = 0.0f;

	bool Dead() const noexcept { return health <= 0.0f; }
	// 続けて受けた分は、強い方の差だけ通す (0.5 秒)。
	float Hurt(float amount){
		if(amount <= 0.0f || Dead()) return 0.0f;
		const float passed = sinceHurt < 0.5f ? (std::max)(amount - lastHurt, 0.0f) : amount;
		if(passed <= 0.0f) return 0.0f;
		if(sinceHurt >= 0.5f) sinceHurt = 0.0f;
		lastHurt = amount;
		health = (std::max)(health - passed, 0.0f);
		tired += 0.1f;
		return passed;
	}
	// 落ちた高さ (m)。3 m までは痛くない。
	float Fall(float metres, float share = 1.0f){ return Hurt(std::floor(metres - 3.0f + 0.01f) * share); }
	bool Hungry() const noexcept { return hunger < kFull; }
	void Eat(const Item& item){
		hunger = (std::min)(hunger + item.food, kFull);
		saturation = (std::min)(saturation + item.saturation, hunger);
	}
	struct Doing { float walked = 0.0f, ran = 0.0f; int jumps = 0; bool underWater = false; float breath = 1.0f, heal = 1.0f; };     // 前の Tick から
	void Tick(float dt, const Doing& doing){
		if(Dead()) return;
		sinceHurt += dt;
		tired += doing.walked * 0.01f + doing.ran * 0.1f + static_cast<float>(doing.jumps) * 0.05f;
		while(tired >= 4.0f){
			tired -= 4.0f;
			if(saturation > 0.0f) saturation = (std::max)(saturation - 1.0f, 0.0f);
			else hunger = (std::max)(hunger - 1.0f, 0.0f);
		}
		// 満腹に近いほど早く治り、その分おなかが減る。
		heal = health < kFull && hunger >= 18.0f ? heal + dt * doing.heal : 0.0f;
		if(heal >= (hunger >= kFull && saturation > 0.0f ? 0.5f : 4.0f)){ heal = 0.0f; health = (std::min)(health + 1.0f, kFull); tired += 6.0f; }
		starve = hunger <= 0.0f && health > 1.0f ? starve + dt : 0.0f;
		if(starve >= 4.0f){ starve = 0.0f; health = (std::max)(health - 1.0f, 1.0f); }
		air = doing.underWater ? (std::max)(air - dt / (std::max)(doing.breath, 0.1f), 0.0f) : (std::min)(air + dt * 4.0f, kAir);
		drown = air <= 0.0f ? drown + dt : 0.0f;
		if(drown >= 1.0f){ drown = 0.0f; Hurt(2.0f); }
	}
	float lastHurt = 0.0f;
};

struct Furnace {
	Stack input, fuel, output;
	float burn = 0.0f, burnFull = 0.0f, progress = 0.0f;      // 燃え残りの秒、今の燃料の全体、焼けた秒
	bool Burning() const noexcept { return burn > 0.0f; }
	float Seconds(const ItemRules& rules) const { const Smelting* smelt = rules.Smelt(input.item); return smelt ? smelt->seconds : 0.0f; }
	// 長い dt (離れていた間) も、燃料と材料の切れ目で区切って正しく進める。
	void Tick(const ItemRules& rules, float dt){
		for(int guard = 0; dt > 0.0f && guard < 100000; ++guard){
			const Smelting* smelt = input.Empty() ? nullptr : rules.Smelt(input.item);
			const bool room = smelt && (output.Empty() || (output.item == smelt->result.item && output.count + smelt->result.count <= rules.StackSize(output)));
			if(burn <= 0.0f && room && !fuel.Empty() && rules.Of(fuel.item).fuel > 0.0f){
				burn = burnFull = rules.Of(fuel.item).fuel;
				if(--fuel.count <= 0) fuel = {};
			}
			if(burn <= 0.0f){ progress = (std::max)(progress - dt * 2.0f, 0.0f); return; }
			if(!room){ progress = 0.0f; burn = (std::max)(burn - dt, 0.0f); return; }
			const float step = (std::min)({dt, burn, smelt->seconds - progress});
			dt -= step;
			burn -= step;
			progress += step;
			if(burn < 0.001f) burn = 0.0f;
			if(progress < smelt->seconds - 0.01f) continue;
			progress = 0.0f;
			output = {smelt->result.item, (output.Empty() ? 0 : output.count) + smelt->result.count};
			if(--input.count <= 0) input = {};
		}
	}
};

// 1 日の時刻。0 = 日の出、0.25 = 正午、0.5 = 日の入り、0.75 = 真夜中。
struct Clock {
	float length = 1200.0f;                 // 1 日の秒数
	double days = 0.08;
	float Time() const { return static_cast<float>(days - std::floor(days)); }
	int Day() const { return static_cast<int>(std::floor(days)) + 1; }
	void Tick(float dt){ days += static_cast<double>(dt) / static_cast<double>((std::max)(length, 1.0f)); }
	bool Night() const { return Time() > 0.53f && Time() < 0.97f; }
	void SkipToMorning(){ days = std::floor(days) + 1.02; }
};

} // namespace craft
