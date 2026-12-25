// 空 (テクスチャまたは大気の計算) をリニア HDR の Equirect へ描く。mip は GenerateMips で作る。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "SkyCommon.hlsli"

Texture2D SkyTexture : register(t0);
SamplerState SkyWrapSampler : register(s3);

float4 main(PS_IN In) : SV_Target
{
    float3 dir = SceneLookUVToDir(In.TexCoord);
    if (SceneLookHas(SCENE_LOOK_FLAG_SKY_PROCEDURAL))
    {
        float cloudAlpha;
        return float4(ProceduralSky(dir, 5, cloudAlpha), 1.0f);
    }
    uint w, h;
    SkyTexture.GetDimensions(w, h);
    float2 uv = SceneLookClampPole(In.TexCoord + float2(SceneLookSkyParams.x * 0.1591549f, 0.0f), (float) h);
    // 出力 1 Texel が覆う範囲の 4 点を平均する (大きい空テクスチャの縮小)。
    float2 texel = SceneLookScreen.zw * 0.25f;
    float3 color = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 offset = float2((i & 1) ? texel.x : -texel.x, (i & 2) ? texel.y : -texel.y);
        color += SceneLookDecodeSky(SkyTexture.SampleLevel(SkyWrapSampler, uv + offset, 0).rgb);
    }
    return float4(color * 0.25f * SceneLookSkyTint.rgb * SceneLookSkyTint.a, 1.0f);
}
