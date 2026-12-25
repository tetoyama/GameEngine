// =======================================================================
//
// tilemapComponent.h
//
// 2D のタイルマップ。TextureComponent (並んだタイルの画像) と同じ Entity に付ける。
//
//   ・原点が左下、右が +x、上が +y、手前が -z。平行投影の CameraComponent (Orthographic) で見る。
//   ・Tiles は 1 行 1 文字列で、いちばん上の行から。"." は空。Scene のファイルを直接書き換えてもよい。
//   ・ColliderComponent の Mesh 形を付けると、空でないマスの外周が壁や床になる (PassThrough のタイルは除く)。
//   ・遊んでいる間に SetTile すると、描画と当たり判定の両方が変わる (掘れる地面など)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Backends/myVector3.h"
#include "Scene/Component/meshRendererComponent.h"
#include "Scene/System/Render/Tilemap/TilemapMath.h"
#include "scene.h"

struct TilemapComponent {
	static constexpr int kMaxSide = 1024;

	int columns = 16, rows = 9;
	float tileSize = 1.0f;                  // 1 マスの長さ (m)
	int atlasColumns = 8, atlasRows = 8;    // 画像の中のタイルの並び
	float colliderDepth = 2.0f;             // 当たり判定の奥行き (m)。z = 0 を中心に前後へ
	std::vector<int> passThrough;           // 当たらないタイル (草、背景など)
	std::vector<int> tiles = std::vector<int>(16 * 9, tilemap::kEmpty);   // 上の行から。変えたら Touch() を呼ぶ

	// ---- 実行時 (保存しない) ----
	std::uint64_t revision = 1;
	std::uint64_t builtRevision = 0;
	std::uint64_t builtTexture = 0;
	std::shared_ptr<MeshRendererComponent> meshRenderer;

	void Touch(){ ++revision; }
	bool Inside(int column, int row) const { return column >= 0 && row >= 0 && column < columns && row < rows; }
	int GetTile(int column, int row) const {
		const size_t at = Index(column, row);
		return Inside(column, row) && at < tiles.size() ? tiles[at] : tilemap::kEmpty;
	}
	void SetTile(int column, int row, int tile){
		const size_t at = Index(column, row);
		if(!Inside(column, row) || at >= tiles.size() || tiles[at] == tile) return;
		tiles[at] = tile;
		Touch();
	}
	bool IsSolid(int column, int row) const {
		const int tile = GetTile(column, row);
		return tile >= 0 && std::find(passThrough.begin(), passThrough.end(), tile) == passThrough.end();
	}
	// Entity から見た位置 (scale と回転を外した座標) のマス。
	std::pair<int, int> CellAt(float localX, float localY) const {
		return {static_cast<int>(std::floor(localX / tileSize)), rows - 1 - static_cast<int>(std::floor(localY / tileSize))};
	}
	void ResizeTo(int newColumns, int newRows){
		newColumns = (std::clamp)(newColumns, 1, kMaxSide);
		newRows = (std::clamp)(newRows, 1, kMaxSide);
		if(newColumns == columns && newRows == rows) return;
		tiles = tilemap::Resize(tiles, columns, rows, newColumns, newRows);
		columns = newColumns;
		rows = newRows;
		Touch();
	}

	YAML::Node encode(){
		YAML::Node node;
		node["Columns"] = columns;
		node["Rows"] = rows;
		node["TileSize"] = tileSize;
		node["AtlasColumns"] = atlasColumns;
		node["AtlasRows"] = atlasRows;
		node["ColliderDepth"] = colliderDepth;
		node["PassThrough"] = passThrough;
		node["PassThrough"].SetStyle(YAML::EmitterStyle::Flow);
		YAML::Node lines(YAML::NodeType::Sequence);
		if(tiles.size() == static_cast<size_t>(columns) * static_cast<size_t>(rows)){
			for(int r = 0; r < rows; ++r) lines.push_back(tilemap::FormatRow(tiles.data() + static_cast<size_t>(r) * columns, columns));
		}
		node["Tiles"] = lines;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Columns"]) columns = node["Columns"].as<int>();
		if(node["Rows"]) rows = node["Rows"].as<int>();
		if(node["TileSize"]) tileSize = node["TileSize"].as<float>();
		if(node["AtlasColumns"]) atlasColumns = node["AtlasColumns"].as<int>();
		if(node["AtlasRows"]) atlasRows = node["AtlasRows"].as<int>();
		if(node["ColliderDepth"]) colliderDepth = node["ColliderDepth"].as<float>();
		if(node["PassThrough"]) passThrough = node["PassThrough"].as<std::vector<int>>();
		Clamp();
		tiles.assign(static_cast<size_t>(columns) * static_cast<size_t>(rows), tilemap::kEmpty);
		if(const YAML::Node lines = node["Tiles"]; lines && lines.IsSequence()){
			for(int r = 0; r < rows && r < static_cast<int>(lines.size()); ++r){
				const std::vector<int> row = tilemap::ParseRow(lines[r].as<std::string>(), columns);
				std::copy(row.begin(), row.end(), tiles.begin() + static_cast<std::ptrdiff_t>(r) * columns);
			}
		}
		Touch();
		return true;
	}

	void inspector(SceneContext* context);

private:
	size_t Index(int column, int row) const { return static_cast<size_t>(row) * static_cast<size_t>(columns) + static_cast<size_t>(column); }
	void Clamp(){
		columns = (std::clamp)(columns, 1, kMaxSide);
		rows = (std::clamp)(rows, 1, kMaxSide);
		tileSize = (std::max)(tileSize, 0.001f);
		atlasColumns = (std::max)(atlasColumns, 1);
		atlasRows = (std::max)(atlasRows, 1);
		colliderDepth = (std::max)(colliderDepth, 0.01f);
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<TilemapComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "A 2D grid of tiles cut from the TextureComponent image on the same entity. The origin is the bottom left, +x is right, "
		"+y is up, and it is seen from -z. With a ColliderComponent whose shape is Mesh, the outline of the filled cells becomes solid.";
	desc.Add({
		sc::Int("Columns", "Cells across.").Range(1, TilemapComponent::kMaxSide),
		sc::Int("Rows", "Cells up.").Range(1, TilemapComponent::kMaxSide),
		sc::Float("TileSize", "Length of one cell.").Min(0.001).Units("m"),
		sc::Int("AtlasColumns", "Tiles across in the image.").Min(1),
		sc::Int("AtlasRows", "Tiles down in the image.").Min(1),
		sc::Float("ColliderDepth", "Depth of the collision walls, centred on the map.").Min(0.01).Units("m"),
		sc::Array("PassThrough", sc::Item(sc::FieldType::Int), "Tile numbers that do not collide."),
		sc::Array("Tiles", sc::Item(sc::FieldType::String), "One string per row, top row first: tile numbers separated by spaces, '.' = empty. "
			"Number 0 is the top left tile of the image, counting right, then down."),
	});
}

#include "Operations/TilemapComponentInspector.h"
