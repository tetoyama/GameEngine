// =======================================================================
//
// MaterialGraph.hlsli
//
// 材質グラフの差し込み口。材質の Shader は、材質とマップの値を作り終えた所で ApplyMaterialGraph を呼ぶ。
// MATERIAL_GRAPH が無い時 (ふつうの材質) は何もしない。頂点を動かすグラフは、MATERIAL_GRAPH_VERTEX で commonVS にも入る。
// Generated.hlsli は、グラフから作った EvaluateMaterialGraph に置き換わる (Engine/Scene/MaterialGraph/MaterialGraphSource.h)。
//
// =======================================================================
#ifndef MATERIAL_GRAPH_HLSLI
#define MATERIAL_GRAPH_HLSLI

#if defined(MATERIAL_GRAPH) || defined(MATERIAL_GRAPH_VERTEX)

#include "../materialGraphDefine.h"
#ifdef MATERIAL_GRAPH
#include "../Material/SurfaceMaps.hlsli"
#endif

cbuffer CbMaterialGraph : register(b11)
{
    float MG_Time;
    float3 _MaterialGraphPad;
    float4 MG_Values[MATERIAL_GRAPH_VALUE_MAX];
};
Texture2D MG_Textures[MATERIAL_GRAPH_TEXTURE_MAX] : register(t32);

// Scene Color のノードが読む物。MG_PixelPosition は、呼ぶ前に材質の Shader が入れる。
#ifdef MATERIAL_GRAPH_SCENE_COLOR
#include "../Material/SceneLook.hlsli"
Texture2D MG_SceneCopy : register(t44);
static float2 MG_PixelPosition;
#endif

struct GraphInput
{
    float2 uv;
    float3 worldPosition;
    float3 worldNormal;      // 凹凸を付ける前の面の向き
    float3 tangent;          // 画像の右
    float3 bitangent;        // 画像の上
    float3 viewDirection;
    float4 vertexColor;
    float time;
    // 材質とマップで決まった値
    float3 baseColor;
    float metallic;
    float roughness;
    float ao;
    float3 emissive;
    float opacity;
};

struct GraphOutput
{
    float3 baseColor;
    float3 tangentNormal;
    float metallic;
    float roughness;
    float ao;
    float3 emissive;
    float opacity;
};

float3 MG_TangentToWorld(GraphInput g, float3 normal)
{
    float3 world = g.tangent * normal.x + g.bitangent * normal.y + g.worldNormal * normal.z;
    return world * rsqrt(max(dot(world, world), 1.0e-12f));
}

// 軸は直交しないことがあるので、連立で解く。
float3 MG_WorldToTangent(GraphInput g, float3 world)
{
    float z = dot(world, g.worldNormal);
    float3 along = world - g.worldNormal * z;
    float tt = dot(g.tangent, g.tangent);
    float bb = dot(g.bitangent, g.bitangent);
    float tb = dot(g.tangent, g.bitangent);
    float det = tt * bb - tb * tb;
    if (det < 1.0e-8f)
        return float3(0.0f, 0.0f, 1.0f);
    float at = dot(along, g.tangent);
    float ab = dot(along, g.bitangent);
    return float3((at * bb - ab * tb) / det, (ab * tt - at * tb) / det, z);
}

#ifdef MATERIAL_GRAPH_VERTEX
// 頂点では隣の画素との差が取れない。画像は一番細かい段から読む。
#define Sample(s, uv) SampleLevel(s, uv, 0.0f)
#define ddx(value) ((value) * 0.0f)
#define ddy(value) ((value) * 0.0f)
#define fwidth(value) ((value) * 0.0f)
#endif

#include "Nodes.hlsli"
#include "Generated.hlsli"

#ifdef MATERIAL_GRAPH_VERTEX

SamplerState MG_VertexSampler : register(s0);

