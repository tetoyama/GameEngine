// 2 色のグラデーション。A.rgb 始まり、A.w 角度、B.rgb 終わり、B.w 1 = 円形
float3 NodeGradient(PostOp op, float2 uv)
{
    float2 centered = uv - 0.5f;
    float s, c;
    sincos(op.A.w * 0.01745329f, s, c);
    float t = op.B.w > 0.5f ? length(centered * float2(PostTime.z, 1.0f)) * 2.0f : dot(centered, float2(c, s)) + 0.5f;
    return lerp(op.A.rgb, op.B.rgb, saturate(t));
}
