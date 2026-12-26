#include "../commonDefine.h"
#include "Voxel.hlsli"
#include "VoxelBlade.hlsli"

VoxelOutput main(BladeVertex input)
{
    VoxelSurface surface = Surfaces[input.ids.x];
    float t = (min(floor(input.light.x * input.root.z), input.root.z - 1.0f) + 0.75f) / (input.root.z + 0.5f);     // 明るさも画素ごとの段にする
    // 色むらの式は VoxelPS と同じ。根元は地面に溶け、先は光を通して明るい。
    float macro = VoxelNoise(input.world.xz * 0.045f) * 0.6f + VoxelNoise(input.world.xz * 0.21f + input.world.y * 0.13f) * 0.4f;
    float3 albedo = VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(input.root.xy, surface.layer), 0.0f).rgb) * input.tint * lerp(0.80f, 1.18f, macro);
    albedo *= lerp(float3(0.62f, 0.66f, 0.62f), float3(1.32f, 1.26f, 1.02f), t);
    albedo = lerp(albedo, float3(0.64f, 0.68f, 0.74f), input.light.w);
    float wet = VoxelLook.z * smoothstep(0.72f, 0.95f, input.light.y);
    albedo *= lerp(1.0f, 0.75f, wet);
    float sky = input.light.y * input.light.y * (0.35f + 0.65f * input.light.y);
    float ao = lerp(0.5f, 1.0f, t) * max(sky, 0.012f);
    float3 glow = 0.0f;
    if (input.light.z > 0.0f)
    {
        VoxelSurface lamp = Surfaces[input.ids.y * SURFACES];
        float3 source = lamp.color * VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(0.5f, 0.5f, lamp.layer), 9.0f).rgb);
        source /= max(max(source.r, source.g), max(source.b, 1.0e-3f));
        glow = albedo * lerp(source, 1.0f, 0.25f) * pow(saturate(input.light.z), 2.2f) * 1.6f * lerp(0.5f, 1.0f, t);
    }
    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(albedo)), 1.0f);
    output.Normal = float4(normalize(input.normal) * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, lerp(0.8f, 0.65f, wet), max(ao, 0.004f), 0.0f);
    output.Emissive = EncodeEmissive(glow);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w | (input.light.y < 0.02f ? MATERIAL_FLAG_NO_SUNLIGHT : 0u));
    return output;
}
