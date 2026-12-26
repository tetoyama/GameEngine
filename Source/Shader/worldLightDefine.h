// =======================================================================
//
// worldLightDefine.h
//
// 場面全体の間接光 (画面の外の面からも光が届き、部屋の中では空の光が遮られる) の C++ / HLSL 共通契約。
// common.hlsl を先に include すること。
//
//   場面をカメラの周りの粗い升目 (2 段) に塗り、等間隔に置いた点から光線を飛ばして集めた光を
//   L1 の球面調和で持つ。点 1 つ = 4 テクセル: 赤・緑・青の跳ね返り光と、空の見える割合。
//   係数は (平均, 2 * 方向平均)。法線 n の拡散光 = x + dot(yzw, n)。
//   空の色は持たない (使う時に空の拡散光へ「見える割合」を掛ける) ので、開けた場所の見た目は変わらない。
//
//   b12 CbWorldLight
//   t28 WorldLightProbes   RGBA16F Texture3D
//   t29 / t30 WorldLightVoxels0 / 1   RGBA8 (rgb: 材質色の平方根、a: 面があれば 1)
//   s5  WorldLightSampler  Linear / Clamp
//
//   未 Bind (CB が 0) なら何もしない。
//
// =======================================================================
#ifndef WORLD_LIGHT_DEFINE_H
#define WORLD_LIGHT_DEFINE_H

#define WORLD_LIGHT_LEVELS          (2)
#define WORLD_LIGHT_VOXELS          (96)      // 1 段の升目の数 (各軸)
#define WORLD_LIGHT_BLOCK           (4)       // 空かどうかをまとめて覚える塊の大きさ (升目の数)
#define WORLD_LIGHT_PROBES_X        (32)
#define WORLD_LIGHT_PROBES_Y        (16)
#define WORLD_LIGHT_PROBES_Z        (32)
#define WORLD_LIGHT_RAYS            (64)
#define WORLD_LIGHT_GROUP           (4)       // Compute の 1 組は 4 x 1 x 4 点
#define WORLD_LIGHT_MAX_LIGHTS      (64)      // 影なしの灯りを数える上限

#define WorldLightSlot_ConstantBuffer   (12)
#define WorldLightSlot_Probes           (28)
#define WorldLightSlot_Voxels0          (29)
#define WorldLightSlot_Voxels1          (30)
#define WorldLightSlot_Sampler          (5)

#ifdef __cplusplus
using int4 = DirectX::XMINT4;
#endif

CBUFFER(CbWorldLight, 12)
{
    float WorldLightIntensity;       // 0 = 使わない
    uint WorldLightLevel;            // 作っている段 (塗る時と集める時)
    uint WorldLightCount;            // 影なしの灯りの数
    float WorldLightBlend;           // 集めた光を前の値に混ぜる割合
    float4 WorldLightVoxelOrigin[WORLD_LIGHT_LEVELS];   // xyz: 升目の最小の角、w: 升目の大きさ (m)
    int4 WorldLightProbeBase[WORLD_LIGHT_LEVELS];       // xyz: 最小の点の番号 (世界で通し)
    float4 WorldLightProbeSpacing;                      // x, y: 段ごとの点の間隔 (m)
    float4 WorldLightRotation;       // 光線の向きを回す四元数。回ごとに変え、平均して粒を消す
    int4 WorldLightTraceMin;         // xyz: この Dispatch で更新する最小の点
    int4 WorldLightTraceSize;        // xyz: 更新する点の数
};

#ifdef __cplusplus
static_assert(sizeof(CbWorldLight) % 16 == 0);
#endif

#endif // WORLD_LIGHT_DEFINE_H
