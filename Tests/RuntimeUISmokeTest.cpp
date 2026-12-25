// Runtime UI smoke test (ISSUE-059): RectTransform resolution, CanvasScaler, layout groups
// (Horizontal / Vertical / Grid with padding, spacing, child alignment, expand, preferred size),
// hit testing in draw order (overlap, clip, raycast targets), focus navigation (automatic neighbours,
// key repeat), slider / scroll math and the text placement used by the PrismRun result panel.
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test RuntimeUISmokeTest

#include "System/UI/UILayoutMath.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace ui;

namespace {

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

bool Near(float a, float b, float epsilon = 1e-3f) { return std::fabs(a - b) <= epsilon; }

bool SameRect(const Rect& r, float x, float y, float w, float h, float epsilon = 1e-3f) {
	const bool same = Near(r.x, x, epsilon) && Near(r.y, y, epsilon) && Near(r.w, w, epsilon) && Near(r.h, h, epsilon);
	if(!same) std::fprintf(stderr, "rect (%.3f %.3f %.3f %.3f) != (%.3f %.3f %.3f %.3f)\n", r.x, r.y, r.w, r.h, x, y, w, h);
	return same;
}

RectSpec Spec(Vec2 anchorMin, Vec2 anchorMax, Vec2 pivot, Vec2 position, Vec2 size) {
	RectSpec spec;
	spec.anchorMin = anchorMin;
	spec.anchorMax = anchorMax;
	spec.pivot = pivot;
	spec.anchoredPosition = position;
	spec.sizeDelta = size;
	return spec;
}

void TestRectResolution() {
	const Rect screen{ 0, 0, 1280, 720 };
	// Centered card (PrismRun result card: CardX/CardY).
	const Rect card = ResolveRect(screen, Spec({ 0.5f, 0.5f }, { 0.5f, 0.5f }, { 0.5f, 0.5f }, {}, { 500, 300 }), 1.0f);
	CHECK(SameRect(card, 390, 210, 500, 300));
	// Stretch to the parent.
	CHECK(SameRect(ResolveRect(card, Spec({ 0, 0 }, { 1, 1 }, { 0.5f, 0.5f }, {}, {}), 1.0f), 390, 210, 500, 300));
	// Top strip and bottom strip (anchored to an edge, stretched horizontally).
	CHECK(SameRect(ResolveRect(card, Spec({ 0, 0 }, { 1, 0 }, { 0.5f, 0 }, {}, { 0, 5 }), 1.0f), 390, 210, 500, 5));
	CHECK(SameRect(ResolveRect(card, Spec({ 0, 1 }, { 1, 1 }, { 0.5f, 1 }, {}, { 0, 3 }), 1.0f), 390, 507, 500, 3));
	// Reference pixels are scaled; anchors are not.
	CHECK(SameRect(ResolveRect({ 0, 0, 2560, 1440 }, Spec({ 0, 0 }, { 0, 0 }, { 0, 0 }, { 10, 20 }, { 100, 50 }), 2.0f), 20, 40, 200, 100));
	CHECK(SameRect(ResolveRect({ 0, 0, 2560, 1440 }, Spec({ 1, 1 }, { 1, 1 }, { 1, 1 }, { -10, -10 }, { 100, 50 }), 2.0f), 2340, 1320, 200, 100));
	// Inset stretch: sizeDelta -120 keeps 60 px on both sides.
	CHECK(SameRect(ResolveRect(card, Spec({ 0, 0 }, { 1, 0 }, { 0.5f, 0 }, { 0, 96 }, { -120, 144 }), 1.0f), 450, 306, 380, 144));
	// Negative sizes clamp to zero.
	CHECK(ResolveRect(card, Spec({ 0, 0 }, { 0, 0 }, { 0, 0 }, {}, { -10, -10 }), 1.0f).Empty());
	// Fit to content keeps the pivot in place.
	CHECK(SameRect(ResizeAroundPivot({ 100, 100, 200, 100 }, { 0.5f, 0 }, 200, 300), 100, 100, 200, 300));
	CHECK(SameRect(ResizeAroundPivot({ 100, 100, 200, 100 }, { 0.5f, 0.5f }, 100, 100), 150, 100, 100, 100));
}

void TestCanvasScaler() {
	ScalerSettings scaler;
	scaler.referenceResolution = { 1280, 720 };
	scaler.match = 0.5f;
	CHECK(Near(CanvasScaleFactor(scaler, 1280, 720), 1.0f));
	CHECK(Near(CanvasScaleFactor(scaler, 2560, 1440), 2.0f));
	CHECK(Near(CanvasScaleFactor(scaler, 640, 360), 0.5f));
	scaler.match = 0.0f;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), 1.5f));
	scaler.match = 1.0f;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), 1.0f));
	scaler.match = 0.5f;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), std::sqrt(1.5f)));
	scaler.matchMode = ScreenMatchMode::Expand;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), 1.0f));
	CHECK(Near(CanvasScaleFactor(scaler, 1280, 1440), 1.0f));
	scaler.matchMode = ScreenMatchMode::Shrink;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), 1.5f));
	scaler.mode = ScaleMode::ConstantPixelSize;
	scaler.constantScale = 1.25f;
	CHECK(Near(CanvasScaleFactor(scaler, 1920, 720), 1.25f));
	scaler.mode = ScaleMode::ScaleWithScreenSize;
	CHECK(Near(CanvasScaleFactor(scaler, 0, 720), 1.0f)); // degenerate screen
}

