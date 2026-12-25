// 画面空間の計算 (AO、接触影、間接光) が共有する、深度と位置の変換。
#ifndef SCREEN_SPACE_HLSLI
#define SCREEN_SPACE_HLSLI
#include "../common.hlsl"
#include "../sceneLookDefine.h"

float ViewZ(float depth)
{
    return SceneLookProjectionOffset.z > 0.5f
        ? (depth - SceneLookProjection.w) / SceneLookProjection.z
        : SceneLookProjection.w / (depth - SceneLookProjection.z);
}

float3 ViewPosition(float2 pixel, float z)
{
    float2 ndc = float2(pixel.x * SceneLookScreen.z * 2.0f - 1.0f, 1.0f - pixel.y * SceneLookScreen.w * 2.0f);
    float scale = SceneLookProjectionOffset.z > 0.5f ? 1.0f : z;
    return float3((ndc - SceneLookProjectionOffset.xy) / SceneLookProjection.xy * scale, z);
}

// ViewPosition の逆。戻り値は画素の座標。
float2 ViewToPixel(float3 position)
{
    float scale = SceneLookProjectionOffset.z > 0.5f ? 1.0f : position.z;
    float2 ndc = position.xy * SceneLookProjection.xy / scale + SceneLookProjectionOffset.xy;
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * SceneLookScreen.xy;
}

float3 ViewNormal(float3 encoded)
{
    return normalize(mul(float4(encoded * 2.0f - 1.0f, 0.0f), View).xyz);
}

// 半解像度の計算で、4x4 画素ごとに向きと歩幅を変える (後段の 4x4 平均で消える)。
void CellNoise(int2 pixel, out float rotation, out float jitter)
{
    int2 cell = pixel & 3;
    rotation = (float) (((cell.x + cell.y) & 3) * 4 + cell.x) / 16.0f;
    jitter = frac((float) ((cell.y - cell.x) & 3) * 0.25f + 0.125f);
}

#endif
