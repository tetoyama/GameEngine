#include "../commonDefine.h"
#include "Voxel.hlsli"

VoxelOutput main(VoxelVertex input, bool front : SV_IsFrontFace)
{
    float layer = (float)input.ids.y, vein = -1.0f;
    float3 bare = input.tint.rgb;
    float3 tint = input.tint.rgb;
    float glow = input.light.w;
    if (!(input.ids.w & 2))
    {
        VoxelSurface surface = Surfaces[input.ids.y];
        layer = surface.layer;
        vein = surface.vein;
        tint *= surface.color;
        glow += surface.light * 0.3f;
        if (surface.tint == 3) tint *= lerp(ChunkGrass[0].rgb, 1.0f, BlockColor.Sample(BlockSampler, float3(input.uv, layer)).a);
        else if (surface.tint) tint *= surface.tint == 2 ? ChunkFoliage[0].rgb : ChunkGrass[0].rgb;
    }
    float2 dx = ddx(input.uv), dy = ddy(input.uv), uv = clamp(input.uv, 0.001f, 0.999f);
    if (VoxelLook.x > 0.0f) uv = (floor(uv * VoxelLook.x) + 0.5f) / VoxelLook.x;
    float4 color = BlockColor.SampleGrad(BlockSampler, float3(uv, layer), dx, dy), detail = BlockDetail.SampleGrad(BlockSampler, float3(uv, layer), dx, dy);
    if (vein >= 0.0f)
    {
        float4 ore = BlockColor.SampleGrad(BlockSampler, float3(uv, vein), dx, dy);
        color.rgb = lerp(color.rgb, ore.rgb, ore.a);
        tint = lerp(tint, bare, ore.a);
    }
    // cut: 不透明度がこれより低い所は抜く。0 は、丸ごとのブロックなので抜かない。
    if (color.a < input.light.z) discard;
    float3 albedo = VoxelToLinear(color.rgb) * tint, normal = normalize(front || (input.ids.w & 8) ? input.normal : -input.normal);
    float sky = input.light.y * input.light.y;
    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(albedo)), 1.0f);
    output.Normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, detail.z, max(sky, 0.02f), 0.0f);
    output.Emissive = EncodeEmissive(albedo * glow);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w | (input.light.y < 0.02f ? MATERIAL_FLAG_NO_SUNLIGHT : 0u));
    return output;
}
