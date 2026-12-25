// カメラからの距離を黒→白で返す。A: x 近い側 (m)、y 遠い側 (m)
float3 NodeDepth(PostOp op, float2 uv)
{
    return saturate((LinearDepth(uv) - op.A.x) / max(op.A.y - op.A.x, 1.0e-4f)).xxx;
}
