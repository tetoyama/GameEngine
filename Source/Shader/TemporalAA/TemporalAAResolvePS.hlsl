// ==========================================
// TemporalAAResolvePS.hlsl
//
// 1. 今Frame色: 3x3 近傍をジッター位置に対する Gaussian (Blackman-Harris 近似) で
//    再構成し、ジッターを打ち消した画素中心の値を得る。
// 2. 速度: 3x3 近傍で最も手前 (深度最小) の画素の Motion Vector を使う (輪郭の取りこぼし防止)。
// 3. 履歴: 前FrameのUVを Catmull-Rom で読み、YCoCg 近傍の分散AABB (min/max と交差) へ Clip する。
// 4. 合成: HDR を Karis の輝度重み (c / (1 + luma)) で圧縮した空間で行い、
//    今Frameと履歴の輝度差が大きいほど Feedback を下げてちらつきとゴーストを抑える。
// 出力は線形HDRの履歴 (シャープ化前)。シャープ化は TemporalAASharpenPS が別に行う。
// ==========================================
#include "../common.hlsl"
#include "TemporalCommon.h"

Texture2D<float4> CurrentColor : register(t0);
Texture2D<float4> HistoryColor : register(t1);
Texture2D<float2> VelocityTexture : register(t2);
Texture2D<float> SceneDepth : register(t3);
SamplerState LinearClamp : register(s6);

static const int2 kNeighborOffsets[9] =
{
    int2(-1, -1), int2(0, -1), int2(1, -1),
    int2(-1, 0), int2(0, 0), int2(1, 0),
    int2(-1, 1), int2(0, 1), int2(1, 1)
};

float Luma(float3 color)
{
    return dot(color, float3(0.2126f, 0.7152f, 0.0722f));
}

// HDRの輝度重み付け圧縮 (Karis)。明るい1画素が平均を支配して点滅するのを防ぐ。
float3 CompressHdr(float3 color)
{
    return color / (1.0f + Luma(color));
}

float3 DecompressHdr(float3 color)
{
    return color / max(1e-4f, 1.0f - Luma(color));
}

float3 RGBToYCoCg(float3 c)
{
    return float3(
        dot(c, float3(0.25f, 0.5f, 0.25f)),
        dot(c, float3(0.5f, 0.0f, -0.5f)),
        dot(c, float3(-0.25f, 0.5f, -0.25f)));
}