// 頂点を動かし、少し横の点の動きとの差から面の向きも直す。
// (画像の UV だけで動きを決めるグラフでは、横の点も同じ動きになるので、向きは変わらない)
void ApplyMaterialVertex(float2 uv, float4 vertexColor, inout float3 worldPosition, inout float3 N, inout float3 T, inout float3 B)
{
    float3 along = dot(T, T) > 0.5f ? T : normalize(cross(abs(N.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0), N));
    float3 across = dot(B, B) > 0.5f ? B : cross(N, along);
    GraphInput g;
    g.uv = uv;
    g.worldPosition = worldPosition;
    g.worldNormal = N;
    g.tangent = along;
    g.bitangent = across;
    g.viewDirection = normalize(CameraPosition.xyz - worldPosition);
    g.vertexColor = vertexColor;
    g.time = MG_Time;
    g.baseColor = 1.0f;
    g.metallic = 0.0f;
    g.roughness = 0.5f;
    g.ao = 1.0f;
    g.emissive = 0.0f;
    g.opacity = 1.0f;

    const float reach = 0.02f;   // m
    float3 offset, offsetAlong, offsetAcross;
    EvaluateMaterialVertex(g, MG_VertexSampler, offset);
    g.worldPosition = worldPosition + along * reach;
    EvaluateMaterialVertex(g, MG_VertexSampler, offsetAlong);
    g.worldPosition = worldPosition + across * reach;
    EvaluateMaterialVertex(g, MG_VertexSampler, offsetAcross);

    float3 newAlong = along + (offsetAlong - offset) / reach;
    float3 newAcross = across + (offsetAcross - offset) / reach;
    float3 normal = cross(newAlong, newAcross);
    if (dot(normal, normal) > 1.0e-8f)
    {
        N = normalize(normal) * (dot(cross(along, across), N) < 0.0f ? -1.0f : 1.0f);
        T = normalize(newAlong);
        B = normalize(newAcross);
    }
    worldPosition += offset;
}

#else

// baseColor.a は不透明度。グラフの Emissive は明るさまで掛け終えた色。
void ApplyMaterialGraph(
    SamplerState surfaceSampler, float2 uv, float3 worldPosition, float3 worldNormal, float4 vertexColor,
    inout float4 baseColor, inout float3 N, inout float metallic, inout float roughness, inout float ao,
    inout float3 emissive, inout float emissiveIntensity)
{
    GraphInput g;
    g.uv = uv;
    g.worldPosition = worldPosition;
    g.worldNormal = worldNormal;
    if (!SurfaceTangentFrame(worldNormal, worldPosition, uv, g.tangent, g.bitangent))
    {
        // UV の無いモデル。向きは決まらないが、凹凸は出せる。
        g.tangent = normalize(cross(abs(worldNormal.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0), worldNormal));
        g.bitangent = cross(worldNormal, g.tangent);
    }
    g.viewDirection = normalize(CameraPosition.xyz - worldPosition);
    g.vertexColor = vertexColor;
    g.time = MG_Time;
    g.baseColor = baseColor.rgb;
    g.metallic = metallic;
    g.roughness = roughness;
    g.ao = ao > 0.0f ? ao : 1.0f;
    g.emissive = emissive * emissiveIntensity;
    g.opacity = baseColor.a;

    GraphOutput o;
    o.baseColor = g.baseColor;
    o.tangentNormal = float3(0.0f, 0.0f, 1.0f);
    o.metallic = g.metallic;
    o.roughness = g.roughness;
    o.ao = g.ao;
    o.emissive = g.emissive;
    o.opacity = g.opacity;
    EvaluateMaterialGraph(g, surfaceSampler, o);

    // 0 で割った値などが画面全体のぼかしに広がらないよう、範囲をそろえる。
    baseColor = float4(max(o.baseColor, 0.0f), saturate(o.opacity));
#if (MATERIAL_GRAPH_OUTPUTS & 2) != 0
    float3 tangentNormal = dot(o.tangentNormal, o.tangentNormal) > 1.0e-8f ? o.tangentNormal : float3(0.0f, 0.0f, 1.0f);
    N = MG_TangentToWorld(g, tangentNormal);
#endif
    metallic = saturate(o.metallic);
    roughness = saturate(o.roughness);
    ao = clamp(o.ao, 1.0f / 255.0f, 1.0f);
#if (MATERIAL_GRAPH_OUTPUTS & 32) != 0
    // 色は表示の値、明るさは比例。1 を超えた分は明るさへ回す。
    float3 glow = max(o.emissive, 0.0f);
    emissiveIntensity = max(max(glow.r, max(glow.g, glow.b)), 1.0f);
    emissive = glow / emissiveIntensity;
#endif
}

#endif // MATERIAL_GRAPH_VERTEX
#endif // MATERIAL_GRAPH || MATERIAL_GRAPH_VERTEX
#endif // MATERIAL_GRAPH_HLSLI
