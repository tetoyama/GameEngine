#pragma once

// SHARDFALL: falling-block puzzle rules, independent of rendering (ISSUE-049).
//
// Generic falling-tetromino mechanics: 10x20 well (+2 hidden rows), 7 tetrominoes from a seeded
// 7-bag, hold (once per piece), 5-piece preview, rotation with wall-kick tables (SRS-style, separate
// table for the I piece), ghost, soft / hard drop, lock delay with move-reset limit, line clears,
// levels and gravity, score with combo / back-to-back / T-spin bonuses, and DAS / ARR handled here
// so the human input and the autopilot go through exactly the same code.
// Board coordinates: x 0..9 left to right, y 0..21 bottom to top (rows 20, 21 are hidden).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace DemoGames::Shardfall {

inline constexpr int kWidth = 10;
inline constexpr int kHeight = 22;
inline constexpr int kVisible = 20;
inline constexpr int kPreview = 5;

enum class Piece : uint8_t { I = 0, O, T, S, Z, J, L, None };
inline constexpr int kPieceKinds = 7;

inline char PieceLetter(Piece p) {
	static const char letters[] = "IOTSZJL?";
	return letters[static_cast<int>(p) < 8 ? static_cast<int>(p) : 7];
}

struct Cell { int x = 0; int y = 0; };

// Rotation state 0..3 = spawn, right (CW), 2, left.
class Shapes {
public:
	static const Shapes& Get() {
		static const Shapes shapes;
		return shapes;
	}
	// Cells relative to the piece box's top-left corner, x right, y DOWN (box rows).
	const std::array<Cell, 4>& Box(Piece p, int rotation) const {
		return m_cells[static_cast<int>(p)][rotation & 3];
	}
	static int BoxSize(Piece p) { return p == Piece::I || p == Piece::O ? 4 : 3; }

private:
	Shapes() {
		const Cell spawn[kPieceKinds][4] = {
			{{0, 1}, {1, 1}, {2, 1}, {3, 1}}, // I (4x4)
			{{1, 0}, {2, 0}, {1, 1}, {2, 1}}, // O (4 wide, never rotates)
			{{1, 0}, {0, 1}, {1, 1}, {2, 1}}, // T
			{{1, 0}, {2, 0}, {0, 1}, {1, 1}}, // S
			{{0, 0}, {1, 0}, {1, 1}, {2, 1}}, // Z
			{{0, 0}, {0, 1}, {1, 1}, {2, 1}}, // J
			{{2, 0}, {0, 1}, {1, 1}, {2, 1}}, // L
		};
		for(int p = 0; p < kPieceKinds; ++p) {
			const int n = BoxSize(static_cast<Piece>(p));
			for(int i = 0; i < 4; ++i) m_cells[p][0][i] = spawn[p][i];
			for(int r = 1; r < 4; ++r) {
				for(int i = 0; i < 4; ++i) {
					const Cell c = m_cells[p][r - 1][i];
					m_cells[p][r][i] = static_cast<Piece>(p) == Piece::O ? c : Cell{n - 1 - c.y, c.x}; // CW
				}
			}
		}
	}
	std::array<std::array<std::array<Cell, 4>, 4>, kPieceKinds> m_cells{};
};

