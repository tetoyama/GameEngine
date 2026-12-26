// =======================================================================
//
// StaticBatchCullCS.hlsl
//
// GPU-driven StaticBatch culling.
// One thread per source StaticBatch instance. Visible instances are appended
// to a compacted per-group range of OutputInstances (the 80 byte
// StaticBatchInstanceData record is copied, so StaticBatchVS and the
// INSTANCEWORLD / INSTANCEOBJECT input layout are unchanged) and the
// per-group DrawIndexedInstancedIndirect InstanceCount is incremented.
//
// CullMode
//   0 : frustum only (shadow views, or main view with occlusion disabled)
//   1 : two-phase main view, phase 1: frustum + "visible last frame" history
//   2 : two-phase main view, phase 2: frustum + HZB test against this
//       frame's phase-1 depth; draws only instances not drawn in phase 1
//
// Must stay equivalent to the CPU contract in CullingMath::IsOutsidePlane
// (positive vertex against AABB min/max; plane = normal.xyz, distance.w).
//
// =======================================================================

#include "StaticBatchCulling.hlsli"

StructuredBuffer<InstanceCullData> CullData : register(t0);
ByteAddressBuffer SourceInstances : register(t1);

RWByteAddressBuffer OutputInstances : register(u0);
RWByteAddressBuffer DrawArgs : register(u1);      // 5 uints per mesh LOD (DrawLevels) per group
RWByteAddressBuffer Visibility : register(u2);    // 1 uint per instance (history)
RWByteAddressBuffer Counters : register(u3);

static const uint InstanceStride = 80;
static const uint ArgsStride = 20;
static const uint DrawLevels = 4;   // full mesh + MeshLodLevels
static const uint FlagAlwaysVisible = 1;
static const uint FlagClustered = 2;    // drawn by StaticBatchClusterCullCS

static const uint CounterTested = 0;
static const uint CounterFrustumCulled = 1;
static const uint CounterOcclusionCulled = 2;
static const uint CounterDrawnPhase1 = 3;
static const uint CounterDrawnPhase2 = 4;
static const uint CounterCount = 5;

groupshared uint g_counters[CounterCount];

// Lightest mesh whose error stays below MeshLod.x of the screen height (MeshLodMath::Select, with the AABB as the distance).
uint SelectMeshLevel(InstanceCullData data)
{
    if (MeshLod.x <= 0.0f || data.meshErrors.x < 0.0f || (data.flags & FlagAlwaysVisible) != 0)
    {
        return 0;
    }
    float3 nearest = clamp(LodCamera.xyz, data.boundsMin, data.boundsMax);
    float distance = LodParams.y > 0.5f ? 1.0f : length(nearest - LodCamera.xyz);
    float allowed = MeshLod.x * distance / (LodCamera.w * LodParams.x);
    uint level = 0;
    [unroll]
    for (uint index = 0; index < 3; ++index)
    {
        if (data.meshErrors[index] >= 0.0f && data.meshErrors[index] <= allowed)
        {
            level = index + 1;
        }
    }
    return level;
}

void AppendInstance(uint argsGroup, uint meshLevel, uint sourceIndex)
{
    uint argsAddress = (argsGroup * DrawLevels + meshLevel) * ArgsStride;
    uint slot;
    DrawArgs.InterlockedAdd(argsAddress + 4, 1, slot);
    uint start = DrawArgs.Load(argsAddress + 16);
    uint src = sourceIndex * InstanceStride;
    uint dst = (start + slot) * InstanceStride;
    [unroll]
    for (uint offset = 0; offset < InstanceStride; offset += 16)
    {
        OutputInstances.Store4(dst + offset, SourceInstances.Load4(src + offset));
    }
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID, uint groupThread : SV_GroupIndex)
{
    if (groupThread < CounterCount)
    {
        g_counters[groupThread] = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    uint index = dispatchId.x;
    if (index < InstanceCount && (CullData[index].flags & FlagClustered) == 0)
    {
        InstanceCullData data = CullData[index];
        bool alwaysVisible = (data.flags & FlagAlwaysVisible) != 0;
        bool inFrustum = (alwaysVisible || IntersectsFrustum(data.boundsMin, data.boundsMax)) &&
            IsLodVisible(data);

        if (CullMode == 0)
        {
            InterlockedAdd(g_counters[CounterTested], 1);
            if (inFrustum)
            {
                AppendInstance(data.groupIndex + ArgsGroupOffset, SelectMeshLevel(data), index);
                InterlockedAdd(g_counters[CounterDrawnPhase1], 1);
            }
            else
            {
                InterlockedAdd(g_counters[CounterFrustumCulled], 1);
            }
        }
        else if (CullMode == 1)
        {
            InterlockedAdd(g_counters[CounterTested], 1);
            if (!inFrustum)
            {
                Visibility.Store(index * 4, 0);
                InterlockedAdd(g_counters[CounterFrustumCulled], 1);
            }
            else if (Visibility.Load(index * 4) != 0)
            {
                AppendInstance(data.groupIndex + ArgsGroupOffset, SelectMeshLevel(data), index);
                InterlockedAdd(g_counters[CounterDrawnPhase1], 1);
            }
        }
        else if (inFrustum)
        {
            bool wasVisible = Visibility.Load(index * 4) != 0;
            bool occluded = !alwaysVisible &&
                IsOccludedByHzb(data.boundsMin, data.boundsMax);
            Visibility.Store(index * 4, occluded ? 0 : 1);
            if (!wasVisible)
            {
                if (occluded)
                {
                    InterlockedAdd(g_counters[CounterOcclusionCulled], 1);
                }
                else
                {
                    AppendInstance(data.groupIndex + ArgsGroupOffset, SelectMeshLevel(data), index);
                    InterlockedAdd(g_counters[CounterDrawnPhase2], 1);
                }
            }
        }
    }

    GroupMemoryBarrierWithGroupSync();
    if (groupThread < CounterCount && g_counters[groupThread] != 0)
    {
        Counters.InterlockedAdd(groupThread * 4, g_counters[groupThread]);
    }
}
