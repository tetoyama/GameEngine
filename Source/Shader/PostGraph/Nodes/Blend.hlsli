// B を A に重ねる。A.x 方式、A.y 強さ、convert: B の色空間を A に合わせる
float3 BlendColors(float3 a, float3 b, int mode)
{
    switch (mode)
    {
    case 1: return a + b;
    case 2: return a * b;
    case 3: return a + b * (1.0f - saturate(a));
    case 4: return a < 0.5f ? 2.0f * a * b : 1.0f - 2.0f * (1.0f - saturate(a)) * (1.0f - saturate(b));
    case 5: return max(a, b);
    case 6: return min(a, b);
    case 7: return abs(a - b);
    default: return b;
    }
}

float4 NodeBlend(float4 a, float4 b, float mask, PostOp op, int convert)
{
    if (convert == POST_CONVERT_TO_DISPLAY) b.rgb = LinearToSRGB(b.rgb);
    else if (convert == POST_CONVERT_TO_LINEAR) b.rgb = SRGBToLinear(b.rgb);
    float amount = op.A.y * mask;
    return float4(lerp(a.rgb, max(BlendColors(a.rgb, b.rgb, (int) op.A.x), 0.0f), saturate(amount * b.a)), a.a);
}
