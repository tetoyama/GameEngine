// 場面を升目に塗る。影と同じ頂点シェーダーで 3 方向から描き、色の代わりに升目へ書く。
#include "../common.hlsl"
#include "../worldLightDefine.h"

Texture2D DiffuseTexture : register(t0);
Texture2D EmissiveTexture : register(t6);
SamplerState LinearSampler : register(s0);

RWTexture3D<unorm float4> VoxelColor : register(u0);
RWTexture3D<snorm float4> VoxelNormal : register(u1);
RWTexture3D<float3> VoxelEmissive : register(u2);
RWTexture3D<unorm float> BlockFilled : register(u3);

float3 ToLinear(float3 color) { return pow(max(color, 0.0f), 2.2f); }

void main(PS_IN In)
{
    const float4 origin = WorldLightVoxelOrigin[WorldLightLevel];
    const float3 grid = floor((In.WorldPosition.xyz - origin.xyz) / origin.w);
    if (any(grid < 0.0f) || any(grid >= WORLD_LIGHT_VOXELS))
        discard;
    const uint3 cell = (uint3) grid;

    float4 color = Material.BaseColor * float4(In.Diffuse.rgb, 1.0f);
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0u)
        color *= DiffuseTexture.SampleBias(LinearSampler, In.TexCoord, 1.0f);
    if (color.a < 0.4f)
        discard;

    float3 emissive = Material.EmissiveColor;
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_EMISSIVE_TEXTURE) != 0u)
        emissive *= EmissiveTexture.SampleBias(LinearSampler, In.TexCoord, 1.0f).rgb;

    // 金属は拡散の跳ね返りが弱い。映り込みの分として半分残す。
    const float3 albedo = min(ToLinear(color.rgb), 0.9f) * (1.0f - 0.5f * saturate(Material.Metallic));
    BlockFilled[cell / (uint) WORLD_LIGHT_BLOCK] = 1.0f;
    VoxelColor[cell] = float4(sqrt(albedo), 1.0f);
    VoxelNormal[cell] = float4(normalize(In.Normal.xyz), 0.0f);
    VoxelEmissive[cell] = min(ToLinear(emissive) * Material.EmissiveIntensity, 16.0f);
}
