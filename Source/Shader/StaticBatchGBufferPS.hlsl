#include "common.hlsl"
#include "commonDefine.h"
#include "Material/SurfaceMaps.hlsli"
#include "MaterialGraph/MaterialGraph.hlsli"

struct StaticBatchPSInput
{
    float4 Position : SV_POSITION;
    float4 Normal : NORMAL0;
    float4 Tangent : TANGENT0;
    float4 Bitangent : BINORMAL0;
    float4 Diffuse : COLOR0;
    float2 TexCoord : TEXCOORD0;
    float4 WorldPosition : TEXCOORD1;
    nointerpolation uint4 InstanceObject : TEXCOORD2;
};

struct StaticBatchGBufferOutput
{
    float4 Albedo : SV_Target0;
    float4 Normal : SV_Target1;
    float4 Position : SV_Target2;
    float4 MaterialData : SV_Target3;
    float4 Emissive : SV_Target4;
    uint4 Parameter : SV_Target5;
};

Texture2D DiffuseTexture : register(t0);
SamplerState LinearSampler : register(s0);

StaticBatchGBufferOutput main(StaticBatchPSInput input)
{
    StaticBatchGBufferOutput output;

    float4 baseColor = Material.BaseColor * float4(input.Diffuse.rgb, 1.0f);   // 頂点カラー (持たないモデルは白)。不透明なので A は使わない
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0)
    {
        baseColor *= DiffuseTexture.Sample(LinearSampler, input.TexCoord);
    }
    if (baseColor.a < ALPHA_CLIP_THRESHOLD)
    {
        discard;
    }

    float3 normal = normalize(input.Normal.xyz);
    float metallic = Material.Metallic;
    float roughness = Material.Roughness;
    float ao = Material.AO;
    float3 emissive = Material.EmissiveColor;
    ApplySurfaceMaps(
        LinearSampler, input.TexCoord, input.WorldPosition.xyz, Material.MaterialFlags,
        baseColor.rgb, normal, metallic, roughness, ao, emissive);
    float emissiveIntensity = Material.EmissiveIntensity;
#ifdef MATERIAL_GRAPH
    ApplyMaterialGraph(
        LinearSampler, input.TexCoord, input.WorldPosition.xyz, normalize(input.Normal.xyz), input.Diffuse,
        baseColor, normal, metallic, roughness, ao, emissive, emissiveIntensity);
    if (baseColor.a < ALPHA_CLIP_THRESHOLD)
    {
        discard;
    }
#endif
    output.Albedo = baseColor;
    output.Normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.Position = float4(input.WorldPosition.xyz, 1.0f);
    output.MaterialData = float4(
        metallic,
        roughness,
        ao,
        0.0f
    );
    output.Emissive = float4(
        emissive,
        emissiveIntensity
    );

    output.Parameter = MakeGBufferParameter(
        input.InstanceObject[StaticInstanceObjectChannel_SceneID],
        input.InstanceObject[StaticInstanceObjectChannel_EntityIndex],
        ShaderID,
        Material.MaterialFlags
    );
    return output;
}
