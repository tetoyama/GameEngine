// 深度から面の位置を求め、箱の中の面だけ GBuffer を塗り替える。光の計算は後の Lighting がそのまま行う。
#include "Decal.hlsli"

Texture2D ColorMap : register(t0);
Texture2D NormalMap : register(t1);
Texture2D<float> SceneDepth : register(t2);
Texture2D SceneNormal : register(t3);
SamplerState WrapSampler : register(s0);

struct DECAL_OUT
{
    float4 Albedo : SV_Target0;
    float4 Normal : SV_Target1;
    float4 Material : SV_Target2;   // x: 金属, y: 粗さ, z: AO
    float4 Emissive : SV_Target3;   // 下の発光を隠す
};

float3 WorldPosition(int2 pixel)
{
    pixel = clamp(pixel, int2(0, 0), int2(DecalScreen.zw) - 1);
    float2 uv = (float2(pixel) + 0.5f) * DecalScreen.xy;
    float4 position = mul(float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, SceneDepth.Load(int3(pixel, 0)), 1.0f), DecalInverseViewProjection);
    return position.xyz / position.w;
}

// 物の輪郭をまたぐ側の差を使うと、ミップと向きの判定が縁で崩れる。近い方の隣だけを使う。
float3 Difference(float3 center, int2 pixel, int2 offset)
{
    float3 forward = WorldPosition(pixel + offset) - center;
    float3 backward = center - WorldPosition(pixel - offset);
    return dot(forward, forward) < dot(backward, backward) ? forward : backward;
}

DECAL_OUT main(float4 screen : SV_Position)
{
    int2 pixel = int2(screen.xy);
    if (SceneDepth.Load(int3(pixel, 0)) >= 1.0f)
        discard;
    float3 position = WorldPosition(pixel);
    float3 local = mul(float4(position, 1.0f), DecalInverseWorld).xyz;
    clip(0.5f - abs(local));

    float3 dx = Difference(position, pixel, int2(1, 0));
    float3 dy = Difference(position, pixel, int2(0, 1));
    float3 facing = normalize(cross(dx, dy));
    facing = dot(facing, DecalCamera.xyz - position) < 0.0f ? -facing : facing;

    // 投影の向きから外れた面 (床に貼った時の壁など) では、引き伸ばされて見えるので消す。
    float alpha = DecalColor.a * smoothstep(DecalShape.z, DecalShape.z + 0.15f, dot(facing, DecalAxisY.xyz));
    alpha *= saturate((0.5f - abs(local.y)) * 10.0f);

    float2 uv = float2(local.x + 0.5f, 0.5f - local.z) * DecalShape.xy;
    float3 localX = mul(float4(dx, 0.0f), DecalInverseWorld).xyz;
    float3 localY = mul(float4(dy, 0.0f), DecalInverseWorld).xyz;
    float2 gradientX = float2(localX.x, -localX.z) * DecalShape.xy;
    float2 gradientY = float2(localY.x, -localY.z) * DecalShape.xy;

    float4 color = float4(DecalColor.rgb, 1.0f);
    [branch]
    if (DecalShape.w > 0.5f)
        color *= ColorMap.SampleGrad(WrapSampler, uv, gradientX, gradientY);
    alpha *= color.a;
    if (alpha < 0.004f)
        discard;

    DECAL_OUT output;
    output.Albedo = float4(color.rgb, alpha);
    output.Material = float4(DecalSurface.x, DecalSurface.y, 1.0f, alpha * DecalSurface.z);
    output.Emissive = float4(0.0f, 0.0f, 0.0f, alpha);
    output.Normal = 0.0f;
    [branch]
    if (DecalSurface.w > 0.0f || DecalSurface.z > 0.0f)
    {
        // 下の面をどれだけ置き換えるか。1 なら下の凹凸も消える (水たまり、塗装)、0 なら残る (ひび)。
        float3 N = normalize(SceneNormal.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
        N = normalize(lerp(N, facing, DecalSurface.z));
        float3 map = float3(0.0f, 0.0f, 1.0f);
        [branch]
        if (DecalSurface.w > 0.0f)
            map = NormalMap.SampleGrad(WrapSampler, uv, gradientX, gradientY).xyz * 2.0f - 1.0f;
        float3 T = normalize(DecalAxisX.xyz - N * dot(DecalAxisX.xyz, N));
        float3 B = normalize(DecalAxisZ.xyz - N * dot(DecalAxisZ.xyz, N));
        N = normalize((T * map.x + B * map.y) * DecalSurface.w + N * max(map.z, 0.05f));
        output.Normal = float4(N * 0.5f + 0.5f, alpha);
    }
    return output;
}
