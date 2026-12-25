// =======================================================================
//
// TilemapComponentInspector.h
//
// tilemapComponent.h の最後で include する。Inspector の上でタイルを塗る。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Registry/componentRegistry.h"

namespace TilemapInspector {

// 取り消しは Component のポインターではなく Entity で覚える (削除や Play で場所が変わるため)。
struct Snapshot {
	int columns = 1, rows = 1;
	std::vector<int> tiles;
};

inline Entity FindOwner(const TilemapComponent& map, SceneContext* context){
	if(!context || !context->component) return {};
	for(const Entity entity : context->component->FindEntitiesWithComponent<TilemapComponent>()){
		if(context->component->GetComponent<TilemapComponent>(entity) == &map) return entity;
	}
	return {};
}

inline void Push(SceneContext* context, Entity owner, Snapshot before, Snapshot after, const char* label){
	CommandManager* commands = ImGui::GetCommandManager();
	if(!commands || !owner) return;
	const auto restore = [context, owner](const Snapshot& state){
		TilemapComponent* map = context && context->component ? context->component->GetComponent<TilemapComponent>(owner) : nullptr;
		if(!map) return;
		map->columns = state.columns;
		map->rows = state.rows;
		map->tiles = state.tiles;
		map->Touch();
	};
	commands->Push(std::make_unique<PropertyChangeCommandWithSetter<Snapshot>>(restore, std::move(before), std::move(after), label));
}

} // namespace TilemapInspector

