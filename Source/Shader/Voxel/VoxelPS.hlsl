#include "../commonDefine.h"
#include "Voxel.hlsli"

VoxelOutput main(VoxelVertex input, bool front : SV_IsFrontFace)
{
    VoxelSurface surface = Surfaces[input.ids.y];
    float3 normal = input.normal, tangent, up;
    float2 uv;
#ifdef VOXEL_CARDS
    uv = input.uv;
    tangent = normalize(cross(float3(0, 1, 0), normal) + float3(1.0e-4f, 0, 0));
    up = cross(normal, tangent);
#else
    uint axis = input.ids.x >> 1;
    if (axis == 0) { uv = float2(input.world.z, -input.world.y - input.light.w); tangent = float3(0, 0, 1); up = float3(0, 1, 0); }
    else if (axis == 1) { uv = input.world.xz; tangent = float3(1, 0, 0); up = float3(0, 0, -1); }
    else { uv = float2(input.world.x, -input.world.y - input.light.w); tangent = float3(1, 0, 0); up = float3(0, 1, 0); }
    uv /= surface.tile;
    float groove = 1.0f;
    if (input.ids.w)
    {
        // 仲間のいない側の縁だけを、枠の絵にする。両隣はいて斜めだけいない角にも、四角く付ける。
        float2 at = frac(axis == 0 ? input.world.zy : axis == 1 ? input.world.xz : input.world.xy);
        uint2 upper = at >= 0.5f ? 1u : 0u;
        float2 inside = min(at, 1.0f - at);
        bool2 open = bool2(!(input.ids.w & (1u << upper.x)), !(input.ids.w & (4u << upper.y)));
        float distance = min(open.x ? inside.x : 1.0f, open.y ? inside.y : 1.0f);
        if (!open.x && !open.y && !(input.ids.w & (16u << (upper.x + upper.y * 2)))) distance = max(inside.x, inside.y);
        if (distance < surface.edge) surface.layer = Surfaces[input.ids.y / SURFACES * SURFACES + 4].layer;
        groove = 1.0f - 0.45f * saturate(1.0f - abs(distance - surface.edge) * 28.0f);
    }
#endif
    float4 color = BlockColor.Sample(BlockSampler, float3(uv, surface.layer));
    float4 detail = BlockDetail.Sample(BlockSampler, float3(uv, surface.layer));
#ifdef VOXEL_CUTOUT
    // 遠くで葉が消えないように、ぼけた分だけ しきい値を下げる。
    float2 step = max(abs(ddx(uv)), abs(ddy(uv))) * 512.0f;
    float mip = max(0.0f, log2(max(step.x, step.y)));
    if (color.a < 0.5f / (1.0f + mip * 0.22f)) discard;
#else
    // 広げて使う画像は、向きと大きさを変えたもう 1 枚と混ぜて、繰り返しを目立たなくする。
    if (surface.tile > 1.5f && surface.turn > 0.5f)
    {
        float2 other = float2(uv.y, -uv.x) * 0.71f + 0.37f;
        float mixAmount = smoothstep(0.38f, 0.62f, VoxelNoise(uv * 0.83f + input.world.y * 0.11f) + (color.g - 0.4f) * 0.25f);
        float4 second = BlockDetail.Sample(BlockSampler, float3(other, surface.layer));
        color = lerp(color, BlockColor.Sample(BlockSampler, float3(other, surface.layer)), mixAmount);
        second.xy = 0.5f + float2(-(second.y - 0.5f), second.x - 0.5f);
        detail = lerp(detail, second, mixAmount);
    }
#endif
    float3 albedo = VoxelToLinear(color.rgb) * surface.color;
#ifndef VOXEL_CARDS
    albedo *= groove;
#endif
    if (surface.tint == 3) albedo *= lerp(input.tint, 1.0f, color.a);
    else albedo *= input.tint;
    // 広い所での色のむら。
    float macro = VoxelNoise(input.world.xz * 0.045f) * 0.6f + VoxelNoise(input.world.xz * 0.21f + input.world.y * 0.13f) * 0.4f;
    albedo *= lerp(0.80f, 1.18f, macro);

    float3 bump = float3(detail.xy * 2.0f - 1.0f, 0.0f);
    bump.z = sqrt(saturate(1.0f - dot(bump.xy, bump.xy)));
#ifdef VOXEL_CARDS
    bump.xy *= 0.4f;
#endif
    // 影の画像が届かない遠くでは、日の届かない所を色で暗くする。
    albedo *= lerp(1.0f, lerp(0.12f, 1.0f, saturate(input.light.y * 1.5f)), saturate((length(input.world - VoxelCamera.xyz) - 60.0f) / 40.0f));

    normal = normalize(tangent * bump.x + up * bump.y + normal * bump.z);

    // 空の届かない所は暗い。目が慣れた分の、わずかな明るさは残す。
    float sky = input.light.y * input.light.y * (0.35f + 0.65f * input.light.y);
    float ao = lerp(0.34f, 1.0f, input.light.x) * max(sky, 0.012f);
    float3 glow = 0.0f;
    if (input.light.z > 0.0f)
    {
        float3 source = Surfaces[input.ids.z * SURFACES].color * VoxelToLinear(BlockColor.SampleLevel(BlockSampler, float3(0.5f, 0.5f, Surfaces[input.ids.z * SURFACES].layer), 9).rgb);
        source /= max(max(source.r, source.g), max(source.b, 1.0e-3f));
        glow = albedo * lerp(source, 1.0f, 0.25f) * pow(saturate(input.light.z), 2.2f) * 1.6f * lerp(0.5f, 1.0f, input.light.x);
    }
    glow += albedo * detail.w * surface.light;

    VoxelOutput output;
    output.Albedo = float4(VoxelToDisplay(saturate(albedo)), 1.0f);
    output.Normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.world, 1.0f);
    output.Material = float4(0.0f, detail.z, max(ao, 0.004f), 0.0f);
    output.Emissive = EncodeEmissive(glow);
    output.Param = MakeGBufferParameter(VoxelObject.x, VoxelObject.y, VoxelObject.z, VoxelObject.w | (input.light.y < 0.02f ? MATERIAL_FLAG_NO_SUNLIGHT : 0u));
    return output;
}
