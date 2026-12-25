// 画面内の間接光 1 回分 (半解像度)。照らし終えた画面を光源とみなし、GTAO と同じ切り口ごとに
// 「新しく見えた角度の分」だけ、そこにある面の明るさを集める (Horizon-Based Indirect Lighting)。
// 出力: rgb = 余弦で重み付けた平均の明るさ、a = View Z。
#include "ScreenSpace.hlsli"

Texture2D<float> SceneDepth : register(t0);
Texture2D SceneNormal : register(t1);
Texture2D SceneLight : register(t2);
SamplerState ScreenSampler : register(s6);

static const float FarZ = 60000.0f;

float Arc(float h, float n, float cosN, float sinN)
{
    return 0.25f * (-cos(2.0f * h - n) + cosN + 2.0f * h * sinN);
}

float4 main(PS_IN In) : SV_Target
{
    int2 pixel = int2(In.Position.xy) * 2;
    float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth >= 1.0f)
        return float4(0, 0, 0, FarZ);
    float z = min(ViewZ(depth), FarZ);
    float fade = 1.0f - saturate((z - SceneLookAO.z * 0.7f) / max(SceneLookAO.z * 0.3f, 0.01f));
    if (fade <= 0.0f)
        return float4(0, 0, 0, z);

    float3 P = ViewPosition(float2(pixel) + 0.5f, z);
    float3 V = normalize(-P);
    float3 N = ViewNormal(SceneNormal.Load(int3(pixel, 0)).xyz);

    float perspective = SceneLookProjectionOffset.z > 0.5f ? 1.0f : 1.0f / max(z, 0.05f);
    float radius = SceneLookIndirect.x;
    float radiusPixels = min(radius * SceneLookProjection.y * SceneLookScreen.y * 0.5f * perspective, SceneLookScreen.y * 0.75f);
    if (radiusPixels < 4.0f)
        return float4(0, 0, 0, z);

    const int SLICES = 3;
    const int STEPS = 12;
    float rotation, jitter;
    CellNoise(int2(In.Position.xy), rotation, jitter);

    float3 light = 0.0f;
    [unroll]
    for (int slice = 0; slice < SLICES; ++slice)
    {
        float phi = ((float) slice + rotation) * PI / (float) SLICES;
        float2 direction;
        sincos(phi, direction.y, direction.x);
        float3 axisDir = float3(direction.x, -direction.y, 0.0f);
        float3 ortho = axisDir - dot(axisDir, V) * V;
        float3 axis = normalize(cross(axisDir, V));
        float3 projected = N - axis * dot(N, axis);
        float projectedLength = length(projected);
        float cosN = saturate(dot(projected, V) / max(projectedLength, 1.0e-4f));
        float n = (dot(ortho, projected) >= 0.0f ? 1.0f : -1.0f) * acos(cosN);
        float sinN = sin(n);

        // 面の端から始め、見えた物の分だけ狭める。
        float2 horizon = float2(n - PI * 0.5f, n + PI * 0.5f);
        [loop]
        for (int stepIndex = 0; stepIndex < STEPS; ++stepIndex)
        {
            float t = ((float) stepIndex + jitter + 0.1f) / (float) STEPS;
            float2 delta = direction * max(t * t * radiusPixels, (float) stepIndex + 1.5f);
            [unroll]
            for (int side = 0; side < 2; ++side)
            {
                int2 at = pixel + int2(round(side == 0 ? -delta : delta));
                if (any(at < 0) || any(at >= int2(SceneLookScreen.xy)))
                    continue;
                float sampleDepth = SceneDepth.Load(int3(at, 0));
                if (sampleDepth >= 1.0f)
                    continue;
                float3 S = ViewPosition(float2(at) + 0.5f, ViewZ(sampleDepth)) - P;
                float distanceSq = max(dot(S, S), 1.0e-6f);
                // 光は距離で弱まらない (見える角度が狭まるだけ)。端で切れ目が出ないよう、最後だけ消す。
                float ratio = distanceSq / (radius * radius);
                float weight = saturate(1.0f - ratio * ratio);
                if (weight <= 0.0f)
                    continue;
                float3 toward = S * rsqrt(distanceSq);
                float angle = acos(clamp(dot(toward, V), -1.0f, 1.0f));
                float h = side == 0 ? max(-angle, n - PI * 0.5f) : min(angle, n + PI * 0.5f);
                bool visible = side == 0 ? h > horizon.x : h < horizon.y;
                if (!visible)
                    continue;
                float before = side == 0 ? horizon.x : horizon.y;
                float amount = max(Arc(before, n, cosN, sinN) - Arc(h, n, cosN, sinN), 0.0f);
                // こちらを向いていない面 (裏側) からは光が来ない。
                float facing = saturate(dot(ViewNormal(SceneNormal.Load(int3(at, 0)).xyz), -toward) * 4.0f);
                float3 color = max(SceneLight.SampleLevel(ScreenSampler, (float2(at) + 0.5f) * SceneLookScreen.zw, 0).rgb, 0.0f);
                color *= min(1.0f, 6.0f / max(max(color.r, max(color.g, color.b)), 1.0e-4f));   // 小さく明るい点でちらつかせない
                light += color * (amount * projectedLength * facing * weight);
                if (side == 0) horizon.x = h; else horizon.y = h;
            }
        }
    }
    return float4(light * (fade / (float) SLICES), z);
}
