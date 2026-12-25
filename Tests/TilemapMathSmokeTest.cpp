// TilemapMath.h: タイルマップの読み書き、画像の切り出し、当たり判定の外周。
#include "Engine/Scene/System/Render/Tilemap/TilemapMath.h"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void Check(bool ok, const char* what){
	if(ok) return;
	++failures;
	std::printf("FAILED: %s\n", what);
}
bool Near(float a, float b){ return std::fabs(a - b) < 1e-5f; }
}

int main(){
	using namespace tilemap;
	const std::vector<int> row = ParseRow("0 1 . 12", 6);
	Check(row == std::vector<int>({0, 1, -1, 12, -1, -1}), "short row is padded with empty cells");
	Check(ParseRow("3,4  5 6", 3) == std::vector<int>({3, 4, 5}), "commas, extra spaces and extra cells");
	Check(ParseRow("x 99999999 -3", 3) == std::vector<int>({-1, -1, -1}), "bad cells are empty");
	Check(FormatRow(row.data(), 6) == "0 1 . 12 . .", "format");
	Check(ParseRow(FormatRow(row.data(), 6), 6) == row, "round trip");

	const UV uv = TileUV(5, 4, 2, 0.01f, 0.02f);   // 2 行目の 2 番目
	Check(Near(uv.u0, 0.26f) && Near(uv.u1, 0.49f) && Near(uv.v0, 0.52f) && Near(uv.v1, 0.98f), "tile uv");
	const UV thin = TileUV(0, 1, 1, 9.0f, 9.0f);
	Check(thin.u0 < thin.u1 && thin.v0 < thin.v1, "inset never flips a tile");

	// 3x2:  # . .      上の段は左だけ、下の段は 3 つとも壁。
	//       # # #
	const std::vector<int> map = {1, -1, -1, 1, 1, 1};
	const auto edges = SolidEdges(3, 2, [&](int c, int r){ return map[static_cast<size_t>(r * 3 + c)] >= 0; });
	const auto has = [&](Edge e){
		for(const Edge& x : edges) if(x.x0 == e.x0 && x.y0 == e.y0 && x.x1 == e.x1 && x.y1 == e.y1 && x.nx == e.nx && x.ny == e.ny) return true;
		return false;
	};
	Check(edges.size() == 6, "an L shape has six sides");
	Check(has({0, 0, 3, 0, 0, -1}), "bottom is one edge");
	Check(has({1, 1, 3, 1, 0, 1}), "the low step is one edge");
	Check(has({0, 2, 1, 2, 0, 1}), "the high step");
	Check(has({0, 0, 0, 2, -1, 0}), "left wall is one edge");
	Check(has({1, 1, 1, 2, 1, 0}) && has({3, 0, 3, 1, 1, 0}), "right walls");
	Check(SolidEdges(4, 4, [](int, int){ return false; }).empty(), "no walls, no edges");

	const std::vector<int> grown = Resize(map, 3, 2, 4, 3);
	Check(grown == std::vector<int>({-1, -1, -1, -1, 1, -1, -1, -1, 1, 1, 1, -1}), "growing keeps the bottom left");
	Check(Resize(grown, 4, 3, 3, 2) == map, "shrinking back");

	std::vector<int> paint = map;
	Fill(paint, 3, 2, 2, 0, 7);
	Check(paint == std::vector<int>({1, 7, 7, 1, 1, 1}), "fill stops at other tiles");
	Fill(paint, 3, 2, 0, 0, 1);
	Fill(paint, 3, 2, 9, 9, 1);
	Check(paint == std::vector<int>({1, 7, 7, 1, 1, 1}), "nothing to fill");

	if(failures == 0) std::printf("TilemapMathSmokeTest passed\n");
	return failures == 0 ? 0 : 1;
}
