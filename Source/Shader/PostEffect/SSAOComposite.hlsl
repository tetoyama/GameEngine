#include "../common.hlsl"
#include "PostEffectFunc.hlsli"
#include "SSAOCommon.hlsli"

// ============================================================
// SSAO 合成パス
//
// ぼかし済み AO マスクをシーンカラーに乗算する。
// SSAO → Blur → SSAOComposite の最終段として使用する。
//
// t0 : シーンカラー (前パスの出力, 例: OutlineByShaderID の結果)
// t1 : ぼかし済み AO マスク (Blur パスの出力)
//
// Parameter.x : AO適用距離 (SSAOのParameter.wと同じ値。0 = 既定)
// 低解像度AOのBlurは遠方 (Sky) へ遮蔽を滲ませるため、適用距離外のPixelは
// 合成時に full-res の深度で判定してAO=1にする。
// ============================================================

// シーンカラー (t0)
Texture2D g_Texture   : register(t0);

// ぼかし済み AO マスク (t1)
Texture2D g_AOTexture : register(t1);

void main(in PS_IN In, out float4 outDiffuse : SV_Target)
{
    float2 uv = In.TexCoord;

    float4 sceneColor = g_Texture.Sample(g_SamplerState, uv);
    float  ao         = g_AOTexture.Sample(g_SamplerState, uv).r;

    float maxDistance = SSAOResolveMaxDistance(Parameter.x);
    float depth       = GetDepth(uv);
    float viewZ       = mul(float4(GetWorldPosition(uv), 1.0f), View).z;
    ao = SSAOIsBeyondRange(depth, viewZ, maxDistance)
        ? 1.0f
        : lerp(1.0f, ao, SSAODistanceWeight(viewZ, maxDistance));

    outDiffuse = float4(sceneColor.rgb * ao, sceneColor.a);
}
