#ifndef SHADOW_DEPTH_BIAS_HLSLI
#define SHADOW_DEPTH_BIAS_HLSLI

#ifndef COMMON_DEFINE_H
#include "../commonDefine.h"
#endif

#ifndef COMMON_HLSL
#include "../common.hlsl"
#endif

#ifndef SHADOW_BIAS_MODE_LEGACY_NDC
#define SHADOW_BIAS_MODE_LEGACY_NDC (0)
#endif
#ifndef SHADOW_BIAS_MODE_WORLD_SPACE
#define SHADOW_BIAS_MODE_WORLD_SPACE (1)
#endif

bool UsesWorldSpaceShadowBias(LIGHT light)
{
    return (int) round(light.ShadowBias.z) == SHADOW_BIAS_MODE_WORLD_SPACE;
}

float3 ApplyShadowReceiverBias(
    float3 worldPos,
    float3 worldNormal,
    float3 directionToLight,
    float normalDotLight,
    LIGHT light)
{
    if (!UsesWorldSpaceShadowBias(light))
        return worldPos;

    const float3 safeNormal = normalize(worldNormal);
    const float3 safeDirectionToLight = normalize(directionToLight);
    const float depthBias = max(light.ShadowBias.x, 0.0f);
    const float normalBias = max(light.ShadowBias.y, 0.0f);
    const float grazingFactor = saturate(1.0f - normalDotLight);

    return worldPos +
        safeDirectionToLight * depthBias +
        safeNormal * (normalBias * grazingFactor);
}

float ResolveShadowCompareDepth(float projectedDepth, LIGHT light)
{
    if (UsesWorldSpaceShadowBias(light))
        return saturate(projectedDepth);

    return saturate(projectedDepth - max(light.ShadowBias.x, 0.0f));
}

float ResolveProjectedShadowDepthBias(float projectedDepthBias)
{
    if (!isfinite(projectedDepthBias))
        return 0.0f;

    return min(
        max(projectedDepthBias, 0.0f),
        LOCAL_LIGHT_SHADOW_MAX_NDC_BIAS);
}

float ResolveShadowReceiverAlignment(float receiverAlignment)
{
    return isfinite(receiverAlignment)
        ? saturate(receiverAlignment)
        : 1.0f;
}

float ResolveOrthographicShadowDepthBias(
    float legacyNdcBias,
    float receiverNdotL)
{
    const float baseNdcBias = ResolveProjectedShadowDepthBias(legacyNdcBias);

    const float safeNdotL = ResolveShadowReceiverAlignment(receiverNdotL);
    const float grazing = 1.0f - safeNdotL;
    const float slopeScale = min(
        1.0f + grazing * grazing * 8.0f,
        LOCAL_LIGHT_SHADOW_MAX_SLOPE_SCALE);

    return min(
        baseNdcBias * slopeScale,
        LOCAL_LIGHT_SHADOW_MAX_NDC_BIAS);
}

// CSM専用: WorldSpace Biasを受光点位置オフセットではなく比較深度Biasへ変換する。
// Cascade選択・UV・Fallback入力を動かさず、他SceneのCSM Acneだけを抑える。
float ResolveCsmWorldSpaceCompareDepthBias(
    LIGHT light,
    float receiverNdotL,
    float ndcPerWorldZ)
{
    if (!UsesWorldSpaceShadowBias(light))
        return 0.0f;
    if (!isfinite(ndcPerWorldZ) || ndcPerWorldZ <= 0.0f)
        return 0.0f;

    const float safeNdotL = ResolveShadowReceiverAlignment(receiverNdotL);
    const float grazing = saturate(1.0f - safeNdotL);
    const float depthWorldBias = max(light.ShadowBias.x, 0.0f);
    const float normalWorldBias = max(light.ShadowBias.y, 0.0f) * grazing;
    const float worldBias = depthWorldBias + normalWorldBias;

    if (!isfinite(worldBias) || worldBias <= 0.0f)
        return 0.0f;

    return min(worldBias * ndcPerWorldZ, CSM_WORLD_SPACE_BIAS_MAX_NDC);
}

