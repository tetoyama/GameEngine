// 周辺減光。A: x 強さ、y 広さ、B.rgb 色
float3 NodeVignette(float3 color, PostOp op, float2 uv)
{
    float2 centered = (uv - 0.5f) * float2(PostTime.z, 1.0f) / max(op.A.y, 0.01f);
    float light = lerp(1.0f, smoothstep(1.25f, 0.25f, length(centered)), saturate(op.A.x));
    return color * light + SRGBToLinear(op.B.rgb) * (1.0f - light);
}
