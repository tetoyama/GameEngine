#ifndef MATERIAL_FUNC_HLSLI
#define MATERIAL_FUNC_HLSLI

#ifndef MATERIAL_DEFINE_HLSLI

#include "MaterialDefine.hlsli"

#ifdef FORWARD_FUNC_HLSLI
#include "FowardFunc.hlsli"
#else
#include "DeferredFunc.hlsli"
#endif//FORWARD_FUNC_HLSLI

#endif //MATERIAL_DEFINE_HLSLI

#ifndef COMMON_DEFINE_HLSLI
#include "../commonDefine.h"
#endif

#ifndef COMMON_HLSL
#include "../common.hlsl"
#endif

#ifndef CLUSTERED_LIGHTING_DEFINE_H
#include "../clusteredLightingDefine.h"
#endif

// ISSUE-064: Bake 済み Light / Reflection Probe (b5 / t23 / t24 / s4)。
// Runtime の D3DCompileFromFile (標準 Include) は AutoGen/ からの相対で解決するため "../Material/" 形式にする。
#ifndef PROBE_LIGHTING_HLSLI
#include "../Material/ProbeLighting.hlsli"
#endif

// Scene Look: リニア HDR、空からの環境光 (b7 / t25-t27)。
#ifndef SCENE_LOOK_HLSLI
#include "../Material/SceneLook.hlsli"
#endif

// 場面全体の間接光 (b12 / t28-t30)。
#include "../Material/WorldLight.hlsli"

// true の間、ライトの加算を物理ベース (リニア、クランプなし) で行う。PBR 材質だけが立てる。
// Toon 系は従来の明るさを段階化のしきい値に使うため false のまま。
static bool gPhysicalLighting = false;

// 0 以上なら 2 色のトゥーン (MToonShader) として加算する。gToonShade は影の色の明るさ、gToonSoftness は境目のぼかし。
static float gToonShade = -1.0f;
static float gToonSoftness = 0.1f;

// 光へ向いた度合い (-1〜1) と影から、明るい側の割合を決める。
float ToonBand(float signedNdotL, float shadow)
{
    return saturate((signedNdotL + gToonSoftness) / (2.0f * gToonSoftness)) * shadow;
}

// ===== Clustered local lights (b4 / t20-t22) =====
// ClusterMode == CLUSTER_MODE_OFF (also when nothing is bound: the CB reads 0)
// keeps the legacy CbPerFrame-only loop.
StructuredBuffer<CLUSTER_LIGHT> ClusterLights : register(t20);
StructuredBuffer<uint2> ClusterGrid : register(t21);
StructuredBuffer<uint> ClusterLightIndices : register(t22);

// ===== BRDF =====
float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