void TestHorizontalLayout() {
	LayoutSettings layout;
	layout.kind = LayoutKind::Horizontal;
	layout.padding = { 10, 10, 5, 5 };
	layout.spacing = { 10, 0 };
	const Rect area{ 0, 0, 400, 100 };
	const std::vector<Vec2> sizes{ { 50, 20 }, { 80, 30 }, { 60, 40 } };

	std::vector<Rect> rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(rects.size() == 3);
	CHECK(SameRect(rects[0], 10, 5, 50, 20));
	CHECK(SameRect(rects[1], 70, 5, 80, 30));
	CHECK(SameRect(rects[2], 160, 5, 60, 40));

	layout.alignment = ChildAlignment::MiddleCenter;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[0], 95, 40, 50, 20));
	CHECK(SameRect(rects[1], 155, 35, 80, 30));
	CHECK(SameRect(rects[2], 245, 30, 60, 40));

	layout.alignment = ChildAlignment::LowerRight;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[0], 180, 75, 50, 20));
	CHECK(SameRect(rects[2], 330, 55, 60, 40));

	// Expand: the free width is shared, and the height fills the inner area.
	layout.alignment = ChildAlignment::UpperLeft;
	layout.controlChildWidth = layout.forceExpandWidth = true;
	layout.controlChildHeight = layout.forceExpandHeight = true;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	const float extra = (380.0f - 210.0f) / 3.0f;
	CHECK(SameRect(rects[0], 10, 5, 50 + extra, 90));
	CHECK(SameRect(rects[1], 10 + 50 + extra + 10, 5, 80 + extra, 90));
	CHECK(Near(rects[2].Right(), 390.0f));
	// Force expand without control keeps the preferred sizes.
	layout.controlChildWidth = false;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[1], 70, 5, 80, 90));

	// Preferred size and the scale factor (padding / spacing are reference pixels).
	LayoutSettings plain;
	plain.kind = LayoutKind::Horizontal;
	plain.padding = { 10, 10, 5, 5 };
	plain.spacing = { 10, 0 };
	const Vec2 preferred = PreferredLayoutSize(plain, sizes, 1.0f);
	CHECK(Near(preferred.x, 230.0f) && Near(preferred.y, 50.0f));
	const std::vector<Vec2> doubled{ { 100, 40 }, { 160, 60 }, { 120, 80 } };
	rects = ComputeLayout({ 0, 0, 800, 200 }, plain, doubled, 2.0f);
	CHECK(SameRect(rects[0], 20, 10, 100, 40));
	CHECK(SameRect(rects[1], 140, 10, 160, 60));
	CHECK(SameRect(rects[2], 320, 10, 120, 80));
	CHECK(ComputeLayout(area, plain, {}, 1.0f).empty());
}