// Wall kick offsets (x right, y UP), tried in order. Index: from*4 + to for the 8 legal transitions.
struct Kicks {
	static const std::array<Cell, 5>& For(Piece p, int from, int to) {
		static const std::array<Cell, 5> none = {{{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}}};
		static const std::array<Cell, 5> jlstz[8] = {
			{{{0, 0}, {-1, 0}, {-1, 1}, {0, -2}, {-1, -2}}}, // 0->R
			{{{0, 0}, {1, 0}, {1, -1}, {0, 2}, {1, 2}}},     // R->0
			{{{0, 0}, {1, 0}, {1, -1}, {0, 2}, {1, 2}}},     // R->2
			{{{0, 0}, {-1, 0}, {-1, 1}, {0, -2}, {-1, -2}}}, // 2->R
			{{{0, 0}, {1, 0}, {1, 1}, {0, -2}, {1, -2}}},    // 2->L
			{{{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}}},  // L->2
			{{{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}}},  // L->0
			{{{0, 0}, {1, 0}, {1, 1}, {0, -2}, {1, -2}}},    // 0->L
		};
		static const std::array<Cell, 5> iKicks[8] = {
			{{{0, 0}, {-2, 0}, {1, 0}, {-2, -1}, {1, 2}}},   // 0->R
			{{{0, 0}, {2, 0}, {-1, 0}, {2, 1}, {-1, -2}}},   // R->0
			{{{0, 0}, {-1, 0}, {2, 0}, {-1, 2}, {2, -1}}},   // R->2
			{{{0, 0}, {1, 0}, {-2, 0}, {1, -2}, {-2, 1}}},   // 2->R
			{{{0, 0}, {2, 0}, {-1, 0}, {2, 1}, {-1, -2}}},   // 2->L
			{{{0, 0}, {-2, 0}, {1, 0}, {-2, -1}, {1, 2}}},   // L->2
			{{{0, 0}, {1, 0}, {-2, 0}, {1, -2}, {-2, 1}}},   // L->0
			{{{0, 0}, {-1, 0}, {2, 0}, {-1, 2}, {2, -1}}},   // 0->L
		};
		int index = -1;
		if(from == 0 && to == 1) index = 0;
		else if(from == 1 && to == 0) index = 1;
		else if(from == 1 && to == 2) index = 2;
		else if(from == 2 && to == 1) index = 3;
		else if(from == 2 && to == 3) index = 4;
		else if(from == 3 && to == 2) index = 5;
		else if(from == 3 && to == 0) index = 6;
		else if(from == 0 && to == 3) index = 7;
		if(index < 0 || p == Piece::O) return none;
		return p == Piece::I ? iKicks[index] : jlstz[index];
	}
};

struct ActivePiece {
	Piece kind = Piece::None;
	int rotation = 0;
	int x = 3;   // box left column
	int y = 21;  // box top row (box rows go down)

	std::array<Cell, 4> Cells() const {
		std::array<Cell, 4> out{};
		if(kind == Piece::None) return out;
		const auto& box = Shapes::Get().Box(kind, rotation);
		for(int i = 0; i < 4; ++i) out[i] = Cell{x + box[i].x, y - box[i].y};
		return out;
	}
};

// One fixed step of input. "Held" flags drive DAS / soft drop; "Pressed" flags are edges.
struct StepInput {
	bool leftHeld = false;
	bool rightHeld = false;
	bool softDropHeld = false;
	bool leftPressed = false;
	bool rightPressed = false;
	bool hardDropPressed = false;
	bool rotateCwPressed = false;
	bool rotateCcwPressed = false;
	bool holdPressed = false;
};

// What happened during a step (for presentation and logs).
struct StepEvents {
	bool spawned = false;
	bool moved = false;
	bool rotated = false;
	int kickIndex = 0;          // 0 = no kick needed
	bool held = false;
	bool locked = false;
	bool hardDropped = false;
	int hardDropRows = 0;
	std::array<Cell, 4> lockedCells{};
	Piece lockedKind = Piece::None;
	int linesCleared = 0;
	std::array<int, 4> clearedRows{};             // board rows (bottom-up), ascending
	std::vector<std::pair<Cell, Piece>> clearedCells; // cells removed by the clear (before collapse)
	std::array<int, kHeight> rowSource{};         // after a clear: old row index that each row came from
	bool tSpin = false;
	bool backToBack = false;
	int combo = -1;
	int scoreGained = 0;
	bool levelUp = false;
	bool gameOver = false;
	int autoShiftCells = 0;     // cells moved by auto-repeat during a finished DAS run (0 if none ended)
	int autoShiftDirection = 0;
	int lockResets = 0;
};

class Rules {
public:
	// ---- tuning (seconds)
	static constexpr float kDas = 0.17f;
	static constexpr float kArr = 0.05f;
	static constexpr float kSoftDropFactor = 20.0f;
	static constexpr float kLockDelay = 0.5f;
	static constexpr int kMaxLockResets = 15;
	static constexpr float kClearDelay = 0.28f;
	static constexpr float kSpawnDelay = 0.05f;