float SchlickGGX(float NdotV, float roughness)
{
    float a = roughness;
    float k = (a * a + 1.0) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float G_Smith(float3 N, float3 V, float3 L, float roughness)
{
    float NdotV = saturate(dot(N, V));
    float NdotL = saturate(dot(N, L));
    return SchlickGGX(NdotV, roughness) * SchlickGGX(NdotL, roughness);
}

float D_GTR2(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

float SampleCascadeTapPrevious(
    float2 sampleUV,
    float depth,
    float2 sampleMin,
    float2 sampleMax)
{
    return ShadowMap.SampleCmpLevelZero(
        ShadowSampler,
        clamp(sampleUV, sampleMin, sampleMax),
        depth);
}

// PR #46で正常だったCSM専用PCF処理。
// CSMについては共通Atlas PCFへ統合せず、当時のTexel幅とFallbackを維持する。
// 2026-07-09: タップ座標のみ現在TileのHalf-Texel Safe Rangeへclampする
// (Shadow_Atlas_PCF_Contract §2.4)。offset幅・Texel歩幅は従来のまま変更しない。
// 2026-07-09: Sample数と結果を変えず、1x1 fast pathと3x3/5x5固定展開でCSM sample costを削減する。
float SampleCascadePCFPrevious(
    float2 suvBase,
    float depth,
    float2 texelSize,
    float stepTexel,
    int radius,
    float2 sampleMin,
    float2 sampleMax)
{
    const float2 safeBase = clamp(suvBase, sampleMin, sampleMax);
    const float2 scaledTexel = texelSize * stepTexel;

    if (radius <= 0)
    {
        return SampleCascadeTapPrevious(
            safeBase,
            depth,
            sampleMin,
            sampleMax);
    }

    if (radius == 1)
    {
        float shadow = 0.0;
        [unroll]
        for (int sy = -1; sy <= 1; sy++)
        {
            [unroll]
            for (int sx = -1; sx <= 1; sx++)
            {
                shadow += SampleCascadeTapPrevious(
                    safeBase + float2(sx, sy) * scaledTexel,
                    depth,
                    sampleMin,
                    sampleMax);
            }
        }
        return shadow / 9.0;
    }

    if (radius == 2)
    {
        float shadow = 0.0;
        [unroll]
        for (int sy = -2; sy <= 2; sy++)
        {
            [unroll]
            for (int sx = -2; sx <= 2; sx++)
            {
                shadow += SampleCascadeTapPrevious(
                    safeBase + float2(sx, sy) * scaledTexel,
                    depth,
                    sampleMin,
                    sampleMax);
            }
        }
        return shadow / 25.0;
    }

    // Material側が想定外に大きいKernelRadiusを指定した場合だけ旧式loopへFallbackする。
    float shadow = 0.0;
    int count = 0;

    [loop]
    for (int sy = -radius; sy <= radius; sy++)
    {
        [loop]
        for (int sx = -radius; sx <= radius; sx++)
        {
            shadow += SampleCascadeTapPrevious(
                safeBase + float2(sx, sy) * scaledTexel,
                depth,
                sampleMin,
                sampleMax);
            count++;
        }
    }

    return shadow / max(count, 1);
}

// PR #46時点のCSM選択・Fallback・合成処理を維持する。
// Cascade は元の位置で選び、影を調べる位置だけを法線の向きへずらす。
float ShadowFactorCascadesPrevious(
    float3 worldPos,
    float3 worldNormal,
    int firstLightIdx,
    int cascadeCount,
    int atlasOffset,
    float receiverNdotL,
    ShadowPCFParams pcf,
    out int debugCascadeIndex)
{
    debugCascadeIndex = -1;
    uint texW, texH;
    ShadowMap.GetDimensions(texW, texH);

    uint grid = (uint) ceil(sqrt((float) ShadowAtlasCount));
    float tile = 1.0 / grid;
    float2 texelSize = float2(1.0 / texW, 1.0 / texH) * tile;

    int radius = max(pcf.KernelRadius, 0);
    float finalShadow = 1.0;

    // 展開しない: continue / break を含むループを展開すると、fxc が経路ごとに後続を複製し、
    // Shader が 2 MB になって 720p でも 20 ms 前後かかっていた。
    [loop]
    for (int c = 0; c < DIRECTIONAL_CSM_CASCADE_COUNT; c++)
    {
        if (c >= cascadeCount)
            break;

        int safeIdx = min(firstLightIdx + c, LIGHT_MAX_COUNT - 1);
        LIGHT cLight = Lights[LightSlot(safeIdx)];

        float4 csp = mul(float4(worldPos, 1.0), cLight.LightView);
        csp = mul(csp, cLight.LightProjection);

        if (csp.w <= 0.0)
            continue;

        float3 ndc = csp.xyz / csp.w;
        float2 cuv = ndc.xy * 0.5 + 0.5;
        cuv.y = 1.0 - cuv.y;
        float cdepth = ndc.z;

        bool inUV = all(cuv >= 0.0) && all(cuv <= 1.0);
        if (!inUV)
            continue;

        const float ndcPerWorldZ = abs(cLight.LightProjection[2][2]);

        // 旧SceneのParam.wを基準値として維持しつつ、
        // Grazing面ではSlope Scaleを加えてCSM Acneを抑制する。
        // LightingDebugCsmBiasScaleはStep19A6切り分け用の一時倍率(0=既定1.0)。
        float debugBiasScale = LightingDebugCsmBiasScale > 0.0
            ? LightingDebugCsmBiasScale
            : 1.0;
        float bias = ResolveOrthographicShadowDepthBias(
            cLight.Param.w * debugBiasScale,
            receiverNdotL);

        // CSMではWorldSpace Receiver Biasで受光点を動かさない。
        // 代わりにDepth/Normal Biasを比較深度Biasへ変換し、他SceneのAcneを抑制する。
        bias = max(
            bias,
            ResolveCsmWorldSpaceCompareDepthBias(
                cLight,
                receiverNdotL,
                ndcPerWorldZ));

        // Cascade Texel World Size比例の下限Bias(Step19A5契約・既定ON)。
        // 2026-07-09実機確認でFar Cascade Acneの解消を確認済み(Step19A6)。
        if ((LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_CSM_TEXEL_BIAS) == 0u)
        {
            float orthoWidthScale = abs(cLight.LightProjection[0][0]);
            float tilePixels = max((float) texW * tile, 1.0);
            float texelWorldSize =
                (2.0 / max(orthoWidthScale, 0.000001)) / tilePixels;
            // 面の傾きは法線オフセットが受け持つ。まわりを見る範囲 (PCF と補間) の分も離す。
            const float3 offset = ResolveCascadeNormalOffset(
                worldNormal,
                normalize(-cLight.Direction.xyz),
                texelWorldSize,
                1.0 + radius * pcf.StepTexel * tile);
            const float3 moved = mul(
                mul(float4(worldPos + offset, 1.0), cLight.LightView),
                cLight.LightProjection).xyz;
            cuv = saturate(float2(moved.x * 0.5 + 0.5, 0.5 - moved.y * 0.5));
            cdepth = moved.z;

            // Texel下限専用の調整倍率(0=既定x1)。Param.w倍率とは独立。
            float texelBiasScale = LightingDebugCsmTexelBiasScale > 0.0
                ? LightingDebugCsmTexelBiasScale
                : 1.0;
            const float texelBias = ResolveCascadeTexelProportionalBias(
                texelWorldSize,
                1.0,
                ndcPerWorldZ) * texelBiasScale;
            // Param.w は奥行きの割合なので、広い範囲を写す Cascade ほど実寸のずれが大きくなり (100 m で 0.4 m)、
            // 足元や細い手足の影が消えていた。画素の大きさから決まる必要量の 2.5 倍 + 1 cm までに抑える。
            // Param.w を標準の 0.002 より大きくした時は、その分だけ許す。
            const float mostBias = (texelBias * 2.5 + 0.01 * ndcPerWorldZ) *
                max(cLight.Param.w * debugBiasScale / 0.002, 1.0);
            bias = max(min(bias, mostBias), texelBias);
        }

        float depth = saturate(cdepth - bias);

        int tileIndex = atlasOffset + c;
        uint gx = tileIndex % grid;
        uint gy = tileIndex / grid;
        float2 tileMin = float2(gx, gy) * tile;
        // 隣接Cascade Tileへの侵入をHalf-Texel Safe Rangeで防ぐ。
        float2 atlasTexelSize = float2(1.0 / texW, 1.0 / texH);
        float2 sampleMin = tileMin + atlasTexelSize * 0.5;
        float2 sampleMax = tileMin + tile - atlasTexelSize * 0.5;
        float2 suvBase = clamp(
            tileMin + cuv * tile,
            sampleMin,
            sampleMax);

        float shadow = SampleCascadePCFPrevious(
            suvBase,
            depth,
            texelSize,
            pcf.StepTexel,
            radius,
            sampleMin,
            sampleMax);

        // 影を付ける範囲の端では、線で切れないように薄くしていく。
        if (c == cascadeCount - 1)
        {
            const float edge = max(max(abs(ndc.x), abs(ndc.y)), abs(ndc.z * 2.0 - 1.0));
            shadow = lerp(shadow, 1.0, saturate((edge - 0.88) / 0.12));
        }

        if (shadow >= 1.0 && c < cascadeCount - 1)
            continue;

        if (shadow < 1.0 && c > 0)
        {
            int2 safeLoadCoord = clamp(
                int2(suvBase * float2(texW, texH)),
                int2(0, 0),
                int2((int) texW - 1, (int) texH - 1));
            int3 loadCoord = int3(safeLoadCoord, 0);
            float rawDepth = ShadowMap.Load(loadCoord).r;

            float zScale = cLight.LightProjection[2][2];
            float deltaZ_ndc = abs(cdepth - rawDepth);
            float deltaZ_view = deltaZ_ndc / abs(zScale);
            float3 occluderPos =
                worldPos - cLight.Direction.xyz * deltaZ_view;

            LIGHT prevLight = Lights[LightSlot(safeIdx - 1)];
            float4 prevSp = mul(
                float4(occluderPos, 1.0),
                prevLight.LightView);
            prevSp = mul(prevSp, prevLight.LightProjection);

            LIGHT firstLight = Lights[LightSlot(min(firstLightIdx, LIGHT_MAX_COUNT - 1))];
            float4 firstSp = mul(
                float4(occluderPos, 1.0),
                firstLight.LightView);
            firstSp = mul(firstSp, firstLight.LightProjection);
            float3 firstNdc = firstSp.xyz / firstSp.w;

            if (prevSp.w > 0.0)
            {
                float3 prevNdc = prevSp.xyz / prevSp.w;
                float2 prevUv = prevNdc.xy * 0.5 + 0.5;
                prevUv.y = 1.0 - prevUv.y;

                if (all(prevUv > 0.0) &&
                    all(prevUv < 1.0) &&
                    firstNdc.z > 0.0 &&
                    prevNdc.z < 1.0)
                {
                    continue;
                }
            }
        }

        debugCascadeIndex = c;
        finalShadow = min(finalShadow, shadow);
        if (0.0f >= finalShadow)
            break;
    }

    return finalShadow;
}

// Step19A6切り分け用: Cascade番号の識別色。
float3 ResolveCsmCascadeDebugColor(int cascadeIndex)
{
    if (cascadeIndex == 0) return float3(1.0, 0.2, 0.2); // 赤
    if (cascadeIndex == 1) return float3(0.2, 1.0, 0.2); // 緑
    if (cascadeIndex == 2) return float3(0.2, 0.4, 1.0); // 青
    if (cascadeIndex == 3) return float3(1.0, 1.0, 0.2); // 黄
    return float3(1.0, 0.2, 1.0); // 5段目以降: マゼンタ
}

int ResolvePackedLightEntrySpan(LIGHT light, int firstEntryIndex, int activeEntryCount)
{
    int remainingEntries = max(activeEntryCount - firstEntryIndex, 1);
    int span = 1;

    if (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM && light.Dummy == 1)
    {
        span = max((int) round(light.Position.w), 1);
    }
    else if (light.LightType == LIGHT_TYPE_POINT && light.Dummy == -1)
    {
        span = max((int) round(light.Position.w), 1);
    }

    return min(span, remainingEntries);
}

float3 ResolvePointShadowFaceDirection(int faceIndex)
{
    if (faceIndex == 0) return float3( 1.0,  0.0,  0.0);
    if (faceIndex == 1) return float3(-1.0,  0.0, 0.0);
    if (faceIndex == 2) return float3( 0.0,  1.0, 0.0);
    if (faceIndex == 3) return float3( 0.0, -1.0, 0.0);
    if (faceIndex == 4) return float3( 0.0,  0.0, 1.0);
    return float3(0.0, 0.0, -1.0);
}

float ResolvePointReceiverFaceAlignment(
    float3 worldPos,
    float3 lightPosition,
    float3 receiverNormal)
{
    const float3 lightToReceiver = worldPos - lightPosition;
    const int selectedFace = SelectPointShadowFace(lightToReceiver);
    const float3 faceDirection = ResolvePointShadowFaceDirection(selectedFace);

    return saturate(abs(dot(normalize(receiverNormal), faceDirection)));
}

bool ShouldEvaluateShadow(LIGHT light)
{
    if (light.CastShadow == 0)
        return false;

    if ((LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_SHADOWS) != 0u)
        return false;

    if (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM &&
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_CSM_SHADOWS) != 0u)
        return false;

    if (light.LightType == LIGHT_TYPE_POINT &&
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_POINT_SHADOWS) != 0u)
        return false;

    return true;
}

