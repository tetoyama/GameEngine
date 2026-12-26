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

cbuffer StaticBatchCullConstants : register(b0)
{
    float4 FrustumPlanes[6];
    float4 ViewProjectionRow[4];    // row-vector convention: clip = p.x*R0 + p.y*R1 + p.z*R2 + R3
    uint InstanceCount;
    uint CullMode;
    uint ArgsGroupOffset;           // group index offset of this phase's args region
    uint HzbMipCount;
    float2 ViewportSize;            // pixels covered by the depth buffer / HZB source
    uint2 HzbMip0Size;              // HZB mip0 = ceil(viewport / 2)
    // ISSUE-064 LOD (LodSelection.h と同じ式、Hard switch)
    float4 LodCamera;               // xyz: camera position, w: projectionScale (|P11| / 2)
    float4 LodParams;               // x: bias, y: orthographic, z: forced level (-1 = none), w: view valid
    float4 MeshLod;                 // x: allowed error of a simplified mesh as a fraction of the screen height (0 = off)
};

struct InstanceCullData
{
    float3 boundsMin;
    uint groupIndex;
    float3 boundsMax;
    uint flags;                     // bit0: always visible (no valid bounds)
    float3 lodCenter;
    float lodSize;
    float lodMinHeight;             // visible while minHeight <= h < maxHeight
    float lodMaxHeight;
    uint lodInfo;                   // levelMask | levelCount << 8 (0 = not in a LOD group)
    uint lodPad;
    float3 meshErrors;              // world-space error of each simplified level (MeshLod.h), negative = none
    uint meshPad;
};

StructuredBuffer<InstanceCullData> CullData : register(t0);
ByteAddressBuffer SourceInstances : register(t1);
Texture2D<float> Hzb : register(t2);

RWByteAddressBuffer OutputInstances : register(u0);
RWByteAddressBuffer DrawArgs : register(u1);      // 5 uints per mesh LOD (DrawLevels) per group
RWByteAddressBuffer Visibility : register(u2);    // 1 uint per instance (history)
RWByteAddressBuffer Counters : register(u3);

static const uint InstanceStride = 80;
static const uint ArgsStride = 20;
static const uint DrawLevels = 4;   // full mesh + MeshLodLevels
static const uint FlagAlwaysVisible = 1;

static const uint CounterTested = 0;
static const uint CounterFrustumCulled = 1;
static const uint CounterOcclusionCulled = 2;
static const uint CounterDrawnPhase1 = 3;
static const uint CounterDrawnPhase2 = 4;
static const uint CounterCount = 5;

groupshared uint g_counters[CounterCount];

bool IsOutsidePlane(float4 plane, float3 boundsMin, float3 boundsMax)
{
    float3 positiveVertex = float3(
        plane.x >= 0.0f ? boundsMax.x : boundsMin.x,
        plane.y >= 0.0f ? boundsMax.y : boundsMin.y,
        plane.z >= 0.0f ? boundsMax.z : boundsMin.z
    );
    return dot(plane.xyz, positiveVertex) + plane.w < 0.0f;
}

bool IntersectsFrustum(float3 boundsMin, float3 boundsMax)
{
    [unroll]
    for (uint index = 0; index < 6; ++index)
    {
        if (IsOutsidePlane(FrustumPlanes[index], boundsMin, boundsMax))
        {
            return false;
        }
    }
    return true;
}

// Conservative HZB test. Returns true only when the whole AABB is behind the
// farthest depth stored over its screen footprint.
bool IsOccludedByHzb(float3 boundsMin, float3 boundsMax)
{
    float2 ndcMin = float2(1.0e30f, 1.0e30f);
    float2 ndcMax = float2(-1.0e30f, -1.0e30f);
    float nearestDepth = 1.0f;

    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        float3 p = float3(
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z
        );
        float4 clip = p.x * ViewProjectionRow[0] + p.y * ViewProjectionRow[1] +
            p.z * ViewProjectionRow[2] + ViewProjectionRow[3];
        if (clip.w <= 1.0e-5f)
        {
            // The box crosses the camera plane: cannot be occlusion tested.
            return false;
        }
        float3 ndc = clip.xyz / clip.w;
        ndcMin = min(ndcMin, ndc.xy);
        ndcMax = max(ndcMax, ndc.xy);
        nearestDepth = min(nearestDepth, ndc.z);
    }
    if (nearestDepth <= 0.0f)
    {
        return false;
    }

    // NDC -> depth-buffer pixels (y down), expanded by one pixel.
    float2 pixelMin = float2(ndcMin.x * 0.5f + 0.5f, 0.5f - ndcMax.y * 0.5f) * ViewportSize;
    float2 pixelMax = float2(ndcMax.x * 0.5f + 0.5f, 0.5f - ndcMin.y * 0.5f) * ViewportSize;
    int2 lastPixel = int2(ViewportSize) - 1;
    int2 p0 = clamp(int2(floor(pixelMin)) - 1, int2(0, 0), lastPixel);
    int2 p1 = clamp(int2(floor(pixelMax)) + 1, int2(0, 0), lastPixel);

    // HZB level L texel t covers depth pixels [t * 2^(L+1), (t+1) * 2^(L+1)).
    // Pick the finest level where the footprint spans at most 2x2 texels.
    uint level = 0;
    [loop]
    while (level + 1 < HzbMipCount)
    {
        uint shift = level + 1;
        int2 t0 = p0 >> shift;
        int2 t1 = p1 >> shift;
        if (t1.x - t0.x <= 1 && t1.y - t0.y <= 1)
        {
            break;
        }
        ++level;
    }
    uint shift = level + 1;
    int2 t0 = p0 >> shift;
    int2 t1 = p1 >> shift;
    if (t1.x - t0.x > 1 || t1.y - t0.y > 1)
    {
        return false;
    }

    float farthest = 0.0f;
    [unroll]
    for (int y = 0; y < 2; ++y)
    {
        [unroll]
        for (int x = 0; x < 2; ++x)
        {
            int2 texel = min(t0 + int2(x, y), t1);
            farthest = max(farthest, Hzb.Load(int3(texel, level)));
        }
    }
    return nearestDepth > farthest;
}

// ISSUE-064: LOD Group Member の Hard switch 判定 (CPU の LodMath::Select + DominantLevel と同じ閾値)。
bool IsLodVisible(InstanceCullData data)
{
    if (data.lodInfo == 0)
    {
        return true;
    }
    uint levelMask = data.lodInfo & 0xff;
    uint levelCount = (data.lodInfo >> 8) & 0xff;
    int forced = (int)LodParams.z;
    if (forced < 0 && LodParams.w < 0.5f)
    {
        forced = 0;                 // view without LOD parameters: LOD0
    }
    if (forced >= 0)
    {
        // Global forced level / LOD off. (A per-group preview level is encoded in min/maxHeight.)
        uint level = min((uint)forced, max(levelCount, 1) - 1);
        return ((levelMask >> level) & 1) != 0;
    }
    float h;
    if (LodParams.y > 0.5f)
    {
        h = data.lodSize * LodCamera.w;
    }
    else
    {
        float distance = max(length(data.lodCenter - LodCamera.xyz), 1.0e-4f);
        h = data.lodSize * LodCamera.w / distance;
    }
    h *= LodParams.x;
    return h >= data.lodMinHeight && h < data.lodMaxHeight;
}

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
    if (index < InstanceCount)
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