	void Reset(uint32_t seed, int startLevel = 1) {
		m_board.fill(Piece::None);
		m_rng = seed ? seed : 0x5EEDu;
		m_bag.clear();
		m_queue.clear();
		while(m_queue.size() < static_cast<size_t>(kPreview)) m_queue.push_back(DrawFromBag());
		m_hold = Piece::None;
		m_holdUsed = false;
		m_active = {};
		m_level = (std::max)(1, startLevel);
		m_lines = 0;
		m_score = 0;
		m_combo = -1;
		m_backToBackReady = false;
		m_pieces = 0;
		m_gameOver = false;
		m_gravityTimer = 0.0f;
		m_lockTimer = 0.0f;
		m_lockResets = 0;
		m_lowestY = 99;
		m_delay = 0.0f;
		m_dasDirection = 0;
		m_dasTimer = 0.0f;
		m_arrTimer = 0.0f;
		m_autoShiftCells = 0;
		m_lastWasRotation = false;
		m_lastKick = 0;
		m_time = 0.0f;
	}

	// ---- queries
	Piece At(int x, int y) const {
		if(x < 0 || x >= kWidth || y < 0 || y >= kHeight) return Piece::None;
		return m_board[static_cast<size_t>(y * kWidth + x)];
	}
	const ActivePiece& Active() const { return m_active; }
	bool HasActive() const { return m_active.kind != Piece::None; }
	Piece Hold() const { return m_hold; }
	bool HoldUsed() const { return m_holdUsed; }
	Piece Next(int i) const { return i < static_cast<int>(m_queue.size()) ? m_queue[static_cast<size_t>(i)] : Piece::None; }
	int Level() const { return m_level; }
	int Lines() const { return m_lines; }
	int Score() const { return m_score; }
	int Pieces() const { return m_pieces; }
	int Combo() const { return m_combo; }
	bool GameOver() const { return m_gameOver; }
	float Time() const { return m_time; }
	float LockProgress() const { return HasActive() && OnGround() ? (std::min)(1.0f, m_lockTimer / kLockDelay) : 0.0f; }

	// Lowest y the active piece can drop to (ghost).
	int GhostY() const {
		if(!HasActive()) return 0;
		ActivePiece p = m_active;
		while(Fits(p.kind, p.rotation, p.x, p.y - 1)) --p.y;
		return p.y;
	}
	bool OnGround() const { return HasActive() && !Fits(m_active.kind, m_active.rotation, m_active.x, m_active.y - 1); }

	bool Fits(Piece kind, int rotation, int x, int y) const {
		const auto& box = Shapes::Get().Box(kind, rotation);
		for(const Cell& c : box) {
			const int cx = x + c.x;
			const int cy = y - c.y;
			if(cx < 0 || cx >= kWidth || cy < 0) return false;
			if(cy < kHeight && m_board[static_cast<size_t>(cy * kWidth + cx)] != Piece::None) return false;
		}
		return true;
	}

	// Seconds per row at a level (guideline-style curve).
	static float GravityInterval(int level) {
		const float l = static_cast<float>((std::min)(level, 20) - 1);
		return (std::max)(0.012f, std::pow(0.8f - l * 0.007f, l));
	}

	// ---- step
	StepEvents Step(float dt, const StepInput& in) {
		StepEvents ev;
		if(m_gameOver) return ev;
		m_time += dt;

		if(!HasActive()) {
			m_delay -= dt;
			if(m_delay <= 0.0f) {
				// hold can be pressed during the spawn delay too
				Spawn(ev, NextFromQueue());
			}
			TrackDas(in, ev, false);
			return ev;
		}

		if(in.holdPressed && !m_holdUsed) {
			const Piece current = m_active.kind;
			Piece next = m_hold;
			m_hold = current;
			m_holdUsed = true;
			ev.held = true;
			if(next == Piece::None) next = NextFromQueue();
			Spawn(ev, next, true);
			if(m_gameOver) { ev.gameOver = true; return ev; }
		}

		// rotation
		if(in.rotateCwPressed != in.rotateCcwPressed) {
			const int to = (m_active.rotation + (in.rotateCwPressed ? 1 : 3)) & 3;
			if(TryRotate(to, ev)) OnSuccessfulAction();
		}

		// horizontal: tap + DAS / ARR
		TrackDas(in, ev, true);
		AutoRepeat(dt, in, ev);

		// hard drop
		if(in.hardDropPressed) {
			const int ghost = GhostY();
			ev.hardDropRows = m_active.y - ghost;
			if(ev.hardDropRows > 0) m_lastWasRotation = false;
			m_active.y = ghost;
			m_score += ev.hardDropRows * 2;
			ev.hardDropped = true;
			Lock(ev);
			return ev;
		}

		// gravity / soft drop
		const float interval = GravityInterval(m_level);
		const float effective = in.softDropHeld ? (std::min)(interval, interval / kSoftDropFactor + 0.0f) : interval;
		m_gravityTimer += dt;
		while(m_gravityTimer >= effective) {
			m_gravityTimer -= effective;
			if(Fits(m_active.kind, m_active.rotation, m_active.x, m_active.y - 1)) {
				--m_active.y;
				m_lastWasRotation = false;
				if(in.softDropHeld) m_score += 1;
				if(m_active.y < m_lowestY) { m_lowestY = m_active.y; m_lockResets = 0; }
			} else {
				m_gravityTimer = 0.0f;
				break;
			}
		}

		// lock delay
		if(OnGround()) {
			m_lockTimer += dt;
			if(m_lockTimer >= kLockDelay || m_lockResets >= kMaxLockResets) Lock(ev);
		} else {
			m_lockTimer = 0.0f;
		}
		return ev;
	}

