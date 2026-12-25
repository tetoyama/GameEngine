// =======================================================================
//
// SurfaceMaps.hlsli
//
// 法線 / 粗さ / 金属 / AO / 発光のマップを材質の値へ適用する。GBuffer と Forward の材質 Shader が共有する。
//   t1 法線 (または高さ)  t2 粗さ (G)  t3 金属 (B)  t4 AO (R)  t5 ORM (R = AO, G = 粗さ, B = 金属)  t6 発光
//   粗さ・金属は「材質の値 × マップ」(glTF と同じ)。法線マップは +Y が画像の上 (OpenGL / glTF 形式)。
//   重ね貼り (t9 - t18, CbSurface) は MATERIAL_FLAG_USE_SURFACE_LAYERS の描画だけが読む。
//   チャンネルの割り当ては、1 枚にまとめた ORM でも、白黒の個別マップでも同じ結果になる。
//
// =======================================================================
#ifndef SURFACE_MAPS_HLSLI
#define SURFACE_MAPS_HLSLI

#ifndef COMMON_HLSL
#include "../common.hlsl"
#endif

Texture2D SurfaceNormalMap : register(t1);
Texture2D SurfaceRoughnessMap : register(t2);
Texture2D SurfaceMetallicMap : register(t3);
Texture2D SurfaceOcclusionMap : register(t4);
Texture2D SurfaceOrmMap : register(t5);
Texture2D SurfaceEmissiveMap : register(t6);

Texture2D SurfaceLayerColor[SURFACE_LAYER_MAX] : register(t9);
Texture2D SurfaceLayerNormal[SURFACE_LAYER_MAX] : register(t12);
Texture2D SurfaceLayerOrm[SURFACE_LAYER_MAX] : register(t15);
Texture2D SurfaceLayerMask : register(t18);

#define SURFACE_MAP_FLAGS (MATERIAL_FLAG_USE_SURFACE_LAYERS | MATERIAL_FLAG_USE_NORMAL_TEXTURE | MATERIAL_FLAG_USE_BUMP_TEXTURE | \
    MATERIAL_FLAG_USE_ROUGHNESS_TEXTURE | MATERIAL_FLAG_USE_METALLIC_TEXTURE | MATERIAL_FLAG_USE_ORM_TEXTURE | \
    MATERIAL_FLAG_USE_AO_TEXTURE | MATERIAL_FLAG_USE_EMISSIVE_TEXTURE)

// 頂点の接線に頼らず、位置と UV の微分から接空間を作る (接線の無いモデル・UV の反転・非一様スケールでも正しい)。
// T = 画像の右、B = 画像の上。UV が無ければ false。
bool SurfaceTangentFrame(float3 N, float3 worldPos, float2 uv, out float3 tangent, out float3 bitangent)
{
    float3 dp1 = ddx(worldPos);
    float3 dp2 = ddy(worldPos);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float scale = max(dot(T, T), dot(B, B));
    tangent = 0.0f;
    bitangent = 0.0f;
    if (scale <= 1.0e-20f)
        return false;
    float invScale = rsqrt(scale);
    // 画面の微分は手系に依存する。N との向きで符号を合わせる。
    float handed = dot(cross(dp1, dp2), N) < 0.0f ? -1.0f : 1.0f;
    // DirectX の V は下向きなので、+Y (画像の上) は -B。
    tangent = T * (invScale * handed);
    bitangent = -B * (invScale * handed);
    return true;
}

float3 SurfacePerturbNormal(float3 N, float3 worldPos, float2 uv, float3 tangentNormal)
{
    float3 T, B;
    if (!SurfaceTangentFrame(N, worldPos, uv, T, B))
        return N;
    return normalize(T * tangentNormal.x + B * tangentNormal.y + N * tangentNormal.z);
}

