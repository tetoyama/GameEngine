// Clustered light culling contract (CPU side):
// - which lights are clustered (IsClusterEligible) vs kept in CbPerFrame
// - near/far recovery and froxel lookup consistent with the froxel AABBs
// - culling is conservative: every light that can light a point is listed in
//   that point's cluster (unless the cluster overflowed)
// - spot bounding spheres contain the lit cone
// - per-cluster cap / overflow counters, ascending light order
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "Engine/Scene/System/Render/Lighting/ClusteredLightGrid.h"

namespace {

using namespace DirectX;

LIGHT MakePoint(float x, float y, float z, float range){
	LIGHT light{};
	light.Enable = 1;
	light.LightType = LIGHT_TYPE_POINT;
	light.Position = XMFLOAT4(x, y, z, 0.0f);
	light.Direction = XMFLOAT4(0.0f, 0.0f, 1.0f, 0.0f);
	light.Diffuse = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
	light.Param = XMFLOAT4(range, 0.0f, 0.0f, 0.0f);
	return light;
}

LIGHT MakeSpot(XMFLOAT3 p, XMFLOAT3 d, float range, float innerDeg, float outerDeg){
	LIGHT light = MakePoint(p.x, p.y, p.z, range);
	light.LightType = LIGHT_TYPE_SPOT;
	light.Direction = XMFLOAT4(d.x, d.y, d.z, 0.0f);
	light.Param.y = innerDeg;
	light.Param.z = outerDeg;
	return light;
}

// Same attenuation as MaterialFunc.hlsli: > 0 means the light contributes.
bool LightReaches(const CLUSTER_LIGHT& light, XMFLOAT3 worldPos){
	const float dx = light.PositionWS.x - worldPos.x;
	const float dy = light.PositionWS.y - worldPos.y;
	const float dz = light.PositionWS.z - worldPos.z;
	const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
	float attenuation = (std::max)(0.0f, (std::min)(1.0f, 1.0f - dist / light.Range));
	if(light.LightType == LIGHT_TYPE_SPOT && dist > 1.0e-4f){
		const float cosTheta = -(dx * light.DirectionWS.x + dy * light.DirectionWS.y + dz * light.DirectionWS.z) / dist;
		attenuation *= (std::max)(0.0f, (std::min)(1.0f,
			(cosTheta - light.SpotCosOuter) /
			(std::max)(light.SpotCosInner - light.SpotCosOuter, 0.001f)));
	}
	return attenuation > 0.0f;
}

} // namespace

