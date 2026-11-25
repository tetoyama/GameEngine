// =======================================================================
//
// ClusteredLightHeatmapPS.hlsl
//
// Debug overlay: lights per cluster at each GBuffer pixel, drawn with alpha
// blending over the lit image (LightingVS fullscreen triangle).
// Blue = few lights, red = ClusterHeatmapMaxLights, magenta = cluster overflow.
//
// =======================================================================
#include "commonDefine.h"
#include "common.hlsl"
#include "clusteredLightingDefine.h"

Texture2D GPosition : register(t2);
Texture2D<uint4> GParam : register(t5);
StructuredBuffer<uint2> ClusterGrid : register(t21);

uint ResolveClusterIndex(float3 worldPos)
{
    float3 viewPos = mul(float4(worldPos, 1.0), ClusterView).xyz;
    float viewZ = max(viewPos.z, 1.0e-4);
    float2 ndc = viewPos.xy / viewZ * ClusterProjScale + ClusterProjOffset;
    int tileX = (int) floor((ndc.x * 0.5 + 0.5) * CLUSTER_GRID_X);
    int tileY = (int) floor((0.5 - ndc.y * 0.5) * CLUSTER_GRID_Y);
    int slice = (int) floor(log(viewZ) * ClusterSliceScale + ClusterSliceBias);
    tileX = clamp(tileX, 0, CLUSTER_GRID_X - 1);
    tileY = clamp(tileY, 0, CLUSTER_GRID_Y - 1);
    slice = clamp(slice, 0, CLUSTER_GRID_Z - 1);
    return (uint) (tileX + CLUSTER_GRID_X * (tileY + CLUSTER_GRID_Y * slice));
}

float3 HeatColor(float t)
{
    // 0 -> blue, 0.33 -> cyan/green, 0.66 -> yellow, 1 -> red
    t = saturate(t);
    float3 c;
    c.r = saturate(t * 3.0 - 1.0);
    c.g = t < 0.66 ? saturate(t * 3.0) : saturate((1.0 - t) * 3.0);
    c.b = saturate(1.0 - t * 3.0);
    return c;
}

float4 main(PS_IN In) : SV_Target
{
    uint width, height;
    GParam.GetDimensions(width, height);
    int2 pixel = int2(In.TexCoord * float2(width, height));
    uint4 param = GParam.Load(int3(pixel, 0));
    if (param.y == GBufferParam_InvalidID)
    {
        discard;
    }

    float3 worldPos = GPosition.Load(int3(pixel, 0)).xyz;
    uint count = 0;
    bool overflow = false;
    if (ClusterMode == CLUSTER_MODE_BRUTE_FORCE)
    {
        count = ClusterLightCount;
    }
    else if (ClusterMode != CLUSTER_MODE_OFF)
    {
        uint clusterIndex = ResolveClusterIndex(worldPos);
        count = ClusterGrid[clusterIndex].y;
        overflow = count >= (uint) CLUSTER_MAX_LIGHTS_PER_CLUSTER;
    }

    if (overflow)
    {
        return float4(1.0, 0.0, 1.0, 0.75);
    }
    if (count == 0)
    {
        return float4(0.0, 0.0, 0.15, 0.45);
    }
    float t = (float) count / (float) max(ClusterHeatmapMaxLights, 1u);
    return float4(HeatColor(t), 0.6);
}
