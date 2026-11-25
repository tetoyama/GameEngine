// ==========================================
// VelocityCameraPS.hlsl
// 深度から「カメラだけが動いた」場合の Motion Vector を全画面で書く。
// 静止物 (StaticBatch を含む) はこれで正しい速度になる。
// 動いた Object は後段の VelocityObject で上書きする。
// ==========================================
#include "../common.hlsl"
#include "TemporalCommon.h"

Texture2D<float> SceneDepth : register(t0);

float2 main(in PS_IN In) : SV_Target
{
    const int2 pixel = int2(In.Position.xy);
    const float depth = SceneDepth.Load(int3(pixel, 0));

    const float2 uv = (float2(pixel) + 0.5f) * TemporalScreen.zw;
    const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    // 実際に見えている (ジッター付きで描かれた) 点をワールドへ戻す。
    float4 world = mul(float4(ndc, depth, 1.0f), TemporalInvJitteredViewProj);
    world.xyz /= world.w;

    float4 currentClip;
    float4 previousClip;
    if (depth >= 1.0f)
    {
        // 背景 (空) は無限遠として扱い、回転だけを反映する (w=0 で平行移動を無視)。
        const float3 direction = world.xyz - TemporalCameraPosition.xyz;
        currentClip = mul(float4(direction, 0.0f), TemporalCurViewProj);
        previousClip = mul(float4(direction, 0.0f), TemporalPrevViewProj);
    }
    else
    {
        currentClip = mul(float4(world.xyz, 1.0f), TemporalCurViewProj);
        previousClip = mul(float4(world.xyz, 1.0f), TemporalPrevViewProj);
    }

    return TemporalClipToUV(currentClip) - TemporalClipToUV(previousClip);
}
