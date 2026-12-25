#include "../commonDefine.h"
#include "VoxelFar.hlsli"

VoxelOutput main(FarVertexOut input)
{
    if (FarHidden(input.world.xz)) discard;
    float3 normal = normalize(input.normal);
    // 近くで見える細かい色むらを、離れるほど弱く続ける。
    float distance = length(input.world - VoxelCamera.xyz);
    float macro = VoxelNoise(input.world.xz * 0.045f) * 0.6f + VoxelNoise(input.world.xz * 0.21f) * 0.4f;
    float grain = VoxelNoise(input.world.xz * 0.9f);
    float3 albedo = input.color * lerp(0.80f, 1.18f, macro) * lerp(1.0f, 0.75f + 0.5f * grain, saturate(1.0f - distance / 900.0f));
    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(albedo)), 1.0f);
    output.Normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, 0.92f, 1.0f, 0.0f);
    output.Emissive = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w);
    return output;
}