	// ---- setup hooks (tests, puzzle presets). Not used by normal play.
	void DebugClearBoard() { m_board.fill(Piece::None); }
	void DebugSetCell(int x, int y, Piece p) {
		if(x >= 0 && x < kWidth && y >= 0 && y < kHeight) m_board[static_cast<size_t>(y * kWidth + x)] = p;
	}
	// Replaces the active piece with `kind` at the spawn position. Returns false if it does not fit.
	bool DebugSetActive(Piece kind) {
		StepEvents ev;
		Spawn(ev, kind, true);
		return !m_gameOver;
	}

	// Place the active piece directly (used by the autopilot planner to evaluate moves on a copy).
	bool Place(Piece kind, int rotation, int x, std::vector<int>* clearedOut = nullptr, int* landingY = nullptr) {
		if(!Fits(kind, rotation, x, 21)) return false;
		int y = 21;
		while(Fits(kind, rotation, x, y - 1)) --y;
		if(landingY) *landingY = y;
		const auto& box = Shapes::Get().Box(kind, rotation);
		for(const Cell& c : box) {
			const int cy = y - c.y;
			if(cy >= kHeight) return false;
			m_board[static_cast<size_t>(cy * kWidth + x + c.x)] = kind;
		}
		std::vector<int> full;
		for(int row = 0; row < kHeight; ++row) if(RowFull(row)) full.push_back(row);
		if(!full.empty()) Collapse(full, nullptr);
		if(clearedOut) *clearedOut = full;
		return true;
	}

	// Board features for the planner.
	void Features(int& aggregateHeight, int& holes, int& bumpiness, int& maxHeight, int& wells) const {
		int heights[kWidth]{};
		aggregateHeight = holes = bumpiness = maxHeight = wells = 0;
		for(int x = 0; x < kWidth; ++x) {
			int h = 0;
			for(int y = kHeight - 1; y >= 0; --y) {
				if(At(x, y) != Piece::None) { h = y + 1; break; }
			}
			heights[x] = h;
			aggregateHeight += h;
			maxHeight = (std::max)(maxHeight, h);
			for(int y = 0; y < h; ++y) if(At(x, y) == Piece::None) ++holes;
		}
		for(int x = 0; x + 1 < kWidth; ++x) bumpiness += std::abs(heights[x] - heights[x + 1]);
		for(int x = 0; x < kWidth; ++x) {
			const int left = x > 0 ? heights[x - 1] : 99;
			const int right = x + 1 < kWidth ? heights[x + 1] : 99;
			const int depth = (std::min)(left, right) - heights[x];
			if(depth >= 3) wells += depth - 2;
		}
	}

private:
	uint32_t NextRandom() {
		uint32_t x = m_rng;
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		m_rng = x;
		return x;
	}

	Piece DrawFromBag() {
		if(m_bag.empty()) {
			for(int i = 0; i < kPieceKinds; ++i) m_bag.push_back(static_cast<Piece>(i));
			for(int i = kPieceKinds - 1; i > 0; --i) {
				const int j = static_cast<int>(NextRandom() % static_cast<uint32_t>(i + 1));
				std::swap(m_bag[static_cast<size_t>(i)], m_bag[static_cast<size_t>(j)]);
			}
		}
		const Piece p = m_bag.back();
		m_bag.pop_back();
		return p;
	}

	Piece NextFromQueue() {
		const Piece p = m_queue.front();
		m_queue.erase(m_queue.begin());
		m_queue.push_back(DrawFromBag());
		return p;
	}

