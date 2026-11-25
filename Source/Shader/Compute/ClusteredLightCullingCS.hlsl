// =======================================================================
//
// ClusteredLightCullingCS.hlsl
//
// Builds the froxel light lists for one view.
//   Input : ClusterLightsIn (CLUSTER_LIGHT, BoundsVS = view-space bounding sphere)
//   Output: ClusterGridOut  (uint2 offset/count per cluster)
//           ClusterIndexOut (global light index list)
//           ClusterStatsOut (max lights per cluster, overflow clusters, index count, dropped)
// One thread per cluster. Lights are streamed through groupshared memory in
// batches; each thread counts, reserves its range with one atomic add, then
// writes its indices in ascending light order (same order as the CPU builder).
//
// =======================================================================
#include "../commonDefine.h"
#include "../common.hlsl"
#include "../clusteredLightingDefine.h"

StructuredBuffer<CLUSTER_LIGHT> ClusterLightsIn : register(t0);
RWStructuredBuffer<uint2> ClusterGridOut : register(u0);
RWStructuredBuffer<uint> ClusterIndexOut : register(u1);
RWBuffer<uint> ClusterStatsOut : register(u2);   // R32_UINT, CLUSTER_STAT_COUNT entries

groupshared float4 gsLightBounds[CLUSTER_THREAD_GROUP_SIZE];

float SliceDepth(uint slice)
{
    // near / far are positive (validated on the CPU).
    return ClusterNear * pow(abs(ClusterFar / ClusterNear), (float) slice / (float) CLUSTER_GRID_Z);
}

void ClusterAabb(uint3 cluster, out float3 boxMin, out float3 boxMax)
{
    float zNear = SliceDepth(cluster.z);
    float zFar = SliceDepth(cluster.z + 1);
    float ndcX0 = (float) cluster.x / CLUSTER_GRID_X * 2.0 - 1.0;
    float ndcX1 = (float) (cluster.x + 1) / CLUSTER_GRID_X * 2.0 - 1.0;
    float ndcY0 = 1.0 - (float) (cluster.y + 1) / CLUSTER_GRID_Y * 2.0;
    float ndcY1 = 1.0 - (float) cluster.y / CLUSTER_GRID_Y * 2.0;

    float ax0 = (ndcX0 - ClusterProjOffset.x) / ClusterProjScale.x;
    float ax1 = (ndcX1 - ClusterProjOffset.x) / ClusterProjScale.x;
    float ay0 = (ndcY0 - ClusterProjOffset.y) / ClusterProjScale.y;
    float ay1 = (ndcY1 - ClusterProjOffset.y) / ClusterProjScale.y;

    boxMin.x = min(min(ax0 * zNear, ax0 * zFar), min(ax1 * zNear, ax1 * zFar));
    boxMax.x = max(max(ax0 * zNear, ax0 * zFar), max(ax1 * zNear, ax1 * zFar));
    boxMin.y = min(min(ay0 * zNear, ay0 * zFar), min(ay1 * zNear, ay1 * zFar));
    boxMax.y = max(max(ay0 * zNear, ay0 * zFar), max(ay1 * zNear, ay1 * zFar));
    boxMin.z = zNear;
    boxMax.z = zFar;
}

bool SphereIntersectsAabb(float4 sphere, float3 boxMin, float3 boxMax)
{
    float3 d = max(max(boxMin - sphere.xyz, 0.0), sphere.xyz - boxMax);
    return dot(d, d) <= sphere.w * sphere.w;
}

[numthreads(CLUSTER_THREADS_X, CLUSTER_THREADS_Y, CLUSTER_THREADS_Z)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    uint3 cluster = dispatchThreadId;
    bool validCluster = cluster.z < CLUSTER_GRID_Z;
    uint lightCount = min(ClusterLightCount, (uint) CLUSTER_LIGHT_MAX_COUNT);

    float3 boxMin = 0;
    float3 boxMax = 0;
    if (validCluster)
    {
        ClusterAabb(cluster, boxMin, boxMax);
    }

    // ---- Pass 1: count ----
    uint visible = 0;
    for (uint batch = 0; batch < lightCount; batch += CLUSTER_THREAD_GROUP_SIZE)
    {
        uint loadIndex = batch + groupIndex;
        gsLightBounds[groupIndex] = loadIndex < lightCount
            ? ClusterLightsIn[loadIndex].BoundsVS
            : float4(0, 0, 0, -1);
        GroupMemoryBarrierWithGroupSync();

        uint batchCount = min((uint) CLUSTER_THREAD_GROUP_SIZE, lightCount - batch);
        for (uint i = 0; i < batchCount; ++i)
        {
            if (validCluster && SphereIntersectsAabb(gsLightBounds[i], boxMin, boxMax))
            {
                ++visible;
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    uint count = min(visible, (uint) CLUSTER_MAX_LIGHTS_PER_CLUSTER);
    uint offset = 0;
    uint kept = 0;
    if (validCluster)
    {
        InterlockedMax(ClusterStatsOut[CLUSTER_STAT_MAX_LIGHTS], visible);
        uint droppedHere = visible - count;
        if (visible > (uint) CLUSTER_MAX_LIGHTS_PER_CLUSTER)
        {
            uint ignored;
            InterlockedAdd(ClusterStatsOut[CLUSTER_STAT_OVERFLOW_CLUSTERS], 1, ignored);
        }

        if (count > 0)
        {
            InterlockedAdd(ClusterStatsOut[CLUSTER_STAT_INDEX_COUNT], count, offset);
        }
        kept = offset < (uint) CLUSTER_INDEX_CAPACITY
            ? min(count, (uint) CLUSTER_INDEX_CAPACITY - offset)
            : 0;
        droppedHere += count - kept;
        if (droppedHere > 0)
        {
            uint ignored;
            InterlockedAdd(ClusterStatsOut[CLUSTER_STAT_DROPPED_INDICES], droppedHere, ignored);
        }

        uint clusterIndex = cluster.x + CLUSTER_GRID_X * (cluster.y + CLUSTER_GRID_Y * cluster.z);
        ClusterGridOut[clusterIndex] = uint2(kept > 0 ? offset : 0, kept);
    }

    // ---- Pass 2: write ----
    uint written = 0;
    for (uint batch2 = 0; batch2 < lightCount; batch2 += CLUSTER_THREAD_GROUP_SIZE)
    {
        uint loadIndex = batch2 + groupIndex;
        gsLightBounds[groupIndex] = loadIndex < lightCount
            ? ClusterLightsIn[loadIndex].BoundsVS
            : float4(0, 0, 0, -1);
        GroupMemoryBarrierWithGroupSync();

        uint batchCount = min((uint) CLUSTER_THREAD_GROUP_SIZE, lightCount - batch2);
        for (uint i = 0; i < batchCount; ++i)
        {
            if (written < kept && SphereIntersectsAabb(gsLightBounds[i], boxMin, boxMax))
            {
                ClusterIndexOut[offset + written] = batch2 + i;
                ++written;
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
}
