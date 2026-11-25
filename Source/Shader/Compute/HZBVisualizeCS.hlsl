// =======================================================================
//
// HZBVisualizeCS.hlsl
//
// Debug view of one HZB mip. Writes an RGBA8 image the size of HZB mip0;
// every output texel shows the mip texel that covers it. Depth is remapped
// with pow(1 - d, 0.25) so near geometry is bright and the cleared far
// plane (d = 1) is black.
//
// =======================================================================

cbuffer HzbVisualizeConstants : register(b0)
{
    uint2 OutputSize;
    uint Mip;
    uint MipCount;
};

Texture2D<float> Hzb : register(t0);
RWTexture2D<float4> Output : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= OutputSize.x || id.y >= OutputSize.y)
    {
        return;
    }

    uint mip = min(Mip, MipCount - 1);
    float depth = Hzb.Load(int3(int2(id.xy) >> mip, mip));
    float value = pow(saturate(1.0f - depth), 0.25f);
    // Tint by mip parity so neighbouring texel blocks are distinguishable.
    float3 tint = (mip & 1) ? float3(1.0f, 0.85f, 0.6f) : float3(0.6f, 0.85f, 1.0f);
    Output[id.xy] = float4(value * tint, 1.0f);
}
