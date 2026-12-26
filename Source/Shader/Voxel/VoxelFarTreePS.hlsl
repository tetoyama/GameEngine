#include "../commonDefine.h"
#include "Voxel.hlsli"
#include "VoxelFarTree.hlsli"

VoxelOutput main(FarTreeVertex input)
{
    // 1 m のブロックごとの明るさの違いと、葉のすきまの暗さ。遠いほど弱く。
    float distance = length(input.world - VoxelCamera.xyz), detail = saturate(1.4f - distance / 900.0f);
    float3 cell = floor(input.world - input.normal * 0.5f);
    float speck = VoxelHash(cell.xz + cell.y * 7.3f);
    if (input.surface.y == 1 && speck < max(0.13f * detail * (input.normal.y < 0.5f ? 1.0f : 0.0f), input.bare)) discard;
    float shade = lerp(1.0f, 0.65f + 0.7f * speck, detail) * lerp(0.55f, 1.0f, input.height);
    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(input.color * shade)), 1.0f);
    // 葉の面は、あらゆる向きを向いている。
    output.Normal = float4(normalize(input.normal + float3(0.0f, input.surface.y == 1 ? 0.45f : 0.0f, 0.0f)) * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, 0.95f, lerp(0.45f, 1.0f, input.height), 0.0f);
    output.Emissive = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w);
    return output;
}
