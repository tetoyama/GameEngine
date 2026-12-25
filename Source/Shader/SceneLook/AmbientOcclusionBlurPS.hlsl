// 半解像度 AO を深度を見ながら 4x4 平均し、全解像度へ拡大する (4x4 の回転パターンを消す)。
#include "../common.hlsl"
#include "../sceneLookDefine.h"

Texture2D<float2> HalfOcclusion : register(t0);
Texture2D<float> SceneDepth : register(t1);

float ViewZ(float depth)
{
    return SceneLookProjectionOffset.z > 0.5f
        ? (depth - SceneLookProjection.w) / SceneLookProjection.z
        : SceneLookProjection.w / (depth - SceneLookProjection.z);
}

float main(PS_IN In) : SV_Target
{
    int2 pixel = int2(In.Position.xy);
    float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth >= 1.0f)
        return 1.0f;
    float z = ViewZ(depth);
    // 面の傾きの分は同じ面とみなす。
    float zx = ViewZ(SceneDepth.Load(int3(min(pixel.x + 1, (int) SceneLookScreen.x - 1), pixel.y, 0)));
    float zy = ViewZ(SceneDepth.Load(int3(pixel.x, min(pixel.y + 1, (int) SceneLookScreen.y - 1), 0)));
    float slope = min(max(abs(zx - z), abs(zy - z)), z * 0.02f);
    float tolerance = z * 0.004f + slope * 5.0f + 0.002f;

    uint w, h;
    HalfOcclusion.GetDimensions(w, h);
    float2 center = (float2(pixel) + 0.5f) * 0.5f;
    int2 base = int2(floor(center - 0.5f)) - 1;
    float sum = 0.0f;
    float weightSum = 0.0f;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            int2 p = clamp(base + int2(x, y), int2(0, 0), int2(w, h) - 1);
            float2 value = HalfOcclusion.Load(int3(p, 0));
            float weight = exp(-abs(value.y - z) / tolerance) + 1.0e-4f;
            sum += value.x * weight;
            weightSum += weight;
        }
    }
    return sum / weightSum;
}
