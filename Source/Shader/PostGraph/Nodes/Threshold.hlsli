// 明るさで白黒に分ける。A: x 境目、y 柔らかさ
float3 NodeThreshold(float3 color, PostOp op)
{
    float softness = max(op.A.y * 0.5f, 1.0e-3f);
    return smoothstep(op.A.x - softness, op.A.x + softness, dot(color, kLuma)).xxx;
}
