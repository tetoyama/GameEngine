// 被写界深度: くっきりした絵とぼかした絵を距離で混ぜる。A: x 焦点、y 幅、z 完全にぼけるまで
float4 NodeDepthOfField(float4 sharp, float4 blurred, PostOp op, float2 uv)
{
    float d = LinearDepth(uv);
    float blur = saturate((abs(d - op.A.x) - op.A.y * 0.5f) / max(op.A.z, 0.01f));
    // 手前のぼけは輪郭の外へにじむので、縮小側の値も見る。
    blur = max(smoothstep(0.0f, 0.35f, blur), d > op.A.x ? 0.0f : smoothstep(0.0f, 0.5f, blurred.a));
    blur = max(blur, smoothstep(0.15f, 0.6f, blurred.a) * step(op.A.x, d));
    return float4(lerp(sharp.rgb, blurred.rgb, blur), sharp.a);
}