void TestVerticalLayout() {
	LayoutSettings layout;
	layout.kind = LayoutKind::Vertical;
	layout.spacing = { 0, 8 };
	layout.alignment = ChildAlignment::UpperCenter;
	const Rect area{ 100, 50, 200, 300 };
	const std::vector<Vec2> sizes{ { 100, 40 }, { 150, 40 } };
	std::vector<Rect> rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[0], 150, 50, 100, 40));
	CHECK(SameRect(rects[1], 125, 98, 150, 40));

	layout.alignment = ChildAlignment::LowerRight;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[0], 200, 262, 100, 40));
	CHECK(SameRect(rects[1], 150, 310, 150, 40));

	layout.alignment = ChildAlignment::UpperLeft;
	layout.controlChildWidth = layout.forceExpandWidth = true;
	rects = ComputeLayout(area, layout, sizes, 1.0f);
	CHECK(SameRect(rects[0], 100, 50, 200, 40));
	CHECK(SameRect(rects[1], 100, 98, 200, 40));

	const Vec2 preferred = PreferredLayoutSize(layout, sizes, 1.0f);
	CHECK(Near(preferred.x, 150.0f) && Near(preferred.y, 88.0f));
}

void TestGridLayout() {
	LayoutSettings layout;
	layout.kind = LayoutKind::Grid;
	layout.cellSize = { 100, 50 };
	layout.spacing = { 10, 10 };
	const std::vector<Vec2> seven(7, Vec2{ 1, 1 }); // grid cells ignore the children's own sizes

	// Flexible: as many columns as fit (330 + 10) / 110 = 3.
	std::vector<Rect> rects = ComputeLayout({ 0, 0, 330, 500 }, layout, seven, 1.0f);
	CHECK(rects.size() == 7);
	CHECK(SameRect(rects[0], 0, 0, 100, 50));
	CHECK(SameRect(rects[2], 220, 0, 100, 50));
	CHECK(SameRect(rects[4], 110, 60, 100, 50));
	CHECK(SameRect(rects[6], 0, 120, 100, 50));
	const Vec2 preferred = PreferredLayoutSize(layout, seven, 1.0f, 330.0f);
	CHECK(Near(preferred.x, 320.0f) && Near(preferred.y, 170.0f));

	// Fixed column count, centered block.
	layout.constraint = GridConstraint::FixedColumnCount;
	layout.constraintCount = 2;
	layout.alignment = ChildAlignment::MiddleCenter;
	const std::vector<Vec2> three(3, Vec2{});
	rects = ComputeLayout({ 0, 0, 400, 400 }, layout, three, 1.0f);
	CHECK(SameRect(rects[0], 95, 145, 100, 50));
	CHECK(SameRect(rects[1], 205, 145, 100, 50));
	CHECK(SameRect(rects[2], 95, 205, 100, 50));

	// Fixed row count fills column by column.
	layout.constraint = GridConstraint::FixedRowCount;
	layout.alignment = ChildAlignment::UpperLeft;
	const std::vector<Vec2> five(5, Vec2{});
	const GridShape shape = ComputeGridShape(layout, 5, 1000, 1000, 1.0f);
	CHECK(shape.rows == 2 && shape.columns == 3);
	rects = ComputeLayout({ 0, 0, 1000, 1000 }, layout, five, 1.0f);
	CHECK(SameRect(rects[1], 0, 60, 100, 50));
	CHECK(SameRect(rects[2], 110, 0, 100, 50));

	// Padding and scale.
	layout.constraint = GridConstraint::Flexible;
	layout.padding = { 4, 4, 6, 6 };
	rects = ComputeLayout({ 0, 0, 1000, 1000 }, layout, three, 2.0f);
	CHECK(SameRect(rects[0], 8, 12, 200, 100));
	CHECK(SameRect(rects[1], 228, 12, 200, 100));
}

