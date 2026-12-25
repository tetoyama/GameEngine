// =======================================================================
// 自作ノードの書き方。1 ファイル = 1 ノード = 1 Shader。
//
//   #include "../PostGraph/PostNode.hlsli"
//
//   NODE_VARIABLES            // ノードの欄になる変数。= の値が既定値。無ければ書かなくてよい
//   {
//       float  Amount = 0.5f;
//       float3 EdgeColor = float3(1, 0, 0);   // 名前が Color で終わると色の欄
//   };
//
//   float3 PixelNode(float3 Scene, float3 Normal, float2 uv)
//   {
//       return ...;
//   }
//   PIXEL_NODE_2(Scene, Normal)   // 入力ピンの名前。上から t0, t1 ...
//
// この形のノードは自分の画素だけを使うと分かるので、前後のノードと 1 回の描画にまとめられる。
// Depth の値は .x、GBuffer の値は PostEffectFunc.hlsli の説明どおり (Normal は 0..1)。
// 周りの画素を読むなら、Texture2D と main を自分で書く (その場合は 1 回の描画のまま)。
// =======================================================================
#ifndef POST_NODE_HLSLI
#define POST_NODE_HLSLI

#include "../common.hlsl"
#include "PostMath.hlsli"

#ifdef POST_FUSED

// まとめた Shader の中。入力は前のノードの計算結果で、テクスチャは読まない。
#define NODE_VARIABLES cbuffer NodeVariables : register(NODE_SLOT)
#define PIXEL_NODE_1(a)
#define PIXEL_NODE_2(a, b)
#define PIXEL_NODE_3(a, b, c)
#define PIXEL_NODE_4(a, b, c, d)

#else

#define NODE_VARIABLES cbuffer NodeVariables : register(b10)

// この名前の Sampler が「まとめられるノード」の印になる (pixelShaderReflection.cpp)。
SamplerState PixelNodeSampler : register(s0);

#define PIXEL_NODE_READ(name) name.Sample(PixelNodeSampler, In.TexCoord).rgb
#define PIXEL_NODE_1(a) \
    Texture2D a : register(t0); \
    float4 main(PS_IN In) : SV_Target { return float4(PixelNode(PIXEL_NODE_READ(a), In.TexCoord), 1.0f); }
#define PIXEL_NODE_2(a, b) \
    Texture2D a : register(t0); Texture2D b : register(t1); \
    float4 main(PS_IN In) : SV_Target { return float4(PixelNode(PIXEL_NODE_READ(a), PIXEL_NODE_READ(b), In.TexCoord), 1.0f); }
#define PIXEL_NODE_3(a, b, c) \
    Texture2D a : register(t0); Texture2D b : register(t1); Texture2D c : register(t2); \
    float4 main(PS_IN In) : SV_Target { return float4(PixelNode(PIXEL_NODE_READ(a), PIXEL_NODE_READ(b), PIXEL_NODE_READ(c), In.TexCoord), 1.0f); }
#define PIXEL_NODE_4(a, b, c, d) \
    Texture2D a : register(t0); Texture2D b : register(t1); Texture2D c : register(t2); Texture2D d : register(t3); \
    float4 main(PS_IN In) : SV_Target { return float4(PixelNode(PIXEL_NODE_READ(a), PIXEL_NODE_READ(b), PIXEL_NODE_READ(c), PIXEL_NODE_READ(d), In.TexCoord), 1.0f); }

#endif
#endif
