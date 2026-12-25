// =======================================================================
//
// SceneLook.hlsli
//
// リニア HDR の色変換、空からの環境光、霧。契約は sceneLookDefine.h。
// 材質 Shader (Deferred / Forward)、Sprite 系の Unlit、Scene Look の各 Pass が共有する。
//
// =======================================================================
#ifndef SCENE_LOOK_HLSLI
#define SCENE_LOOK_HLSLI

#ifndef SCENE_LOOK_DEFINE_H
#include "../sceneLookDefine.h"
#endif

Texture2D SkyIrradiance : register(t25);
Texture2D SkySpecular : register(t27);

bool SceneLookHas(uint flag)
{
    return (SceneLookFlags & flag) != 0u;
}

float3 SRGBToLinear(float3 c)
{
    c = max(c, 0.0f);
    // 1 を超える色 (HDR の Emissive) も同じ曲線の延長で扱う。
    return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}

float3 LinearToSRGB(float3 c)
{
    c = max(c, 0.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
}

// 見た目の値で計算する材質 (Unlit / Toon / Sprite) の出力を SceneColor の色空間へ合わせる。
float3 SceneLookFromDisplay(float3 color)
{
    return SceneLookHas(SCENE_LOOK_FLAG_LINEAR) ? SRGBToLinear(color) : color;
}

// 空のテクスチャの値 → リニア。
float3 SceneLookDecodeSky(float3 color)
{
    return SceneLookHas(SCENE_LOOK_FLAG_SKY_LINEAR) ? max(color, 0.0f) : SRGBToLinear(color);
}

float2 SceneLookDirToUV(float3 dir)
{
    float phi = atan2(dir.x, dir.z);
    float theta = asin(clamp(dir.y, -1.0f, 1.0f));
    return float2(phi * 0.1591549f + 0.5f, 0.5f - theta * 0.3183098f);
}

float3 SceneLookUVToDir(float2 uv)
{
    float phi = (uv.x - 0.5f) * 6.2831853f;
    float theta = (0.5f - uv.y) * 3.1415927f;
    float s, c, sp, cp;
    sincos(theta, s, c);
    sincos(phi, sp, cp);
    return float3(c * sp, s, c * cp);
}

// Equirect の上下端は反対側の行と混ざらないよう半 Texel 内側へ寄せる (横は Wrap)。
float2 SceneLookClampPole(float2 uv, float height)
{
    float half_texel = 0.5f / max(height, 1.0f);
    return float2(uv.x, clamp(uv.y, half_texel, 1.0f - half_texel));
}

float3 SampleSkyIrradiance(SamplerState wrapSampler, float3 N)
{
    uint w, h;
    SkyIrradiance.GetDimensions(w, h);
    return SkyIrradiance.SampleLevel(wrapSampler, SceneLookClampPole(SceneLookDirToUV(N), (float) h), 0).rgb;
}

float3 SampleSkySpecular(SamplerState wrapSampler, float3 R, float roughness)
{
    uint w, h, levels;
    SkySpecular.GetDimensions(0, w, h, levels);
    float mip = saturate(roughness) * max(SceneLookSpecularMips - 1.0f, 0.0f);
    float mipHeight = max((float) h * exp2(-ceil(mip)), 1.0f);
    return SkySpecular.SampleLevel(wrapSampler, SceneLookClampPole(SceneLookDirToUV(R), mipHeight), mip).rgb;
}

// GGX の環境 BRDF の近似 (Karis)。戻り値は F0 を含む鏡面反射率。
float3 EnvironmentBRDF(float3 F0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
    float2 AB = float2(-1.04f, 1.04f) * a004 + r.zw;
    return F0 * AB.x + saturate(50.0f * F0.g) * AB.y;
}

// 高さで薄くなる指数の霧。戻り値: rgb = 霧の色、a = 霧の濃さ (0..1)。
float4 EvaluateSceneFog(SamplerState wrapSampler, float3 worldPos, float3 cameraPos)
{
    if (!SceneLookHas(SCENE_LOOK_FLAG_FOG))
        return 0.0f;
    float3 toPoint = worldPos - cameraPos;
    float distance = length(toPoint);
    float3 dir = toPoint / max(distance, 1.0e-4f);
    float travel = max(distance - SceneLookFogParams.z, 0.0f);

    // 視線に沿った exp(-falloff * (y - base)) の積分。
    float falloff = max(SceneLookFogParams.y, 0.0f);
    float startHeight = cameraPos.y + dir.y * min(distance, SceneLookFogParams.z) - SceneLookFogParams.w;
    float startDensity = exp(-clamp(falloff * startHeight, -8.0f, 60.0f));
    float slope = falloff * dir.y * travel;
    float integral = abs(slope) > 1.0e-3f ? (1.0f - exp(-clamp(slope, -30.0f, 60.0f))) / slope : 1.0f;
    float opticalDepth = SceneLookFogParams.x * travel * startDensity * max(integral, 0.0f);
    float amount = (1.0f - exp(-min(opticalDepth, 60.0f))) * saturate(SceneLookFogColor.a);

    float3 color = SceneLookFogColor.rgb;
    if (SceneLookHas(SCENE_LOOK_FLAG_FOG_SKY_COLOR) && SceneLookHas(SCENE_LOOK_FLAG_ENVIRONMENT))
    {
        // 地平線の空の色に合わせると、遠くの地面と空の境目がつながる。
        float3 horizon = normalize(float3(dir.x, max(dir.y, 0.03f), dir.z));
        color *= SampleSkySpecular(wrapSampler, horizon, 0.42f);
    }
    return float4(color, amount);
}

#endif // SCENE_LOOK_HLSLI