void TestDrawOrderAndHitTest() {
	// Pre-order, siblings and roots by index.
	CHECK((HierarchyDrawOrder({ -1, 0, 1, 2, -1 }) == std::vector<int>{ 0, 1, 2, 3, 4 }));
	CHECK((HierarchyDrawOrder({ -1, 3, -1, 0 }) == std::vector<int>{ 0, 3, 1, 2 }));
	CHECK((HierarchyDrawOrder({ 2, 2, -1, 1 }) == std::vector<int>{ 2, 0, 1, 3 }));
	CHECK((HierarchyDrawOrder({ 1, 0 }).size() <= 2)); // a cycle must not loop forever

	// Draw order: panel, button, label (not a raycast target), overlay drawn last.
	std::vector<HitCandidate> candidates{
		{ { 100, 100, 400, 300 }, {}, false, true },   // 0 panel
		{ { 150, 150, 100, 40 }, {}, false, true },    // 1 button
		{ { 150, 150, 100, 40 }, {}, false, false },   // 2 label
		{ { 0, 0, 200, 200 }, {}, false, true },       // 3 overlay (topmost)
	};
	CHECK(HitTest(candidates, 160, 160) == 3);   // the overlay covers the button there
	CHECK(HitTest(candidates, 240, 170) == 1);   // label is skipped, the button behind it wins
	CHECK(HitTest(candidates, 300, 300) == 0);
	CHECK(HitTest(candidates, 600, 600) == -1);
	CHECK(HitTest(candidates, 250, 170) == 0);   // right edge is exclusive
	CHECK(HitTest(candidates, 150, 150) == 3);   // left / top edges are inclusive

	// A scroll view clips its content: outside the clip the button is not hit.
	candidates[1].hasClip = true;
	candidates[1].clip = { 100, 100, 120, 100 };
	CHECK(HitTest(candidates, 230, 160) == 0);
	CHECK(HitTest(candidates, 210, 160) == 1);
	CHECK(HitTest(candidates, 190, 160) == 3);
	candidates[3].raycastTarget = false;
	CHECK(HitTest(candidates, 190, 160) == 1);
	CHECK(HitTest({}, 0, 0) == -1);
}

void TestNavigation() {
	CHECK(DirectionFromVector(0, 1) == NavDirection::Up);
	CHECK(DirectionFromVector(0.3f, -0.9f) == NavDirection::Down);
	CHECK(DirectionFromVector(-1, 0.5f) == NavDirection::Left);
	CHECK(DirectionFromVector(0.2f, 0.1f) == NavDirection::None);

	// 3 x 2 buttons.
	const std::vector<Rect> grid{
		{ 0, 0, 100, 40 }, { 120, 0, 100, 40 }, { 240, 0, 100, 40 },
		{ 0, 60, 100, 40 }, { 120, 60, 100, 40 }, { 240, 60, 100, 40 },
	};
	CHECK(FindNavigationTarget(grid, 0, NavDirection::Right) == 1);
	CHECK(FindNavigationTarget(grid, 0, NavDirection::Down) == 3);
	CHECK(FindNavigationTarget(grid, 0, NavDirection::Left) == -1);
	CHECK(FindNavigationTarget(grid, 0, NavDirection::Up) == -1);
	CHECK(FindNavigationTarget(grid, 4, NavDirection::Up) == 1);
	CHECK(FindNavigationTarget(grid, 4, NavDirection::Left) == 3);
	CHECK(FindNavigationTarget(grid, 4, NavDirection::Right) == 5);
	CHECK(FindNavigationTarget(grid, 2, NavDirection::Down) == 5);
	CHECK(FindNavigationTarget(grid, 2, NavDirection::None) == -1);
	CHECK(FindNavigationTarget(grid, 9, NavDirection::Down) == -1);

	// Straight below beats a nearer diagonal (dot / distance^2).
	const std::vector<Rect> mixed{ { 0, 0, 100, 40 }, { 0, 200, 100, 40 }, { 130, 70, 100, 40 } };
	CHECK(FindNavigationTarget(mixed, 0, NavDirection::Down) == 1);
	CHECK(FindNavigationTarget(mixed, 0, NavDirection::Right) == 2);

	// Key repeat: first press moves at once, then after the delay every interval.
	NavigationRepeat repeat;
	repeat.delay = 0.5f;
	repeat.interval = 0.25f;
	const float dt = 0.125f;
	std::vector<NavDirection> steps;
	for(int i = 0; i < 7; ++i) steps.push_back(repeat.Step(NavDirection::Right, dt));
	CHECK(steps[0] == NavDirection::Right);
	CHECK(steps[1] == NavDirection::None && steps[2] == NavDirection::None && steps[3] == NavDirection::None);
	CHECK(steps[4] == NavDirection::Right);
	CHECK(steps[5] == NavDirection::None);
	CHECK(steps[6] == NavDirection::Right);
	CHECK(repeat.Step(NavDirection::Down, dt) == NavDirection::Down);  // a new direction moves at once
	CHECK(repeat.Step(NavDirection::None, dt) == NavDirection::None);
	CHECK(repeat.Step(NavDirection::Down, dt) == NavDirection::Down);  // released and pressed again
}

