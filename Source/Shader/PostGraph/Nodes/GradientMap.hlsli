// 明るさを 2 色へ置き換える。A.rgb 暗部、B.rgb 明部、A.w 強さ
float3 NodeGradientMap(float3 color, PostOp op)
{
    return lerp(color, lerp(op.A.rgb, op.B.rgb, saturate(dot(color, kLuma))), op.A.w);
}
