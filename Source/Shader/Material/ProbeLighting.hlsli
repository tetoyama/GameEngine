// =======================================================================
//
// ProbeLighting.hlsli
//
// ISSUE-064: Bake 済み間接光の評価 (Deferred Lighting / Forward 共通)。契約は probeLightingDefine.h。
//
//   Light Probe     : Pixel の World 位置を含む Group の Grid (Probe は Cell 中心) から 8 Probe を
//                     Trilinear 補間し、法線方向の L2 SH を評価する。箱の外 BlendDistance で従来の Ambient へ戻す。
//   Reflection Probe: Box Projection で反射方向を補正し、Roughness に応じた mip を読む。
//                     箱の外 Blend Distance で重みを 0 へ。重なりは重みで平均し、不足分は従来の環境マップ。
//
//   どちらも Count = 0 (未 Bind を含む) なら何もしない = 既存の見た目は変わらない。
//
// =======================================================================
#ifndef PROBE_LIGHTING_HLSLI
#define PROBE_LIGHTING_HLSLI

#ifndef PROBE_LIGHTING_DEFINE_H
#include "../probeLightingDefine.h"
#endif

StructuredBuffer<float4> ProbeSH : register(t23);
TextureCubeArray ReflectionProbeCubes : register(t24);
SamplerState ProbeSampler : register(s4);

// SphericalHarmonics.h と同じ基底・係数順。保存値は余弦畳み込み / π 済み。
float3 EvaluateProbeSH(uint probeIndex, float3 n)
{
    uint base = probeIndex * PROBE_SH_COEFFICIENTS;
    float3 result = ProbeSH[base + 0].rgb * 0.282095f;
    result += ProbeSH[base + 1].rgb * (0.488603f * n.y);
    result += ProbeSH[base + 2].rgb * (0.488603f * n.z);
    result += ProbeSH[base + 3].rgb * (0.488603f * n.x);
    result += ProbeSH[base + 4].rgb * (1.092548f * n.x * n.y);
    result += ProbeSH[base + 5].rgb * (1.092548f * n.y * n.z);
    result += ProbeSH[base + 6].rgb * (0.315392f * (3.0f * n.z * n.z - 1.0f));
    result += ProbeSH[base + 7].rgb * (1.092548f * n.x * n.z);
    result += ProbeSH[base + 8].rgb * (0.546274f * (n.x * n.x - n.y * n.y));
    return max(result, 0.0f);
}

// 箱の中は 1、箱の外へ blend (m) かけて 0 に落とす (箱の面と壁・床が一致していても面上の Pixel は 1)。
float ProbeBoxWeight(float3 p, float3 boxMin, float3 boxMax, float blend)
{
    float3 outside = max(max(boxMin - p, p - boxMax), 0.0f);
    float distance = length(outside);
    if (blend <= 1.0e-4f)
        return distance > 0.0f ? 0.0f : 1.0f;
    return 1.0f - saturate(distance / blend);
}

