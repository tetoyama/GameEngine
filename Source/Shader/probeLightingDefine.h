// =======================================================================
//
// probeLightingDefine.h
//
// ISSUE-064: Bake 済み Light Probe (L2 SH) / Reflection Probe (Cubemap) の C++ / HLSL 共通契約。
// common.hlsl を先に include すること (CBUFFER マクロと float 型)。
//
//   b5  CbProbeLighting      Probe Group / Reflection Probe の配置
//   t23 ProbeSH              StructuredBuffer<float4>、Probe 1 個 = 9 要素 (係数 i の rgb、w 未使用)
//   t24 ReflectionProbeCubes TextureCubeArray (RGBA16F、mip 付き)
//   s4  ProbeSampler         Linear / Clamp
//
//   未 Bind (CB が 0) なら LightProbeGroupCount = ReflectionProbeCount = 0 で、従来の描画と同じ。
//
// =======================================================================
#ifndef PROBE_LIGHTING_DEFINE_H
#define PROBE_LIGHTING_DEFINE_H

#define PROBE_MAX_LIGHT_GROUPS          (8)
#define PROBE_MAX_REFLECTION_PROBES     (8)
#define PROBE_SH_COEFFICIENTS           (9)
#define PROBE_MAX_SH_PROBES             (4096)

#define ProbeSlot_SH                    (23)
#define ProbeSlot_ReflectionCubes       (24)   // HLSL 名 ReflectionProbeCubes
#define ProbeSlot_ConstantBuffer        (5)
#define ProbeSlot_Sampler               (4)

// Light Probe Group (AABB Grid、Probe は各 Cell の中心)。
struct LIGHT_PROBE_GROUP
{
    float4 BoundsMin;       // xyz: AABB min, w: first probe index (float)
    float4 BoundsMax;       // xyz: AABB max, w: blend distance (m)
    float4 Params;          // x: intensity, yzw: unused
    uint4 Dims;             // xyz: probe count per axis, w: unused
};

// Reflection Probe (Box)。
struct REFLECTION_PROBE
{
    float4 PositionIntensity;   // xyz: capture position, w: intensity
    float4 BoxMin;              // xyz: box min, w: blend distance (m)
    float4 BoxMax;              // xyz: box max, w: box projection (0 / 1)
    float4 Params;              // x: cube array slice, y: mip count, zw: unused
};

#ifdef __cplusplus
static_assert(sizeof(LIGHT_PROBE_GROUP) == 64);
static_assert(sizeof(REFLECTION_PROBE) == 64);
#endif

CBUFFER(CbProbeLighting, 5)
{
    uint LightProbeGroupCount;
    uint ReflectionProbeCount;
    float ProbeGlobalIntensity;      // Light Probe 全体倍率 (Settings)
    float ReflectionGlobalIntensity; // Reflection Probe 全体倍率 (Settings)

    LIGHT_PROBE_GROUP LightProbeGroups[PROBE_MAX_LIGHT_GROUPS];
    REFLECTION_PROBE ReflectionProbes[PROBE_MAX_REFLECTION_PROBES];
};

#ifdef __cplusplus
static_assert(sizeof(CbProbeLighting) % 16 == 0);
static_assert(sizeof(CbProbeLighting) == 16 + 64 * PROBE_MAX_LIGHT_GROUPS + 64 * PROBE_MAX_REFLECTION_PROBES);
#endif

#endif // PROBE_LIGHTING_DEFINE_H
