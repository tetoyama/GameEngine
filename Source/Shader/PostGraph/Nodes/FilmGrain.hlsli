// 動く粒子。A.x 強さ
float3 NodeFilmGrain(float3 color, PostOp op, float2 pixel)
{
    float noise = GradientNoise(pixel + 5.588238f * fmod(PostTime.y, 64.0f));
    return saturate(color + (noise - 0.5f) * op.A.x * 0.12f * (1.0f - color));
}
