// =======================================================================
//
// UILayoutMath.h
//
// Runtime UI (ISSUE-059) の純粋な計算部分。Engine / D3D / yaml-cpp に依存しない
// (UISystem と単体 Smoke Test `RuntimeUISmokeTest` で同じコードを使う)。
//
//   座標系 : Player View の物理ピクセル。原点は左上、x は右、y は下 (D2D と同じ)。
//   Rect   : Unity の RectTransform と同じ規則。anchorMin / anchorMax は親 Rect 内の比率
//            (0,0 = 左上)、pivot は自 Rect 内の比率、anchoredPosition / sizeDelta は
//            Reference Pixel (CanvasScaler の scale を掛けて物理ピクセルになる)。
//   Layout : Horizontal / Vertical / Grid。padding / spacing / childAlignment は Reference Pixel。
//   Hit    : 描画順 (先に描いたものが奥) の配列を後ろから調べ、最前面の Raycast Target を返す。
//   Focus  : 方向キーでの移動先 (Unity の Selectable.FindSelectable と同じ評価)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ui {

struct Vec2 {
	float x = 0.0f;
	float y = 0.0f;
};

struct Rect {
	float x = 0.0f;
	float y = 0.0f;
	float w = 0.0f;
	float h = 0.0f;

	float Right() const noexcept { return x + w; }
	float Bottom() const noexcept { return y + h; }
	Vec2 Center() const noexcept { return { x + w * 0.5f, y + h * 0.5f }; }
	bool Empty() const noexcept { return w <= 0.0f || h <= 0.0f; }
	// 左上を含み右下を含まない (隣接する Rect の境界が二重に当たらない)。
	bool Contains(float px, float py) const noexcept {
		return px >= x && py >= y && px < x + w && py < y + h;
	}
	Rect Translated(float dx, float dy) const noexcept { return { x + dx, y + dy, w, h }; }
};

inline Rect Intersect(const Rect& a, const Rect& b) noexcept {
	const float left = (std::max)(a.x, b.x);
	const float top = (std::max)(a.y, b.y);
	const float right = (std::min)(a.Right(), b.Right());
	const float bottom = (std::min)(a.Bottom(), b.Bottom());
	return { left, top, (std::max)(0.0f, right - left), (std::max)(0.0f, bottom - top) };
}

// a が b に (許容誤差 tolerance で) 完全に収まるか。
inline bool InsideOf(const Rect& a, const Rect& b, float tolerance = 0.5f) noexcept {
	return a.x >= b.x - tolerance && a.y >= b.y - tolerance &&
		a.Right() <= b.Right() + tolerance && a.Bottom() <= b.Bottom() + tolerance;
}

struct Color {
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
	float a = 1.0f;
};

inline Color Multiply(const Color& lhs, const Color& rhs) noexcept {
	return { lhs.r * rhs.r, lhs.g * rhs.g, lhs.b * rhs.b, lhs.a * rhs.a };
}

// ---------------------------------------------------------------- RectTransform

struct RectSpec {
	Vec2 anchorMin{ 0.5f, 0.5f };
	Vec2 anchorMax{ 0.5f, 0.5f };
	Vec2 pivot{ 0.5f, 0.5f };
	Vec2 anchoredPosition{};
	Vec2 sizeDelta{ 100.0f, 100.0f };
};

// 親 Rect と scale (Reference → 物理ピクセル) から自 Rect を求める。
inline Rect ResolveRect(const Rect& parent, const RectSpec& spec, float scale) noexcept {
	const float anchorLeft = parent.x + parent.w * spec.anchorMin.x;
	const float anchorTop = parent.y + parent.h * spec.anchorMin.y;
	const float anchorRight = parent.x + parent.w * spec.anchorMax.x;
	const float anchorBottom = parent.y + parent.h * spec.anchorMax.y;
	const float width = (std::max)(0.0f, (anchorRight - anchorLeft) + spec.sizeDelta.x * scale);
	const float height = (std::max)(0.0f, (anchorBottom - anchorTop) + spec.sizeDelta.y * scale);
	const float pivotX = anchorLeft + (anchorRight - anchorLeft) * spec.pivot.x + spec.anchoredPosition.x * scale;
	const float pivotY = anchorTop + (anchorBottom - anchorTop) * spec.pivot.y + spec.anchoredPosition.y * scale;
	return { pivotX - width * spec.pivot.x, pivotY - height * spec.pivot.y, width, height };
}