// 重ね貼り。下から順に、色・凹凸・粗さ・金属・AO・発光へ混ぜる。
// orm = (AO, 粗さ, 金属) の、材質の値を掛け終えたもの。
void ApplySurfaceLayers(
    SamplerState surfaceSampler,
    float2 uv,
    float2 gx,
    float2 gy,
    float3 worldNormal,
    inout float3 baseColor,
    inout float3 tangentNormal,
    inout float3 orm,
    inout float3 emissive)
{
    // 下地の繰り返しを外し、モデルの元の UV へ戻す。
    float2 span = UVEnd - UVStart;
    span = float2(abs(span.x) < 1.0e-6f ? 1.0f : span.x, abs(span.y) < 1.0e-6f ? 1.0f : span.y);
    float2 modelUv = (uv - UVStart) / span;
    float2 mgx = gx / span;
    float2 mgy = gy / span;
    float4 mask = SurfaceLayerMask.SampleGrad(surfaceSampler, modelUv, mgx, mgy);

    [unroll]
    for (uint i = 0; i < SURFACE_LAYER_MAX; ++i)
    {
        [branch]
        if (i < SurfaceLayerCount)
        {
            float2 tiling = SurfaceLayerUV[i].xy;
            float2 layerUv = modelUv * tiling + SurfaceLayerUV[i].zw;
            float2 lgx = mgx * tiling;
            float2 lgy = mgy * tiling;
            float4 color = SurfaceLayerColor[i].SampleGrad(surfaceSampler, layerUv, lgx, lgy);
            uint4 mode = SurfaceLayerMode[i];

            float weight = 1.0f;
            if (mode.y == SURFACE_LAYER_MASK_TEXTURE)
                weight = mode.w == 0 ? mask.r : mode.w == 1 ? mask.g : mask.b;
            else if (mode.y == SURFACE_LAYER_MASK_UP_FACING)
                weight = smoothstep(SurfaceLayerShape[i].y - 0.15f, SurfaceLayerShape[i].y + 0.15f, worldNormal.y);
            // 0 と 1 はそのままで、途中の所だけ画像の明るい所から先に出す。
            float breakup = SurfaceLayerShape[i].x;
            float bright = dot(color.rgb, float3(0.299f, 0.587f, 0.114f));
            weight = saturate(weight * (1.0f + breakup) - breakup * (1.0f - bright));
            weight = saturate(weight * color.a * SurfaceLayerTint[i].w);

            float3 layer = color.rgb * SurfaceLayerTint[i].rgb;
            float3 normal = float3(0.0f, 0.0f, 1.0f);
            if ((mode.z & SURFACE_LAYER_HAS_NORMAL) != 0)
            {
                float2 xy = SurfaceLayerNormal[i].SampleGrad(surfaceSampler, layerUv, lgx, lgy).xy * 2.0f - 1.0f;
                normal = float3(xy, sqrt(saturate(1.0f - dot(xy, xy))));
            }
            if (mode.x == SURFACE_LAYER_BLEND_MIX)
            {
                baseColor = lerp(baseColor, layer, weight);
                emissive *= 1.0f - weight;
                tangentNormal = lerp(tangentNormal, normal, weight);
                if ((mode.z & SURFACE_LAYER_HAS_ORM) != 0)
                    orm = lerp(orm, SurfaceLayerOrm[i].SampleGrad(surfaceSampler, layerUv, lgx, lgy).rgb, weight);
            }
            else
            {
                if (mode.x == SURFACE_LAYER_BLEND_MULTIPLY)
                    baseColor *= lerp(1.0f, layer, weight);
                else if (mode.x == SURFACE_LAYER_BLEND_ADD)
                    baseColor = saturate(baseColor + layer * weight);
                else
                    baseColor = saturate(baseColor * lerp(1.0f, layer * 2.0f, weight));
                tangentNormal.xy += normal.xy * weight;   // 下地の凹凸に、細かい凹凸を足す
            }
        }
    }
}

