#include "common.hlsl"
#include "commonDefine.h"

struct GBUFFER_OUT
{
    float4 OutAlbedo : SV_Target0; // RGB: Albedo, A: Alpha
    float4 OutNormal : SV_Target1; // XYZ: World Normal, W: unused
    float4 OutPosition : SV_Target2; // XYZ: World Position, W: LinearDepth or 1
    float4 OutMaterial : SV_Target3; // x: Roughness, y: Metallic, z: AO, w: Flags
    float4 OutEmissive : SV_Target4; // RGB: Emissive (HDR), A: Intensity

    uint4 OutParam : SV_Target5; // SceneID / ObjectID / ShaderID / Flags
};

Texture2D DiffuseTexture : register(t0);
Texture2D NormalMap : register(t1);
SamplerState LinearSampler : register(s0);

// ISSUE-064: LOD Cross-fade。4x4 Bayer の Dither 値 n で、上位 Level は n < q、
// 下位 Level は n >= q の Pixel だけ残す (同じ Pixel 座標で補集合 = 穴も重なりも出ない)。
static const float LodBayer4x4[16] =
{
     0.0f / 16.0f,  8.0f / 16.0f,  2.0f / 16.0f, 10.0f / 16.0f,
    12.0f / 16.0f,  4.0f / 16.0f, 14.0f / 16.0f,  6.0f / 16.0f,
     3.0f / 16.0f, 11.0f / 16.0f,  1.0f / 16.0f,  9.0f / 16.0f,
    15.0f / 16.0f,  7.0f / 16.0f, 13.0f / 16.0f,  5.0f / 16.0f
};

void ApplyLodFadeDither(float4 svPosition)
{
    if (LodFade == 0)
    {
        return;
    }
    uint2 pixel = uint2(svPosition.xy) & 3;
    float n = LodBayer4x4[pixel.y * 4 + pixel.x] + 0.5f / 16.0f;
    float q = (float)(LodFade & 0xff) / 255.0f;
    bool keep = (LodFade & 0x100) != 0 ? (n < q) : (n >= q);
    if (!keep)
    {
        discard;
    }
}

GBUFFER_OUT main(PS_IN In)
{
    GBUFFER_OUT Out;

    ApplyLodFadeDither(In.Position);

    // -----------------------------
    // Albedo
    // -----------------------------
    float4 baseColor = Material.BaseColor;

    // Diffuse Texture を使うか
    if ((Material.MaterialFlags & MATERIAL_FLAG_USE_DIFFUSE_TEXTURE) != 0)
    {
        baseColor *= DiffuseTexture.Sample(LinearSampler, In.TexCoord);
    }

    if (baseColor.a < ALPHA_CLIP_THRESHOLD)
    {
        discard;
    }

    Out.OutAlbedo = baseColor;

    // -----------------------------
    // Normal (World Space)
    // -----------------------------
    float3 N = normalize(In.Normal.xyz);
    // Normal Texture を使うか (TODO: 法線マッピング未実装 — タンジェント空間変換が必要)
    // if ((Material.MaterialFlags & MATERIAL_FLAG_USE_NORMAL_TEXTURE) != 0)
    // {
    //     N = normalize(N + NormalMap.Sample(LinearSampler, In.TexCoord).xyz * 2 - 1);
    // }
    // World Normal [-1,1] → [0,1] encode
    Out.OutNormal = float4(N * 0.5f + 0.5f, 1.0f);

    // -----------------------------
    // Position (World Space)
    // -----------------------------
    Out.OutPosition.xyz = In.WorldPosition.xyz;
    Out.OutPosition.w = 1.0f;

    // -----------------------------
    // Material Parameters
    // -----------------------------
    Out.OutMaterial = float4(
        Material.Metallic,
        Material.Roughness,
        Material.AO,
        0
    );

    // -----------------------------
    // Emissive
    // -----------------------------
    // Emissive は HDR で保持する
    // Material.EmissiveColor は RGB、Material.EmissiveIntensity はスカラー
    Out.OutEmissive = float4(
        Material.EmissiveColor,
        Material.EmissiveIntensity
    );

    // -----------------------------
    // Param (UINT4)
    // -----------------------------
    Out.OutParam = MakeGBufferParameter(
        SceneID,
        ObjectID,
        ShaderID,
        Material.MaterialFlags
    );

    return Out;
}
