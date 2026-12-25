// 半解像度の間接光を全解像度へ広げ、面の色を掛けて SceneColor へ足す (加算 Blend)。
#include "ScreenSpace.hlsli"
#include "../commonDefine.h"
#include "../Material/SceneLook.hlsli"

Texture2D Light : register(t0);
Texture2D<float> SceneDepth : register(t1);
Texture2D Albedo : register(t2);
Texture2D SurfaceParams : register(t3);
Texture2D<uint4> Param : register(t4);

float4 main(PS_IN In) : SV_Target
{
    int3 pixel = int3(In.Position.xy, 0);
    float depth = SceneDepth.Load(pixel);
    // 自前の陰影を持つ材質 (Toon、Unlit) には足さない。1 = PBR。
    if (depth >= 1.0f || Param.Load(pixel)[GBufferParamChannel_ShaderID] != 1u)
        discard;
    float z = ViewZ(depth);
    float tolerance = z * 0.02f + 0.01f;
    uint w, h;
    Light.GetDimensions(w, h);
    float2 center = In.Position.xy * 0.5f - 0.5f;
    int2 base = int2(floor(center));
    float2 f = center - float2(base);
    float3 sum = 0.0f;
    float total = 0.0f;
    [unroll]
    for (int index = 0; index < 4; ++index)
    {
        int2 offset = int2(index & 1, index >> 1);
        float4 value = Light.Load(int3(clamp(base + offset, int2(0, 0), int2(w, h) - 1), 0));
        float2 side = lerp(1.0f - f, f, float2(offset));
        float weight = side.x * side.y * exp(-abs(value.a - z) / tolerance) + 1.0e-5f;
        sum += value.rgb * weight;
        total += weight;
    }
    float3 diffuse = SRGBToLinear(Albedo.Load(pixel).rgb) * (1.0f - saturate(SurfaceParams.Load(pixel).r));
    return float4(sum / total * diffuse * SceneLookIndirect.y, 1.0f);
}
