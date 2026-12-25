// 画像。A: xy 繰り返し、zw 流れる速さ
float4 NodeImage(PostOp op, int slot, float2 uv)
{
    return LoadImage(slot, uv * op.A.xy + PostTime.x * op.A.zw);
}
