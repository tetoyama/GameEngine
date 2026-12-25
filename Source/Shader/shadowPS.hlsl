#include "common.hlsl"
#include "commonDefine.h"
#include "MaterialGraph/MaterialGraph.hlsli"
Texture2D g_Texture : register(t0);
SamplerState g_SamplerState : register(s0);

void main(in PS_IN In)
{
    float4 outDiffuse = Material.BaseColor;
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0)
    {
        outDiffuse *= g_Texture.Sample(g_SamplerState, In.TexCoord);
    }
#ifdef MATERIAL_GRAPH
    float3 normal = normalize(In.Normal.xyz);
    float3 emissive = 0.0f;
    float metallic = Material.Metallic, roughness = Material.Roughness, ao = 1.0f, intensity = 0.0f;
    ApplyMaterialGraph(
        g_SamplerState, In.TexCoord, In.WorldPosition.xyz, normal, In.Diffuse,
        outDiffuse, normal, metallic, roughness, ao, emissive, intensity);
#endif
    if (outDiffuse.a <= ALPHA_CLIP_THRESHOLD)
    {
        discard;
    }
}