// 大きさを変えた Rect を、pivot の位置を保ったまま返す (Layout の Fit To Content)。
inline Rect ResizeAroundPivot(const Rect& rect, Vec2 pivot, float width, float height) noexcept {
	const float pivotX = rect.x + rect.w * pivot.x;
	const float pivotY = rect.y + rect.h * pivot.y;
	return { pivotX - width * pivot.x, pivotY - height * pivot.y, width, height };
}

// ---------------------------------------------------------------- CanvasScaler

enum class ScaleMode : int { ConstantPixelSize = 0, ScaleWithScreenSize = 1 };
// MatchWidthOrHeight: match (0 = 幅, 1 = 高さ) で対数補間。Expand: 全体が収まる小さい方。Shrink: 大きい方。
enum class ScreenMatchMode : int { MatchWidthOrHeight = 0, Expand = 1, Shrink = 2 };

struct ScalerSettings {
	ScaleMode mode = ScaleMode::ScaleWithScreenSize;
	float constantScale = 1.0f;
	Vec2 referenceResolution{ 1280.0f, 720.0f };
	ScreenMatchMode matchMode = ScreenMatchMode::MatchWidthOrHeight;
	float match = 0.5f;
};

inline float CanvasScaleFactor(const ScalerSettings& settings, float screenWidth, float screenHeight) noexcept {
	if(settings.mode == ScaleMode::ConstantPixelSize) {
		return settings.constantScale > 0.0f ? settings.constantScale : 1.0f;
	}
	if(screenWidth <= 0.0f || screenHeight <= 0.0f ||
		settings.referenceResolution.x <= 0.0f || settings.referenceResolution.y <= 0.0f) {
		return 1.0f;
	}
	const float ratioX = screenWidth / settings.referenceResolution.x;
	const float ratioY = screenHeight / settings.referenceResolution.y;
	switch(settings.matchMode) {
	case ScreenMatchMode::Expand: return (std::min)(ratioX, ratioY);
	case ScreenMatchMode::Shrink: return (std::max)(ratioX, ratioY);
	case ScreenMatchMode::MatchWidthOrHeight:
	default: {
		const float t = (std::clamp)(settings.match, 0.0f, 1.0f);
		const float logX = std::log2(ratioX);
		const float logY = std::log2(ratioY);
		return std::exp2(logX + (logY - logX) * t);
	}
	}
}

// ---------------------------------------------------------------- Layout groups

enum class LayoutKind : int { Horizontal = 0, Vertical = 1, Grid = 2 };

enum class ChildAlignment : int {
	UpperLeft = 0, UpperCenter, UpperRight,
	MiddleLeft, MiddleCenter, MiddleRight,
	LowerLeft, LowerCenter, LowerRight
};

// (0,0) = 左上、(1,1) = 右下。
inline Vec2 AlignmentFactors(ChildAlignment alignment) noexcept {
	const int value = (std::clamp)(static_cast<int>(alignment), 0, 8);
	return { static_cast<float>(value % 3) * 0.5f, static_cast<float>(value / 3) * 0.5f };
}

enum class GridConstraint : int { Flexible = 0, FixedColumnCount = 1, FixedRowCount = 2 };

struct Padding {
	float left = 0.0f;
	float right = 0.0f;
	float top = 0.0f;
	float bottom = 0.0f;
};

struct LayoutSettings {
	LayoutKind kind = LayoutKind::Vertical;
	Padding padding;
	Vec2 spacing{};                     // x: 横の間隔 (Horizontal / Grid)、y: 縦の間隔 (Vertical / Grid)
	ChildAlignment alignment = ChildAlignment::UpperLeft;
	bool controlChildWidth = false;     // 子の幅を Group が決める (Vertical: 内側の幅、Horizontal: 下の Expand と併用)
	bool controlChildHeight = false;
	bool forceExpandWidth = false;      // Horizontal: 余りを子に等分 / Vertical: 幅いっぱい
	bool forceExpandHeight = false;
	Vec2 cellSize{ 100.0f, 100.0f };    // Grid
	GridConstraint constraint = GridConstraint::Flexible;
	int constraintCount = 2;
};

