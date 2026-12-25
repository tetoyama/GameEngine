// 動く柔らかいノイズ。A: x 細かさ、y 速さ、z コントラスト
float3 NodeNoise(PostOp op, float2 uv)
{
    float2 p = uv * float2(PostTime.z, 1.0f) * op.A.x;
    float move = PostTime.x * op.A.y;
    float n = ValueNoise(p + move) * 0.6f + ValueNoise(p * 2.03f - move * 0.7f) * 0.3f + ValueNoise(p * 4.1f + move * 0.4f) * 0.1f;
    return saturate((n - 0.5f) * op.A.z + 0.5f).xxx;
}
