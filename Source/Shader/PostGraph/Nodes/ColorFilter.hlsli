// 色を掛ける。A.rgb 色、A.w 強さ
float3 NodeColorFilter(float3 color, PostOp op)
{
    return color * lerp(1.0f, SRGBToLinear(op.A.rgb), op.A.w);
}
