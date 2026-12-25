// 点描で色数を減らす。A: x 段の数、y 点の大きさ
float3 NodeDither(float3 color, PostOp op, float2 pixel)
{
    float steps = max(floor(op.A.x), 2.0f) - 1.0f;
    float pattern = Bayer((uint2) (pixel / max(op.A.y * PostTime.w, 1.0f)));
    return floor(saturate(color + pattern / steps) * steps + 0.5f) / steps;
}
