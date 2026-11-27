// ==========================================
// VelocityObjectVS.hlsl
// World行列が前Frameから変化した Object の Motion Vector を描く。
// SV_Position は commonVS と同じ式で求め、GBuffer深度に対して LESS_EQUAL で判定する。
// ==========================================
#include "../common.hlsl"
#include "TemporalCommon.h"

void main(in VS_IN In, out VELOCITY_VS_OUT Out)
{
    // commonVS と同じ演算順にして深度を一致させる。
    matrix wvp;
    wvp = mul(World, View);
    wvp = mul(wvp, Projection);
    Out.Position = mul(In.Position, wvp);
    // 浮動小数の丸め差で GBuffer 深度と僅かにずれても描けるよう、ごく小さく手前へ寄せる。
    Out.Position.z -= 1e-6f * Out.Position.w;

    const float4 worldPosition = mul(In.Position, World);
    const float4 previousWorldPosition = mul(In.Position, TemporalPrevWorld);
    Out.CurClip = mul(worldPosition, TemporalCurViewProj);
    Out.PrevClip = mul(previousWorldPosition, TemporalPrevViewProj);
}