void TestSliderAndScroll() {
	const Rect horizontal{ 100, 0, 200, 20 };
	CHECK(Near(SliderValueFromPoint(horizontal, SliderDirection::LeftToRight, 150, 10, 0, 10, false), 2.5f));
	CHECK(Near(SliderValueFromPoint(horizontal, SliderDirection::LeftToRight, 150, 10, 0, 10, true), 3.0f));
	CHECK(Near(SliderValueFromPoint(horizontal, SliderDirection::RightToLeft, 150, 10, 0, 10, false), 7.5f));
	CHECK(Near(SliderValueFromPoint(horizontal, SliderDirection::LeftToRight, -50, 10, 0, 10, false), 0.0f));
	CHECK(Near(SliderValueFromPoint(horizontal, SliderDirection::LeftToRight, 900, 10, 0, 10, false), 10.0f));
	const Rect vertical{ 0, 100, 20, 200 };
	CHECK(Near(SliderValueFromPoint(vertical, SliderDirection::BottomToTop, 10, 150, 0, 1, false), 0.75f));
	CHECK(Near(SliderValueFromPoint(vertical, SliderDirection::TopToBottom, 10, 150, 0, 1, false), 0.25f));
	CHECK(Near(SliderNormalized(5, 0, 10), 0.5f));
	CHECK(Near(SliderNormalized(5, 5, 5), 0.0f));
	CHECK(Near(SliderClampValue(12, 0, 10, false), 10.0f));
	CHECK(SameRect(SliderFillRect(horizontal, SliderDirection::LeftToRight, 0.25f), 100, 0, 50, 20));
	CHECK(SameRect(SliderFillRect(horizontal, SliderDirection::RightToLeft, 0.25f), 250, 0, 50, 20));
	CHECK(SameRect(SliderFillRect(vertical, SliderDirection::BottomToTop, 0.25f), 0, 250, 20, 50));
	const Vec2 handle = SliderHandleCenter(horizontal, SliderDirection::LeftToRight, 0.25f);
	CHECK(Near(handle.x, 150.0f) && Near(handle.y, 10.0f));

	Vec2 offset = ClampScrollOffset({ 0, 500 }, { 300, 800 }, { 300, 400 });
	CHECK(Near(offset.y, 400.0f) && Near(offset.x, 0.0f));
	offset = ClampScrollOffset({ -20, -5 }, { 300, 800 }, { 300, 400 });
	CHECK(Near(offset.y, 0.0f) && Near(offset.x, 0.0f));
	offset = ClampScrollOffset({ 0, 50 }, { 300, 100 }, { 300, 400 });
	CHECK(Near(offset.y, 0.0f));
	const Rect view{ 0, 0, 300, 400 };
	CHECK(Near(ScrollDeltaToReveal(view, { 0, 450, 300, 40 }).y, 90.0f));
	CHECK(Near(ScrollDeltaToReveal(view, { 0, -30, 300, 40 }).y, -30.0f));
	CHECK(Near(ScrollDeltaToReveal(view, { 0, 100, 300, 40 }).y, 0.0f));

	CHECK(SameRect(Intersect({ 0, 0, 100, 100 }, { 50, 50, 100, 100 }), 50, 50, 50, 50));
	CHECK(Intersect({ 0, 0, 10, 10 }, { 50, 50, 10, 10 }).Empty());
	CHECK(InsideOf({ 10, 10, 20, 20 }, { 0, 0, 100, 100 }));
	CHECK(!InsideOf({ 90, 10, 20, 20 }, { 0, 0, 100, 100 }));
}

