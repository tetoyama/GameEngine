// 反転。A.x 強さ
float3 NodeInvert(float3 color, PostOp op)
{
    return lerp(color, 1.0f - saturate(color), op.A.x);
}