void ApplySurfaceMaps(
    SamplerState surfaceSampler,
    float2 uv,
    float3 worldPos,
    uint flags,
    inout float3 baseColor,
    inout float3 N,
    inout float metallic,
    inout float roughness,
    inout float ao,
    inout float3 emissive)
{
    // 微分とミップの選択は分岐の外で決める (分岐の中の ddx は未定義)。
    if ((flags & SURFACE_MAP_FLAGS) == 0)
        return;
    float2 gx = ddx(uv);
    float2 gy = ddy(uv);
    float3 tangentNormal = float3(0.0f, 0.0f, 1.0f);
    [branch]
    if ((flags & MATERIAL_FLAG_USE_NORMAL_TEXTURE) != 0)
    {
        // 2 チャンネルの圧縮形式 (BC5) でも読めるよう Z は作り直す。
        float2 xy = SurfaceNormalMap.SampleGrad(surfaceSampler, uv, gx, gy).xy * 2.0f - 1.0f;
        tangentNormal = float3(xy, sqrt(saturate(1.0f - dot(xy, xy))));
    }
    else if ((flags & MATERIAL_FLAG_USE_BUMP_TEXTURE) != 0)
    {
        uint w, h;
        SurfaceNormalMap.GetDimensions(w, h);
        float2 texel = 1.0f / float2(max(w, 1u), max(h, 1u));
        float left = SurfaceNormalMap.SampleGrad(surfaceSampler, uv - float2(texel.x, 0), gx, gy).r;
        float right = SurfaceNormalMap.SampleGrad(surfaceSampler, uv + float2(texel.x, 0), gx, gy).r;
        float top = SurfaceNormalMap.SampleGrad(surfaceSampler, uv - float2(0, texel.y), gx, gy).r;
        float bottom = SurfaceNormalMap.SampleGrad(surfaceSampler, uv + float2(0, texel.y), gx, gy).r;
        tangentNormal = normalize(float3((left - right) * 2.0f, (bottom - top) * 2.0f, 1.0f));
    }
    [branch]
    if ((flags & MATERIAL_FLAG_USE_ORM_TEXTURE) != 0)
    {
        float3 orm = SurfaceOrmMap.SampleGrad(surfaceSampler, uv, gx, gy).rgb;
        ao = (ao > 0.0f ? ao : 1.0f) * max(orm.r, 1.0f / 255.0f);
        roughness *= orm.g;
        metallic *= orm.b;
    }
    [branch]
    if ((flags & MATERIAL_FLAG_USE_ROUGHNESS_TEXTURE) != 0)
        roughness *= SurfaceRoughnessMap.SampleGrad(surfaceSampler, uv, gx, gy).g;
    [branch]
    if ((flags & MATERIAL_FLAG_USE_METALLIC_TEXTURE) != 0)
        metallic *= SurfaceMetallicMap.SampleGrad(surfaceSampler, uv, gx, gy).b;
    [branch]
    if ((flags & MATERIAL_FLAG_USE_AO_TEXTURE) != 0)
        ao = (ao > 0.0f ? ao : 1.0f) * max(SurfaceOcclusionMap.SampleGrad(surfaceSampler, uv, gx, gy).r, 1.0f / 255.0f);
    [branch]
    if ((flags & MATERIAL_FLAG_USE_EMISSIVE_TEXTURE) != 0)
        emissive *= SurfaceEmissiveMap.SampleGrad(surfaceSampler, uv, gx, gy).rgb;

    [branch]
    if ((flags & MATERIAL_FLAG_USE_SURFACE_LAYERS) != 0)
    {
        tangentNormal.xy *= SurfaceNormalStrength;
        float3 orm = float3(ao > 0.0f ? ao : 1.0f, roughness, metallic);
        ApplySurfaceLayers(surfaceSampler, uv, gx, gy, N, baseColor, tangentNormal, orm, emissive);
        ao = max(orm.r, 1.0f / 255.0f);
        roughness = orm.g;
        metallic = orm.b;
    }
    N = SurfacePerturbNormal(N, worldPos, uv, tangentNormal);
}

#endif // SURFACE_MAPS_HLSLI
