#pragma once

// SHARDFALL session: the game state machine (Title -> Countdown -> Playing -> Result) on top of the rules,
// with the autopilot and the round statistics. Standard library only, like ShardfallRules.h, so the
// same core runs in the editor, the native Player and the web Player; the engine component only maps
// keys to SessionInput and presents SessionEvents.

#include "Game/DemoGames/Shardfall/ShardfallPlanner.h"
#include "Game/DemoGames/Shardfall/ShardfallRules.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace DemoGames::Shardfall {

enum class Phase : uint8_t { Title, Countdown, Playing, Result };

struct SessionInput {
	bool start = false;   // Enter / Space on the title screen
	bool retry = false;   // R / Enter on the result screen
	StepInput play;       // ignored while the autopilot plays
};

struct SessionEvents {
	bool countdownBegan = false;
	int countdownBeat = -1;  // 3, 2, 1 when that beat starts
	bool go = false;
	bool stepped = false;    // `step` holds a rules step
	StepEvents step;
	bool ended = false;
	bool cleared = false;    // ended by reaching the goal (false = top out)
};

struct SessionConfig {
	bool autopilot = false;
	int goalLines = 150;      // 0 = endless
	int startLevel = 1;
	uint32_t seed = 20491u;
	float titleAutoStart = 0.5f; // autopilot leaves the title after this long
	// true: the game asks NextAutopilotInput() and passes the result back through `in.play`
	// (through the engine's input actions); Step() then does not query the driver itself.
	bool autopilotViaInput = false;
	float countdownSeconds = 3.0f;
};

struct SessionStats {
	int bestCombo = 0;   // combo counter (0 = no back-to-back clears); shown +1
	int quads = 0;
	int tSpins = 0;
	int singles = 0, doubles = 0, triples = 0;
};

class Session {
public:
	void Configure(const SessionConfig& config) {
		m_config = config;
		m_round = 0;
		m_rules.Reset(config.seed, config.startLevel);
		Enter(Phase::Title);
	}

	SessionEvents Step(float dt, const SessionInput& in) {
		SessionEvents ev;
		m_phaseTime += dt;
		switch(m_phase) {
		case Phase::Title:
			if((m_config.autopilot && m_phaseTime > m_config.titleAutoStart) || in.start) BeginRound(ev);
			break;
		case Phase::Countdown: {
			const int beat = (std::max)(0, static_cast<int>(std::ceil(m_config.countdownSeconds - m_phaseTime)));
			if(beat != m_lastBeat) {
				m_lastBeat = beat;
				if(beat >= 1) ev.countdownBeat = beat;
			}
			if(m_phaseTime >= m_config.countdownSeconds) {
				Enter(Phase::Playing);
				ev.go = true;
			}
			break;
		}
		case Phase::Playing: {
			const StepInput input = m_config.autopilot && !m_config.autopilotViaInput ? m_driver.Next(m_rules, true) : in.play;
			ev.step = m_rules.Step(dt, input);
			ev.stepped = true;
			if(ev.step.locked && ev.step.linesCleared > 0) {
				m_stats.bestCombo = (std::max)(m_stats.bestCombo, ev.step.combo);
				if(ev.step.tSpin) ++m_stats.tSpins;
				switch(ev.step.linesCleared) {
				case 1: ++m_stats.singles; break;
				case 2: ++m_stats.doubles; break;
				case 3: ++m_stats.triples; break;
				default: ++m_stats.quads; break;
				}
			}
			if(ev.step.gameOver) End(ev, false);
			else if(m_config.goalLines > 0 && m_rules.Lines() >= m_config.goalLines) End(ev, true);
			break;
		}
		case Phase::Result:
			if(m_phaseTime > 1.0f && (in.retry || in.start)) {
				++m_round;
				BeginRound(ev);
			}
			break;
		}
		return ev;
	}

	// The autopilot's input for the next Playing step (call once per step, before Step()).
	StepInput NextAutopilotInput() { return m_driver.Next(m_rules, true); }

	Phase GetPhase() const { return m_phase; }
	bool Is(Phase p) const { return m_phase == p; }
	float PhaseTime() const { return m_phaseTime; }
	int LastBeat() const { return m_lastBeat; }
	const Rules& GetRules() const { return m_rules; }
	const SessionConfig& Config() const { return m_config; }
	const SessionStats& Stats() const { return m_stats; }
	int Round() const { return m_round; }
	uint32_t RoundSeed() const { return m_roundSeed; }
	bool Cleared() const { return m_cleared; }

private:
	void Enter(Phase phase) {
		m_phase = phase;
		m_phaseTime = 0.0f;
		m_lastBeat = -1;
	}

	void BeginRound(SessionEvents& ev) {
		m_roundSeed = m_config.seed + static_cast<uint32_t>(m_round) * 7919u;
		m_rules.Reset(m_roundSeed, m_config.startLevel);
		m_driver.Reset();
		m_stats = {};
		m_cleared = false;
		Enter(Phase::Countdown);
		ev.countdownBegan = true;
	}

	void End(SessionEvents& ev, bool cleared) {
		m_cleared = cleared;
		Enter(Phase::Result);
		ev.ended = true;
		ev.cleared = cleared;
	}

	SessionConfig m_config;
	Rules m_rules;
	AutoDriver m_driver;
	SessionStats m_stats;
	Phase m_phase = Phase::Title;
	float m_phaseTime = 0.0f;
	int m_lastBeat = -1;
	int m_round = 0;
	uint32_t m_roundSeed = 0;
	bool m_cleared = false;
};

} // namespace DemoGames::Shardfall