struct GridShape {
	int columns = 1;
	int rows = 1;
};

inline GridShape ComputeGridShape(const LayoutSettings& settings, int childCount, float innerWidth, float innerHeight,
	float scale) noexcept {
	GridShape shape;
	if(childCount <= 0) return { 0, 0 };
	const float cellW = settings.cellSize.x * scale;
	const float cellH = settings.cellSize.y * scale;
	const float spaceX = settings.spacing.x * scale;
	const float spaceY = settings.spacing.y * scale;
	const int count = (std::max)(1, settings.constraintCount);
	switch(settings.constraint) {
	case GridConstraint::FixedColumnCount:
		shape.columns = (std::min)(count, childCount);
		shape.rows = (childCount + count - 1) / count;
		break;
	case GridConstraint::FixedRowCount:
		shape.rows = (std::min)(count, childCount);
		shape.columns = (childCount + count - 1) / count;
		break;
	case GridConstraint::Flexible:
	default: {
		const int fit = cellW + spaceX > 0.0f
			? static_cast<int>(std::floor((innerWidth + spaceX + 0.001f) / (cellW + spaceX))) : childCount;
		shape.columns = (std::clamp)(fit, 1, childCount);
		shape.rows = (childCount + shape.columns - 1) / shape.columns;
		break;
	}
	}
	(void)innerHeight;
	(void)cellH;
	(void)spaceY;
	return shape;
}

// 子を並べるのに必要な大きさ (padding 込み、物理ピクセル)。childSizes は物理ピクセル。
inline Vec2 PreferredLayoutSize(const LayoutSettings& settings, const std::vector<Vec2>& childSizes, float scale,
	float availableWidth = 0.0f) {
	const float padX = (settings.padding.left + settings.padding.right) * scale;
	const float padY = (settings.padding.top + settings.padding.bottom) * scale;
	const int n = static_cast<int>(childSizes.size());
	if(n == 0) return { padX, padY };
	if(settings.kind == LayoutKind::Grid) {
		const GridShape shape = ComputeGridShape(settings, n, (std::max)(0.0f, availableWidth - padX), 0.0f, scale);
		const float width = shape.columns * settings.cellSize.x * scale + (shape.columns - 1) * settings.spacing.x * scale;
		const float height = shape.rows * settings.cellSize.y * scale + (shape.rows - 1) * settings.spacing.y * scale;
		return { padX + width, padY + height };
	}
	const bool horizontal = settings.kind == LayoutKind::Horizontal;
	float along = 0.0f;
	float across = 0.0f;
	for(const Vec2& size : childSizes) {
		along += horizontal ? size.x : size.y;
		across = (std::max)(across, horizontal ? size.y : size.x);
	}
	along += (horizontal ? settings.spacing.x : settings.spacing.y) * scale * static_cast<float>(n - 1);
	return horizontal ? Vec2{ padX + along, padY + across } : Vec2{ padX + across, padY + along };
}

