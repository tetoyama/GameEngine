// デカールの箱。x, y, z とも -0.5..0.5。局所の -Y へ投影し、画像の上が +Z を向く。
#ifndef DECAL_HLSLI
#define DECAL_HLSLI

cbuffer CbDecal : register(b8)
{
    float4x4 DecalWorld;
    float4x4 DecalInverseWorld;
    float4x4 DecalViewProjection;
    float4x4 DecalInverseViewProjection;
    float4 DecalColor;      // a = 不透明度
    float4 DecalSurface;    // x: 金属, y: 粗さ, z: 下の面を置き換える強さ, w: 法線マップの強さ (0 = 無し)
    float4 DecalShape;      // xy: 繰り返しの数, z: 貼る面の向きの限界 (cos), w: 1 = 画像あり
    float4 DecalAxisX;      // 箱の軸 (World、長さ 1)
    float4 DecalAxisY;
    float4 DecalAxisZ;
    float4 DecalCamera;     // xyz: カメラの位置
    float4 DecalScreen;     // xy: 1 / 画面の大きさ, zw: 画面の大きさ
};

#endif
