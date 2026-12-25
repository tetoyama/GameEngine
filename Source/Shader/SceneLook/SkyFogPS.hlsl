// 背景の空と、不透明物への霧。Blend は One / SrcAlpha なので「加算色, 元の色の残り」を返す。
#include "../common.hlsl"
#include "../Material/SceneLook.hlsli"
#include "SkyCommon.hlsli"

Texture2D<float> SceneDepth : register(t0);
Texture2D SkyTexture : register(t1);
Texture2D FogLight : register(t2);           // 半解像度 (FogLightPS)
SamplerState SkyWrapSampler : register(s3);

// 霧に差す光を、近い距離まで進んだ画素だけで 4x4 平均しながら全解像度へ広げる。
float3 SampleFogLight(int2 pixel, float viewZ)
{
    if (!SceneLookHas(SCENE_LOOK_FLAG_FOG_LIGHT))
        return 0.0f;
    uint w, h;
    FogLight.GetDimensions(w, h);
    int2 base = int2(floor((float2(pixel) + 0.5f) * 0.5f - 0.5f)) - 1;
    float3 sum = 0.0f;
    float weightSum = 0.0f;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            float4 value = FogLight.Load(int3(clamp(base + int2(x, y), int2(0, 0), int2(w, h) - 1), 0));
            float weight = exp(-abs(value.a - viewZ) / (viewZ * 0.06f + 0.05f)) + 1.0e-4f;
            sum += value.rgb * weight;
            weightSum += weight;
        }
    }
    return sum / weightSum;
}

float4 main(PS_IN In) : SV_Target
{
    float depth = SceneDepth.Load(int3(In.Position.xy, 0));
    float2 ndc = float2(In.TexCoord.x * 2.0f - 1.0f, 1.0f - In.TexCoord.y * 2.0f);
    float4 relative = mul(float4(ndc, min(depth, 0.99999f), 1.0f), SceneLookInvViewProj);
    float3 offset = relative.xyz / relative.w;
    float surface = length(offset);
    float3 viewDir = offset / max(surface, 1.0e-4f);
    float3 scattered = SampleFogLight(int2(In.Position.xy),
        min(surface, SceneLookFogLight.w) * abs(mul(float4(viewDir, 0.0f), View).z));

    if (depth < 1.0f)
    {
        float4 fog = EvaluateSceneFog(SkyWrapSampler, CameraPosition.xyz + offset, CameraPosition.xyz);
        return float4(fog.rgb * fog.a + scattered, 1.0f - fog.a);
    }

    if (!SceneLookHas(SCENE_LOOK_FLAG_SKY))
        return float4(scattered, 1.0f);

    float3 dir = viewDir;
    float3 color;
    float cloudAlpha = 0.0f;
    if (SceneLookHas(SCENE_LOOK_FLAG_SKY_PROCEDURAL))
    {
        color = ProceduralSky(dir, 7, cloudAlpha);
    }
    else
    {
        uint w, h;
        SkyTexture.GetDimensions(w, h);
        float2 uv = SceneLookDirToUV(dir) + float2(SceneLookSkyParams.x * 0.1591549f, 0.0f);
        color = SceneLookDecodeSky(SkyTexture.SampleLevel(SkyWrapSampler, SceneLookClampPole(uv, (float) h), 0).rgb) *
            SceneLookSkyTint.rgb * SceneLookSkyTint.a;
    }

    // 太陽の円盤と周りの光。
    if (SceneLookSunDirection.w > 0.0f)
    {
        float mu = dot(dir, SceneLookSunDirection.xyz);
        float disc = smoothstep(SceneLookSunColor.a, lerp(SceneLookSunColor.a, 1.0f, 0.35f), mu);
        float glow = pow(saturate(mu), 900.0f) * 0.06f;
        float horizon = smoothstep(-0.02f, 0.01f, dir.y);
        color += SceneLookSunColor.rgb * SceneLookSunDirection.w * (disc + glow) * horizon * (1.0f - cloudAlpha * 0.96f);
    }

    // 霧の地平線側だけ空へもかけて、地面との境目をつなぐ。
    if (SceneLookHas(SCENE_LOOK_FLAG_FOG))
    {
        float4 fog = EvaluateSceneFog(SkyWrapSampler, CameraPosition.xyz + dir * 4000.0f, CameraPosition.xyz);
        float amount = fog.a * smoothstep(0.22f, 0.0f, dir.y);
        color = lerp(color, fog.rgb, amount);
    }
    return float4(min(color + scattered, 500.0f), 0.0f);
}
