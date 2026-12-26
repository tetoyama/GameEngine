// StaticBatchCullCS.hlsl と StaticBatchClusterCullCS.hlsl が共有する、入力と判定。
#ifndef STATIC_BATCH_CULLING_HLSLI
#define STATIC_BATCH_CULLING_HLSLI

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
    float4 MeshLod;                 // x: allowed error of a simplified mesh as a fraction of the screen height (0 = off), y: error allowed anywhere (world, clusters only)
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

Texture2D<float> Hzb : register(t2);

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

#endif
