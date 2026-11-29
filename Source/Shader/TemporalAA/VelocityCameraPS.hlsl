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

    // 画素中心 (ジッター付きで描かれた位置)。ジッターなしの今Frame位置は uv - jitter で厳密に求まる。
    precise const float2 uv = (float2(pixel) + 0.5f) * TemporalScreen.zw;
    precise const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    precise const float2 currentUV = uv - TemporalJitter.xy;

    precise const float4 previousClip = depth >= 1.0f
        ? mul(float4(ndc, depth, 1.0f), TemporalReprojectDirection)
        : mul(float4(ndc, depth, 1.0f), TemporalReprojectPoint);

    precise const float2 velocity = currentUV - TemporalClipToUV(previousClip);
    return velocity;
}
