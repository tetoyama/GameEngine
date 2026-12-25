// HDR を画面の色 (sRGB) へ。A.x: 0 Filmic、1 ACES、2 Neutral、3 なし
// 中間調はほぼそのまま、明部だけをなだらかに丸める曲線 (Uchimura 2017)。
float3 ToneMapFilmic(float3 x)
{
    const float P = 1.0f;
    const float a = 1.0f;
    const float m = 0.22f;
    const float l = 0.4f;
    const float c = 1.2f;
    const float l0 = ((P - m) * l) / a;
    const float S0 = m + l0;
    const float S1 = m + a * l0;
    const float C2 = (a * P) / (P - S1);
    float3 w0 = 1.0f - smoothstep(0.0f, m, x);
    float3 w2 = step(m + l0, x);
    float3 w1 = 1.0f - w0 - w2;
    float3 T = m * pow(max(x, 0.0f) / m, c);
    float3 S = P - (P - S1) * exp(-(C2 / P) * (x - S0));
    float3 L = m + a * (x - m);
    return T * w0 + L * w1 + S * w2;
}

float3 ToneMapACES(float3 color)
{
    const float3x3 inputMatrix = {
        { 0.59719f, 0.35458f, 0.04823f },
        { 0.07600f, 0.90834f, 0.01566f },
        { 0.02840f, 0.13383f, 0.83777f } };
    const float3x3 outputMatrix = {
        { 1.60475f, -0.53108f, -0.07367f },
        { -0.10208f, 1.10813f, -0.00605f },
        { -0.00327f, -0.07276f, 1.07602f } };
    color = mul(inputMatrix, color);
    float3 a = color * (color + 0.0245786f) - 0.000090537f;
    float3 b = color * (0.983729f * color + 0.4329510f) + 0.238081f;
    return saturate(mul(outputMatrix, a / b));
}

// Khronos PBR Neutral。材質の色味を変えない。
float3 ToneMapNeutral(float3 color)
{
    const float startCompression = 0.8f - 0.04f;
    const float desaturation = 0.15f;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression)
        return color;
    const float d = 1.0f - startCompression;
    float newPeak = 1.0f - d * d / (peak + d - startCompression);
    color *= newPeak / peak;
    float g = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
    return lerp(color, newPeak, g);
}

float3 NodeToneMap(float3 color, PostOp op, float2 pixel)
{
    int mode = (int) op.A.x;
    if (mode == 0) color = ToneMapFilmic(color);
    else if (mode == 1) color = ToneMapACES(color);
    else if (mode == 2) color = ToneMapNeutral(color);
    // 8 bit 出力の縞を消すディザ (空の階調など)。
    return saturate(LinearToSRGB(saturate(color)) + (GradientNoise(pixel) - 0.5f) / 255.0f);
}
