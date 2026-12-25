// =======================================================================
//
// sceneLookDefine.h
//
// Scene Look (リニア HDR ライティング / 空と環境光 / 霧 / AO / 露出とトーンマップ) の C++ / HLSL 共通契約。
// common.hlsl を先に include すること (CBUFFER マクロと float 型)。
//
//   b7  CbSceneLook        View ごとに更新
//   t25 SkyIrradiance      Equirect、余弦畳み込み済み (アルベド 1 の拡散面の放射輝度)
//   t26 AmbientOcclusion   Deferred Lighting のみ (R: 画面空間 AO、G: 太陽の接触影)
//   t27 SkySpecular        Equirect + mip (Roughness = mip / (mip 数 - 1) の GGX Prefilter)
//
//   色の契約: 材質色・テクスチャ・ライト色は sRGB の見た目の値 (Editor の色選択と同じ) で保存する。
//   SCENE_LOOK_FLAG_LINEAR が立つ間、Shader は材質色をリニアへ戻して計算し、SceneColor はリニア HDR になる。
//   ライト色は強さ (リニアの倍率) としてそのまま使う。
//   未 Bind (CB が 0) なら全 Flag が 0 で、Scene Look 導入前の描画と同じ。
//
// =======================================================================
#ifndef SCENE_LOOK_DEFINE_H
#define SCENE_LOOK_DEFINE_H

#define SCENE_LOOK_FLAG_LINEAR          (1u << 0)   // SceneColor はリニア HDR
#define SCENE_LOOK_FLAG_ENVIRONMENT     (1u << 1)   // t25 / t27 が有効
#define SCENE_LOOK_FLAG_AO              (1u << 2)   // t26 が有効
#define SCENE_LOOK_FLAG_FOG             (1u << 3)
#define SCENE_LOOK_FLAG_FOG_SKY_COLOR   (1u << 4)   // 霧の色を空から取る
#define SCENE_LOOK_FLAG_SKY             (1u << 5)   // 背景に空を描く
#define SCENE_LOOK_FLAG_SKY_PROCEDURAL  (1u << 6)   // 大気の計算で描く空 (0 = テクスチャ)
#define SCENE_LOOK_FLAG_SKY_LINEAR      (1u << 8)   // 空のテクスチャがリニア (.hdr)
#define SCENE_LOOK_FLAG_DISPLAY_INPUT   (1u << 7)   // Camera PostEffect の入力はトーンマップ済み
#define SCENE_LOOK_FLAG_FOG_LIGHT       (1u << 9)   // SkyFogPS の t2 (霧に差す光) が有効

#define SCENE_LOOK_FLAG_CONTACT         (1u << 10)  // t26 の G (太陽の接触影) が有効

#define SCENE_LOOK_TONEMAP_FILMIC       (0)
#define SCENE_LOOK_TONEMAP_ACES         (1)
#define SCENE_LOOK_TONEMAP_NEUTRAL      (2)
#define SCENE_LOOK_TONEMAP_NONE         (3)

#define SceneLookSlot_Irradiance        (25)
#define SceneLookSlot_AmbientOcclusion  (26)
#define SceneLookSlot_Specular          (27)
#define SceneLookSlot_ConstantBuffer    (7)

CBUFFER(CbSceneLook, 7)
{
    uint SceneLookFlags;
    float SceneLookSpecularMips;     // t27 の mip 数
    float SceneLookAmbient;          // 空の拡散光の倍率
    float SceneLookReflection;       // 空の映り込みの倍率

    float4 SceneLookFogColor;        // rgb: リニア色、a: 最大の濃さ
    float4 SceneLookFogParams;       // x: 密度 (1/m)、y: 高さ減衰 (1/m)、z: 開始距離 (m)、w: 基準の高さ (m)
    float4 SceneLookSunDirection;    // xyz: 太陽へ向かう方向、w: 太陽の円盤の明るさ
    float4 SceneLookSunColor;        // rgb: 太陽光の色 (強さ込み)、a: 円盤の cos 角
    float4 SceneLookSkyTint;         // rgb: 空の色の倍率、a: 空の明るさ
    float4 SceneLookGroundColor;     // rgb: 地平線より下のリニア色、a: 雲の量 (0..1)
    float4 SceneLookSkyParams;       // x: 空テクスチャの水平回転 (rad)、y: 雲の流れ (秒)、z: かすみ (0..1)、w: 雲の濃さ

    float4x4 SceneLookInvViewProj;   // Clip → World - Camera
    float4 SceneLookScreen;          // xy: 解像度、zw: 1 / 解像度
    float4 SceneLookProjection;      // x: P[0][0]、y: P[1][1]、z: P[2][2]、w: P[3][2]
    float4 SceneLookProjectionOffset;// xy: P[2][0], P[2][1] (Jitter)、z: 1 = 平行投影、w: Frame 番号

    float4 SceneLookAO;              // x: 半径 (m)、y: 強さ、z: 最大距離 (m)、w: 未使用
    float4 SceneLookBloom;           // x: 強さ、y: しきい値、z: 広がり (0..1)、w: 今の段が最初なら 1
    float4 SceneLookGrade;           // x: 露出の倍率、y: コントラスト、z: 彩度、w: 色温度 (-1..1)
    float4 SceneLookFinish;          // x: 周辺減光、y: 粒子、z: Tone Map、w: 輪郭の締め
    float4 SceneLookBloomTexel;      // xy: 入力の 1 / 解像度、zw: 出力の 1 / 解像度
    float4 SceneLookIndirect;        // 間接光 x: 半径 (m)、y: 強さ、z: 平均の間隔。AO の Pass では z: 接触影の長さ (m)、w: 接触影の濃さ
    float4 SceneLookFogLight;        // x: 太陽の光の強さ、y: 点光源の強さ、z: 前方への偏り (g)、w: 計算する距離 (m)
};

#ifdef __cplusplus
static_assert(sizeof(CbSceneLook) % 16 == 0);
#endif

#endif // SCENE_LOOK_DEFINE_H