// 戻り値: 重み (0..1)。irradiance は「アルベド 1 の拡散面の放射輝度」(Ambient と同じ単位)。
float EvaluateLightProbeGroups(float3 worldPos, float3 N, out float3 irradiance)
{
    irradiance = 0.0f;
    float weightSum = 0.0f;
    uint groupCount = min(LightProbeGroupCount, (uint) PROBE_MAX_LIGHT_GROUPS);
    [loop]
    for (uint g = 0; g < groupCount; ++g)
    {
        LIGHT_PROBE_GROUP group = LightProbeGroups[g];
        float weight = ProbeBoxWeight(worldPos, group.BoundsMin.xyz, group.BoundsMax.xyz, group.BoundsMax.w);
        if (weight <= 0.0f)
            continue;

        uint3 dims = max(group.Dims.xyz, uint3(2, 2, 2));
        float3 extent = max(group.BoundsMax.xyz - group.BoundsMin.xyz, 1.0e-4f);
        // Probe は Cell 中心 (min + (i + 0.5) / dims * extent) にある。端は最寄りの Probe に Clamp。
        float3 t = clamp(saturate((worldPos - group.BoundsMin.xyz) / extent) * (float3) dims - 0.5f,
            0.0f, (float3) (dims - 1));
        uint3 i0 = min((uint3) floor(t), dims - 2);
        float3 f = t - (float3) i0;
        uint first = (uint) group.BoundsMin.w;

        float3 color = 0.0f;
        [unroll]
        for (uint corner = 0; corner < 8; ++corner)
        {
            uint3 o = uint3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
            uint3 c = i0 + o;
            float w = (o.x ? f.x : 1.0f - f.x) * (o.y ? f.y : 1.0f - f.y) * (o.z ? f.z : 1.0f - f.z);
            uint index = first + c.x + dims.x * (c.y + dims.y * c.z);
            color += EvaluateProbeSH(index, N) * w;
        }
        irradiance += color * group.Params.x * weight;
        weightSum += weight;
    }
    if (weightSum <= 0.0f)
        return 0.0f;
    irradiance = irradiance / weightSum * ProbeGlobalIntensity;
    return saturate(weightSum);
}

// ComputeLightingFromMaterialInput から呼ぶ: Probe 範囲内では Ambient を Bake した間接光に置き換える。
void ApplyLightProbes(inout float3 ambient, float3 worldPos, float3 N)
{
    if (LightProbeGroupCount == 0)
        return;
    float3 probeAmbient;
    float weight = EvaluateLightProbeGroups(worldPos, N, probeAmbient);
    if (weight > 0.0f)
        ambient = lerp(ambient, probeAmbient, weight);
}

// 戻り値: 重み (0..1)。color は Prefilter 済みの鏡面放射輝度 (Fresnel を掛ける前)。
float EvaluateReflectionProbes(float3 worldPos, float3 R, float roughness, out float3 color)
{
    color = 0.0f;
    float weightSum = 0.0f;
    uint probeCount = min(ReflectionProbeCount, (uint) PROBE_MAX_REFLECTION_PROBES);
    [loop]
    for (uint p = 0; p < probeCount; ++p)
    {
        REFLECTION_PROBE probe = ReflectionProbes[p];
        float weight = ProbeBoxWeight(worldPos, probe.BoxMin.xyz, probe.BoxMax.xyz, probe.BoxMin.w);
        if (weight <= 0.0f)
            continue;

        float3 dir = R;
        if (probe.BoxMax.w > 0.5f)
        {
            // Box Projection: 反射 Ray と箱の交点を Capture 位置から見た方向。
            float3 safeR = abs(R) < 1.0e-5f ? float3(1.0e-5f, 1.0e-5f, 1.0e-5f) : R;
            float3 toMax = (probe.BoxMax.xyz - worldPos) / safeR;
            float3 toMin = (probe.BoxMin.xyz - worldPos) / safeR;
            float3 furthest = max(toMax, toMin);
            float distance = min(furthest.x, min(furthest.y, furthest.z));
            dir = worldPos + R * max(distance, 0.0f) - probe.PositionIntensity.xyz;
        }
        float mip = saturate(roughness) * max(probe.Params.y - 1.0f, 0.0f);
        float3 sampleColor = ReflectionProbeCubes.SampleLevel(
            ProbeSampler, float4(dir, probe.Params.x), mip).rgb;
        color += sampleColor * probe.PositionIntensity.w * weight;
        weightSum += weight;
    }
    if (weightSum <= 0.0f)
        return 0.0f;
    // 重なり: 重みで平均。全体の重みは 1 で飽和 (不足分は呼び出し側の環境マップ)。
    color = color / weightSum * ReflectionGlobalIntensity;
    return saturate(weightSum);
}

#endif // PROBE_LIGHTING_HLSLI
