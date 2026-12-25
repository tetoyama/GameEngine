// 色と乱数の計算。テクスチャや定数に触らないので、自作ノードからも使える (PostNode.hlsli)。
#ifndef POST_MATH_HLSLI
#define POST_MATH_HLSLI

static const float3 kLuma = float3(0.2126f, 0.7152f, 0.0722f);

float3 SRGBToLinear(float3 c)
{
    c = max(c, 0.0f);
    return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}

float3 LinearToSRGB(float3 c)
{
    c = max(c, 0.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
}

float GradientNoise(float2 pixel)
{
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

float Hash(float2 p)
{
    return frac(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f);
}

float ValueNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    f = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(Hash(cell), Hash(cell + float2(1, 0)), f.x),
        lerp(Hash(cell + float2(0, 1)), Hash(cell + 1.0f), f.x), f.y);
}

float Bayer(uint2 p)
{
    static const float kBayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    return (kBayer[(p.y & 3) * 4 + (p.x & 3)] + 0.5f) / 16.0f - 0.5f;
}

#endif
