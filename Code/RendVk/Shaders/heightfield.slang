// rend-rewrite M4.2: the heightfield's regions for every shader that reads the ground (the
// terrain's passes, and from M5 vegetation, decals and roads). No entry points of its own.
//
// The table (Heightfield/Blocks.h) lists the regions; each has a height and a normal texture whose
// texel (c, r) is sample (c, r). Heights between samples follow the region's triangle split, so a
// point's height is the height of the ground the region's grid of triangles describes. Native
// (README, Rules).
module heightfield;

import bindless;

#include "Heightfield/Blocks.h"

public uint heightRegionCount(uint table)
{
    return g_buffers[table].Load(0);
}

public HeightRegion loadHeightRegion(uint table, uint region)
{
    return g_buffers[table].Load<HeightRegion>(16 + region * 64);
}

// The position of world point `xz` in the region's samples (fractional).
public float2 regionSamplePosition(HeightRegion r, float2 xz)
{
    return (xz - r.placement.xy) * r.placement.zw;
}

// The world x and z of sample `s`.
public float2 regionSampleWorld(HeightRegion r, int2 s)
{
    return r.placement.xy + float2(s) * r.scale.xy;
}

// Whether the region covers world point `xz`, its edges included.
public bool regionCovers(HeightRegion r, float2 xz)
{
    const float2 s = regionSamplePosition(r, xz);
    return all(s >= 0.0) && all(s <= float2(r.textures.zw - 1));
}

// The height in metres of sample `s`, clamped to the grid.
public float regionSampleHeight(HeightRegion r, int2 s)
{
    const int2 c = clamp(s, int2(0), int2(r.textures.zw) - 1);
    return g_textures2D[NonUniformResourceIndex(r.textures.x)].Load(int3(c, 0)).x * r.scale.z + r.scale.w;
}

// The height in metres at world point `xz`: the plane of the grid triangle under it, as the
// region's split divides the square. Outside the region the edge samples continue.
public float regionHeight(HeightRegion r, float2 xz)
{
    const float2 g = regionSamplePosition(r, xz);
    const int2 s = int2(floor(g));
    const float2 f = g - float2(s);
    const float h00 = regionSampleHeight(r, s);
    const float h10 = regionSampleHeight(r, s + int2(1, 0));
    const float h01 = regionSampleHeight(r, s + int2(0, 1));
    const float h11 = regionSampleHeight(r, s + int2(1, 1));
    if (r.params.y == kSplitMainDiagonal)
        return f.x >= f.y ? h00 + (h10 - h00) * f.x + (h11 - h10) * f.y
                          : h00 + (h11 - h01) * f.x + (h01 - h00) * f.y;
    return f.x + f.y < 1.0 ? h00 + (h10 - h00) * f.x + (h01 - h00) * f.y
                           : h11 + (h01 - h11) * (1.0 - f.x) + (h10 - h11) * (1.0 - f.y);
}

// The unit normal of sample `s`, clamped to the grid.
public float3 regionSampleNormal(HeightRegion r, int2 s)
{
    const int2 c = clamp(s, int2(0), int2(r.textures.zw) - 1);
    const float2 n = g_textures2D[NonUniformResourceIndex(r.textures.y)].Load(int3(c, 0)).xy;
    return float3(n.x, sqrt(saturate(1.0 - dot(n, n))), n.y);
}

// The shading normal at world point `xz`: the samples' normals filtered bilinearly with `sampler`
// (a linear, clamped sampler), renormalised.
public float3 regionNormal(HeightRegion r, float2 xz, uint sampler)
{
    const float2 uv = (regionSamplePosition(r, xz) + 0.5) / float2(r.textures.zw);
    const float2 n = g_textures2D[NonUniformResourceIndex(r.textures.y)]
                         .SampleLevel(g_samplers[NonUniformResourceIndex(sampler)], uv, 0.0).xy;
    return normalize(float3(n.x, sqrt(saturate(1.0 - dot(n, n))), n.y));
}

// The shading normal at world point `xz` with the mip its screen gradients `dx` and `dy` (in world
// x and z) choose: the normals filtered trilinearly with `sampler` (a linear, clamped sampler with
// mips), renormalised. Since M4.5 the normal texture has its mips, the unit normals averaged over
// each texel's footprint.
public float3 regionNormalGrad(HeightRegion r, float2 xz, float2 dx, float2 dy, uint sampler)
{
    const float2 scale = r.placement.zw / float2(r.textures.zw);
    const float2 uv = (regionSamplePosition(r, xz) + 0.5) / float2(r.textures.zw);
    const float2 n = g_textures2D[NonUniformResourceIndex(r.textures.y)]
                         .SampleGrad(g_samplers[NonUniformResourceIndex(sampler)], uv, dx * scale, dy * scale).xy;
    return normalize(float3(n.x, sqrt(saturate(1.0 - dot(n, n))), n.y));
}