// Group の Rect (物理ピクセル) と子の希望サイズ (物理ピクセル) から、子の Rect を返す。
inline std::vector<Rect> ComputeLayout(const Rect& area, const LayoutSettings& settings,
	const std::vector<Vec2>& childSizes, float scale) {
	std::vector<Rect> result(childSizes.size());
	const int n = static_cast<int>(childSizes.size());
	if(n == 0) return result;
	const Rect inner{
		area.x + settings.padding.left * scale,
		area.y + settings.padding.top * scale,
		(std::max)(0.0f, area.w - (settings.padding.left + settings.padding.right) * scale),
		(std::max)(0.0f, area.h - (settings.padding.top + settings.padding.bottom) * scale)
	};
	const Vec2 align = AlignmentFactors(settings.alignment);

	if(settings.kind == LayoutKind::Grid) {
		const GridShape shape = ComputeGridShape(settings, n, inner.w, inner.h, scale);
		const float cellW = settings.cellSize.x * scale;
		const float cellH = settings.cellSize.y * scale;
		const float spaceX = settings.spacing.x * scale;
		const float spaceY = settings.spacing.y * scale;
		const float blockW = shape.columns * cellW + (shape.columns - 1) * spaceX;
		const float blockH = shape.rows * cellH + (shape.rows - 1) * spaceY;
		const float startX = inner.x + (inner.w - blockW) * align.x;
		const float startY = inner.y + (inner.h - blockH) * align.y;
		const bool columnMajor = settings.constraint == GridConstraint::FixedRowCount;
		for(int i = 0; i < n; ++i) {
			const int column = columnMajor ? i / shape.rows : i % shape.columns;
			const int row = columnMajor ? i % shape.rows : i / shape.columns;
			result[static_cast<size_t>(i)] = { startX + column * (cellW + spaceX), startY + row * (cellH + spaceY), cellW, cellH };
		}
		return result;
	}

	const bool horizontal = settings.kind == LayoutKind::Horizontal;
	const float spacing = (horizontal ? settings.spacing.x : settings.spacing.y) * scale;
	const float innerAlong = horizontal ? inner.w : inner.h;
	const float innerAcross = horizontal ? inner.h : inner.w;
	const bool expandAlong = horizontal ? settings.forceExpandWidth : settings.forceExpandHeight;
	const bool controlAlong = horizontal ? settings.controlChildWidth : settings.controlChildHeight;
	const bool expandAcross = horizontal ? settings.forceExpandHeight : settings.forceExpandWidth;
	const bool controlAcross = horizontal ? settings.controlChildHeight : settings.controlChildWidth;

	std::vector<float> along(childSizes.size());
	float total = spacing * static_cast<float>(n - 1);
	for(int i = 0; i < n; ++i) {
		const Vec2& size = childSizes[static_cast<size_t>(i)];
		along[static_cast<size_t>(i)] = horizontal ? size.x : size.y;
		total += along[static_cast<size_t>(i)];
	}
	// 余りを子へ等分する (Group が子の大きさを決める場合だけ)。
	if(expandAlong && controlAlong && total < innerAlong) {
		const float extra = (innerAlong - total) / static_cast<float>(n);
		for(float& value : along) value += extra;
		total = innerAlong;
	}
	const float alignAlong = horizontal ? align.x : align.y;
	const float alignAcross = horizontal ? align.y : align.x;
	float cursor = (horizontal ? inner.x : inner.y) + (innerAlong - total) * alignAlong;
	for(int i = 0; i < n; ++i) {
		const Vec2& size = childSizes[static_cast<size_t>(i)];
		float across = horizontal ? size.y : size.x;
		if(controlAcross && expandAcross) across = innerAcross;
		const float acrossStart = (horizontal ? inner.y : inner.x) + (innerAcross - across) * alignAcross;
		const float length = along[static_cast<size_t>(i)];
		result[static_cast<size_t>(i)] = horizontal
			? Rect{ cursor, acrossStart, length, across }
			: Rect{ acrossStart, cursor, across, length };
		cursor += length + spacing;
	}
	return result;
}

// ---------------------------------------------------------------- Hit test

struct HitCandidate {
	Rect rect;
	Rect clip;
	bool hasClip = false;
	bool raycastTarget = true;
};

// candidates は描画順 (index が大きいほど手前)。最前面で point を含む Raycast Target の index、無ければ -1。
inline int HitTest(const std::vector<HitCandidate>& candidates, float x, float y) noexcept {
	for(int i = static_cast<int>(candidates.size()) - 1; i >= 0; --i) {
		const HitCandidate& candidate = candidates[static_cast<size_t>(i)];
		if(!candidate.raycastTarget) continue;
		if(!candidate.rect.Contains(x, y)) continue;
		if(candidate.hasClip && !candidate.clip.Contains(x, y)) continue;
		return i;
	}
	return -1;
}