// The PrismRun result panel rebuilt with widgets must land where DemoHud drew it.
void TestPrismRunResultPanelMatchesHud() {
	const Rect screen{ 0, 0, 1280, 720 };
	const Rect card = ResolveRect(screen, Spec({ 0.5f, 0.5f }, { 0.5f, 0.5f }, { 0.5f, 0.5f }, {}, { 500, 300 }), 1.0f);
	const float x = (1280.0f - 500.0f) * 0.5f, y = (720.0f - 300.0f) * 0.5f;   // DemoHud::CardX / CardY

	// Title: TextCenter("TIME UP", 640, y + 24, 46).
	const Rect title = ResolveRect(card, Spec({ 0, 0 }, { 1, 0 }, { 0.5f, 0 }, { 0, 24 }, { 0, 56 }), 1.0f);
	const Vec2 titleOrigin = TextOrigin(title, "TIME UP", 46, TextAlignH::Center, TextAlignV::Top);
	CHECK(Near(titleOrigin.x, 640.0f - EstimateTextWidth("TIME UP", 46) * 0.5f));
	CHECK(Near(titleOrigin.y, y + 24.0f));

	// Rows: a vertical layout of 36 px rows; label Text(x + 60, ry, 18), value TextRight(x + w - 60, ry - 4, 24).
	const Rect rows = ResolveRect(card, Spec({ 0, 0 }, { 1, 0 }, { 0.5f, 0 }, { 0, 96 }, { -120, 144 }), 1.0f);
	LayoutSettings layout;
	layout.kind = LayoutKind::Vertical;
	layout.controlChildWidth = layout.forceExpandWidth = true;
	const std::vector<Rect> rowRects = ComputeLayout(rows, layout, std::vector<Vec2>(4, Vec2{ 0, 36 }), 1.0f);
	for(int i = 0; i < 4; ++i) {
		const float ry = y + 100.0f + 36.0f * static_cast<float>(i);
		const Rect label = ResolveRect(rowRects[static_cast<size_t>(i)], Spec({ 0, 0 }, { 1, 0 }, { 0, 0 }, { 0, 4 }, { 0, 24 }), 1.0f);
		const Vec2 labelOrigin = TextOrigin(label, "SCORE", 18, TextAlignH::Left, TextAlignV::Top);
		CHECK(Near(labelOrigin.x, x + 60.0f) && Near(labelOrigin.y, ry));
		const Rect value = ResolveRect(rowRects[static_cast<size_t>(i)], Spec({ 0, 0 }, { 1, 0 }, { 0, 0 }, {}, { 0, 30 }), 1.0f);
		const Vec2 valueOrigin = TextOrigin(value, "29500", 24, TextAlignH::Right, TextAlignV::Top);
		CHECK(Near(valueOrigin.x, x + 500.0f - 60.0f - EstimateTextWidth("29500", 24)) && Near(valueOrigin.y, ry - 4.0f));
	}
	CHECK(Near(EstimateTextWidth("SCORE", 18), 5 * 0.66f * 18));
	const Vec2 middle = TextOrigin({ 0, 0, 100, 40 }, "A", 10, TextAlignH::Left, TextAlignV::Middle);
	CHECK(Near(middle.y, (40.0f - EstimateLineHeight(10)) * 0.5f));
}

// Press / hover feedback: the spring overshoots a little, settles exactly, and looks the same at any frame rate.
void TestFeedbackMotion() {
	float peak[2] = {};
	const float rates[2] = { 1.0f / 60.0f, 1.0f / 144.0f };
	for(int i = 0; i < 2; ++i) {
		Spring spring;
		spring.value = 0.95f;
		for(float t = 0.0f; t < 1.0f; t += rates[i]) {
			spring.Step(1.0f, rates[i]);
			peak[i] = (std::max)(peak[i], spring.value);
		}
		CHECK(spring.value == 1.0f && spring.speed == 0.0f);
		CHECK(peak[i] > 1.001f && peak[i] < 1.02f);
	}
	CHECK(Near(peak[0], peak[1], 2e-3f));
	Spring slow;
	slow.value = 0.0f;
	for(int i = 0; i < 40; ++i) slow.Step(1.0f, 5.0f);      // a long hitch must not blow up
	CHECK(slow.value == 1.0f);
	CHECK(Near(Approach(Approach(0.0f, 1.0f, 18.0f, 0.02f), 1.0f, 18.0f, 0.02f), Approach(0.0f, 1.0f, 18.0f, 0.04f)));
	CHECK(Approach(0.9999f, 1.0f, 18.0f, 0.001f) == 1.0f);
	CHECK(SameRect(ScaleAround({ 100, 100, 200, 100 }, { 200, 150 }, 1.1f), 90, 95, 220, 110));
	CHECK(SameRect(Lerp({ 0, 0, 10, 10 }, { 100, 50, 30, 20 }, 0.5f), 50, 25, 20, 15));
}

} // namespace

int main() {
	TestFeedbackMotion();
	TestRectResolution();
	TestCanvasScaler();
	TestHorizontalLayout();
	TestVerticalLayout();
	TestGridLayout();
	TestDrawOrderAndHitTest();
	TestNavigation();
	TestSliderAndScroll();
	TestPrismRunResultPanelMatchesHud();
	std::printf("RuntimeUISmokeTest: all checks passed\n");
	return 0;
}
