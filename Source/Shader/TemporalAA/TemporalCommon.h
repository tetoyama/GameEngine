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
    float4x4 TemporalInvJitteredViewProj;  // 今Frame (View * ジッター付きProjection) の逆行列。深度からの復元用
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
    const float w = abs(clip.w) > 1e-6f ? clip.w : 1e-6f;
    const float2 ndc = clip.xy / w;
    return ndc * float2(0.5f, -0.5f) + 0.5f;
}

#endif // __cplusplus

#endif // TEMPORAL_COMMON_H
