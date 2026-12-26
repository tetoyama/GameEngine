// =======================================================================
//
// MeshLod.h
//
// モデルを読む時に自動で作る、三角形を減らした段 (MeshSimplifier) の表と選び方。
//
//   - 段は Index Buffer の後ろに続けて置く。頂点 Buffer は共有
//   - 元の形とのずれが画面の 0.5 画素 (高さ 1080 の時) に収まる、最も軽い段を選ぶ。つなぎの処理は要らない
//   - LODGroupComponent (人が作った段) とは独立。両方あれば、選ばれた段の中でさらに減らす
//
// C++ (RenderableModel) と HLSL (StaticBatchCullCS.hlsl) で同じ式を使う。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

#include "LodSelection.h"

struct MeshClusterGeometry;

inline constexpr std::uint32_t MeshLodLevels = 3;                // 元の形を除く
inline constexpr std::uint32_t MeshLodMinTriangles = 200;        // これより少ない Mesh は減らさない

struct MeshLodRange {
	std::uint32_t firstIndex = 0;
	std::uint32_t indexCount = 0;
	float error = 0.0f;                                          // 元の形からのずれ (モデルの長さの単位)
};

struct MeshLodTable {
	std::array<MeshLodRange, MeshLodLevels> levels{};
	std::uint32_t count = 0;
	std::array<float, 3> center{};                               // 頂点を囲む球
	float radius = 0.0f;
	std::shared_ptr<const MeshClusterGeometry> clusters;         // 細かい Mesh だけ。StaticBatch の GPU 経路が使う (MeshClusterGeometry.h)
};

namespace MeshLodMath {

// 行ベクトル規約の World 行列の、最も大きい拡大率。
inline float MaxScale(const float* m) noexcept {
	float largest = 0.0f;
	for(int row = 0; row < 3; ++row){
		const float* r = m + row * 4;
		largest = (std::max)(largest, r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
	}
	return std::sqrt(largest);
}

// ずれが allowed (World の長さ) 以下の、最も軽い段。0 = 元の形、n = levels[n - 1]。
inline std::uint32_t LevelWithin(const MeshLodTable& table, float scale, float allowed) noexcept {
	std::uint32_t level = 0;
	for(std::uint32_t i = 0; i < table.count; ++i) if(table.levels[i].error * scale <= allowed) level = i + 1;
	return level;
}

// distance だけ離れた所で許せるずれ。
inline float AllowedError(const LodViewParams& view, const LodGlobalParams& global, float distance) noexcept {
	if(!view.valid || !global.enabled || global.meshError <= 0.0f || global.bias <= 0.0f) return -1.0f;
	return global.meshError * (view.orthographic ? 1.0f : distance) / (view.projectionScale * global.bias);
}

// slack: 骨で動く形など、球からはみ出す分の倍率。
inline std::uint32_t Select(const MeshLodTable& table, const float* world, const LodViewParams& view, const LodGlobalParams& global, float slack = 1.0f) noexcept {
	if(table.count == 0) return 0;
	const float scale = MaxScale(world);
	float squared = 0.0f;
	for(int i = 0; i < 3; ++i){
		const float place = table.center[0] * world[i] + table.center[1] * world[4 + i] + table.center[2] * world[8 + i] + world[12 + i];
		squared += (place - view.cameraPosition[i]) * (place - view.cameraPosition[i]);
	}
	const float distance = (std::max)(std::sqrt(squared) - table.radius * scale * slack, 0.0f);
	return LevelWithin(table, scale, AllowedError(view, global, distance));
}

} // namespace MeshLodMath
