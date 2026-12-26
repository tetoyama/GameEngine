#ifndef MATERIAL_FUNC_HLSLI
#include "MaterialFunc.hlsli"
#endif

// ------------------------------------------------------------
// 方向ベクトル → Equirectangular UV
// ------------------------------------------------------------
float2 DirToSkyUV(float3 dir)
{
    float phi = atan2(dir.x, dir.z);
    float theta = asin(clamp(dir.y, -1.0f, 1.0f));

    return float2(phi * 0.1591549f + 0.5f, 0.5f - theta * 0.3183098f);
}

// ------------------------------------------------------------
// ワールド座標ノイズ
// ------------------------------------------------------------
float GetNoiseFromWorldPos(float3 worldPos)
{
    float2 seed = worldPos.xy + worldPos.z;
    return frac(52.9829189f * frac(dot(seed, float2(0.06711056f, 0.00583715f))));
}

// ------------------------------------------------------------
// フレネル
// ------------------------------------------------------------
float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
    return F0 + (max((float3) (1.0f - roughness), F0) - F0) * pow(1.0f - cosTheta, 5.0f);
}

int ResolveDiagnosticPcfRadius(int materialDefaultRadius)
{
    if (LightingDebugPcfMode == LIGHTING_DEBUG_PCF_1X1)
        return 0;
    if (LightingDebugPcfMode == LIGHTING_DEBUG_PCF_3X3)
        return 1;
    if (LightingDebugPcfMode == LIGHTING_DEBUG_PCF_5X5)
        return 2;
    return materialDefaultRadius;
}

// ------------------------------------------------------------
// PBR
// ------------------------------------------------------------
// リニア HDR の PBR。空 (または Reflection Probe) の拡散光と映り込みを、AO を掛けて加える。
float4 ShadePhysical(MaterialInput materialInput, LightingResult lighting)
{
    const float3 N = normalize(materialInput.normal);
    const float3 V = normalize(CameraPosition.xyz - materialInput.worldPos);
    const float NdotV = max(saturate(dot(N, V)), 1.0e-3f);
    const float metallic = saturate(materialInput.Metallic);
    const float roughness = materialInput.Roughness;

    const float3 albedo = SRGBToLinear(materialInput.baseColor.rgb);
    const float3 diffuseColor = albedo * (1.0f - metallic);
    const float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);

    const float ao = saturate(materialInput.AO) * saturate(materialInput.ScreenAO);
    // 明るい面ほど相互反射で溝が明るくなる (Jimenez et al. 2016)。
    const float3 bounce = max(ao, ((ao * (2.0404f * diffuseColor - 0.3324f) - (4.7951f * diffuseColor - 0.6417f)) * ao +
        (2.7552f * diffuseColor + 0.6903f)) * ao);
    const float specularOcclusion =
        saturate(pow(NdotV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);

    // ---- 映り込み ----
    const float3 R = reflect(-V, N);
    const bool environmentEnabled =
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_ENVIRONMENT) == 0u;
    // 空が無い Scene でも金属が真っ黒にならないよう、Ambient を上下に少し傾けた色を映す。
    float3 reflection = lighting.ambient * (0.75f + 0.5f * saturate(R.y * 0.5f + 0.5f));
    if (environmentEnabled && SceneLookHas(SCENE_LOOK_FLAG_ENVIRONMENT))
    {
        // 「Environment Map」を切った材質は、輪郭の無いぼけた空だけを映す。
        const float reflectionRoughness =
            (materialInput.materialFlags & MATERIAL_FLAG_USE_ENVIRONMENT_MAP) != 0u ? roughness : 1.0f;
        reflection = SampleSkySpecular(EnvSampler, R, reflectionRoughness) * SceneLookReflection * gSkyVisible + gBouncedReflection;
    }
    if (environmentEnabled && ReflectionProbeCount > 0)
    {
        float3 probeSpecular = 0;
        const float probeWeight = EvaluateReflectionProbes(
            materialInput.worldPos, R, roughness, probeSpecular);
        if (probeWeight > 0.0f)
            reflection = lerp(reflection, probeSpecular, probeWeight);
    }
    // 面の裏側へ潜る反射は消す。
    const float horizon = saturate(1.0f + dot(R, N));
    const float3 environmentSpecular =
        reflection * EnvironmentBRDF(F0, roughness, NdotV) * specularOcclusion * horizon * horizon;

    // lighting.specular の Fresnel は無彩色 (F0 = lerp(0.04, 1, metallic))。金属の色はここで掛ける。
    const float3 specularTint = lerp(float3(1.0f, 1.0f, 1.0f), albedo, metallic);
    const float3 emissive =
        SRGBToLinear(materialInput.Emissive.rgb) * materialInput.Emissive.a;

    const float3 color =
        lighting.diffuse * diffuseColor +
        lighting.specular * specularTint +
        lighting.ambient * diffuseColor * bounce +
        environmentSpecular +
        emissive;
    return float4(color, materialInput.baseColor.a);
}