// 1 Lightの直接光(拡散 / 鏡面)寄与。CbPerFrameループとClusterループで共有する。
// AmbientはN·Lに依存しないため呼出し側で加算する。
void AccumulatePunctualLight(
    inout LightingResult result,
    float3 N,
    float3 V,
    float3 F0,
    float roughness,
    float3 L,
    float NdotL,
    float3 lightColor,
    float attenuation,
    float shadow)
{
    float NdotV = saturate(dot(N, V));
    if (gPhysicalLighting)
    {
        // ライト色は「真正面から当たった白い拡散面の明るさ」。鏡面項は同じ単位にするため π を掛ける。
        const float a = max(roughness * roughness, 0.0025);
        const float3 halfVector = normalize(V + L);
        const float nh = saturate(dot(N, halfVector));
        const float d = nh * nh * (a * a - 1.0) + 1.0;
        const float distribution = a * a / (PI * d * d);
        const float nv = max(NdotV, 1.0e-3);
        const float visibility = 0.5 / max(
            NdotL * sqrt(nv * nv * (1.0 - a * a) + a * a) +
            nv * sqrt(NdotL * NdotL * (1.0 - a * a) + a * a), 1.0e-4);
        const float3 fresnel = FresnelSchlick(saturate(dot(V, halfVector)), F0);
        const float3 radiance = lightColor * attenuation * NdotL * shadow;
        result.diffuse += radiance;
        result.specular += min(distribution * visibility * PI * fresnel, 64.0) * radiance;
        return;
    }
    float toonShadow = lerp(0.1, 1.0, shadow);

    float3 diffuse =
        lightColor *
        attenuation *
        NdotL *
        toonShadow;

    float3 H = normalize(V + L);
    float NdotH = saturate(dot(N, H));
    float3 F = FresnelSchlick(saturate(dot(V, H)), F0);
    float G = G_Smith(N, V, L, roughness);
    float D = D_GTR2(NdotH, roughness);

    float3 specBRDF =
        (D * G * F) /
        max(4.0 * NdotL * NdotV, 0.001);

    float specularShadow =
        lerp(1.0, shadow, saturate(1.0 - roughness));

    float3 specular =
        specBRDF *
        lightColor *
        attenuation *
        NdotL *
        specularShadow;

    result.diffuse += saturate(diffuse);
    result.specular += specular;
}

