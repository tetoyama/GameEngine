// ==========================================
// VelocityObjectPS.hlsl
// ==========================================
#include "../common.hlsl"
#include "TemporalCommon.h"

float2 main(in VELOCITY_VS_OUT In) : SV_Target
{
    return TemporalClipToUV(In.CurClip) - TemporalClipToUV(In.PrevClip);
}
