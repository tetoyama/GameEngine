// GBuffer の 1 枚を加工せずに返す。index の並びは PostEffectGBufferSlot_*。
float3 NodeGBuffer(int index, float2 uv)
{
    switch (index)
    {
    case 0: return GAlbedo.SampleLevel(LinearClamp, uv, 0).rgb;
    case 1: return GNormal.SampleLevel(LinearClamp, uv, 0).rgb;
    case 2: return GPosition.SampleLevel(LinearClamp, uv, 0).rgb;
    case 3: return GMaterial.SampleLevel(LinearClamp, uv, 0).rgb;
    case 4: return GEmissive.SampleLevel(LinearClamp, uv, 0).rgb;
    case 5:
    {
        uint2 size;
        GParam.GetDimensions(size.x, size.y);
        return (float3) GParam.Load(int3(uv * size, 0)).rgb;
    }
    default: return GDepth.SampleLevel(LinearClamp, uv, 0).xxx;
    }
}
