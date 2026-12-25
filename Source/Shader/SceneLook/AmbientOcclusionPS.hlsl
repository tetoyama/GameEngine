// Ground Truth AO (Jimenez et al. 2016) の半解像度版。出力: R = 遮蔽 (1 = 遮蔽なし)、G = View Z。
#include "ScreenSpace.hlsli"

Texture2D<float> SceneDepth : register(t0);
Texture2D SceneNormal : register(t1);


float3 LoadViewPosition(int2 pixel)
{
    pixel = clamp(pixel, int2(0, 0), int2(SceneLookScreen.xy) - 1);
    return ViewPosition(float2(pixel) + 0.5f, ViewZ(SceneDepth.Load(int3(pixel, 0))));
}

float2 main(PS_IN In) : SV_Target
{
    int2 pixel = int2(In.Position.xy) * 2;
    float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth >= 1.0f)
        return float2(1.0f, 60000.0f);

    float z = ViewZ(depth);
    float fade = 1.0f - saturate((z - SceneLookAO.z * 0.7f) / max(SceneLookAO.z * 0.3f, 0.01f));
    if (fade <= 0.0f)
        return float2(1.0f, min(z, 60000.0f));

    float3 P = ViewPosition(float2(pixel) + 0.5f, z);
    float3 V = normalize(-P);
    float3 N = ViewNormal(SceneNormal.Load(int3(pixel, 0)).xyz);

    float perspective = SceneLookProjectionOffset.z > 0.5f ? 1.0f : 1.0f / max(z, 0.05f);
    float radiusPixels = SceneLookAO.x * SceneLookProjection.y * SceneLookScreen.y * 0.5f * perspective;
    radiusPixels = min(radiusPixels, SceneLookScreen.y * 0.22f);
    if (radiusPixels < 2.0f)
        return float2(1.0f, min(z, 60000.0f));

    const int SLICES = 3;
    const int STEPS = 6;
    float rotation, jitter;
    CellNoise(int2(In.Position.xy), rotation, jitter);

    float visibility = 0.0f;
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

        float2 horizon = float2(-1.0f, -1.0f);
        [loop]
        for (int stepIndex = 0; stepIndex < STEPS; ++stepIndex)
        {
            float t = ((float) stepIndex + jitter) / (float) STEPS;
            float2 delta = direction * max(t * t * radiusPixels, (float) stepIndex + 1.5f);
            [unroll]
            for (int side = 0; side < 2; ++side)
            {
                float3 S = LoadViewPosition(pixel + int2(round(side == 0 ? -delta : delta))) - P;
                float lengthSq = dot(S, S);
                float falloff = saturate(1.0f - lengthSq / (SceneLookAO.x * SceneLookAO.x));
                float cosH = dot(S, V) * rsqrt(max(lengthSq, 1.0e-6f));
                cosH = lerp(-1.0f, cosH, falloff);
                horizon[side] = max(horizon[side], cosH);
            }
        }
        float h0 = n + clamp(-acos(clamp(horizon.x, -1.0f, 1.0f)) - n, -PI * 0.5f, PI * 0.5f);
        float h1 = n + clamp(acos(clamp(horizon.y, -1.0f, 1.0f)) - n, -PI * 0.5f, PI * 0.5f);
        float sinN = sin(n);
        float arc0 = -cos(2.0f * h0 - n) + cosN + 2.0f * h0 * sinN;
        float arc1 = -cos(2.0f * h1 - n) + cosN + 2.0f * h1 * sinN;
        visibility += projectedLength * 0.25f * (arc0 + arc1);
    }
    visibility = saturate(visibility / (float) SLICES);
    visibility = pow(visibility, max(SceneLookAO.y, 0.0f));
    return float2(lerp(1.0f, visibility, fade), min(z, 60000.0f));
}
