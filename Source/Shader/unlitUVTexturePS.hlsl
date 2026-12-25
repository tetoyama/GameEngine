
#include "common.hlsl"
#include "Material/SceneLook.hlsli"

Texture2D g_Texture : register(t0);
SamplerState g_SamplerState : register(s0);

void main(in PS_IN In, out float4 outDiffuse : SV_Target)
{
    outDiffuse = Material.BaseColor;
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0)
    {
        outDiffuse *= g_Texture.Sample(g_SamplerState, In.TexCoord);
    }

    if (outDiffuse.a <= ALPHA_CLIP_THRESHOLD)
    {
        discard;
    }
    // 3D の Scene に描くときだけリニアへ戻す (UI の描画では Flag が立たない)。
    outDiffuse.rgb = SceneLookFromDisplay(outDiffuse.rgb);
    
}
