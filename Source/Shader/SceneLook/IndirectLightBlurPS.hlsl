// 間接光を、同じ面の近くどうしで平均する (4x4)。SceneLookIndirect.z = 取る間隔 (1 → 4 と 2 回掛けて 16x16 相当)。
#include "ScreenSpace.hlsli"

Texture2D Light : register(t0);
Texture2D SceneNormal : register(t1);

float4 main(PS_IN In) : SV_Target
{
    int2 pixel = int2(In.Position.xy);
    float4 center = Light.Load(int3(pixel, 0));
    if (center.a >= 59999.0f)
        return center;
    uint w, h;
    Light.GetDimensions(w, h);
    int stride = (int) SceneLookIndirect.z;
    float3 normal = SceneNormal.Load(int3(pixel * 2, 0)).xyz * 2.0f - 1.0f;
    float tolerance = center.a * 0.02f * (float) stride + 0.02f;
    float3 sum = 0.0f;
    float total = 0.0f;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            int2 p = clamp(pixel + (int2(x, y) - 1) * stride, int2(0, 0), int2(w, h) - 1);
            float4 value = Light.Load(int3(p, 0));
            float3 other = SceneNormal.Load(int3(p * 2, 0)).xyz * 2.0f - 1.0f;
            float weight = exp(-abs(value.a - center.a) / tolerance) * pow(saturate(dot(normal, other)), 8.0f) + 1.0e-4f;
            sum += value.rgb * weight;
            total += weight;
        }
    }
    return float4(sum / total, center.a);
}
