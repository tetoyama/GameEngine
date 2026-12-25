#ifndef FORWARD_FUNC_HLSLI
#define FORWARD_FUNC_HLSLI

#ifndef MATERIAL_DEFINE_HLSLI
#include "MaterialDefine.hlsli"
#endif

#ifndef COMMON_DEFINE_HLSLI
#include "../commonDefine.h"
#endif

#ifndef COMMON_HLSL
#include "../common.hlsl"
#endif

#ifndef SHADOW_DEPTH_BIAS_HLSLI
#include "ShadowDepthBias.hlsli"
#endif

#ifndef SURFACE_MAPS_HLSLI
#include "../Material/SurfaceMaps.hlsli"
#endif

#define MATERIAL_GRAPH_SCENE_COLOR 1   // 後ろの画面を読めるのは Forward だけ
#include "../MaterialGraph/MaterialGraph.hlsli"

// ================= Texture =================
Texture2D BaseColorTex : register(t0);
SamplerState LinearSampler : register(s0);

// ================= Shadow =================
Texture2D ShadowMap : register(t7);
SamplerComparisonState ShadowSampler : register(s1);

// ================= Environment Map =================
Texture2D EnvironmentMap : register(t8);
SamplerState EnvSampler : register(s3);

MaterialInput GetMaterialInput(PS_IN In)
{
    MaterialInput input;
    input.uv = In.TexCoord;
    input.worldPos = In.WorldPosition.xyz;
    input.viewDir = normalize(CameraPosition.xyz - input.worldPos);

    input.baseColor = Material.BaseColor * In.Diffuse;   // 頂点カラー (持たないモデルは白)
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0)
    {
        input.baseColor *= BaseColorTex.Sample(LinearSampler, In.TexCoord);
    }

    input.normal = normalize(In.Normal.xyz);
    input.Metallic = Material.Metallic;
    input.Roughness = Material.Roughness;
    input.AO = Material.AO > 0.0f ? Material.AO : 1.0f;
    input.ScreenAO = 1.0f;
    input.ContactShadow = 1.0f;
    input.Emissive = float4(Material.EmissiveColor, Material.EmissiveIntensity);
    ApplySurfaceMaps(
        LinearSampler, In.TexCoord, In.WorldPosition.xyz, Material.MaterialFlags,
        input.baseColor.rgb, input.normal, input.Metallic, input.Roughness, input.AO, input.Emissive.rgb);
#ifdef MATERIAL_GRAPH
    MG_PixelPosition = In.Position.xy;
    ApplyMaterialGraph(
        LinearSampler, In.TexCoord, In.WorldPosition.xyz, normalize(In.Normal.xyz), In.Diffuse,
        input.baseColor, input.normal, input.Metallic, input.Roughness, input.AO, input.Emissive.rgb, input.Emissive.a);
#endif

    input.materialID = ShaderID;
    input.objectID = ObjectID;
    input.sceneID = SceneID;
    input.materialFlags = Material.MaterialFlags;

    BaseColorTex.GetDimensions(input.screenSize.x, input.screenSize.y);
    input.screenUV = In.Position.xy / float2(input.screenSize.x, input.screenSize.y);
    return input;
}

int ResolveShadowAtlasTileForEntry(int lightEntryIndex)
{
    int activeEntryCount = clamp(ActiveLightCount, 0, LIGHT_MAX_COUNT);
    int endEntry = clamp(lightEntryIndex, 0, activeEntryCount);
    int tileIndex = 0;

    [loop]
    for (int entryIndex = 0; entryIndex < endEntry; ++entryIndex)
    {
        LIGHT entry = Lights[LightSlot(entryIndex)];
        if (entry.Enable != 0 && entry.CastShadow != 0)
        {
            ++tileIndex;
        }
    }

    return tileIndex;
}

float2 ResolveShadowAtlasSampleBase(
    float2 uv,
    int tileIndex,
    out float2 atlasTexelSize,
    out float2 sampleMin,
    out float2 sampleMax)
{
    uint atlasCount = max((uint) ShadowAtlasCount, 1u);
    uint grid = max((uint) ceil(sqrt((float) atlasCount)), 1u);
    float tile = 1.0 / grid;

    uint safeTileIndex = min((uint) max(tileIndex, 0), atlasCount - 1u);
    uint gx = safeTileIndex % grid;
    uint gy = safeTileIndex / grid;

    uint texW, texH;
    ShadowMap.GetDimensions(texW, texH);

    // PCF StepはFull Atlas上の実Texel単位。Tile比率を重ねて掛けない。
    atlasTexelSize = float2(1.0 / texW, 1.0 / texH);
    float2 tileMin = float2(gx, gy) * tile;
    float2 tileMax = tileMin + tile;
    sampleMin = tileMin + atlasTexelSize * 0.5;
    sampleMax = tileMax - atlasTexelSize * 0.5;

    return clamp(
        tileMin + saturate(uv) * tile,
        sampleMin,
        sampleMax);
}

