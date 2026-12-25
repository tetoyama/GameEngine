// 色の段を減らす。A.x 段の数
float3 NodePosterize(float3 color, PostOp op)
{
    float steps = max(floor(op.A.x), 2.0f) - 1.0f;
    return floor(saturate(color) * steps + 0.5f) / steps;
}
