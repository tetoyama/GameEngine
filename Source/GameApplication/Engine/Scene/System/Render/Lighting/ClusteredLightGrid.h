#pragma once

// Clustered local-light culling: CPU-side contract.
// - Which lights go to the clustered buffer instead of CbPerFrame.
// - CLUSTER_LIGHT construction and view-space bounds.
// - Froxel math shared with ClusteredLightCullingCS.hlsl / MaterialFunc.hlsli.
// - A CPU reference builder (CLUSTER_MODE_CPU and GPU validation).
// No D3D dependency, so the smoke test can compile it standalone.

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"

namespace ClusteredLightGrid {

inline bool IsLocalLightType(int lightType) noexcept {
	return lightType == LIGHT_TYPE_POINT || lightType == LIGHT_TYPE_SPOT;
}

// Only unshadowed, zero-Ambient point / spot lights are clustered.
// - The legacy per-pixel loop adds a light's Ambient whenever N.L > 0, even outside
//   its range. Culling would change that, so Ambient lights stay in CbPerFrame.
// - Shadowed local lights keep their packed shadow entries and are lit by the
//   CbPerFrame loop exactly as before (they are few: bounded by the shadow atlas,
//   and cost one distance test per pixel outside their range). Evaluating their
//   shadows from the cluster loop measured slower (pointlightscene, 1280x720:
//   10.5 -> 13.6 ms in Debug).
// Clustered lights are never written to CbPerFrame, so the shader needs no skip rule.
inline bool IsClusterEligible(const LIGHT& light) noexcept {
	return light.Enable != 0 &&
		light.CastShadow == 0 &&
		IsLocalLightType(light.LightType) &&
		light.Ambient.x == 0.0f &&
		light.Ambient.y == 0.0f &&
		light.Ambient.z == 0.0f;
}

inline bool IsClusteringMode(std::uint32_t mode) noexcept {
	return mode == CLUSTER_MODE_GPU ||
		mode == CLUSTER_MODE_CPU ||
		mode == CLUSTER_MODE_BRUTE_FORCE;
}

// Bounding sphere of the lit volume in world space.
// Point: center/range. Spot: smallest of the range sphere and the cone's sphere.
inline void ComputeWorldBounds(
	const CLUSTER_LIGHT& light,
	DirectX::XMFLOAT3& center,
	float& radius
) noexcept {
	center = light.PositionWS;
	radius = light.Range;
	if(light.LightType != LIGHT_TYPE_SPOT){
		return;
	}

	const float cosOuter = (std::clamp)(light.SpotCosOuter, -1.0f, 1.0f);
	if(cosOuter <= 0.0f){
		// Half angle >= 90 degrees: the range sphere is already tight enough.
		return;
	}
	const float sinOuter = std::sqrt((std::max)(0.0f, 1.0f - cosOuter * cosOuter));
	const DirectX::XMFLOAT3& d = light.DirectionWS;
	float offset = 0.0f;
	float coneRadius = 0.0f;
	if(cosOuter < 0.70710678f){
		// Wide cone (> 45 deg): sphere through the cap rim.
		offset = light.Range * cosOuter;
		coneRadius = light.Range * sinOuter;
	}else{
		// Narrow cone: sphere through the apex and the cap rim.
		offset = light.Range / (2.0f * cosOuter);
		coneRadius = offset;
	}
	if(coneRadius >= radius){
		return;
	}
	center = DirectX::XMFLOAT3(
		light.PositionWS.x + d.x * offset,
		light.PositionWS.y + d.y * offset,
		light.PositionWS.z + d.z * offset
	);
	// Small slack against float error at the rim.
	radius = coneRadius * 1.001f;
}

inline CLUSTER_LIGHT MakeClusterLight(
	const LIGHT& light,
	int shadowEntry,
	int shadowSpan
) noexcept {
	CLUSTER_LIGHT result{};
	result.PositionWS = DirectX::XMFLOAT3(light.Position.x, light.Position.y, light.Position.z);
	result.Range = (std::max)(light.Param.x, 0.001f);
	result.Color = DirectX::XMFLOAT3(light.Diffuse.x, light.Diffuse.y, light.Diffuse.z);
	result.LightType = light.LightType;

	DirectX::XMVECTOR direction = DirectX::XMVectorSet(
		light.Direction.x,
		light.Direction.y,
		light.Direction.z,
		0.0f
	);
	if(DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(direction)) > 1.0e-12f){
		direction = DirectX::XMVector3Normalize(direction);
	}else{
		direction = DirectX::XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
	}
	DirectX::XMStoreFloat3(&result.DirectionWS, direction);

