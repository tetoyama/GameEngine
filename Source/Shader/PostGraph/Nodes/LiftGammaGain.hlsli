// 暗部 (A)・中間 (B)・明部 (C) の色
float3 NodeLiftGammaGain(float3 color, PostOp op)
{
    float3 gained = color * op.C.rgb;
    gained += SRGBToLinear(op.A.rgb) * (1.0f - saturate(gained));
    return 0.18f * pow(max(gained, 1.0e-6f) / 0.18f, 1.0f / max(op.B.rgb, 0.05f));
}