// Point(6面) / SpotのShadow。lightは先頭Packed Entry、entryIndexはそのCbPerFrame Index。
float EvaluatePackedLocalShadow(
    float3 worldPos,
    float3 N,
    float3 L,
    float NdotL,
    LIGHT light,
    int entryIndex,
    int entrySpan,
    ShadowPCFParams shadowParam)
{
    const float3 shadowWorldPos = ApplyShadowReceiverBias(
        worldPos,
        N,
        L,
        NdotL,
        light);

    if (light.LightType == LIGHT_TYPE_POINT && light.Dummy == -1)
    {
        const float receiverFaceAlignment =
            ResolvePointReceiverFaceAlignment(
                worldPos,
                light.Position.xyz,
                N);

        return ShadowFactorPoint(
            shadowWorldPos,
            entryIndex,
            entrySpan,
            receiverFaceAlignment,
            shadowParam);
    }

    return ShadowFactor(
        shadowWorldPos,
        light,
        entryIndex,
        NdotL,
        shadowParam);
}

// World座標 → Froxel Index。C++ ClusteredLightGrid::ClusterIndexForViewPosition と同じ式。
uint ResolveClusterIndex(float3 worldPos)
{
    float3 viewPos = mul(float4(worldPos, 1.0), ClusterView).xyz;
    float viewZ = max(viewPos.z, 1.0e-4);
    float2 ndc = viewPos.xy / viewZ * ClusterProjScale + ClusterProjOffset;
    int tileX = (int) floor((ndc.x * 0.5 + 0.5) * CLUSTER_GRID_X);
    int tileY = (int) floor((0.5 - ndc.y * 0.5) * CLUSTER_GRID_Y);
    int slice = (int) floor(log(viewZ) * ClusterSliceScale + ClusterSliceBias);
    tileX = clamp(tileX, 0, CLUSTER_GRID_X - 1);
    tileY = clamp(tileY, 0, CLUSTER_GRID_Y - 1);
    slice = clamp(slice, 0, CLUSTER_GRID_Z - 1);
    return (uint) (tileX + CLUSTER_GRID_X * (tileY + CLUSTER_GRID_Y * slice));
}

