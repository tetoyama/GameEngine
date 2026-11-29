// ==========================================
// TemporalCommon.h
// Motion Vector / TAA 用の共有定義 (C++ と HLSL の両方から include する)
//
// Velocity の規約:
//   velocity = uvCurrent - uvPrevious (UV空間, +x右 / +y下)。
//   どちらもジッターなしの View-Projection で求める。
//   前FrameのUV = uv - velocity。
// ==========================================
#ifndef TEMPORAL_COMMON_H
#define TEMPORAL_COMMON_H

#include "../common.hlsl"

// b6: Temporal (Velocity / TAA) 専用。他の共通cbuffer (b0-b3) とは独立して更新する。
CBUFFER(CbTemporal, 6)
{
    float4x4 TemporalCurViewProj;          // 今Frame View * Projection (ジッターなし)
    float4x4 TemporalPrevViewProj;         // 前Frame View * Projection (ジッターなし)
    // 今Frameのジッター付きNDC+深度 → 前Frame (ジッターなし) Clip。CPUが倍精度で合成する。
    // GPU側で逆行列→再投影を2段に分けると遠景で桁落ちし、ドライバの最適化差で丸めが揺れるため1回の乗算にする。
    float4x4 TemporalReprojectPoint;
    // 背景 (depth=1) 用。ワールド点からカメラ位置を引いた方向として再投影する (平行移動を無視)。
    float4x4 TemporalReprojectDirection;
    float4x4 TemporalPrevWorld;            // Object Velocity 描画中の前Frame World行列
    float4 TemporalCameraPosition;         // xyz: 今Frameのカメラ位置
    float4 TemporalScreen;                 // xy: 解像度, zw: 1 / 解像度
    float4 TemporalJitter;                 // xy: ジッター (UV), zw: ジッター (Pixel, +y下)
    float4 TemporalParams;                 // x: Feedback最大, y: Sharpness, z: 履歴有効(1/0), w: Feedback最小
};

#ifdef __cplusplus
static_assert(sizeof(CbTemporal) % 16 == 0);
#else

struct VELOCITY_VS_OUT
{
    float4 Position : SV_POSITION;
    float4 CurClip : TEXCOORD0;
    float4 PrevClip : TEXCOORD1;
};

float2 TemporalClipToUV(float4 clip)
{
    precise const float w = abs(clip.w) > 1e-6f ? clip.w : 1e-6f;
    precise const float2 ndc = clip.xy / w;
    precise const float2 uv = ndc * float2(0.5f, -0.5f) + 0.5f;
    return uv;
}

#endif // __cplusplus

#endif // TEMPORAL_COMMON_H
