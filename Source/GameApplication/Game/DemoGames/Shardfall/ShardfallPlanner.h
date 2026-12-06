#pragma once

// SHARDFALL autopilot: picks a placement for the current piece (optionally through hold) by trying every
// rotation / column on a copy of the rules and scoring the resulting board, then turns the plan into the
// same per-step inputs a player would press (rotate, tap left / right, hard drop).

#include "Game/DemoGames/Shardfall/ShardfallRules.h"

namespace DemoGames::Shardfall {

struct Plan {
	bool valid = false;
	bool useHold = false;
	int rotation = 0;
	int x = 3;
	float score = -1e30f;
};

class Planner {
public:
	static float Evaluate(const Rules& board, int lines) {
		int aggregate = 0, holes = 0, bumpiness = 0, maxHeight = 0, wells = 0;
		board.Features(aggregate, holes, bumpiness, maxHeight, wells);
		float score = -0.51f * aggregate + 0.76f * lines - 0.36f * holes - 0.18f * bumpiness;
		score -= 0.25f * wells;
		if(lines == 4) score += 2.5f;                      // prefer quads when the stack allows it
		if(maxHeight > 12) score -= (maxHeight - 12) * 1.5f; // stay away from the top
		return score;
	}

	static Plan Best(const Rules& rules, Piece kind) {
		Plan best;
		if(kind == Piece::None) return best;
		const int rotations = kind == Piece::O ? 1 : (kind == Piece::I || kind == Piece::S || kind == Piece::Z) ? 2 : 4;
		for(int r = 0; r < rotations; ++r) {
			for(int x = -2; x < kWidth; ++x) {
				Rules copy = rules;
				std::vector<int> cleared;
				if(!copy.Place(kind, r, x, &cleared)) continue;
				const float score = Evaluate(copy, static_cast<int>(cleared.size()));
				if(score > best.score) {
					best.valid = true;
					best.rotation = r;
					best.x = x;
					best.score = score;
				}
			}
		}
		return best;
	}

	// Plan for the active piece; also considers swapping with hold (or the next piece if hold is empty).
	static Plan Choose(const Rules& rules, bool stashFirst) {
		const ActivePiece& active = rules.Active();
		Plan plan = Best(rules, active.kind);
		if(rules.HoldUsed()) return plan;
		const Piece other = rules.Hold() != Piece::None ? rules.Hold() : rules.Next(0);
		if(stashFirst && rules.Hold() == Piece::None) {
			Plan hold = Best(rules, other);
			hold.useHold = true;
			return hold;
		}
		Plan alternative = Best(rules, other);
		if(alternative.valid && alternative.score > plan.score + 0.75f) {
			alternative.useHold = true;
			return alternative;
		}
		return plan;
	}
};

// Turns a plan into step inputs. One action every `period` steps, with a release step between taps.
class AutoDriver {
public:
	int period = 3;
	int thinkSteps = 6;

	void Reset() { m_pieceKey = -1; m_wait = 0; m_release = false; m_stuck = 0; m_plan = {}; }

	StepInput Next(const Rules& rules, bool stashFirst) {
		StepInput in;
		if(!rules.HasActive() || rules.GameOver()) { m_release = false; return in; }
		const int key = rules.Pieces() * 2 + (rules.HoldUsed() ? 1 : 0);
		if(key != m_pieceKey) {
			m_pieceKey = key;
			m_plan = Planner::Choose(rules, stashFirst);
			m_wait = thinkSteps;
			m_release = false;
			m_stuck = 0;
		}
		if(m_wait > 0) { --m_wait; return in; }
		if(m_release) { m_release = false; m_wait = period - 1; return in; }

		const ActivePiece& p = rules.Active();
		if(m_plan.useHold && !rules.HoldUsed()) {
			in.holdPressed = true;
			m_release = true;
			return in;
		}
		if(!m_plan.valid) { in.hardDropPressed = true; return in; }
		if(p.rotation != m_plan.rotation) {
			const int diff = (m_plan.rotation - p.rotation + 4) & 3;
			if(diff == 3) in.rotateCcwPressed = true; else in.rotateCwPressed = true;
			m_release = true;
			if(++m_stuck > 8) { m_plan.rotation = p.rotation; }
			return in;
		}
		if(p.x != m_plan.x) {
			if(p.x > m_plan.x) { in.leftHeld = true; in.leftPressed = true; }
			else { in.rightHeld = true; in.rightPressed = true; }
			m_release = true;
			if(++m_stuck > 24) { m_plan.x = p.x; }
			return in;
		}
		in.hardDropPressed = true;
		m_release = true;
		return in;
	}

private:
	int m_pieceKey = -1;
	int m_wait = 0;
	bool m_release = false;
	int m_stuck = 0;
	Plan m_plan;
};

} // namespace DemoGames::Shardfall
