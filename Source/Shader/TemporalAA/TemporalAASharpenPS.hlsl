// ==========================================
// TemporalAASharpenPS.hlsl
// TAA の解像結果へアンシャープマスクを掛けてシーン色へ書き戻す。
// 履歴へは書かない (シャープ化を毎Frame累積させないため)。
// リンギングを避けるため結果を十字近傍の min/max に収める。
// ==========================================
#include "../common.hlsl"
#include "TemporalCommon.h"

Texture2D<float4> ResolvedColor : register(t0);

float Luma(float3 color)
{
    return dot(color, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 CompressHdr(float3 color)
{
    return color / (1.0f + Luma(color));
}

float3 DecompressHdr(float3 color)
{
    return color / max(1e-4f, 1.0f - Luma(color));
}

float3 LoadCompressed(int2 pixel)
{
    const int2 maxPixel = int2(TemporalScreen.xy) - 1;
    return CompressHdr(ResolvedColor.Load(int3(clamp(pixel, int2(0, 0), maxPixel), 0)).rgb);
}

float4 main(in PS_IN In) : SV_Target
{
    const int2 pixel = int2(In.Position.xy);
    const float3 center = LoadCompressed(pixel);
    const float3 up = LoadCompressed(pixel + int2(0, -1));
    const float3 down = LoadCompressed(pixel + int2(0, 1));
    const float3 left = LoadCompressed(pixel + int2(-1, 0));
    const float3 right = LoadCompressed(pixel + int2(1, 0));

    const float3 blur = (up + down + left + right) * 0.25f;
    float3 sharpened = center + (center - blur) * TemporalParams.y;

    const float3 minimum = min(center, min(min(up, down), min(left, right)));
    const float3 maximum = max(center, max(max(up, down), max(left, right)));
    sharpened = clamp(sharpened, minimum, maximum);

    const float alpha = ResolvedColor.Load(int3(pixel, 0)).a;
    return float4(DecompressHdr(sharpened), alpha);
}
