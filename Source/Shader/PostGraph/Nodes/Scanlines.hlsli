// 走査線。A: x 本数、y 強さ、z 速さ
float3 NodeScanlines(float3 color, PostOp op, float2 uv)
{
    float wave = 0.5f + 0.5f * cos((uv.y * op.A.x + PostTime.x * op.A.z) * 6.2831853f);
    return color * (1.0f - op.A.y * wave);
}
