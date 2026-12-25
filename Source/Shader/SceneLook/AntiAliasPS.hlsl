// FXAA (表示色で動く) と軽い輪郭強調。TAA が動く View では強調だけを使う。
//   SceneLookBloom.x == 1 : FXAA あり
#include "../common.hlsl"
#include "../sceneLookDefine.h"

Texture2D Source : register(t0);
SamplerState LinearClamp : register(s6);

float Luma(float3 c)
{
    return dot(c, float3(0.299f, 0.587f, 0.114f));
}

float3 At(float2 uv)
{
    return Source.SampleLevel(LinearClamp, uv, 0).rgb;
}

float4 main(PS_IN In) : SV_Target
{
    float2 t = SceneLookScreen.zw;
    float2 uv = In.TexCoord;
    float3 center = At(uv);
    float3 north = At(uv + float2(0, -t.y));
    float3 south = At(uv + float2(0, t.y));
    float3 west = At(uv + float2(-t.x, 0));
    float3 east = At(uv + float2(t.x, 0));

    float m = Luma(center);
    float n = Luma(north);
    float s = Luma(south);
    float w = Luma(west);
    float e = Luma(east);
    float lo = min(m, min(min(n, s), min(w, e)));
    float hi = max(m, max(max(n, s), max(w, e)));
    float range = hi - lo;

    float3 color = center;
    if (SceneLookBloom.x > 0.5f && range > max(0.0312f, hi * 0.125f))
    {
        float nw = Luma(At(uv + float2(-t.x, -t.y)));
        float ne = Luma(At(uv + float2(t.x, -t.y)));
        float sw = Luma(At(uv + float2(-t.x, t.y)));
        float se = Luma(At(uv + float2(t.x, t.y)));
        float horizontalEdge = abs(nw + sw - 2.0f * w) + 2.0f * abs(n + s - 2.0f * m) + abs(ne + se - 2.0f * e);
        float verticalEdge = abs(nw + ne - 2.0f * n) + 2.0f * abs(w + e - 2.0f * m) + abs(sw + se - 2.0f * s);
        bool horizontal = horizontalEdge >= verticalEdge;

        float l1 = horizontal ? n : w;
        float l2 = horizontal ? s : e;
        float g1 = abs(l1 - m);
        float g2 = abs(l2 - m);
        float gradient = max(g1, g2) * 0.25f;
        float stepLength = horizontal ? t.y : t.x;
        float average;
        if (g1 >= g2)
        {
            stepLength = -stepLength;
            average = 0.5f * (l1 + m);
        }
        else
        {
            average = 0.5f * (l2 + m);
        }

        float2 edge = uv;
        if (horizontal)
            edge.y += stepLength * 0.5f;
        else
            edge.x += stepLength * 0.5f;
        float2 along = horizontal ? float2(t.x, 0) : float2(0, t.y);
        static const float kStride[10] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.5f, 2.0f, 2.0f, 2.0f, 4.0f, 8.0f };

        float2 uv1 = edge;
        float2 uv2 = edge;
        float end1 = 0.0f;
        float end2 = 0.0f;
        bool done1 = false;
        bool done2 = false;
        [loop]
        for (int i = 0; i < 10; ++i)
        {
            if (!done1)
            {
                uv1 -= along * kStride[i];
                end1 = Luma(At(uv1)) - average;
                done1 = abs(end1) >= gradient;
            }
            if (!done2)
            {
                uv2 += along * kStride[i];
                end2 = Luma(At(uv2)) - average;
                done2 = abs(end2) >= gradient;
            }
            if (done1 && done2)
                break;
        }
        float d1 = horizontal ? uv.x - uv1.x : uv.y - uv1.y;
        float d2 = horizontal ? uv2.x - uv.x : uv2.y - uv.y;
        bool near1 = d1 < d2;
        float shift = 0.5f - min(d1, d2) / max(d1 + d2, 1.0e-6f);
        bool centerSmaller = m < average;
        bool correct = ((near1 ? end1 : end2) < 0.0f) != centerSmaller;
        shift = correct ? shift : 0.0f;

        float area = (2.0f * (n + s + w + e) + nw + ne + sw + se) / 12.0f;
        float sub = saturate(abs(area - m) / range);
        sub = smoothstep(0.0f, 1.0f, sub);
        shift = max(shift, sub * sub * 0.65f);
        color = At(horizontal ? float2(uv.x, uv.y + shift * stepLength) : float2(uv.x + shift * stepLength, uv.y));
    }

    float sharpen = saturate(SceneLookFinish.w);
    if (sharpen > 0.0f)
    {
        // 局所の幅が狭いところほど強く効かせ、輪郭のハローは min/max で止める。
        float3 low = min(color, min(min(north, south), min(west, east)));
        float3 high = max(color, max(max(north, south), max(west, east)));
        float amount = sharpen * 0.5f * (1.0f - saturate(range * 1.5f));
        color = clamp(color + (color * 4.0f - north - south - west - east) * amount * 0.5f, low, high);
    }
    return float4(color, 1.0f);
}
