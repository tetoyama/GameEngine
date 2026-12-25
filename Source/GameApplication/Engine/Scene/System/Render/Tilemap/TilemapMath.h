// =======================================================================
//
// TilemapMath.h
//
// タイルマップの計算 (描画や物理に依存しない)。
//
//   ・行 0 がいちばん上。Scene の文字列を、そのまま見た目の並びで読めるようにするため。
//   ・座標は 1 マス = 1、原点は左下、上が +y。
//   ・タイル番号は、素材の画像の左上が 0 で、右へ、次に下へ。-1 は空。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tilemap {

inline constexpr int kEmpty = -1;

// 1 行の文字列 "0 1 . . 12" を番号へ。空白で区切り、"." は空。列が足りなければ空で埋め、余りは捨てる。
inline std::vector<int> ParseRow(std::string_view text, int columns){
	std::vector<int> row;
	size_t at = 0;
	while(at < text.size() && static_cast<int>(row.size()) < columns){
		while(at < text.size() && (text[at] == ' ' || text[at] == ',' || text[at] == '\t')) ++at;
		if(at >= text.size()) break;
		int value = 0;
		bool number = true;
		size_t digits = 0;
		for(; at < text.size() && text[at] != ' ' && text[at] != ',' && text[at] != '\t'; ++at, ++digits){
			if(text[at] < '0' || text[at] > '9' || digits >= 6) number = false;
			else value = value * 10 + (text[at] - '0');
		}
		row.push_back(number ? value : kEmpty);
	}
	row.resize(static_cast<size_t>((std::max)(columns, 0)), kEmpty);
	return row;
}

inline std::string FormatRow(const int* tiles, int columns){
	std::string text;
	for(int c = 0; c < columns; ++c){
		if(c) text += ' ';
		text += tiles[c] < 0 ? std::string(".") : std::to_string(tiles[c]);
	}
	return text;
}

struct UV { float u0 = 0, v0 = 0, u1 = 1, v1 = 1; };

// 素材の画像の中の 1 タイル。inset は端を内側へ寄せる量 (画像全体を 1 とした長さ)。隣のタイルの色がにじむのを防ぐ。
inline UV TileUV(int tile, int atlasColumns, int atlasRows, float insetU, float insetV){
	atlasColumns = (std::max)(atlasColumns, 1);
	atlasRows = (std::max)(atlasRows, 1);
	const int column = tile % atlasColumns, row = (tile / atlasColumns) % atlasRows;
	const float w = 1.0f / static_cast<float>(atlasColumns), h = 1.0f / static_cast<float>(atlasRows);
	insetU = (std::min)(insetU, w * 0.49f);
	insetV = (std::min)(insetV, h * 0.49f);
	return {static_cast<float>(column) * w + insetU, static_cast<float>(row) * h + insetV,
		static_cast<float>(column + 1) * w - insetU, static_cast<float>(row + 1) * h - insetV};
}

// 通れるマスに面した辺。(nx, ny) は、外側 (通れる側) を向く。
struct Edge { int x0, y0, x1, y1, nx, ny; };

// 壁のマスの外周だけを、まっすぐ続く限り 1 本にまとめて返す。
// マスごとの箱にすると、並んだ箱の継ぎ目に引っ掛かるため。
inline std::vector<Edge> SolidEdges(int columns, int rows, const std::function<bool(int, int)>& solidAt){
	std::vector<Edge> edges;
	const auto solid = [&](int c, int r){ return c >= 0 && r >= 0 && c < columns && r < rows && solidAt(c, r); };
	for(int r = 0; r < rows; ++r) for(const int side : {-1, 1}){         // 上の行 (r-1) に面する辺と、下の行に面する辺
		const int y = side < 0 ? rows - r : rows - r - 1;
		for(int c = 0; c < columns;){
			if(!solid(c, r) || solid(c, r + side)){ ++c; continue; }
			const int start = c;
			while(c < columns && solid(c, r) && !solid(c, r + side)) ++c;
			edges.push_back({start, y, c, y, 0, -side});
		}
	}
	for(int c = 0; c < columns; ++c) for(const int side : {-1, 1}){
		const int x = side < 0 ? c : c + 1;
		for(int r = 0; r < rows;){
			if(!solid(c, r) || solid(c + side, r)){ ++r; continue; }
			const int start = r;
			while(r < rows && solid(c, r) && !solid(c + side, r)) ++r;
			edges.push_back({x, rows - r, x, rows - start, side, 0});
		}
	}
	return edges;
}

// 大きさを変える。左下を基準にする (原点が左下なので、残ったマスの位置は動かない)。
inline std::vector<int> Resize(const std::vector<int>& tiles, int columns, int rows, int newColumns, int newRows){
	std::vector<int> result(static_cast<size_t>(newColumns) * static_cast<size_t>(newRows), kEmpty);
	if(tiles.size() != static_cast<size_t>(columns) * static_cast<size_t>(rows)) return result;
	for(int up = 0; up < (std::min)(rows, newRows); ++up) for(int c = 0; c < (std::min)(columns, newColumns); ++c){
		result[static_cast<size_t>(newRows - 1 - up) * static_cast<size_t>(newColumns) + static_cast<size_t>(c)] =
			tiles[static_cast<size_t>(rows - 1 - up) * static_cast<size_t>(columns) + static_cast<size_t>(c)];
	}
	return result;
}

// 続いている同じ番号のマスを塗り替える。
inline void Fill(std::vector<int>& tiles, int columns, int rows, int c, int r, int tile){
	if(c < 0 || r < 0 || c >= columns || r >= rows) return;
	const auto at = [&](int x, int y) -> int& { return tiles[static_cast<size_t>(y) * static_cast<size_t>(columns) + static_cast<size_t>(x)]; };
	const int from = at(c, r);
	if(from == tile) return;
	std::vector<std::pair<int, int>> open{{c, r}};
	at(c, r) = tile;
	while(!open.empty()){
		const auto [x, y] = open.back();
		open.pop_back();
		for(const auto& [nx, ny] : {std::pair{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}}){
			if(nx < 0 || ny < 0 || nx >= columns || ny >= rows || at(nx, ny) != from) continue;
			at(nx, ny) = tile;
			open.push_back({nx, ny});
		}
	}
}

} // namespace tilemap
