// Bloom の拡大 (3x3 tent)。小さい段をぼかして大きい段へ混ぜる。
#include "../common.hlsl"
#include "../sceneLookDefine.h"

Texture2D Smaller : register(t0);
Texture2D Current : register(t1);
SamplerState LinearClamp : register(s6);

float4 main(PS_IN In) : SV_Target
{
    float2 t = SceneLookBloomTexel.xy;
    float2 uv = In.TexCoord;
    float3 blur = Smaller.SampleLevel(LinearClamp, uv, 0).rgb * 4.0f;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(-t.x, 0), 0).rgb * 2.0f;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(t.x, 0), 0).rgb * 2.0f;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(0, -t.y), 0).rgb * 2.0f;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(0, t.y), 0).rgb * 2.0f;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(-t.x, -t.y), 0).rgb;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(t.x, -t.y), 0).rgb;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(-t.x, t.y), 0).rgb;
    blur += Smaller.SampleLevel(LinearClamp, uv + float2(t.x, t.y), 0).rgb;
    float3 current = Current.SampleLevel(LinearClamp, uv, 0).rgb;
    return float4(lerp(current, blur / 16.0f, saturate(SceneLookBloom.z)), 1.0f);
}