inline void TilemapComponent::inspector(SceneContext* context){
	enum Tool { Pen, Rectangle, Bucket };
	// 塗る道具の状態。編集画面は 1 つなので共有する。
	static int tool = Pen, brush = 0;
	static float zoom = 20.0f;
	static bool stroking = false, erasing = false;
	static std::pair<int, int> start, last;
	static TilemapInspector::Snapshot before;
	static const TilemapComponent* strokeOwner = nullptr;

	const Entity owner = TilemapInspector::FindOwner(*this, context);
	const TextureComponent* texture = owner ? context->component->GetComponent<TextureComponent>(owner) : nullptr;
	const ImTextureID image = texture && texture->m_TextureData && texture->m_TextureData->pTexture
		? (ImTextureID)texture->m_TextureData->pTexture.Get() : ImTextureID{};

	// 入力の途中 ("120" の "1" など) で縮めてタイルを失わないよう、書き終わってから変える。
	static int size[2] = {};
	static bool typing = false;
	if(!typing){ size[0] = columns; size[1] = rows; }
	ImGui::InputInt2("Columns / Rows", size);
	typing = ImGui::IsItemActive();
	if(ImGui::IsItemDeactivatedAfterEdit()){
		TilemapInspector::Snapshot old{columns, rows, tiles};
		ResizeTo(size[0], size[1]);
		TilemapInspector::Push(context, owner, std::move(old), {columns, rows, tiles}, "タイルマップの大きさを変更");
	}
	// 取り消しでも作り直せるよう、値の変化そのものを見る。
	const auto shape = [this]{ return std::make_tuple(tileSize, atlasColumns, atlasRows, colliderDepth); };
	static std::pair<const TilemapComponent*, decltype(shape())> seen;
	ImGui::UndoDragFloat("Tile Size (m)", &tileSize, 0.01f, 0.01f, 100.0f);
	ImGui::UndoDragInt("Image Columns", &atlasColumns, 0.1f, 1, 256);
	ImGui::UndoDragInt("Image Rows", &atlasRows, 0.1f, 1, 256);
	ImGui::UndoDragFloat("Collider Depth (m)", &colliderDepth, 0.01f, 0.01f, 100.0f);
	Clamp();
	if(seen.first == this && seen.second != shape()) Touch();
	seen = {this, shape()};

	if(!image) ImGui::TextUnformatted("Add a TextureComponent with the tile image to this entity.");

	ImGui::SeparatorText("Tiles");
	ImGui::RadioButton("Pen", &tool, Pen); ImGui::SameLine();
	ImGui::RadioButton("Rectangle", &tool, Rectangle); ImGui::SameLine();
	ImGui::RadioButton("Fill", &tool, Bucket);
	ImGui::TextDisabled("Left = paint, right = erase, Ctrl + wheel = zoom");

	// ---- 見本 ----
	const float cell = 28.0f;
	ImDrawList* draw = nullptr;
	const auto drawTile = [&](int tile, ImVec2 a, ImVec2 b){
		if(image){
			const tilemap::UV uv = tilemap::TileUV(tile, atlasColumns, atlasRows, 0.0f, 0.0f);
			draw->AddImage(image, a, b, ImVec2(uv.u0, uv.v0), ImVec2(uv.u1, uv.v1));
		}else{
			draw->AddRectFilled(a, b, ImColor::HSV(std::fmod(static_cast<float>(tile) * 0.13f, 1.0f), 0.5f, 0.7f));
		}
	};
	const int count = atlasColumns * atlasRows;
	brush = (std::clamp)(brush, 0, count - 1);
	if(ImGui::BeginChild("Palette", ImVec2(0.0f, (std::min)(static_cast<float>(atlasRows) * cell + 20.0f, 180.0f)), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)){
		draw = ImGui::GetWindowDrawList();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("palette", ImVec2(static_cast<float>(atlasColumns) * cell, static_cast<float>(atlasRows) * cell));
		if(ImGui::IsItemClicked()){
			const ImVec2 mouse = ImGui::GetMousePos();
			const int c = (std::clamp)(static_cast<int>((mouse.x - origin.x) / cell), 0, atlasColumns - 1);
			const int r = (std::clamp)(static_cast<int>((mouse.y - origin.y) / cell), 0, atlasRows - 1);
			brush = r * atlasColumns + c;
		}
		for(int i = 0; i < count; ++i){
			const ImVec2 a(origin.x + static_cast<float>(i % atlasColumns) * cell, origin.y + static_cast<float>(i / atlasColumns) * cell);
			const ImVec2 b(a.x + cell - 2.0f, a.y + cell - 2.0f);
			drawTile(i, a, b);
			if(i == brush) draw->AddRect(a, b, IM_COL32(255, 210, 60, 255), 0.0f, 0, 3.0f);
		}
	}
	ImGui::EndChild();

	bool solid = std::find(passThrough.begin(), passThrough.end(), brush) == passThrough.end();
	const std::string solidLabel = "Tile " + std::to_string(brush) + " is solid";
	if(ImGui::UndoCheckbox(solidLabel.c_str(), &solid)){
		std::erase(passThrough, brush);
		if(!solid) passThrough.push_back(brush);
		std::sort(passThrough.begin(), passThrough.end());
		Touch();
	}

	// ---- 地図 ----
	ImGui::SliderFloat("Zoom", &zoom, 4.0f, 64.0f, "%.0f px");
	if(ImGui::BeginChild("Map", ImVec2(0.0f, 320.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse)){
		if(ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f) zoom = (std::clamp)(zoom * std::pow(1.15f, ImGui::GetIO().MouseWheel), 4.0f, 64.0f);
		draw = ImGui::GetWindowDrawList();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("map", ImVec2(static_cast<float>(columns) * zoom, static_cast<float>(rows) * zoom),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
		const ImVec2 mouse = ImGui::GetMousePos();
		const std::pair<int, int> at{static_cast<int>(std::floor((mouse.x - origin.x) / zoom)), static_cast<int>(std::floor((mouse.y - origin.y) / zoom))};

		if(ImGui::IsItemActivated()){
			stroking = true;
			strokeOwner = this;
			erasing = ImGui::IsMouseDown(ImGuiMouseButton_Right);
			start = last = at;
			before = {columns, rows, tiles};
			if(tool == Bucket && Inside(at.first, at.second)){
				tilemap::Fill(tiles, columns, rows, at.first, at.second, erasing ? tilemap::kEmpty : brush);
				Touch();
			}
		}
		if(stroking && strokeOwner == this){
			const int tile = erasing ? tilemap::kEmpty : brush;
			if(ImGui::IsItemActive()){
				if(tool == Pen){
					// 速く動かしても途切れないように、前の位置との間も塗る。
					const int steps = (std::max)({std::abs(at.first - last.first), std::abs(at.second - last.second), 1});
					for(int i = 0; i <= steps; ++i) SetTile(last.first + (at.first - last.first) * i / steps, last.second + (at.second - last.second) * i / steps, tile);
				}
				last = at;
			}else{
				if(tool == Rectangle){
					const auto [left, right] = std::minmax(start.first, last.first);
					const auto [top, bottom] = std::minmax(start.second, last.second);
					for(int r = (std::max)(top, 0); r <= (std::min)(bottom, rows - 1); ++r)
						for(int c = (std::max)(left, 0); c <= (std::min)(right, columns - 1); ++c) SetTile(c, r, tile);
				}
				stroking = false;
				if(before.tiles != tiles) TilemapInspector::Push(context, owner, std::move(before), {columns, rows, tiles}, "タイルを塗る");
			}
		}

		// 見えている範囲だけ描く。
		const ImVec2 clipMin = ImGui::GetWindowPos(), clipMax(clipMin.x + ImGui::GetWindowWidth(), clipMin.y + ImGui::GetWindowHeight());
		const int firstColumn = (std::max)(0, static_cast<int>((clipMin.x - origin.x) / zoom)), lastColumn = (std::min)(columns - 1, static_cast<int>((clipMax.x - origin.x) / zoom));
		const int firstRow = (std::max)(0, static_cast<int>((clipMin.y - origin.y) / zoom)), lastRow = (std::min)(rows - 1, static_cast<int>((clipMax.y - origin.y) / zoom));
		const auto corner = [&](int c, int r){ return ImVec2(origin.x + static_cast<float>(c) * zoom, origin.y + static_cast<float>(r) * zoom); };
		for(int r = firstRow; r <= lastRow; ++r) for(int c = firstColumn; c <= lastColumn; ++c){
			if(const int tile = GetTile(c, r); tile >= 0) drawTile(tile, corner(c, r), corner(c + 1, r + 1));
			if(zoom >= 10.0f) draw->AddRect(corner(c, r), corner(c + 1, r + 1), IM_COL32(128, 128, 128, 50));
		}
		draw->AddRect(corner(0, 0), corner(columns, rows), IM_COL32(200, 200, 200, 160));
		if(stroking && strokeOwner == this && tool == Rectangle){
			draw->AddRect(corner((std::min)(start.first, last.first), (std::min)(start.second, last.second)),
				corner((std::max)(start.first, last.first) + 1, (std::max)(start.second, last.second) + 1), IM_COL32(255, 210, 60, 255), 0.0f, 0, 2.0f);
		}else if(ImGui::IsItemHovered() && Inside(at.first, at.second)){
			draw->AddRect(corner(at.first, at.second), corner(at.first + 1, at.second + 1), IM_COL32(255, 210, 60, 255), 0.0f, 0, 2.0f);
		}
	}
	ImGui::EndChild();
}
