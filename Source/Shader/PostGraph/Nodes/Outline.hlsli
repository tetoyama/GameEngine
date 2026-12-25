// 輪郭線
float3 NodeOutline(float3 color, PostOp op, float2 uv)
{
    float2 t = PostScreen.zw * max(op.A.x * PostTime.w, 0.5f);
    float2 taps[4] = { uv + float2(t.x, 0), uv - float2(t.x, 0), uv + float2(0, t.y), uv - float2(0, t.y) };
    float center = LinearDepth(uv);
    float3 normal = GNormal.SampleLevel(LinearClamp, uv, 0).xyz * 2.0f - 1.0f;
    float depthSum = 0.0f;
    float normalEdge = 0.0f;
    float nearest = center;
    for (int i = 0; i < 4; ++i)
    {
        float d = LinearDepth(taps[i]);
        nearest = min(nearest, d);
        depthSum += d;
        normalEdge = max(normalEdge, 1.0f - dot(normal, GNormal.SampleLevel(LinearClamp, taps[i], 0).xyz * 2.0f - 1.0f));
    }
    // 2 階差分なので、斜めに見た床では出ない。
    float depthEdge = abs(depthSum - 4.0f * center) / max(nearest, 0.05f);
    float edge = max(smoothstep(0.1f, 0.3f, depthEdge * op.A.y), smoothstep(0.25f, 0.6f, normalEdge * op.A.z));
    return lerp(color, SRGBToLinear(op.B.rgb), edge * saturate(op.A.w));
}