	result.ShadowEntry = shadowEntry;
	result.ShadowSpan = shadowEntry >= 0 ? (std::max)(shadowSpan, 1) : 0;
	result.SpotCosInner = std::cos(DirectX::XMConvertToRadians(light.Param.y));
	result.SpotCosOuter = std::cos(DirectX::XMConvertToRadians(light.Param.z));
	return result;
}

// Per-view parameters, computed from the (row-vector, non-transposed) view and
// projection matrices of a left-handed perspective camera.
struct ViewParams {
	CbClusteredLighting constants{};
	bool perspective = false;
};

inline ViewParams MakeViewParams(
	const DirectX::XMMATRIX& view,
	const DirectX::XMMATRIX& projection,
	std::uint32_t mode,
	std::uint32_t lightCount,
	std::uint32_t heatmapMaxLights
) noexcept {
	ViewParams params{};
	CbClusteredLighting& cb = params.constants;
	DirectX::XMStoreFloat4x4(&cb.ClusterView, DirectX::XMMatrixTranspose(view));

	DirectX::XMFLOAT4X4 p{};
	DirectX::XMStoreFloat4x4(&p, projection);
	params.perspective = std::fabs(p._34 - 1.0f) < 1.0e-4f && std::fabs(p._44) < 1.0e-4f;

	float nearZ = 0.1f;
	float farZ = 1000.0f;
	if(params.perspective && std::fabs(p._33) > 1.0e-6f && std::fabs(1.0f - p._33) > 1.0e-6f){
		// LH perspective: _33 = f/(f-n), _43 = -n*f/(f-n).
		nearZ = -p._43 / p._33;
		farZ = p._43 / (1.0f - p._33);
	}
	if(!(nearZ > 0.0f) || !std::isfinite(nearZ)) nearZ = 0.1f;
	nearZ = (std::max)(nearZ, 0.01f);
	if(!(farZ > nearZ * 1.01f) || !std::isfinite(farZ)) farZ = nearZ * 10000.0f;

	const float logRatio = std::log(farZ / nearZ);
	cb.ClusterMode = mode;
	cb.ClusterLightCount = lightCount;
	cb.ClusterSliceScale = static_cast<float>(CLUSTER_GRID_Z) / logRatio;
	cb.ClusterSliceBias = -static_cast<float>(CLUSTER_GRID_Z) * std::log(nearZ) / logRatio;
	cb.ClusterProjScale = DirectX::XMFLOAT2(p._11, p._22);
	cb.ClusterProjOffset = DirectX::XMFLOAT2(p._31, p._32);
	cb.ClusterNear = nearZ;
	cb.ClusterFar = farZ;
	cb.ClusterHeatmapMaxLights = (std::max)(heatmapMaxLights, 1u);
	return params;
}

inline void ComputeViewBounds(
	CLUSTER_LIGHT& light,
	const DirectX::XMMATRIX& view
) noexcept {
	DirectX::XMFLOAT3 center{};
	float radius = 0.0f;
	ComputeWorldBounds(light, center, radius);
	const DirectX::XMVECTOR centerVS = DirectX::XMVector3TransformCoord(
		DirectX::XMLoadFloat3(&center),
		view
	);
	DirectX::XMFLOAT3 c{};
	DirectX::XMStoreFloat3(&c, centerVS);
	light.BoundsVS = DirectX::XMFLOAT4(c.x, c.y, c.z, radius);
}

