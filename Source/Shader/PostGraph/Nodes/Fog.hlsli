// 距離の霧。A: x 始まり、y 終わり、z 濃さ、w 曲線、B.rgb 色。空 (何も描いていない所) には掛けない
float3 NodeFog(float3 color, PostOp op, float2 uv)
{
    float amount = 0.0f;
    if (GDepth.SampleLevel(LinearClamp, uv, 0) < 1.0f)
        amount = pow(saturate((LinearDepth(uv) - op.A.x) / max(op.A.y - op.A.x, 1.0e-3f)), max(op.A.w, 0.1f)) * op.A.z;
    return lerp(color, SRGBToLinear(op.B.rgb), amount);
}
