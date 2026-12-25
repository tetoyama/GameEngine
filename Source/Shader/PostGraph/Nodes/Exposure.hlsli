// 露出。A.x: 倍率
float3 NodeExposure(float3 color, PostOp op)
{
    return color * op.A.x;
}