// Clustered Light (影なし・Ambient 0のPoint / Spot)。影付き / Ambient付きLightは
// CbPerFrameループ側で従来どおり評価するため、ここではShadowを扱わない。
void AccumulateClusteredLight(
    inout LightingResult result,
    float3 worldPos,
    float3 N,
    float3 V,
    float3 F0,
    float roughness,
    CLUSTER_LIGHT light)
{
    float3 toL = light.PositionWS - worldPos;
    float dist = length(toL);

    float3 L = toL / max(dist, 0.001);
    float attenuation = saturate(1.0 - dist / max(light.Range, 0.001));
    if (gPhysicalLighting)
        attenuation *= attenuation;

    if (light.LightType == LIGHT_TYPE_SPOT)
    {
        float cosTheta = dot(L, -light.DirectionWS);
        attenuation *= saturate(
            (cosTheta - light.SpotCosOuter) /
            max(light.SpotCosInner - light.SpotCosOuter, 0.001));
    }

    const float signedNdotL = dot(N, L);
    if (gToonShade >= 0.0f)
    {
        // 小さな灯りは、背中側へ回り込ませない。
        result.diffuse += light.Color * attenuation *
            (lerp(gToonShade, 1.0f, ToonBand(signedNdotL, 1.0f)) * (min(signedNdotL, 0.0f) + 1.0f));
        return;
    }

    float NdotL = saturate(signedNdotL);
    if (NdotL <= 0 || attenuation <= 0.0f)
        return;

    AccumulatePunctualLight(
        result, N, V, F0, roughness, L, NdotL,
        light.Color, attenuation, 1.0);
}