// Cascade Texel World Size比例のOrthographic Bias(Step19A5契約)。
// NDC固定Biasは遠Cascadeのtexelあたり深度誤差へ追従しないため、
// texel世界サイズ×受光面勾配から必要量を推定し、NDCへ換算した下限を返す。
// 既定ON。LIGHTING_DEBUG_FLAG_DISABLE_CSM_TEXEL_BIASでA/B無効化できる。
// Param.wは再解釈しない。
float ResolveCascadeTexelProportionalBias(
    float texelWorldSize,
    float receiverNdotL,
    float ndcPerWorldZ)
{
    if (!isfinite(texelWorldSize) || texelWorldSize <= 0.0f)
        return 0.0f;
    if (!isfinite(ndcPerWorldZ) || ndcPerWorldZ <= 0.0f)
        return 0.0f;

    const float safeNdotL = ResolveShadowReceiverAlignment(receiverNdotL);
    const float slopeTan = min(
        sqrt(saturate(1.0f - safeNdotL * safeNdotL)) / max(safeNdotL, 0.001f),
        CSM_TEXEL_BIAS_MAX_SLOPE_TAN);

    // 定数texel分の深度量 + 勾配由来のtexel投影誤差。
    // 定数項を盛ると接地影が浮く(Peter Panning)ため小さく保つ。
    const float worldBias =
        texelWorldSize * (CSM_TEXEL_BIAS_CONST_TEXELS + slopeTan);

    return min(worldBias * ndcPerWorldZ, CSM_TEXEL_BIAS_MAX_NDC);
}

// CSM の法線オフセット: 影を調べる位置を、面の外へ画素 reachTexels 個分ずらす。
// 傾き t の面では画素 1 つで奥行きが texel * tan(t) ずれるが、面から texel * sin(t) 離すとちょうど打ち消せる。
// 面から離れる量は傾きによらず画素の大きさで決まるので、光とほぼ平行な面でもしまが出ず、足元の影も離れない。
float3 ResolveCascadeNormalOffset(
    float3 worldNormal,
    float3 directionToLight,
    float texelWorldSize,
    float reachTexels)
{
    const float facing = saturate(dot(worldNormal, directionToLight));
    const float slope = max(sqrt(1.0f - facing * facing), CSM_NORMAL_OFFSET_MIN_SLOPE);
    return worldNormal * (texelWorldSize * reachTexels * slope);
}

float ResolvePerspectiveShadowDepthBias(
    float viewDepth,
    float farPlane,
    float projectedDepthBias,
    float receiverNdotL)
{
    const float baseNdcBias = ResolveProjectedShadowDepthBias(projectedDepthBias);
    if (baseNdcBias <= 0.0f)
        return 0.0f;

    const float nearPlane = LOCAL_LIGHT_SHADOW_NEAR_PLANE;
    const float safeFarInput = isfinite(farPlane)
        ? farPlane
        : nearPlane + LOCAL_LIGHT_SHADOW_MIN_DEPTH_SPAN;
    const float safeFar = max(
        safeFarInput,
        nearPlane + LOCAL_LIGHT_SHADOW_MIN_DEPTH_SPAN);
    const float safeViewDepth = isfinite(viewDepth)
        ? abs(viewDepth)
        : nearPlane;
    const float safeDepth = clamp(safeViewDepth, nearPlane, safeFar);
    const float referenceDepth = clamp(
        LOCAL_LIGHT_SHADOW_BIAS_REFERENCE_DEPTH,
        nearPlane,
        safeFar);

    const float projectionScale =
        (nearPlane * safeFar) /
        max(safeFar - nearPlane, 0.000001f);
    const float referenceDerivative =
        projectionScale /
        max(referenceDepth * referenceDepth, 0.000001f);
    const float currentDerivative =
        projectionScale /
        max(safeDepth * safeDepth, 0.000001f);

    const float worldEquivalentBias =
        baseNdcBias /
        max(referenceDerivative, 0.000001f);

    const float safeNdotL = ResolveShadowReceiverAlignment(receiverNdotL);
    const float grazing = 1.0f - safeNdotL;
    const float slopeScale = min(
        1.0f + grazing * grazing * 8.0f,
        LOCAL_LIGHT_SHADOW_MAX_SLOPE_SCALE);

    const float distanceAdjustedBias =
        worldEquivalentBias * slopeScale * currentDerivative;

    return min(baseNdcBias, distanceAdjustedBias);
}

float ResolvePerspectiveShadowDepthBias(
    float viewDepth,
    float farPlane,
    float projectedDepthBias)
{
    return ResolvePerspectiveShadowDepthBias(
        viewDepth,
        farPlane,
        projectedDepthBias,
        1.0f);
}

#endif // SHADOW_DEPTH_BIAS_HLSLI
