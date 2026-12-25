// 内蔵ノードの共通部: 入力テクスチャ・GBuffer・定数。契約は postGraphDefine.h。
#ifndef POST_COMMON_HLSLI
#define POST_COMMON_HLSLI

#include "../common.hlsl"
#include "../postGraphDefine.h"
#include "PostMath.hlsli"

Texture2D Inputs[POST_MAX_TEXTURES] : register(t0);
Texture2D GAlbedo : register(t8);
Texture2D GNormal : register(t9);
Texture2D GPosition : register(t10);
Texture2D GMaterial : register(t11);
Texture2D GEmissive : register(t12);
Texture2D<uint4> GParam : register(t13);
Texture2D<float> GDepth : register(t14);
SamplerState LinearWrap : register(s3);
SamplerState LinearClamp : register(s6);

float LinearDepth(float2 uv)
{
    float d = GDepth.SampleLevel(LinearClamp, uv, 0);
    if (Projection._m33 > 0.5f)   // 平行投影
        return (d - Projection._m32) / Projection._m22;
    float denominator = d - Projection._m22;
    return abs(denominator) < 1.0e-6f ? 1.0e6f : Projection._m32 / denominator;
}

float4 LoadInput(int slot, float2 uv)
{
    float4 color = 0.0f;
    [branch] switch (slot)
    {
    case 0: color = Inputs[0].SampleLevel(LinearClamp, uv, 0); break;
    case 1: color = Inputs[1].SampleLevel(LinearClamp, uv, 0); break;
    case 2: color = Inputs[2].SampleLevel(LinearClamp, uv, 0); break;
    case 3: color = Inputs[3].SampleLevel(LinearClamp, uv, 0); break;
    case 4: color = Inputs[4].SampleLevel(LinearClamp, uv, 0); break;
    default: color = Inputs[5].SampleLevel(LinearClamp, uv, 0); break;
    }
    return (color == color) ? clamp(color, 0.0f, 2000.0f) : 0.0f;
}

float4 LoadImage(int slot, float2 uv)
{
    float4 color = 1.0f;
    [branch] switch (slot)
    {
    case 0: color = Inputs[0].Sample(LinearWrap, uv); break;
    case 1: color = Inputs[1].Sample(LinearWrap, uv); break;
    case 2: color = Inputs[2].Sample(LinearWrap, uv); break;
    case 3: color = Inputs[3].Sample(LinearWrap, uv); break;
    case 4: color = Inputs[4].Sample(LinearWrap, uv); break;
    default: color = Inputs[5].Sample(LinearWrap, uv); break;
    }
    return color;
}

#endif