// 映り込みの向きの間接光 (ShadePhysical が使う)。
static float gSkyVisible = 1.0f;
static float3 gBouncedReflection = 0.0f;

LightingResult ComputeLightingFromMaterialInput(MaterialInput input, ShadowPCFParams shadowParam)
{
    LightingResult result = (LightingResult) 0;

    float3 N = normalize(input.normal);
    float3 V = normalize(CameraPosition.xyz - input.worldPos);

    float roughness = saturate(input.Roughness);
    float metallic = saturate(input.Metallic);

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), float3(1.0, 1.0, 1.0), metallic);

    int activeEntryCount = clamp(ActiveLightCount, 0, LIGHT_MAX_COUNT);
    int entryIndex = 0;
    int shadowAtlasOffset = 0;
    int csmDebugCascade = -1;

    // ---- CbPerFrame: Directional / CSM / 影付き・Ambient付き局所Light (ClusterMode OFFでは全Light) ----
    // Clustered LightはShadowMapPassがCbPerFrameへ入れないため、ここで読み飛ばす必要はない。
    [loop]
    while (entryIndex < activeEntryCount)
    {
        int currentEntryIndex = entryIndex;
        LIGHT light = Lights[LightSlot(currentEntryIndex)];
        int entrySpan = ResolvePackedLightEntrySpan(
            light,
            currentEntryIndex,
            activeEntryCount);
        int currentShadowAtlasOffset = shadowAtlasOffset;

        entryIndex += entrySpan;
        if (light.CastShadow != 0)
            shadowAtlasOffset += entrySpan;

        if (light.Enable == 0)
            continue;

        if (light.LightType == LIGHT_TYPE_POINT && light.Dummy < -1)
            continue;
        if (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM && light.Dummy > 1)
            continue;

        // Ambientは受光面の向き(N·L)と距離に関係なく加算する。
        // 以前はN·L <= 0でcontinueした後に加算していたため、全Lightに背を向けた面が真っ黒になっていた。
        // 直接光(拡散 / 鏡面 / Shadow)だけをN·L <= 0・減衰0で打ち切る。
        result.ambient += light.Ambient.rgb;

        float3 L;
        float attenuation = 1.0;

        if (light.LightType == LIGHT_TYPE_DIRECTIONAL ||
            light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM)
        {
            if ((input.materialFlags & MATERIAL_FLAG_NO_SUNLIGHT) != 0u)
                continue;
            L = normalize(-light.Direction.xyz);
        }
        else
        {
            float3 toL = light.Position.xyz - input.worldPos;
            float dist = length(toL);

            L = toL / max(dist, 0.001);
            attenuation = saturate(1.0 - dist / max(light.Param.x, 0.001));
            if (gPhysicalLighting)
                attenuation *= attenuation;

            if (light.LightType == LIGHT_TYPE_SPOT)
            {
                float3 spotDir = normalize(-light.Direction.xyz);
                float cosTheta = dot(L, spotDir);
                float innerCos = cos(radians(light.Param.y));
                float outerCos = cos(radians(light.Param.z));
                attenuation *= saturate(
                    (cosTheta - outerCos) /
                    max(innerCos - outerCos, 0.001));
            }
        }

        const float signedNdotL = dot(N, L);
        const bool toon = gToonShade >= 0.0f;
        const float litBand = toon ? ToonBand(signedNdotL, 1.0f) : 1.0f;
        float NdotL = toon ? max(saturate(signedNdotL), 0.35f) : saturate(signedNdotL);

        if (NdotL <= 0 || attenuation <= 0.0f)
            continue;

        float shadow = 1.0;

        if (litBand > 0.0f && ShouldEvaluateShadow(light))
        {
            if (light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM && light.Dummy == 1)
            {
                int usedCascade = -1;
                // Acne対策は、影の画素の大きさに比例した法線オフセットと、小さな比較深度Biasで行う。
                shadow = ShadowFactorCascadesPrevious(
                    input.worldPos,
                    N,
                    currentEntryIndex,
                    entrySpan,
                    currentShadowAtlasOffset,
                    NdotL,
                    shadowParam,
                    usedCascade);
                if (usedCascade >= 0)
                    csmDebugCascade = usedCascade;
            }
            else
            {
                shadow = EvaluatePackedLocalShadow(
                    input.worldPos,
                    N,
                    L,
                    NdotL,
                    light,
                    currentEntryIndex,
                    entrySpan,
                    shadowParam);
            }
        }

        if (toon)
        {
            const bool sun = light.LightType == LIGHT_TYPE_DIRECTIONAL || light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM;
            result.diffuse += light.Diffuse.rgb * attenuation *
                (lerp(gToonShade, 1.0f, litBand * shadow) * (sun ? 1.0f : min(signedNdotL, 0.0f) + 1.0f));
            continue;
        }

        // 接触影は最初の平行光 (太陽) のもの。影を落とす設定の時だけ掛ける。
        if (gPhysicalLighting && light.CastShadow != 0 && dot(L, SceneLookSunDirection.xyz) > 0.9999f &&
            (light.LightType == LIGHT_TYPE_DIRECTIONAL || light.LightType == LIGHT_TYPE_DIRECTIONAL_CSM))
            shadow = min(shadow, input.ContactShadow);

        AccumulatePunctualLight(
            result, N, V, F0, roughness, L, NdotL,
            light.Diffuse.rgb, attenuation, shadow);
    }

    // ---- Clustered local lights (Point / Spot) ----
    if (ClusterMode == CLUSTER_MODE_BRUTE_FORCE)
    {
        uint clusteredCount = min(ClusterLightCount, (uint) CLUSTER_LIGHT_MAX_COUNT);
        [loop]
        for (uint i = 0; i < clusteredCount; ++i)
        {
            AccumulateClusteredLight(
                result, input.worldPos, N, V, F0, roughness,
                ClusterLights[i]);
        }
    }
    else if (ClusterMode != CLUSTER_MODE_OFF)
    {
        uint2 range = ClusterGrid[ResolveClusterIndex(input.worldPos)];
        [loop]
        for (uint i = 0; i < range.y; ++i)
        {
            AccumulateClusteredLight(
                result, input.worldPos, N, V, F0, roughness,
                ClusterLights[ClusterLightIndices[range.x + i]]);
        }
    }

    // ISSUE-064: Light Probe の範囲内では Ambient を Bake した間接光 (L2 SH) に置き換える。
    if (gPhysicalLighting &&
        SceneLookHas(SCENE_LOOK_FLAG_ENVIRONMENT) &&
        (LightingDebugFlags & LIGHTING_DEBUG_FLAG_DISABLE_ENVIRONMENT) == 0u)
    {
        // 空があれば、ライトの単色 Ambient の代わりに空の色と向きを持つ拡散光を使う。
        result.ambient = SampleSkyIrradiance(EnvSampler, N) * SceneLookAmbient;
    }

    // 場面全体の間接光: 空の光を見える割合だけ残し、周りの面から跳ね返った光を足す。
    gSkyVisible = 1.0f;
    gBouncedReflection = 0.0f;
    if (gPhysicalLighting && WorldLightIntensity > 0.0f)
    {
        const WorldLightValue world = WorldLightAt(input.worldPos, N);
        result.ambient = result.ambient * lerp(1.0f, WorldLightSky(world, N), saturate(WorldLightIntensity)) +
            WorldLightBounce(world, N) * WorldLightIntensity;
        const float3 mirrored = reflect(-V, N);
        // 半分ほど空が見える所では映り込みを残す (点の値はぼけているので、そのままでは鏡の空が消える)。閉じた部屋では消える。
        gSkyVisible = lerp(1.0f, smoothstep(0.0f, 0.4f, WorldLightSky(world, mirrored)), saturate(WorldLightIntensity));
        gBouncedReflection = WorldLightBounce(world, mirrored) * WorldLightIntensity;
    }

    ApplyLightProbes(result.ambient, input.worldPos, N);

    // Step19A6切り分け用: 実際にSamplingへ採用されたCascadeを色分け表示する。
    // Shadow模様(Acne含む)が見えるよう色は50%混合に留める。
    if ((LightingDebugFlags & LIGHTING_DEBUG_FLAG_SHOW_CSM_CASCADES) != 0u &&
        csmDebugCascade >= 0)
    {
        result.diffuse = lerp(
            result.diffuse,
            ResolveCsmCascadeDebugColor(csmDebugCascade),
            0.5);
    }

    return result;
}

float Quantize4(float v)
{
    v = saturate(v);
    v = floor(v * 4.0) / 3.0;
    v = saturate(saturate(saturate(v - 0.1) + 0.2) - 0.1);
    return v;
}

#endif