float4 ShadeMaterial_PBR(MaterialInput materialInput)
{
    // ライトのループを 1 回だけ展開させるため、計算方法は実行時の分岐で選ぶ。
    ShadowPCFParams pcf = { ResolveDiagnosticPcfRadius(2), 1 };
    gPhysicalLighting = SceneLookHas(SCENE_LOOK_FLAG_LINEAR);
    if (gPhysicalLighting)
        materialInput.Roughness = clamp(materialInput.Roughness, 0.045f, 1.0f);
    LightingResult lighting = ComputeLightingFromMaterialInput(materialInput, pcf);
    if (gPhysicalLighting)
        return ShadePhysical(materialInput, lighting);

    float3 N = normalize(materialInput.normal);
    float3 V = normalize(CameraPosition.xyz - materialInput.worldPos);

    float dotNV = saturate(dot(N, V));

    float roughness = saturate(materialInput.Roughness);
    float metallic = saturate(materialInput.Metallic);

    float3 baseColor = materialInput.baseColor.rgb;

    float3 F0 = baseColor * metallic;

    float3 envSpecular = 0;

    float3 F = FresnelSchlickRoughness(dotNV, F0, roughness);

    // ------------------------------------------------
    // Environment reflection
    // ------------------------------------------------
    const bool environmentEnabled =
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_ENVIRONMENT) == 0u;

    // ISSUE-064: Reflection Probe (Box Projection)。重みの不足分は従来の環境マップ。
    float3 probeSpecular = 0;
    float probeWeight = 0;
    if (environmentEnabled && metallic > 0.0f && ReflectionProbeCount > 0)
    {
        probeWeight = EvaluateReflectionProbes(
            materialInput.worldPos, reflect(-V, N), roughness, probeSpecular);
    }
    if (environmentEnabled &&
        (materialInput.materialFlags & MATERIAL_FLAG_USE_ENVIRONMENT_MAP) &&
        metallic > 0.0f)
    {
        const int SAMPLE_COUNT = 8;
        const float INV_SAMPLE_COUNT = 0.125f;
        const float INV_SQRT_SAMPLE_COUNT = 0.35355339f;

        float3 R = reflect(-V, N);

        float3 up = abs(R.y) < 0.999f ? float3(0, 1, 0) : float3(1, 0, 0);
        float3 T = normalize(cross(up, R));
        float3 B = cross(R, T);

        float spread = roughness * roughness;

        float noise = GetNoiseFromWorldPos(materialInput.worldPos);

        float angle = noise * 2.0f * PI;

        float s, c;
        sincos(angle, s, c);

        float3 envAccum = 0;

        [unroll]
        for (int i = 0; i < SAMPLE_COUNT; i++)
        {
            float r = sqrt(i + 0.5f) * INV_SQRT_SAMPLE_COUNT;

            float theta = i * 2.3999632f;

            float2 p = float2(cos(theta), sin(theta)) * r * spread;

            float2 rotatedP = float2(
                p.x * c - p.y * s,
                p.x * s + p.y * c
            );

            float3 sampleDir = normalize(R + T * rotatedP.x + B * rotatedP.y);

            float2 uv = DirToSkyUV(sampleDir);

            envAccum += EnvironmentMap.Sample(EnvSampler, uv).rgb;
        }

        envSpecular = envAccum * INV_SAMPLE_COUNT * F;
    }

    if (probeWeight > 0.0f)
    {
        envSpecular = lerp(envSpecular, probeSpecular * F, probeWeight);
    }

    // ------------------------------------------------
    // Energy conservation
    // ------------------------------------------------
    float3 kS = F;
    float3 kD = (1.0f - kS) * (1.0f - metallic);

    float3 diffuse =
    saturate(lighting.diffuse) * baseColor;

    float3 ambient =
    lighting.ambient * baseColor * (1.0f - metallic);

    float3 litColor =
    diffuse +
    ambient +
    lighting.specular +
    envSpecular;

    float3 emissive =
        materialInput.Emissive.rgb *
        materialInput.Emissive.a;

    return float4(saturate(litColor) + emissive,
                  materialInput.baseColor.a);
}
