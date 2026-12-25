// 草 1 本ずつを、頂点バッファ無しで描く。GrassFeature.cpp / GrassScatter.h と同じ並び。
#ifndef GRASS_HLSLI
#define GRASS_HLSLI

#define GRASS_MAX_PUSHERS (8)

cbuffer CbGrass : register(b8)
{
    float4x4 GrassViewProjection;
    float4 GrassCamera;     // xyz: カメラの位置, w: 描く距離
    float4 GrassWind;       // xy: 吹く向き (x, z), z: 強さ, w: 時刻 (秒)
    float4 GrassShape;      // x: 高さ, y: 高さのゆらぎ, z: 幅, w: 場所によるむら
    float4 GrassRootColor;
    float4 GrassTipColor;
    float4 GrassGroundColor;  // w: 0 = 不明, 1 = 色だけ, 2 = 画像の平均も掛ける
    float4 GrassLod;        // x: ここまでは全部描く距離, y: 節の数, z: 1 m 先の 1 画素の幅 (m), w: 減らし方
    uint4 GrassObject;      // Scene, Object, Shader, MaterialFlags
    uint4 GrassCounts;      // x: 倒す物の数
    float4 GrassPushers[GRASS_MAX_PUSHERS];   // xyz: 位置, w: 半径
};

struct GrassBlade
{
    float3 position;
    uint shape;
    uint look;
};

struct GrassVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL0;
    float3 color : COLOR0;
    float height : TEXCOORD1;   // 0 = 根元, 1 = 先
};

#endif