float3 YCoCgToRGB(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// AABB の中心へ向けて線分で Clip する (Clamp より色の偏りが少ない)。
float3 ClipToAABB(float3 aabbMin, float3 aabbMax, float3 value)
{
    const float3 center = 0.5f * (aabbMax + aabbMin);
    const float3 extent = 0.5f * (aabbMax - aabbMin) + 1e-5f;
    const float3 offset = value - center;
    const float3 units = abs(offset / extent);
    const float maxUnit = max(units.x, max(units.y, units.z));
    return maxUnit > 1.0f ? center + offset / maxUnit : value;
}

// 5 tap の Catmull-Rom。Bilinear より履歴のボケ蓄積が少ない。
float3 SampleHistoryCatmullRom(float2 uv)
{
    const float2 size = TemporalScreen.xy;
    const float2 invSize = TemporalScreen.zw;
    const float2 samplePosition = uv * size;
    const float2 texPos1 = floor(samplePosition - 0.5f) + 0.5f;
    const float2 f = samplePosition - texPos1;

    const float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    const float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    const float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    const float2 w3 = f * f * (-0.5f + 0.5f * f);

    const float2 w12 = w1 + w2;
    const float2 offset12 = w2 / w12;

    const float2 texPos0 = (texPos1 - 1.0f) * invSize;
    const float2 texPos3 = (texPos1 + 2.0f) * invSize;
    const float2 texPos12 = (texPos1 + offset12) * invSize;

    float3 result = 0.0f;
    float weight = 0.0f;
    float w;
    w = w12.x * w0.y;  result += HistoryColor.SampleLevel(LinearClamp, float2(texPos12.x, texPos0.y), 0).rgb * w;  weight += w;
    w = w0.x * w12.y;  result += HistoryColor.SampleLevel(LinearClamp, float2(texPos0.x, texPos12.y), 0).rgb * w;  weight += w;
    w = w12.x * w12.y; result += HistoryColor.SampleLevel(LinearClamp, float2(texPos12.x, texPos12.y), 0).rgb * w; weight += w;
    w = w3.x * w12.y;  result += HistoryColor.SampleLevel(LinearClamp, float2(texPos3.x, texPos12.y), 0).rgb * w;  weight += w;
    w = w12.x * w3.y;  result += HistoryColor.SampleLevel(LinearClamp, float2(texPos12.x, texPos3.y), 0).rgb * w;  weight += w;
    return max(result / max(weight, 1e-4f), 0.0f);
}

float4 main(in PS_IN In) : SV_Target
{
    const int2 pixel = int2(In.Position.xy);
    const int2 maxPixel = int2(TemporalScreen.xy) - 1;
    const float2 uv = (float2(pixel) + 0.5f) * TemporalScreen.zw;
    const float2 jitterPixels = TemporalJitter.zw;

    float3 moment1 = 0.0f;
    float3 moment2 = 0.0f;
    float3 neighborMin = 1e9f;
    float3 neighborMax = -1e9f;
    float3 filtered = 0.0f;
    float filterWeight = 0.0f;
    float closestDepth = 2.0f;
    int2 closestPixel = pixel;

    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 samplePixel = clamp(pixel + kNeighborOffsets[i], int2(0, 0), maxPixel);
        float3 color = CurrentColor.Load(int3(samplePixel, 0)).rgb;
        // NaN / 負値は履歴へ混入させない。
        color = (color == color) ? max(color, 0.0f) : 0.0f;
        color = CompressHdr(color);

        const float3 ycocg = RGBToYCoCg(color);
        moment1 += ycocg;
        moment2 += ycocg * ycocg;
        neighborMin = min(neighborMin, ycocg);
        neighborMax = max(neighborMax, ycocg);

        // サンプルが表すジッターなしの位置と出力画素中心との距離。
        const float2 distance = float2(kNeighborOffsets[i]) - jitterPixels;
        const float weight = exp(-2.29f * dot(distance, distance));
        filtered += color * weight;
        filterWeight += weight;

        const float depth = SceneDepth.Load(int3(samplePixel, 0));
        if (depth < closestDepth)
        {
            closestDepth = depth;
            closestPixel = samplePixel;
        }
    }
    const float3 current = filtered / max(filterWeight, 1e-4f);
    // Alpha は後段の互換のため中心画素の値をそのまま通す。
    const float alpha = CurrentColor.Load(int3(pixel, 0)).a;

    const float2 velocity = VelocityTexture.Load(int3(closestPixel, 0));
    const float2 previousUV = uv - velocity;

    const bool historyValid = TemporalParams.z > 0.5f &&
        all(previousUV >= 0.0f) && all(previousUV <= 1.0f);
    if (!historyValid)
    {
        return float4(DecompressHdr(current), alpha);
    }

    float3 history = CompressHdr(SampleHistoryCatmullRom(previousUV));

    // 分散 Clip (gamma=1.25) と近傍 min/max の交差を AABB とする。
    const float3 mean = moment1 / 9.0f;
    const float3 sigma = sqrt(max(moment2 / 9.0f - mean * mean, 0.0f));
    const float gamma = 1.25f;
    const float3 boxMin = max(neighborMin, mean - gamma * sigma);
    const float3 boxMax = min(neighborMax, mean + gamma * sigma);
    history = YCoCgToRGB(ClipToAABB(boxMin, boxMax, RGBToYCoCg(history)));

    // 輝度差が大きい (= Clip後もなお不一致) 画素ほど今Frameを優先し、ちらつきとゴーストを抑える。
    const float currentLuma = Luma(current);
    const float historyLuma = Luma(history);
    const float difference = abs(currentLuma - historyLuma) /
        max(currentLuma, max(historyLuma, 0.2f));
    const float similarity = (1.0f - difference) * (1.0f - difference);
    float feedback = lerp(TemporalParams.w, TemporalParams.x, similarity);

    // 大きく動いた画素は再投影の補間ボケが溜まるため履歴を少し弱める。
    const float velocityPixels = length(velocity * TemporalScreen.xy);
    feedback *= lerp(1.0f, 0.9f, saturate(velocityPixels / 32.0f));

    const float3 result = lerp(current, history, feedback);
    return float4(DecompressHdr(result), alpha);
}
