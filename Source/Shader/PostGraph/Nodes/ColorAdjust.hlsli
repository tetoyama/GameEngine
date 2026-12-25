// 明るさ・色温度・コントラスト・彩度・色相
float3 NodeColorAdjust(float3 color, PostOp op)
{
    color *= op.B.y;
    // 色温度 (+ で暖かく)。明るさは保つ。
    float warm = op.A.z;
    float tint = op.A.w;
    float3 balance = float3(1.0f + 0.16f * warm + 0.08f * tint, 1.0f + 0.01f * warm - 0.12f * tint, 1.0f - 0.18f * warm + 0.08f * tint);
    color *= balance / dot(balance, kLuma);
    // コントラストは中間グレー (0.18) を軸に対数で掛ける。
    if (abs(op.A.x - 1.0f) > 1.0e-3f)
        color = 0.18f * pow(max(color, 1.0e-6f) / 0.18f, op.A.x);
    float luma = dot(color, kLuma);
    color = max(lerp(luma.xxx, color, op.A.y), 0.0f);
    if (abs(op.B.x) > 1.0e-3f)
    {
        // 灰色の軸のまわりに回す。
        float angle = op.B.x * 0.01745329f;
        float3 axis = 0.57735f;
        float s, c;
        sincos(angle, s, c);
        color = max(color * c + cross(axis, color) * s + axis * dot(axis, color) * (1.0f - c), 0.0f);
    }
    return color;
}
