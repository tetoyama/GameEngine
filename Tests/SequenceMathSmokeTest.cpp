// タイムラインの時間と値の計算 (Scene/System/Animation/SequenceMath.h) の単体テスト。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Scene/System/Animation/SequenceMath.h"

using namespace sequence;

namespace {
bool Near(float a, float b){ return std::fabs(a - b) < 1.0e-4f; }

struct Player {
	Clock clock{ .playing = true };
	std::vector<float> events;
	std::vector<size_t> heard;
	void Step(float dt, float length, Wrap wrap){ Advance(clock, dt, length, wrap, events, [this](size_t i){ heard.push_back(i); }); }
};
}

int main(){
	const std::vector<Key> keys = { { 1.0f, { 0, 10 }, Ease::Linear }, { 3.0f, { 4, 20 }, Ease::Hold }, { 4.0f, { 8, 0 }, Ease::Linear } };
	assert(Near(Evaluate(keys, 0.0f)[1], 10) && Near(Evaluate(keys, 2.0f)[0], 2) && Near(Evaluate(keys, 2.0f)[1], 15));
	assert(Near(Evaluate(keys, 3.9f)[0], 4) && Near(Evaluate(keys, 4.0f)[0], 8) && Near(Evaluate(keys, 99.0f)[0], 8));
	assert(Evaluate({}, 1.0f)[0] == 0.0f);

	for(int ease = 0; ease < 9; ++ease){
		assert(Near(ApplyEase(static_cast<Ease>(ease), 0.0f), 0) && Near(ApplyEase(static_cast<Ease>(ease), 1.0f), 1));
	}
	// Smooth は Key を必ず通り、前後で速さがつながる。間隔が違っても同じ。直線上の点なら直線のまま。
	const std::vector<Key> path = { { 0, { 0, 0 }, Ease::Smooth }, { 1, { 2, 1 }, Ease::Smooth }, { 4, { 3, 5 }, Ease::Smooth }, { 5, { 0, 6 }, Ease::Smooth } };
	for(const Key& key : path) assert(Near(Evaluate(path, key.time)[0], key.value[0]));
	const float before = (Evaluate(path, 1.0f)[0] - Evaluate(path, 0.99f)[0]) / 0.01f, after = (Evaluate(path, 1.01f)[0] - Evaluate(path, 1.0f)[0]) / 0.01f;
	assert(std::fabs(before - after) < 0.1f);
	const std::vector<Key> line = { { 0, { 0 }, Ease::Smooth }, { 1, { 1 }, Ease::Smooth }, { 4, { 4 }, Ease::Smooth }, { 5, { 5 }, Ease::Smooth } };
	for(float t = 0; t < 5; t += 0.1f) assert(Near(Evaluate(line, t)[0], t));

	// Curve: 傾きのとおりに出入りする。Smooth から作れば形は同じで、間に Key を足しても変わらない。
	const std::vector<Key> bend = { { 0, { 0 }, Ease::Curve, {}, { 3 } }, { 2, { 1 }, Ease::Linear, { -1 } }, { 3, { 1 } } };
	assert(std::fabs(Evaluate(bend, 0.001f)[0] - 0.003f) < 1.0e-4f && std::fabs(Evaluate(bend, 1.999f)[0] - 1.001f) < 1.0e-4f);
	std::vector<Key> curve = path;
	for(size_t i = curve.size(); i-- > 0;) MakeCurve(curve, i);
	for(float t = 0; t < 5; t += 0.05f) assert(Near(Evaluate(curve, t)[0], Evaluate(path, t)[0]) && Near(Evaluate(curve, t)[1], Evaluate(path, t)[1]));
	assert(InsertKey(curve, 2.3f) == 2 && curve.size() == 5 && InsertKey(curve, 2.301f) == 2 && curve.size() == 5);
	for(float t = 0; t < 5; t += 0.05f) assert(Near(Evaluate(curve, t)[0], Evaluate(path, t)[0]));
	for(const Ease ease : { Ease::Linear, Ease::EaseIn, Ease::EaseOut, Ease::EaseInOut, Ease::Overshoot }){
		std::vector<Key> keys = { { 1, { 2 }, ease }, { 4, { -3 } } };
		const std::vector<Key> original = keys;
		MakeCurve(keys, 0);
		for(float t = 1; t < 4; t += 0.1f) assert(Near(Evaluate(keys, t)[0], Evaluate(original, t)[0]));
	}
	std::vector<Key> none;
	assert(InsertKey(none, 1.0f) == 0 && none.size() == 1);
	// まとめて動かしても順番は変わらない。
	assert(Near(ClampMove(path, { false, true, true, false }, 9.0f), 0.99f) && Near(ClampMove(path, { false, true, true, false }, -9.0f), -0.99f));
	assert(Near(ClampMove(path, { true, true, true, true }, -9.0f), 0.0f) && Near(ClampMove(path, { true, true, true, true }, 9.0f), 9.0f));

	// Once: 端で止まり、時刻 0 と終わりの合図も 1 度ずつ出る。
	Player once;
	once.events = { 0.0f, 0.5f, 1.0f };
	for(int i = 0; i < 20; ++i) once.Step(0.1f, 1.0f, Wrap::Once);
	assert(!once.clock.playing && Near(once.clock.time, 1.0f) && once.heard == (std::vector<size_t>{ 0, 1, 2 }));
	// 逆再生では合図を出さず、0 で止まる。次に前へ進めばまた出る。
	once.clock.direction = -1.0f;
	once.clock.playing = true;
	for(int i = 0; i < 20; ++i) once.Step(0.1f, 1.0f, Wrap::Once);
	assert(!once.clock.playing && once.clock.time == 0.0f && once.heard.size() == 3);
	once.clock.direction = 1.0f;
	once.clock.playing = true;
	for(int i = 0; i < 20; ++i) once.Step(0.1f, 1.0f, Wrap::Once);
	assert(once.heard.size() == 6);

	// Loop: 端数を持ち越し、合図は 1 周に 1 度。
	Player loop;
	loop.events = { 0.0f, 0.25f };
	for(int i = 0; i < 35; ++i) loop.Step(0.1f, 1.0f, Wrap::Loop);
	assert(loop.clock.playing && std::fabs(loop.clock.time - 0.5f) < 1.0e-3f && loop.heard.size() == 8);

	Player swing;
	swing.events = { 0.5f };
	swing.Step(1.25f, 1.0f, Wrap::PingPong);
	assert(Near(swing.clock.time, 0.75f) && swing.clock.direction < 0 && swing.heard.size() == 1);
	swing.Step(1.0f, 1.0f, Wrap::PingPong);
	assert(Near(swing.clock.time, 0.25f) && swing.clock.direction > 0 && swing.heard.size() == 1);

	// 長さ 0 と、周期よりずっと大きい dt でも終わる。
	Player empty;
	empty.events = { 0.0f };
	empty.Step(0.1f, 0.0f, Wrap::Loop);
	assert(!empty.clock.playing && empty.heard.size() == 1);
	Player tiny;
	tiny.Step(1000.0f, 0.001f, Wrap::Loop);
	assert(tiny.clock.playing && tiny.clock.time >= 0.0f && tiny.clock.time <= 0.001f);
	std::puts("SequenceMathSmokeTest passed");
	return 0;
}
