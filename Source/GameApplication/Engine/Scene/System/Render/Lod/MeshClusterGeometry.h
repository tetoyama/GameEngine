// =======================================================================
//
// MeshClusterGeometry.h
//
// 塊に分けた Mesh (MeshClusters.h) と、GPU で塊を描く時に読む頂点。
// モデルを読む時に作り (Resources/Data/modelLods.cpp)、MeshLodTable::clusters で描画まで運ぶ。
//
// =======================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "MeshClusters.h"

inline constexpr std::uint32_t MeshClusterMinTriangles = 8192;   // これより少ない Mesh は段 (MeshLodRange) だけで足りる

// StaticBatchClusterVS.hlsl が読む 32 Byte。
struct MeshClusterVertex {
	float position[3];
	std::uint32_t normal, tangent;                                // 八面体に展開した向き (16 bit x 2)
	std::uint32_t color;
	float uv[2];
};
static_assert(sizeof(MeshClusterVertex) == 32);

struct MeshClusterGeometry {
	mesh_clusters::Hierarchy hierarchy;
	std::vector<MeshClusterVertex> vertices;
};

inline std::uint32_t PackDirection(float x, float y, float z) noexcept {
	const float sum = std::fabs(x) + std::fabs(y) + std::fabs(z);
	if(!(sum > 0.0f)) return 0x80000000u;                        // (0, 0, 0) の印
	float u = x / sum, v = y / sum;
	if(z < 0.0f){
		const float a = (1.0f - std::fabs(v)) * (u >= 0.0f ? 1.0f : -1.0f), b = (1.0f - std::fabs(u)) * (v >= 0.0f ? 1.0f : -1.0f);
		u = a;
		v = b;
	}
	const auto pack = [](float value){ return static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(value * 32767.0f)))); };
	return pack(u) | pack(v) << 16;
}

inline std::uint32_t PackColor(float r, float g, float b, float a) noexcept {
	const auto pack = [](float value){ return static_cast<std::uint32_t>(std::lround((std::min)((std::max)(value, 0.0f), 1.0f) * 255.0f)); };
	return pack(r) | pack(g) << 8 | pack(b) << 16 | pack(a) << 24;
}