float SampleShadowAtlasPCFResolved(
    float2 suvBase,
    float depth,
    float2 atlasTexelSize,
    float2 sampleMin,
    float2 sampleMax,
    ShadowPCFParams pcf)
{
    float shadow = 0.0;
    int count = 0;
    int radius = max(pcf.KernelRadius, 0);

    [loop]
    for (int sy = -radius; sy <= radius; sy++)
    {
        [loop]
        for (int sx = -radius; sx <= radius; sx++)
        {
            float2 sampleUV = clamp(
                suvBase + float2(sx, sy) * atlasTexelSize * pcf.StepTexel,
                sampleMin,
                sampleMax);
            shadow += ShadowMap.SampleCmpLevelZero(
                ShadowSampler,
                sampleUV,
                depth);
            count++;
        }
    }

    return shadow / max(count, 1);
}

float SampleShadowAtlasPCF(
    float2 uv,
    float depth,
    int tileIndex,
    ShadowPCFParams pcf)
{
    float2 atlasTexelSize;
    float2 sampleMin;
    float2 sampleMax;
    float2 suvBase = ResolveShadowAtlasSampleBase(
        uv,
        tileIndex,
        atlasTexelSize,
        sampleMin,
        sampleMax);

    return SampleShadowAtlasPCFResolved(
        suvBase,
        depth,
        atlasTexelSize,
        sampleMin,
        sampleMax,
        pcf);
}

float ShadowFactor(
    float3 worldPos,
    LIGHT light,
    int lightEntryIndex,
    float receiverNdotL,
    ShadowPCFParams pcf)
{
    float4 sp = mul(float4(worldPos, 1.0), light.LightView);
    sp = mul(sp, light.LightProjection);

    if (sp.w <= 0.0)
        return 1.0;

    const float perspectiveViewDepth = sp.w;
    sp.xyz /= sp.w;

    float2 uv = sp.xy * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;

    if (any(uv < 0.0) || any(uv > 1.0))
        return 1.0;

    float bias = ResolveOrthographicShadowDepthBias(
        light.Param.w,
        receiverNdotL);
    if (light.LightType == LIGHT_TYPE_SPOT)
    {
        bias = ResolvePerspectiveShadowDepthBias(
            perspectiveViewDepth,
            light.Param.x,
            light.Param.w,
            receiverNdotL);
    }

    float depth = saturate(sp.z - bias);
    int tileIndex = ResolveShadowAtlasTileForEntry(lightEntryIndex);
    return SampleShadowAtlasPCF(uv, depth, tileIndex, pcf);
}

int SelectPointShadowFace(float3 direction)
{
    float3 absDir = abs(direction);

    if (absDir.x >= absDir.y && absDir.x >= absDir.z)
        return (direction.x >= 0.0) ? 0 : 1;

    if (absDir.y >= absDir.z)
        return (direction.y >= 0.0) ? 2 : 3;

    return (direction.z >= 0.0) ? 4 : 5;
}

float ShadowFactorPoint(
    float3 worldPos,
    int firstLightIdx,
    int faceCount,
    float receiverNdotL,
    ShadowPCFParams pcf)
{
    if (firstLightIdx >= LIGHT_MAX_COUNT || faceCount <= 0)
        return 1.0;

    LIGHT firstFaceLight = Lights[LightSlot(firstLightIdx)];
    float3 direction = worldPos - firstFaceLight.Position.xyz;
    int selectedFace = SelectPointShadowFace(direction);

    if (selectedFace >= faceCount)
        return 1.0;

    int faceLightIdx = firstLightIdx + selectedFace;
    if (faceLightIdx >= LIGHT_MAX_COUNT)
        return 1.0;

    LIGHT faceLight = Lights[LightSlot(faceLightIdx)];
    if (!faceLight.Enable || !faceLight.CastShadow ||
        faceLight.LightType != LIGHT_TYPE_POINT || faceLight.Dummy > -1)
        return 1.0;

    float4 sp = mul(float4(worldPos, 1.0), faceLight.LightView);
    sp = mul(sp, faceLight.LightProjection);

    if (sp.w <= 0.0)
        return 1.0;

    const float perspectiveViewDepth = sp.w;
    sp.xyz /= sp.w;

    float2 uv = sp.xy * 0.5 + 0.5;
    uv.y = 1.0 - uv.y;

    if (any(uv < 0.0) || any(uv > 1.0))
        return 1.0;

    const float bias = ResolvePerspectiveShadowDepthBias(
        perspectiveViewDepth,
        faceLight.Param.x,
        faceLight.Param.w,
        receiverNdotL);
    float depth = saturate(sp.z - bias);

    int tileIndex = ResolveShadowAtlasTileForEntry(faceLightIdx);
    return SampleShadowAtlasPCF(uv, depth, tileIndex, pcf);
}

#endif