// 階層 (parent[i] = 親の添字、-1 = 根) の描画順。UISystem と同じ規則: 根も兄弟も添字 (Entity の index) の
// 昇順、親を子より先に描く (前順)。HitTest の candidates はこの順に並べる。
inline std::vector<int> HierarchyDrawOrder(const std::vector<int>& parent) {
	const int n = static_cast<int>(parent.size());
	std::vector<std::vector<int>> children(parent.size());
	std::vector<int> roots;
	for(int i = 0; i < n; ++i) {
		const int p = parent[static_cast<size_t>(i)];
		if(p >= 0 && p < n && p != i) children[static_cast<size_t>(p)].push_back(i);
		else roots.push_back(i);
	}
	std::vector<int> order;
	order.reserve(parent.size());
	std::vector<int> stack(roots.rbegin(), roots.rend());
	while(!stack.empty() && order.size() <= parent.size()) {
		const int index = stack.back();
		stack.pop_back();
		order.push_back(index);
		const std::vector<int>& list = children[static_cast<size_t>(index)];
		stack.insert(stack.end(), list.rbegin(), list.rend());
	}
	return order;
}

// ---------------------------------------------------------------- Focus navigation

enum class NavDirection : int { None = -1, Up = 0, Down = 1, Left = 2, Right = 3 };

// Navigate Action の値 (y = 上が +) から方向を選ぶ。大きい軸を採り、deadzone 未満は None。
inline NavDirection DirectionFromVector(float x, float y, float deadzone = 0.5f) noexcept {
	const float ax = std::fabs(x);
	const float ay = std::fabs(y);
	if(ax < deadzone && ay < deadzone) return NavDirection::None;
	if(ax > ay) return x > 0.0f ? NavDirection::Right : NavDirection::Left;
	return y > 0.0f ? NavDirection::Up : NavDirection::Down;
}

inline Vec2 DirectionVector(NavDirection direction) noexcept {
	switch(direction) {
	case NavDirection::Up: return { 0.0f, -1.0f };
	case NavDirection::Down: return { 0.0f, 1.0f };
	case NavDirection::Left: return { -1.0f, 0.0f };
	case NavDirection::Right: return { 1.0f, 0.0f };
	default: return {};
	}
}

// Unity の Selectable.FindSelectable: 現在 Rect の方向側の辺の中点から見て、
// 方向成分 dot > 0 の候補のうち dot / 距離^2 が最大のもの。candidates[current] は除外する。
inline int FindNavigationTarget(const std::vector<Rect>& candidates, int current, NavDirection direction) {
	if(direction == NavDirection::None || current < 0 || current >= static_cast<int>(candidates.size())) return -1;
	const Vec2 dir = DirectionVector(direction);
	const Rect& from = candidates[static_cast<size_t>(current)];
	const Vec2 center = from.Center();
	const Vec2 origin{ center.x + dir.x * from.w * 0.5f, center.y + dir.y * from.h * 0.5f };
	int best = -1;
	float bestScore = 0.0f;
	for(int i = 0; i < static_cast<int>(candidates.size()); ++i) {
		if(i == current) continue;
		const Vec2 target = candidates[static_cast<size_t>(i)].Center();
		const float vx = target.x - origin.x;
		const float vy = target.y - origin.y;
		const float dot = vx * dir.x + vy * dir.y;
		if(dot <= 0.0f) continue;
		const float lengthSq = vx * vx + vy * vy;
		const float score = lengthSq > 1e-6f ? dot / lengthSq : 1e9f;
		if(best < 0 || score > bestScore) {
			best = i;
			bestScore = score;
		}
	}
	return best;
}

// 目標へ少し行き過ぎて落ち着くばね。長い Frame でも発散しないよう、細かく刻んで進める。
struct Spring {
	float value = 1.0f;
	float speed = 0.0f;

	void Step(float target, float dt) noexcept {
		constexpr float kStep = 1.0f / 240.0f, kStiffness = 900.0f, kDamping = 34.0f;
		for(float left = (std::min)(dt, 0.1f); left > 0.0f; left -= kStep) {
			const float h = (std::min)(left, kStep);
			speed += (kStiffness * (target - value) - kDamping * speed) * h;
			value += speed * h;
		}
		if(std::fabs(target - value) < 0.0005f && std::fabs(speed) < 0.005f) { value = target; speed = 0.0f; }
	}
};

// value を target へ、フレームレートによらず同じ速さで近付ける。
inline float Approach(float value, float target, float rate, float dt) noexcept {
	const float next = target + (value - target) * std::exp(-rate * (std::max)(0.0f, dt));
	return std::fabs(target - next) < 0.002f ? target : next;
}

