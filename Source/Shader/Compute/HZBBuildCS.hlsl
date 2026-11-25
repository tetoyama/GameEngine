// =======================================================================
//
// HZBBuildCS.hlsl
//
// Hierarchical Z (max depth) pyramid build, one dispatch per mip.
// Standard depth (near 0 / far 1, LESS_EQUAL): a texel stores the FARTHEST
// depth of the pixels it covers, so "nearest box depth > texel" proves
// occlusion.
//
// Mip0 is ceil(viewport / 2) padded up to powers of two (half resolution,
// reduced directly from the depth buffer), so the D3D11 mip chain halves
// exactly. Destination texel t covers source texels 2t and 2t+1 (reads are
// clamped to the source size), so HZB level L texel t covers exactly depth
// pixels [t * 2^(L+1), (t+1) * 2^(L+1)).
//
// =======================================================================

cbuffer HzbBuildConstants : register(b0)
{
    uint2 SourceSize;
    uint2 DestinationSize;
};

Texture2D<float> Source : register(t0);
RWTexture2D<float> Destination : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= DestinationSize.x || id.y >= DestinationSize.y)
    {
        return;
    }

    int2 base = int2(id.xy) * 2;
    int2 last = int2(SourceSize) - 1;
    float d0 = Source.Load(int3(min(base, last), 0));
    float d1 = Source.Load(int3(min(base + int2(1, 0), last), 0));
    float d2 = Source.Load(int3(min(base + int2(0, 1), last), 0));
    float d3 = Source.Load(int3(min(base + int2(1, 1), last), 0));
    Destination[id.xy] = max(max(d0, d1), max(d2, d3));
}
