// Shardfall core smoke test (ISSUE-049): rules, DAS / ARR, rotation and wall kicks, line clears and
// scoring, lock delay, gravity, 7-bag, the session state machine with the autopilot, and the CPU debris.
// The core is standard-library only, so this builds alone:
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test ShardfallRulesSmokeTest

#include "Game/DemoGames/Shardfall/ShardfallDebris.h"
#include "Game/DemoGames/Shardfall/ShardfallPlanner.h"
#include "Game/DemoGames/Shardfall/ShardfallRules.h"
#include "Game/DemoGames/Shardfall/ShardfallSession.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <vector>

using namespace DemoGames::Shardfall;

namespace {

constexpr float kDt = 1.0f / 60.0f;

StepEvents Idle(Rules& rules) { return rules.Step(kDt, StepInput{}); }

StepEvents Press(Rules& rules, StepInput in) { return rules.Step(kDt, in); }

// One tap (press for a step, then release for a step).
void Tap(Rules& rules, int dir) {
	StepInput in;
	if(dir < 0) { in.leftHeld = true; in.leftPressed = true; }
	else { in.rightHeld = true; in.rightPressed = true; }
	Press(rules, in);
	Idle(rules);
}

int MinX(const ActivePiece& p) {
	int m = 99;
	for(const Cell& c : p.Cells()) m = std::min(m, c.x);
	return m;
}
int MaxX(const ActivePiece& p) {
	int m = -99;
	for(const Cell& c : p.Cells()) m = std::max(m, c.x);
	return m;
}

// Fresh rules with an empty board and the given active piece.
Rules Fresh(Piece kind, int level = 1) {
	Rules rules;
	rules.Reset(1234u, level);
	Idle(rules); // spawns the first queued piece
	assert(rules.HasActive());
	rules.DebugClearBoard();
	const bool ok = rules.DebugSetActive(kind);
	assert(ok);
	(void)ok;
	return rules;
}

void TestShapes() {
	for(int p = 0; p < kPieceKinds; ++p) {
		const Piece kind = static_cast<Piece>(p);
		for(int r = 0; r < 4; ++r) {
			const auto& cells = Shapes::Get().Box(kind, r);
			std::set<int> unique;
			for(const Cell& c : cells) {
				assert(c.x >= 0 && c.y >= 0 && c.x < Shapes::BoxSize(kind) && c.y < Shapes::BoxSize(kind));
				unique.insert(c.x * 10 + c.y);
			}
			assert(unique.size() == 4);
		}
		// O never changes; four turns of anything come back to the spawn state (same table entry)
		if(kind == Piece::O) {
			for(int r = 1; r < 4; ++r) {
				for(int i = 0; i < 4; ++i) {
					assert(Shapes::Get().Box(kind, r)[static_cast<size_t>(i)].x == Shapes::Get().Box(kind, 0)[static_cast<size_t>(i)].x);
					assert(Shapes::Get().Box(kind, r)[static_cast<size_t>(i)].y == Shapes::Get().Box(kind, 0)[static_cast<size_t>(i)].y);
				}
			}
		}
	}
	// T pointing up at spawn: the single top cell is in the middle
	const auto& t = Shapes::Get().Box(Piece::T, 0);
	assert(t[0].x == 1 && t[0].y == 0);
}

void TestBagAndDeterminism() {
	Rules a, b;
	a.Reset(99u);
	b.Reset(99u);
	for(int i = 0; i < kPreview; ++i) assert(a.Next(i) == b.Next(i));

	// 21 pieces = 3 full bags: every group of 7 is a permutation of the 7 shapes
	Rules rules;
	rules.Reset(4242u);
	std::vector<Piece> seen;
	for(int guard = 0; guard < 4000 && seen.size() < 21; ++guard) {
		const StepEvents ev = Idle(rules);
		if(ev.spawned) {
			seen.push_back(rules.Active().kind);
			rules.DebugClearBoard();
			StepInput drop;
			drop.hardDropPressed = true;
			Press(rules, drop);
		}
	}
	assert(seen.size() == 21);
	for(int bag = 0; bag < 3; ++bag) {
		std::set<int> kinds;
		for(int i = 0; i < 7; ++i) kinds.insert(static_cast<int>(seen[static_cast<size_t>(bag * 7 + i)]));
		assert(kinds.size() == 7);
	}
}

void TestDasAndArr() {
	Rules rules = Fresh(Piece::T);
	assert(rules.Active().x == 3 && MinX(rules.Active()) == 3);
	StepInput hold;
	hold.rightHeld = true;
	hold.rightPressed = true;
	Press(rules, hold); // the tap moves one cell at once
	assert(MinX(rules.Active()) == 4);
	hold.rightPressed = false;
	for(int i = 0; i < 5; ++i) Press(rules, hold); // 0.1 s < DAS: no auto-shift yet
	assert(MinX(rules.Active()) == 4);
	for(int i = 0; i < 40; ++i) Press(rules, hold); // past DAS, ARR slides to the wall
	assert(MaxX(rules.Active()) == kWidth - 1);

	// a tap to the left from the wall moves exactly one cell
	Tap(rules, -1);
	assert(MaxX(rules.Active()) == kWidth - 2);
}

void TestRotationAndKicks() {
	// T rotates in open space without a kick
	{
		Rules rules = Fresh(Piece::T);
		StepInput cw;
		cw.rotateCwPressed = true;
		const StepEvents ev = Press(rules, cw);
		assert(ev.rotated && ev.kickIndex == 0 && rules.Active().rotation == 1);
		Idle(rules);
		StepInput ccw;
		ccw.rotateCcwPressed = true;
		const StepEvents back = Press(rules, ccw);
		assert(back.rotated && rules.Active().rotation == 0);
	}
	// vertical I against the left wall needs a kick to turn flat
	{
		Rules rules = Fresh(Piece::I);
		StepInput cw;
		cw.rotateCwPressed = true;
		Press(rules, cw);
		Idle(rules);
		assert(rules.Active().rotation == 1);
		for(int i = 0; i < 8; ++i) Tap(rules, -1);
		assert(MinX(rules.Active()) == 0 && MaxX(rules.Active()) == 0);
		const StepEvents ev = Press(rules, cw);
		assert(ev.rotated && ev.kickIndex > 0);
		assert(rules.Active().rotation == 2);
		assert(MinX(rules.Active()) >= 0 && MaxX(rules.Active()) <= kWidth - 1);
	}
	// O does not rotate (and never kicks)
	{
		Rules rules = Fresh(Piece::O);
		const int x = rules.Active().x;
		StepInput cw;
		cw.rotateCwPressed = true;
		Press(rules, cw);
		assert(rules.Active().x == x);
	}
}

void TestQuadClearAndScore() {
	Rules rules = Fresh(Piece::I);
	for(int y = 0; y < 4; ++y) for(int x = 0; x < kWidth - 1; ++x) rules.DebugSetCell(x, y, Piece::O);
	StepInput cw;
	cw.rotateCwPressed = true;
	Press(rules, cw);
	Idle(rules);
	for(int i = 0; i < 6; ++i) Tap(rules, +1); // to the right wall
	assert(MinX(rules.Active()) == kWidth - 1);
	const int before = rules.Score();
	StepInput drop;
	drop.hardDropPressed = true;
	const StepEvents ev = Press(rules, drop);
	assert(ev.hardDropped && ev.locked);
	assert(ev.linesCleared == 4);
	assert(ev.hardDropRows > 10);
	assert(ev.scoreGained == 800);
	assert(rules.Score() - before == 800 + 2 * ev.hardDropRows);
	assert(rules.Lines() == 4);
	assert(static_cast<int>(ev.clearedCells.size()) == 4 * kWidth);
	for(int y = 0; y < kHeight; ++y) for(int x = 0; x < kWidth; ++x) assert(rules.At(x, y) == Piece::None);
}

void TestSingleAtLevelAndCollapse() {
	Rules rules = Fresh(Piece::O, 3);
	// row 0 full except columns 4 and 5, one marker block on row 1 that must fall to row 0
	for(int x = 0; x < kWidth; ++x) if(x != 4 && x != 5) rules.DebugSetCell(x, 0, Piece::J);
	rules.DebugSetCell(0, 1, Piece::Z);
	// O spawns at box x 3 -> cells x 4..5
	assert(MinX(rules.Active()) == 4 && MaxX(rules.Active()) == 5);
	StepInput drop;
	drop.hardDropPressed = true;
	const StepEvents ev = Press(rules, drop);
	assert(ev.linesCleared == 1);
	assert(ev.scoreGained == 100 * 3);
	assert(rules.At(0, 0) == Piece::Z);  // the marker came down one row
	assert(rules.At(4, 0) == Piece::O && rules.At(5, 0) == Piece::O); // upper half of the O stays
	assert(ev.rowSource[0] == 1);
}

void TestGravityAndLockDelay() {
	Rules rules = Fresh(Piece::T);
	const int y0 = rules.Active().y;
	for(int i = 0; i < 61; ++i) Idle(rules); // level 1: one row per second
	assert(rules.Active().y == y0 - 1);

	// soft drop is 20x faster and scores a point per row
	StepInput soft;
	soft.softDropHeld = true;
	const int score = rules.Score();
	for(int i = 0; i < 6; ++i) Press(rules, soft);
	assert(rules.Active().y < y0 - 1);
	assert(rules.Score() > score);

	// on the ground the piece locks after 0.5 s without input
	Rules ground = Fresh(Piece::T);
	StepInput drop;
	drop.softDropHeld = true;
	int guard = 0;
	while(!ground.OnGround() && guard++ < 600) Press(ground, drop);
	assert(ground.OnGround());
	int steps = 0;
	bool locked = false;
	while(!locked && steps < 120) {
		locked = Idle(ground).locked;
		++steps;
	}
	assert(locked);
	assert(steps >= 29 && steps <= 32);
}

void TestHold() {
	Rules rules = Fresh(Piece::S);
	const Piece next = rules.Next(0);
	StepInput hold;
	hold.holdPressed = true;
	const StepEvents ev = Press(rules, hold);
	assert(ev.held && rules.Hold() == Piece::S && rules.Active().kind == next);
	// only once per piece
	Idle(rules);
	const StepEvents again = Press(rules, hold);
	assert(!again.held && rules.Active().kind == next);
}

void TestSessionAutopilot() {
	Session session;
	SessionConfig config;
	config.autopilot = true;
	config.goalLines = 20;
	config.seed = 777u;
	session.Configure(config);
	assert(session.Is(Phase::Title));
	int beats = 0;
	bool go = false, ended = false, cleared = false;
	int clears = 0;
	int steps = 0;
	for(; steps < 60 * 300 && !ended; ++steps) {
		const SessionEvents ev = session.Step(kDt, SessionInput{});
		if(ev.countdownBeat >= 1) ++beats;
		if(ev.go) go = true;
		if(ev.stepped && ev.step.linesCleared > 0) ++clears;
		if(ev.ended) { ended = true; cleared = ev.cleared; }
	}
	assert(beats == 3 && go);
	assert(ended && cleared);
	assert(session.Is(Phase::Result));
	assert(session.GetRules().Lines() >= 20);
	assert(clears > 0 && !session.GetRules().GameOver());
	std::printf("autopilot: %d lines, score %d, %d pieces, %.1f s (%d steps)\n", session.GetRules().Lines(),
		session.GetRules().Score(), session.GetRules().Pieces(), session.GetRules().Time(), steps);

	// retry starts a new round with a different seed
	SessionInput retry;
	retry.retry = true;
	for(int i = 0; i < 70; ++i) session.Step(kDt, retry);
	assert(session.Is(Phase::Countdown) && session.Round() == 1);
}

void TestDebris() {
	DebrisField field;
	field.Resize(4);
	field.Seed(5u);
	const int index = field.Spawn(Vec3f{0.0f, 10.0f, 0.0f}, 8.0f, Piece::T, 4);
	assert(index == 0);
	const Shard& s = field.At(0);
	assert(s.velocity.x > 0.0f && s.velocity.y > 0.0f && s.velocity.z < 0.0f); // right side flies right, up, toward the camera
	bool expired = false;
	float lowest = 1e9f;
	for(int i = 0; i < 60 * 4; ++i) {
		field.Step(kDt, true);
		if(field.At(0).life > 0.0f) lowest = std::min(lowest, field.At(0).position.y);
		if(field.At(0).expired) expired = true;
	}
	assert(lowest >= field.floorY + DebrisField::kHalfSize - 1e-4f); // never sinks through the stage
	assert(expired && field.At(0).life <= 0.0f);
	// pool wraps round robin
	for(int i = 0; i < 5; ++i) field.Spawn(Vec3f{}, 1.0f, Piece::I, 1);
	assert(field.At(0).life > 0.0f && field.At(0).velocity.x < 0.0f); // left side flies left
}

} // namespace

int main() {
	TestShapes();
	TestBagAndDeterminism();
	TestDasAndArr();
	TestRotationAndKicks();
	TestQuadClearAndScore();
	TestSingleAtLevelAndCollapse();
	TestGravityAndLockDelay();
	TestHold();
	TestSessionAutopilot();
	TestDebris();
	std::printf("Shardfall core smoke tests passed\n");
	return 0;
}
