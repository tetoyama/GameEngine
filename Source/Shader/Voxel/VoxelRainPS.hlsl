// 雨粒の筋、はね、雪、木の葉。Blend は One / SrcAlpha (a = 後ろを残す割合)。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "Voxel.hlsli"

SamplerState WrapSampler : register(s3);

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0, float4 color : COLOR0, nointerpolation uint kind : TEXCOORD1) : SV_Target
{
    float3 light = SampleSkyIrradiance(WrapSampler, float3(0.0f, 1.0f, 0.0f)) + SceneLookSunColor.rgb * saturate(SceneLookSunDirection.y) * 0.25f;
    if (kind == 2)
    {
        // 葉の形も、5 x 5 の画素で。
        float2 pixel = floor(uv * 5.0f) - 2.0f;
        if (abs(pixel.x) + abs(pixel.y) > 2.5f) discard;
        float cover = saturate(color.a * 1.5f);
        return float4(light * color.rgb * (pixel.x == 0.0f ? 0.75f : 1.0f) * cover, 1.0f - cover);
    }
    if (kind == 1)
    {
        float2 pixel = floor(uv * 3.0f) - 1.0f;
        if (abs(pixel.x) + abs(pixel.y) > 1.5f) discard;
        float cover = color.a * 0.85f;
        return float4(light * 1.05f * cover, 1.0f - cover);
    }
    float cover = (1.0f - abs(uv.x * 2.0f - 1.0f)) * smoothstep(0.0f, 0.5f, uv.y) * color.a * 0.55f;
    return float4(light * float3(1.5f, 1.65f, 1.8f) * cover, 1.0f - cover);
}
