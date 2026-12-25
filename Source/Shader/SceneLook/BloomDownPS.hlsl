// Bloom の縮小 (Jimenez 2014 の 13 tap)。最初の段はしきい値と Karis 平均で光点のちらつきを抑える。
#include "../common.hlsl"
#include "../sceneLookDefine.h"

Texture2D Source : register(t0);
SamplerState LinearClamp : register(s6);

float3 Fetch(float2 uv)
{
    float3 color = Source.SampleLevel(LinearClamp, uv, 0).rgb;
    return (color == color) ? clamp(color, 0.0f, 500.0f) : 0.0f;
}

float Weight(float3 color)
{
    return SceneLookBloom.w > 0.5f ? 1.0f / (1.0f + max(color.r, max(color.g, color.b))) : 1.0f;
}

float3 Threshold(float3 color)
{
    float brightness = max(color.r, max(color.g, color.b)) * SceneLookGrade.x;
    float threshold = SceneLookBloom.y;
    float knee = threshold * 0.5f + 1.0e-4f;
    float soft = clamp(brightness - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee);
    return color * max(soft, brightness - threshold) / max(brightness, 1.0e-4f);
}

float4 main(PS_IN In) : SV_Target
{
    float2 t = SceneLookBloomTexel.xy;
    float2 uv = In.TexCoord;
    float3 a = Fetch(uv + t * float2(-2, -2));
    float3 b = Fetch(uv + t * float2(0, -2));
    float3 c = Fetch(uv + t * float2(2, -2));
    float3 d = Fetch(uv + t * float2(-2, 0));
    float3 e = Fetch(uv);
    float3 f = Fetch(uv + t * float2(2, 0));
    float3 g = Fetch(uv + t * float2(-2, 2));
    float3 h = Fetch(uv + t * float2(0, 2));
    float3 i = Fetch(uv + t * float2(2, 2));
    float3 j = Fetch(uv + t * float2(-1, -1));
    float3 k = Fetch(uv + t * float2(1, -1));
    float3 l = Fetch(uv + t * float2(-1, 1));
    float3 m = Fetch(uv + t * float2(1, 1));

    float3 g0 = (j + k + l + m) * 0.25f;
    float3 g1 = (a + b + d + e) * 0.25f;
    float3 g2 = (b + c + e + f) * 0.25f;
    float3 g3 = (d + e + g + h) * 0.25f;
    float3 g4 = (e + f + h + i) * 0.25f;
    float w0 = 0.5f * Weight(g0);
    float w1 = 0.125f * Weight(g1);
    float w2 = 0.125f * Weight(g2);
    float w3 = 0.125f * Weight(g3);
    float w4 = 0.125f * Weight(g4);
    float3 color = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / (w0 + w1 + w2 + w3 + w4);
    if (SceneLookBloom.w > 0.5f)
        color = Threshold(color);
    return float4(color, 1.0f);
}