	void Spawn(StepEvents& ev, Piece kind, bool fromHold = false) {
		m_active.kind = kind;
		m_active.rotation = 0;
		m_active.x = 3;
		m_active.y = 21;
		m_gravityTimer = 0.0f;
		m_lockTimer = 0.0f;
		m_lockResets = 0;
		m_lowestY = m_active.y;
		m_lastWasRotation = false;
		if(!fromHold) m_holdUsed = false;
		ev.spawned = true;
		if(!Fits(kind, 0, m_active.x, m_active.y)) {
			m_gameOver = true;
			ev.gameOver = true;
			return;
		}
		// drop one row immediately if possible (pieces appear at the top of the visible well)
		if(Fits(kind, 0, m_active.x, m_active.y - 1)) --m_active.y;
	}

	bool TryRotate(int to, StepEvents& ev) {
		const auto& kicks = Kicks::For(m_active.kind, m_active.rotation, to);
		for(int k = 0; k < 5; ++k) {
			const int nx = m_active.x + kicks[static_cast<size_t>(k)].x;
			const int ny = m_active.y + kicks[static_cast<size_t>(k)].y;
			if(Fits(m_active.kind, to, nx, ny)) {
				m_active.rotation = to;
				m_active.x = nx;
				m_active.y = ny;
				ev.rotated = true;
				ev.kickIndex = k;
				m_lastWasRotation = true;
				m_lastKick = k;
				return true;
			}
		}
		return false;
	}

	bool TryShift(int dx) {
		if(!Fits(m_active.kind, m_active.rotation, m_active.x + dx, m_active.y)) return false;
		m_active.x += dx;
		m_lastWasRotation = false;
		return true;
	}

	void OnSuccessfulAction() {
		if(OnGround() && m_lockResets < kMaxLockResets) {
			m_lockTimer = 0.0f;
			++m_lockResets;
		}
	}

	void TrackDas(const StepInput& in, StepEvents& ev, bool canMove) {
		int direction = 0;
		if(in.leftHeld != in.rightHeld) direction = in.leftHeld ? -1 : 1;
		const bool tapped = (direction < 0 && in.leftPressed) || (direction > 0 && in.rightPressed);
		if(direction != m_dasDirection || tapped) {
			if(m_dasDirection != 0 && m_autoShiftCells > 0) {
				ev.autoShiftCells = m_autoShiftCells;
				ev.autoShiftDirection = m_dasDirection;
			}
			m_dasDirection = direction;
			m_dasTimer = 0.0f;
			m_arrTimer = 0.0f;
			m_autoShiftCells = 0;
			if(direction != 0 && canMove && TryShift(direction)) {
				ev.moved = true;
				OnSuccessfulAction();
			}
			return;
		}
	}

	// Auto-shift: after DAS the piece slides one cell every ARR while the direction stays held.
	void AutoRepeat(float dt, const StepInput& in, StepEvents& ev) {
		if(m_dasDirection == 0 || !HasActive()) return;
		int direction = 0;
		if(in.leftHeld != in.rightHeld) direction = in.leftHeld ? -1 : 1;
		if(direction != m_dasDirection) return;
		m_dasTimer += dt;
		if(m_dasTimer < kDas) return;
		m_arrTimer += dt;
		// first auto-shift fires as DAS expires, then every ARR
		while(m_arrTimer >= kArr || m_autoShiftCells == 0) {
			if(m_autoShiftCells > 0) m_arrTimer -= kArr;
			if(!TryShift(m_dasDirection)) { m_arrTimer = 0.0f; break; }
			++m_autoShiftCells;
			ev.moved = true;
			OnSuccessfulAction();
			if(m_autoShiftCells == 1) m_arrTimer = 0.0f;
		}
	}

	bool RowFull(int row) const {
		for(int x = 0; x < kWidth; ++x) if(m_board[static_cast<size_t>(row * kWidth + x)] == Piece::None) return false;
		return true;
	}