inline std::uint32_t ClusterIndex(std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept {
	return x + CLUSTER_GRID_X * (y + CLUSTER_GRID_Y * z);
}

// View-space depth at a slice boundary (slice 0..CLUSTER_GRID_Z).
inline float SliceDepth(const CbClusteredLighting& cb, std::uint32_t slice) noexcept {
	return cb.ClusterNear * std::pow(
		cb.ClusterFar / cb.ClusterNear,
		static_cast<float>(slice) / static_cast<float>(CLUSTER_GRID_Z)
	);
}

struct Aabb {
	DirectX::XMFLOAT3 min;
	DirectX::XMFLOAT3 max;
};

// View-space AABB of one froxel. Mirrors ClusterAabb() in ClusteredLightCullingCS.hlsl.
inline Aabb ClusterAabb(
	const CbClusteredLighting& cb,
	std::uint32_t x,
	std::uint32_t y,
	std::uint32_t z
) noexcept {
	const float zNear = SliceDepth(cb, z);
	const float zFar = SliceDepth(cb, z + 1);
	const float ndcX0 = static_cast<float>(x) / CLUSTER_GRID_X * 2.0f - 1.0f;
	const float ndcX1 = static_cast<float>(x + 1) / CLUSTER_GRID_X * 2.0f - 1.0f;
	const float ndcY0 = 1.0f - static_cast<float>(y + 1) / CLUSTER_GRID_Y * 2.0f;
	const float ndcY1 = 1.0f - static_cast<float>(y) / CLUSTER_GRID_Y * 2.0f;

	// ndc = view.xy / view.z * scale + offset  ->  view.xy = (ndc - offset) / scale * view.z
	const float ax0 = (ndcX0 - cb.ClusterProjOffset.x) / cb.ClusterProjScale.x;
	const float ax1 = (ndcX1 - cb.ClusterProjOffset.x) / cb.ClusterProjScale.x;
	const float ay0 = (ndcY0 - cb.ClusterProjOffset.y) / cb.ClusterProjScale.y;
	const float ay1 = (ndcY1 - cb.ClusterProjOffset.y) / cb.ClusterProjScale.y;

	Aabb box{};
	box.min.x = (std::min)((std::min)(ax0 * zNear, ax0 * zFar), (std::min)(ax1 * zNear, ax1 * zFar));
	box.max.x = (std::max)((std::max)(ax0 * zNear, ax0 * zFar), (std::max)(ax1 * zNear, ax1 * zFar));
	box.min.y = (std::min)((std::min)(ay0 * zNear, ay0 * zFar), (std::min)(ay1 * zNear, ay1 * zFar));
	box.max.y = (std::max)((std::max)(ay0 * zNear, ay0 * zFar), (std::max)(ay1 * zNear, ay1 * zFar));
	box.min.z = zNear;
	box.max.z = zFar;
	return box;
}

inline bool SphereIntersectsAabb(const DirectX::XMFLOAT4& sphere, const Aabb& box) noexcept {
	const float dx = (std::max)((std::max)(box.min.x - sphere.x, 0.0f), sphere.x - box.max.x);
	const float dy = (std::max)((std::max)(box.min.y - sphere.y, 0.0f), sphere.y - box.max.y);
	const float dz = (std::max)((std::max)(box.min.z - sphere.z, 0.0f), sphere.z - box.max.z);
	return dx * dx + dy * dy + dz * dz <= sphere.w * sphere.w;
}

// Cluster lookup for a view-space position. Mirrors ResolveClusterIndex() in MaterialFunc.hlsli.
inline std::uint32_t ClusterIndexForViewPosition(
	const CbClusteredLighting& cb,
	const DirectX::XMFLOAT3& viewPosition
) noexcept {
	const float viewZ = (std::max)(viewPosition.z, 1.0e-4f);
	const float ndcX = viewPosition.x / viewZ * cb.ClusterProjScale.x + cb.ClusterProjOffset.x;
	const float ndcY = viewPosition.y / viewZ * cb.ClusterProjScale.y + cb.ClusterProjOffset.y;
	const int tileX = static_cast<int>(std::floor((ndcX * 0.5f + 0.5f) * CLUSTER_GRID_X));
	const int tileY = static_cast<int>(std::floor((0.5f - ndcY * 0.5f) * CLUSTER_GRID_Y));
	const int slice = static_cast<int>(std::floor(std::log(viewZ) * cb.ClusterSliceScale + cb.ClusterSliceBias));
	return ClusterIndex(
		static_cast<std::uint32_t>((std::clamp)(tileX, 0, CLUSTER_GRID_X - 1)),
		static_cast<std::uint32_t>((std::clamp)(tileY, 0, CLUSTER_GRID_Y - 1)),
		static_cast<std::uint32_t>((std::clamp)(slice, 0, CLUSTER_GRID_Z - 1))
	);
}

struct GridStats {
	std::uint32_t maxLightsPerCluster = 0;
	std::uint32_t overflowClusters = 0;
	std::uint32_t indexCount = 0;
	std::uint32_t droppedIndices = 0;
};

struct CpuGrid {
	// (offset, count) per cluster, same layout as the GPU ClusterGrid buffer.
	std::vector<DirectX::XMUINT2> ranges;
	std::vector<std::uint32_t> indices;
	GridStats stats;
};

// Reference builder. Lights are visited in index order, so each cluster's list is
// ascending, like the GPU path. Cluster offsets are assigned in cluster order
// (the GPU assigns them with an atomic counter, so only the contents per cluster
// are comparable, not the offsets).
inline void BuildCpu(
	const CbClusteredLighting& cb,
	const std::vector<CLUSTER_LIGHT>& lights,
	CpuGrid& grid
) {
	grid.ranges.assign(CLUSTER_COUNT, DirectX::XMUINT2(0, 0));
	grid.indices.clear();
	grid.stats = {};
	const std::uint32_t lightCount = (std::min)(
		static_cast<std::uint32_t>(lights.size()),
		static_cast<std::uint32_t>(CLUSTER_LIGHT_MAX_COUNT)
	);

	std::vector<std::uint32_t> local;
	local.reserve(CLUSTER_MAX_LIGHTS_PER_CLUSTER);
	for(std::uint32_t z = 0; z < CLUSTER_GRID_Z; ++z){
		for(std::uint32_t y = 0; y < CLUSTER_GRID_Y; ++y){
			for(std::uint32_t x = 0; x < CLUSTER_GRID_X; ++x){
				const Aabb box = ClusterAabb(cb, x, y, z);
				local.clear();
				std::uint32_t visible = 0;
				for(std::uint32_t i = 0; i < lightCount; ++i){
					if(!SphereIntersectsAabb(lights[i].BoundsVS, box)) continue;
					++visible;
					if(local.size() < CLUSTER_MAX_LIGHTS_PER_CLUSTER){
						local.push_back(i);
					}
				}
				grid.stats.maxLightsPerCluster = (std::max)(grid.stats.maxLightsPerCluster, visible);
				if(visible > CLUSTER_MAX_LIGHTS_PER_CLUSTER){
					++grid.stats.overflowClusters;
					grid.stats.droppedIndices += visible - CLUSTER_MAX_LIGHTS_PER_CLUSTER;
				}
				const std::uint32_t offset = static_cast<std::uint32_t>(grid.indices.size());
				std::uint32_t count = static_cast<std::uint32_t>(local.size());
				if(offset + count > CLUSTER_INDEX_CAPACITY){
					const std::uint32_t kept = CLUSTER_INDEX_CAPACITY > offset
						? CLUSTER_INDEX_CAPACITY - offset
						: 0u;
					grid.stats.droppedIndices += count - kept;
					count = kept;
				}
				grid.indices.insert(grid.indices.end(), local.begin(), local.begin() + count);
				grid.ranges[ClusterIndex(x, y, z)] = DirectX::XMUINT2(offset, count);
			}
		}
	}
	grid.stats.indexCount = static_cast<std::uint32_t>(grid.indices.size());
}

} // namespace ClusteredLightGrid