int main(){
	// ---- Eligibility ----
	LIGHT point = MakePoint(0, 0, 0, 5);
	assert(ClusteredLightGrid::IsClusterEligible(point));
	LIGHT ambientPoint = point;
	ambientPoint.Ambient = XMFLOAT4(0.05f, 0.0f, 0.0f, 1.0f);
	assert(!ClusteredLightGrid::IsClusterEligible(ambientPoint));
	LIGHT disabled = point;
	disabled.Enable = 0;
	assert(!ClusteredLightGrid::IsClusterEligible(disabled));
	LIGHT shadowedPoint = point;
	shadowedPoint.CastShadow = 1;
	assert(!ClusteredLightGrid::IsClusterEligible(shadowedPoint));
	LIGHT directional = point;
	directional.LightType = LIGHT_TYPE_DIRECTIONAL;
	assert(!ClusteredLightGrid::IsClusterEligible(directional));
	LIGHT csm = point;
	csm.LightType = LIGHT_TYPE_DIRECTIONAL_CSM;
	assert(!ClusteredLightGrid::IsClusterEligible(csm));
	assert(!ClusteredLightGrid::IsClusteringMode(CLUSTER_MODE_OFF));
	assert(ClusteredLightGrid::IsClusteringMode(CLUSTER_MODE_GPU));
	assert(ClusteredLightGrid::IsClusteringMode(CLUSTER_MODE_CPU));
	assert(ClusteredLightGrid::IsClusteringMode(CLUSTER_MODE_BRUTE_FORCE));

	const CLUSTER_LIGHT shadowed = ClusteredLightGrid::MakeClusterLight(point, 7, 6);
	assert(shadowed.ShadowEntry == 7 && shadowed.ShadowSpan == 6);
	const CLUSTER_LIGHT unshadowed = ClusteredLightGrid::MakeClusterLight(point, -1, 6);
	assert(unshadowed.ShadowEntry == -1 && unshadowed.ShadowSpan == 0);

	// ---- View parameters ----
	const float nearZ = 0.1f;
	const float farZ = 500.0f;
	const XMMATRIX view = XMMatrixLookAtLH(
		XMVectorSet(3.0f, 4.0f, -12.0f, 1.0f),
		XMVectorSet(0.0f, 1.0f, 10.0f, 1.0f),
		XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
	);
	const XMMATRIX projection = XMMatrixPerspectiveFovLH(
		XMConvertToRadians(60.0f), 16.0f / 9.0f, nearZ, farZ);
	const XMMATRIX invView = XMMatrixInverse(nullptr, view);
	ClusteredLightGrid::ViewParams params = ClusteredLightGrid::MakeViewParams(
		view, projection, CLUSTER_MODE_CPU, 0, 32);
	assert(params.perspective);
	assert(std::fabs(params.constants.ClusterNear - nearZ) < 1.0e-4f);
	assert(std::fabs(params.constants.ClusterFar - farZ) / farZ < 1.0e-3f);
	const XMMATRIX ortho = XMMatrixOrthographicLH(10.0f, 10.0f, 0.1f, 100.0f);
	assert(!ClusteredLightGrid::MakeViewParams(view, ortho, CLUSTER_MODE_GPU, 0, 32).perspective);

	const CbClusteredLighting& cb = params.constants;
	assert(std::fabs(ClusteredLightGrid::SliceDepth(cb, 0) - nearZ) < 1.0e-4f);
	assert(std::fabs(ClusteredLightGrid::SliceDepth(cb, CLUSTER_GRID_Z) - farZ) / farZ < 1.0e-3f);

	// ---- Lookup lands in a froxel whose AABB contains the point ----
	std::mt19937 rng(1234u);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	auto randomVisibleWorldPoint = [&](float maxDepth){
		const float ndcX = unit(rng) * 2.0f - 1.0f;
		const float ndcY = unit(rng) * 2.0f - 1.0f;
		const float z = nearZ + (maxDepth - nearZ) * unit(rng) * unit(rng);
		const XMVECTOR viewPos = XMVectorSet(
			(ndcX - cb.ClusterProjOffset.x) / cb.ClusterProjScale.x * z,
			(ndcY - cb.ClusterProjOffset.y) / cb.ClusterProjScale.y * z,
			z,
			1.0f
		);
		XMFLOAT3 world{};
		XMStoreFloat3(&world, XMVector3TransformCoord(viewPos, invView));
		return world;
	};

	for(int i = 0; i < 20000; ++i){
		const XMFLOAT3 world = randomVisibleWorldPoint(farZ);
		XMFLOAT3 viewPos{};
		XMStoreFloat3(&viewPos, XMVector3TransformCoord(XMLoadFloat3(&world), view));
		const std::uint32_t index = ClusteredLightGrid::ClusterIndexForViewPosition(cb, viewPos);
		const std::uint32_t x = index % CLUSTER_GRID_X;
		const std::uint32_t y = (index / CLUSTER_GRID_X) % CLUSTER_GRID_Y;
		const std::uint32_t z = index / (CLUSTER_GRID_X * CLUSTER_GRID_Y);
		const ClusteredLightGrid::Aabb box = ClusteredLightGrid::ClusterAabb(cb, x, y, z);
		const float eps = 1.0e-3f * (std::max)(1.0f, viewPos.z);
		assert(viewPos.x >= box.min.x - eps && viewPos.x <= box.max.x + eps);
		assert(viewPos.y >= box.min.y - eps && viewPos.y <= box.max.y + eps);
		assert(viewPos.z >= box.min.z - eps && viewPos.z <= box.max.z + eps);
	}

	// ---- Spot bounds contain the lit cone ----
	for(int i = 0; i < 64; ++i){
		const float outer = 5.0f + 80.0f * unit(rng);
		const float inner = outer * unit(rng);
		XMFLOAT3 dir(unit(rng) - 0.5f, unit(rng) - 0.5f, unit(rng) - 0.5f);
		XMStoreFloat3(&dir, XMVector3Normalize(XMLoadFloat3(&dir)));
		const CLUSTER_LIGHT spot = ClusteredLightGrid::MakeClusterLight(
			MakeSpot(XMFLOAT3(1, 2, 3), dir, 4.0f + 10.0f * unit(rng), inner, outer), -1, 0);
		XMFLOAT3 center{};
		float radius = 0.0f;
		ClusteredLightGrid::ComputeWorldBounds(spot, center, radius);
		assert(radius <= spot.Range * 1.001f);
		for(int s = 0; s < 2000; ++s){
			const XMFLOAT3 p(
				spot.PositionWS.x + (unit(rng) * 2.0f - 1.0f) * spot.Range,
				spot.PositionWS.y + (unit(rng) * 2.0f - 1.0f) * spot.Range,
				spot.PositionWS.z + (unit(rng) * 2.0f - 1.0f) * spot.Range);
			if(!LightReaches(spot, p)) continue;
			const float dx = p.x - center.x, dy = p.y - center.y, dz = p.z - center.z;
			assert(dx * dx + dy * dy + dz * dz <= radius * radius * 1.0001f);
		}
	}

	// ---- Conservative culling against the shading attenuation ----
	std::vector<CLUSTER_LIGHT> lights;
	for(int i = 0; i < 300; ++i){
		const XMFLOAT3 p = randomVisibleWorldPoint(80.0f);
		const float range = 1.0f + 6.0f * unit(rng);
		LIGHT source = (i % 3 == 0)
			? MakeSpot(p, XMFLOAT3(unit(rng) - 0.5f, -1.0f, unit(rng) - 0.5f), range, 20.0f, 20.0f + 40.0f * unit(rng))
			: MakePoint(p.x, p.y, p.z, range);
		CLUSTER_LIGHT light = ClusteredLightGrid::MakeClusterLight(source, -1, 0);
		ClusteredLightGrid::ComputeViewBounds(light, view);
		lights.push_back(light);
	}
	params = ClusteredLightGrid::MakeViewParams(
		view, projection, CLUSTER_MODE_CPU, static_cast<std::uint32_t>(lights.size()), 32);
	ClusteredLightGrid::CpuGrid grid;
	ClusteredLightGrid::BuildCpu(params.constants, lights, grid);
	assert(grid.ranges.size() == CLUSTER_COUNT);
	assert(grid.stats.overflowClusters == 0);
	assert(grid.stats.droppedIndices == 0);
	assert(grid.stats.indexCount == grid.indices.size());

	std::uint32_t checkedPairs = 0;
	for(int i = 0; i < 20000; ++i){
		const XMFLOAT3 world = randomVisibleWorldPoint(90.0f);
		XMFLOAT3 viewPos{};
		XMStoreFloat3(&viewPos, XMVector3TransformCoord(XMLoadFloat3(&world), view));
		const std::uint32_t cluster = ClusteredLightGrid::ClusterIndexForViewPosition(params.constants, viewPos);
		const XMUINT2 range = grid.ranges[cluster];
		for(std::uint32_t l = 0; l < lights.size(); ++l){
			if(!LightReaches(lights[l], world)) continue;
			bool found = false;
			for(std::uint32_t k = 0; k < range.y && !found; ++k){
				found = grid.indices[range.x + k] == l;
			}
			assert(found);
			++checkedPairs;
		}
	}
	assert(checkedPairs > 1000);

	for(const XMUINT2& range : grid.ranges){
		for(std::uint32_t k = 1; k < range.y; ++k){
			assert(grid.indices[range.x + k - 1] < grid.indices[range.x + k]);
		}
	}

	// ---- Overflow: more lights than the per-cluster cap at one spot ----
	std::vector<CLUSTER_LIGHT> crowded;
	XMFLOAT3 crowdCenter{};
	XMStoreFloat3(&crowdCenter, XMVector3TransformCoord(XMVectorSet(0.0f, 0.0f, 10.0f, 1.0f), invView));
	for(int i = 0; i < CLUSTER_MAX_LIGHTS_PER_CLUSTER + 40; ++i){
		CLUSTER_LIGHT light = ClusteredLightGrid::MakeClusterLight(
			MakePoint(crowdCenter.x, crowdCenter.y, crowdCenter.z, 2.0f), -1, 0);
		ClusteredLightGrid::ComputeViewBounds(light, view);
		crowded.push_back(light);
	}
	ClusteredLightGrid::BuildCpu(params.constants, crowded, grid);
	assert(grid.stats.maxLightsPerCluster == CLUSTER_MAX_LIGHTS_PER_CLUSTER + 40);
	assert(grid.stats.overflowClusters > 0);
	assert(grid.stats.droppedIndices == grid.stats.overflowClusters * 40u);
	for(const XMUINT2& range : grid.ranges){
		assert(range.y <= CLUSTER_MAX_LIGHTS_PER_CLUSTER);
	}

	std::printf(
		"ClusteredLightGridSmokeTest passed (%u light/point pairs, %u indices)\n",
		checkedPairs,
		static_cast<std::uint32_t>(grid.indices.size())
	);
	return 0;
}