	void Collapse(const std::vector<int>& rows, StepEvents* ev) {
		// rows ascending; build the new board bottom-up skipping cleared rows
		std::array<Piece, kWidth * kHeight> next{};
		next.fill(Piece::None);
		int write = 0;
		size_t skip = 0;
		for(int read = 0; read < kHeight; ++read) {
			if(skip < rows.size() && rows[skip] == read) { ++skip; continue; }
			for(int x = 0; x < kWidth; ++x) next[static_cast<size_t>(write * kWidth + x)] = m_board[static_cast<size_t>(read * kWidth + x)];
			if(ev) ev->rowSource[static_cast<size_t>(write)] = read;
			++write;
		}
		if(ev) for(int r = write; r < kHeight; ++r) ev->rowSource[static_cast<size_t>(r)] = r + static_cast<int>(rows.size());
		m_board = next;
	}

	bool IsTSpin() const {
		if(m_active.kind != Piece::T || !m_lastWasRotation) return false;
		// 3-corner rule around the T centre (box cell 1,1)
		const int cx = m_active.x + 1;
		const int cy = m_active.y - 1;
		int occupied = 0;
		const int corners[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
		for(const auto& c : corners) {
			const int x = cx + c[0], y = cy + c[1];
			if(x < 0 || x >= kWidth || y < 0 || At(x, y) != Piece::None) ++occupied;
		}
		return occupied >= 3;
	}

	void Lock(StepEvents& ev) {
		const bool tSpin = IsTSpin();
		const auto cells = m_active.Cells();
		bool allHidden = true;
		for(const Cell& c : cells) {
			if(c.y < kHeight && c.x >= 0 && c.x < kWidth && c.y >= 0) {
				m_board[static_cast<size_t>(c.y * kWidth + c.x)] = m_active.kind;
			}
			if(c.y < kVisible) allHidden = false;
		}
		ev.locked = true;
		ev.lockedCells = cells;
		ev.lockedKind = m_active.kind;
		ev.lockResets = m_lockResets;
		++m_pieces;

		std::vector<int> full;
		for(int row = 0; row < kHeight; ++row) if(RowFull(row)) full.push_back(row);
		const int lines = static_cast<int>(full.size());
		ev.linesCleared = lines;
		ev.tSpin = tSpin;
		if(lines > 0) {
			for(int i = 0; i < lines && i < 4; ++i) ev.clearedRows[static_cast<size_t>(i)] = full[static_cast<size_t>(i)];
			for(int row : full) {
				for(int x = 0; x < kWidth; ++x) ev.clearedCells.push_back({Cell{x, row}, At(x, row)});
			}
			Collapse(full, &ev);
		}

		// score
		static const int lineScore[5] = {0, 100, 300, 500, 800};
		static const int tSpinScore[4] = {400, 800, 1200, 1600};
		int gained = tSpin ? tSpinScore[(std::min)(lines, 3)] : lineScore[(std::min)(lines, 4)];
		const bool difficult = lines == 4 || (tSpin && lines > 0);
		if(lines > 0) {
			if(difficult && m_backToBackReady) { gained = gained * 3 / 2; ev.backToBack = true; }
			m_backToBackReady = difficult;
			++m_combo;
			if(m_combo > 0) gained += 50 * m_combo;
		} else {
			m_combo = -1;
		}
		gained *= m_level;
		m_score += gained;
		ev.scoreGained = gained;
		ev.combo = m_combo;

		if(lines > 0) {
			m_lines += lines;
			const int level = 1 + m_lines / 10;
			if(level > m_level) { m_level = level; ev.levelUp = true; }
		}

		m_active = {};
		m_delay = lines > 0 ? kClearDelay : kSpawnDelay;
		if(allHidden) { m_gameOver = true; ev.gameOver = true; }
	}

	std::array<Piece, kWidth * kHeight> m_board{};
	uint32_t m_rng = 0x5EEDu;
	std::vector<Piece> m_bag;
	std::vector<Piece> m_queue;
	Piece m_hold = Piece::None;
	bool m_holdUsed = false;
	ActivePiece m_active;
	int m_level = 1;
	int m_lines = 0;
	int m_score = 0;
	int m_combo = -1;
	bool m_backToBackReady = false;
	int m_pieces = 0;
	bool m_gameOver = false;
	float m_gravityTimer = 0.0f;
	float m_lockTimer = 0.0f;
	int m_lockResets = 0;
	int m_lowestY = 99;
	float m_delay = 0.0f;
	int m_dasDirection = 0;
	float m_dasTimer = 0.0f;
	float m_arrTimer = 0.0f;
	int m_autoShiftCells = 0;
	bool m_lastWasRotation = false;
	int m_lastKick = 0;
	float m_time = 0.0f;
};

} // namespace DemoGames::Shardfall
