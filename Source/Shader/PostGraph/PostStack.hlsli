// =======================================================================
// ノードを順に掛ける土台。
//
//   ・グラフから作る Shader (PostGraphShaderSource.h) は RunNode を定数の番号で並べる。
//     コンパイラが番号で選ぶ所と積む所をすべて消し、使うノードの計算だけが残る。
//   ・PostStackPS.hlsl は同じ RunNode を実行時の番号で回す。作った Shader ができるまでの代わり。
// =======================================================================
#ifndef POST_STACK_HLSLI
#define POST_STACK_HLSLI

#include "PostCommon.hlsli"
#include "Nodes/Depth.hlsli"
#include "Nodes/GBuffer.hlsli"
#include "Nodes/Color.hlsli"
#include "Nodes/Gradient.hlsli"
#include "Nodes/Noise.hlsli"
#include "Nodes/Image.hlsli"
#include "Nodes/Exposure.hlsli"
#include "Nodes/ColorAdjust.hlsli"
#include "Nodes/LiftGammaGain.hlsli"
#include "Nodes/ColorFilter.hlsli"
#include "Nodes/ToneMap.hlsli"
#include "Nodes/Invert.hlsli"
#include "Nodes/Posterize.hlsli"
#include "Nodes/GradientMap.hlsli"
#include "Nodes/Threshold.hlsli"
#include "Nodes/Lut.hlsli"
#include "Nodes/Vignette.hlsli"
#include "Nodes/FilmGrain.hlsli"
#include "Nodes/Outline.hlsli"
#include "Nodes/Scanlines.hlsli"
#include "Nodes/Dither.hlsli"
#include "Nodes/Fog.hlsli"
#include "Nodes/Blend.hlsli"
#include "Nodes/DepthOfField.hlsli"

struct PostStack
{
    float4 top;                      // 一番上の色
    float4 below0, below1, below2, below3;   // 配列にすると、番号を実行時に決める時に書き込めない
    int depth;
};

PostStack BeginStack()
{
    PostStack stack;
    stack.top = 0.0f;
    stack.below0 = stack.below1 = stack.below2 = stack.below3 = 0.0f;
    stack.depth = 0;
    return stack;
}

void Push(inout PostStack stack, float4 color)
{
    if (stack.depth <= 0) stack.below0 = stack.top;
    else if (stack.depth == 1) stack.below1 = stack.top;
    else if (stack.depth == 2) stack.below2 = stack.top;
    else stack.below3 = stack.top;
    ++stack.depth;
    stack.top = color;
}

// 1 つ下の色を取り出す。
float4 Pop(inout PostStack stack)
{
    --stack.depth;
    return stack.depth <= 0 ? stack.below0 : stack.depth == 1 ? stack.below1 : stack.depth == 2 ? stack.below2 : stack.below3;
}

void RunNode(inout PostStack stack, PostOp op, int code, int slot, int work, int convert, float2 uv, float2 pixel)
{
    float4 cur = stack.top;
    if (code >= 20 && work == POST_WORK_FROM_DISPLAY)
        cur.rgb = SRGBToLinear(cur.rgb);

    [branch] switch (code)
    {
    case POST_OP_LOAD: cur = LoadInput(slot, uv); break;
    case POST_OP_SRC_DEPTH: cur = float4(NodeDepth(op, uv), 1.0f); break;
    case POST_OP_SRC_NORMAL: cur = float4(NodeGBuffer(1, uv), 1.0f); break;
    case POST_OP_SRC_ALBEDO: cur = float4(NodeGBuffer(0, uv), 1.0f); break;
    case POST_OP_SRC_GBUFFER: cur = float4(NodeGBuffer(slot, uv), 1.0f); break;
    case POST_OP_SRC_COLOR: cur = float4(NodeColor(op), 1.0f); break;
    case POST_OP_SRC_GRADIENT: cur = float4(NodeGradient(op, uv), 1.0f); break;
    case POST_OP_SRC_NOISE: cur = float4(NodeNoise(op, uv), 1.0f); break;
    case POST_OP_SRC_IMAGE: cur = NodeImage(op, slot, uv); break;

    case POST_OP_EXPOSURE: cur.rgb = NodeExposure(cur.rgb, op); break;
    case POST_OP_COLOR_ADJUST: cur.rgb = NodeColorAdjust(cur.rgb, op); break;
    case POST_OP_LIFT_GAMMA_GAIN: cur.rgb = NodeLiftGammaGain(cur.rgb, op); break;
    case POST_OP_COLOR_FILTER: cur.rgb = NodeColorFilter(cur.rgb, op); break;
    case POST_OP_TONE_MAP: cur.rgb = NodeToneMap(cur.rgb, op, pixel); break;
    case POST_OP_INVERT: cur.rgb = NodeInvert(cur.rgb, op); break;
    case POST_OP_POSTERIZE: cur.rgb = NodePosterize(cur.rgb, op); break;
    case POST_OP_GRADIENT_MAP: cur.rgb = NodeGradientMap(cur.rgb, op); break;
    case POST_OP_THRESHOLD: cur.rgb = NodeThreshold(cur.rgb, op); break;
    case POST_OP_LUT: cur.rgb = NodeLut(cur.rgb, op, slot); break;
    case POST_OP_VIGNETTE: cur.rgb = NodeVignette(cur.rgb, op, uv); break;
    case POST_OP_FILM_GRAIN: cur.rgb = NodeFilmGrain(cur.rgb, op, pixel); break;
    case POST_OP_OUTLINE: cur.rgb = NodeOutline(cur.rgb, op, uv); break;
    case POST_OP_SCANLINES: cur.rgb = NodeScanlines(cur.rgb, op, uv); break;
    case POST_OP_DITHER: cur.rgb = NodeDither(cur.rgb, op, pixel); break;
    case POST_OP_FOG: cur.rgb = NodeFog(cur.rgb, op, uv); break;

    case POST_OP_BLEND:
    {
        float mask = 1.0f;
        if (slot > 0)
        {
            mask = saturate(dot(cur.rgb, kLuma));
            cur = Pop(stack);
        }
        cur = NodeBlend(Pop(stack), cur, mask, op, convert);
        break;
    }
    case POST_OP_BLOOM_ADD:
    {
        float4 a = Pop(stack);
        cur = float4(a.rgb + cur.rgb * op.A.x, a.a);
        break;
    }
    case POST_OP_DOF_MIX: cur = NodeDepthOfField(Pop(stack), cur, op, uv); break;
    case POST_OP_SCALE_BY:
    {
        float4 a = Pop(stack);
        cur = float4(a.rgb * cur.r, a.a);
        break;
    }
    default: break;
    }

    if (code >= 20 && work == POST_WORK_FROM_DISPLAY)
        cur.rgb = LinearToSRGB(cur.rgb);
    if (code < 20) Push(stack, cur);
    else stack.top = cur;
}

float4 EndStack(PostStack stack)
{
    float3 color = stack.top.rgb;
    if (PostInfo.z > 0.5f)   // Preview
        color = LinearToSRGB(saturate(color));
    return float4(color, 1.0f);
}

#endif