inline Color Approach(const Color& value, const Color& target, float rate, float dt) noexcept {
	return { Approach(value.r, target.r, rate, dt), Approach(value.g, target.g, rate, dt),
		Approach(value.b, target.b, rate, dt), Approach(value.a, target.a, rate, dt) };
}

inline Rect Lerp(const Rect& a, const Rect& b, float t) noexcept {
	return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.w + (b.w - a.w) * t, a.h + (b.h - a.h) * t };
}

inline Rect ScaleAround(const Rect& r, Vec2 center, float scale) noexcept {
	return { center.x + (r.x - center.x) * scale, center.y + (r.y - center.y) * scale, r.w * scale, r.h * scale };
}

// 押しっぱなしの Navigate を「最初に 1 回、delay 後は interval ごと」に変換する。
class NavigationRepeat {
public:
	float delay = 0.4f;
	float interval = 0.12f;

	// 今 Frame の方向と dt から、移動すべき方向 (無ければ None) を返す。
	NavDirection Step(NavDirection held, float dt) noexcept {
		if(held == NavDirection::None) {
			m_held = NavDirection::None;
			m_timer = 0.0f;
			return NavDirection::None;
		}
		if(held != m_held) {
			m_held = held;
			m_timer = delay;
			return held;
		}
		m_timer -= dt;
		if(m_timer <= 0.0f) {
			m_timer += interval;
			if(m_timer <= 0.0f) m_timer = interval;
			return held;
		}
		return NavDirection::None;
	}

	void Reset() noexcept {
		m_held = NavDirection::None;
		m_timer = 0.0f;
	}

private:
	NavDirection m_held = NavDirection::None;
	float m_timer = 0.0f;
};

// ---------------------------------------------------------------- Slider / Scroll

enum class SliderDirection : int { LeftToRight = 0, RightToLeft, BottomToTop, TopToBottom };

inline bool SliderIsHorizontal(SliderDirection direction) noexcept {
	return direction == SliderDirection::LeftToRight || direction == SliderDirection::RightToLeft;
}

inline float SliderClampValue(float value, float minValue, float maxValue, bool wholeNumbers) noexcept {
	const float low = (std::min)(minValue, maxValue);
	const float high = (std::max)(minValue, maxValue);
	float result = (std::clamp)(value, low, high);
	if(wholeNumbers) result = std::round(result);
	return result;
}

inline float SliderNormalized(float value, float minValue, float maxValue) noexcept {
	if(std::fabs(maxValue - minValue) < 1e-6f) return 0.0f;
	return (std::clamp)((value - minValue) / (maxValue - minValue), 0.0f, 1.0f);
}

// Slider の Rect 内の点から値を求める。
inline float SliderValueFromPoint(const Rect& rect, SliderDirection direction, float px, float py,
	float minValue, float maxValue, bool wholeNumbers) noexcept {
	float t = 0.0f;
	switch(direction) {
	case SliderDirection::LeftToRight: t = rect.w > 0.0f ? (px - rect.x) / rect.w : 0.0f; break;
	case SliderDirection::RightToLeft: t = rect.w > 0.0f ? (rect.Right() - px) / rect.w : 0.0f; break;
	case SliderDirection::BottomToTop: t = rect.h > 0.0f ? (rect.Bottom() - py) / rect.h : 0.0f; break;
	case SliderDirection::TopToBottom: t = rect.h > 0.0f ? (py - rect.y) / rect.h : 0.0f; break;
	}
	t = (std::clamp)(t, 0.0f, 1.0f);
	return SliderClampValue(minValue + (maxValue - minValue) * t, minValue, maxValue, wholeNumbers);
}

// 値 t (0..1) に対応する Fill の Rect (Slider Rect の一部)。
inline Rect SliderFillRect(const Rect& rect, SliderDirection direction, float t) noexcept {
	t = (std::clamp)(t, 0.0f, 1.0f);
	switch(direction) {
	case SliderDirection::RightToLeft: return { rect.Right() - rect.w * t, rect.y, rect.w * t, rect.h };
	case SliderDirection::BottomToTop: return { rect.x, rect.Bottom() - rect.h * t, rect.w, rect.h * t };
	case SliderDirection::TopToBottom: return { rect.x, rect.y, rect.w, rect.h * t };
	case SliderDirection::LeftToRight:
	default: return { rect.x, rect.y, rect.w * t, rect.h };
	}
}

// 値 t に対応する Handle の中心。
inline Vec2 SliderHandleCenter(const Rect& rect, SliderDirection direction, float t) noexcept {
	const Rect fill = SliderFillRect(rect, direction, t);
	const Vec2 center = rect.Center();
	switch(direction) {
	case SliderDirection::RightToLeft: return { fill.x, center.y };
	case SliderDirection::BottomToTop: return { center.x, fill.y };
	case SliderDirection::TopToBottom: return { center.x, fill.Bottom() };
	case SliderDirection::LeftToRight:
	default: return { fill.Right(), center.y };
	}
}

// Content が View より大きい分だけスクロールできる。offset は Reference Pixel (下・右が +)。
inline Vec2 ClampScrollOffset(Vec2 offset, Vec2 contentSize, Vec2 viewSize) noexcept {
	const float maxX = (std::max)(0.0f, contentSize.x - viewSize.x);
	const float maxY = (std::max)(0.0f, contentSize.y - viewSize.y);
	return { (std::clamp)(offset.x, 0.0f, maxX), (std::clamp)(offset.y, 0.0f, maxY) };
}

// target (物理ピクセル) を view に収めるために必要な offset の変化量 (物理ピクセル)。
inline Vec2 ScrollDeltaToReveal(const Rect& view, const Rect& target) noexcept {
	Vec2 delta{};
	if(target.y < view.y) delta.y = target.y - view.y;
	else if(target.Bottom() > view.Bottom()) delta.y = (std::min)(target.Bottom() - view.Bottom(), target.y - view.y);
	if(target.x < view.x) delta.x = target.x - view.x;
	else if(target.Right() > view.Right()) delta.x = (std::min)(target.Right() - view.Right(), target.x - view.x);
	return delta;
}

// ---------------------------------------------------------------- Text

// Runtime 2D (D2D DrawText) の比例フォントの概算幅。DemoHud::TextWidth と同じ表。
inline float EstimateTextWidth(std::string_view text, float size) noexcept {
	float units = 0.0f;
	for(unsigned char c : text) {
		if(c > 0x7f) units += 0.33f;
		else if(c == ' ' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == '\'' || c == '|') units += 0.37f;
		else if(c == '/' || c == '-' || c == '(' || c == ')' || c == '[' || c == ']') units += 0.40f;
		else if(c == 'I' || c == 'i' || c == 'l' || c == 'j' || c == 'f' || c == 't' || c == 'r') units += 0.30f;
		else if(c == 'M' || c == 'W' || c == 'm' || c == 'w') units += 0.84f;
		else if(c >= 'A' && c <= 'Z') units += 0.66f;
		else if(c >= 'a' && c <= 'z') units += 0.55f;
		else units += 0.62f;
	}
	return units * size;
}

// 1 行の高さの概算 (Yu Gothic UI の ascent + descent)。
inline float EstimateLineHeight(float size) noexcept { return size * 1.33f; }

enum class TextAlignH : int { Left = 0, Center = 1, Right = 2 };
enum class TextAlignV : int { Top = 0, Middle = 1, Bottom = 2 };

// 文字列の左上の描画位置。
inline Vec2 TextOrigin(const Rect& rect, std::string_view text, float size, TextAlignH h, TextAlignV v) noexcept {
	const float width = EstimateTextWidth(text, size);
	const float height = EstimateLineHeight(size);
	Vec2 origin{ rect.x, rect.y };
	if(h == TextAlignH::Center) origin.x = rect.x + rect.w * 0.5f - width * 0.5f;
	else if(h == TextAlignH::Right) origin.x = rect.Right() - width;
	if(v == TextAlignV::Middle) origin.y = rect.y + (rect.h - height) * 0.5f;
	else if(v == TextAlignV::Bottom) origin.y = rect.Bottom() - height;
	return origin;
}

} // namespace ui
