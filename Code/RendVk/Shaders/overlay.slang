// rend-rewrite M5.7: the ground overlay sampled by the ground (Overlay/Overlay.h): the level a pixel
// reads, the crossfade to the next, and the blend into the surface's inputs. Imported by
// grounddraw.slang; no entry points of its own. Native (README, Rules).
module overlay;

import bindless;
import material;

#include "Overlay/Blocks.h"

public OverlayView loadOverlayView(uint buffer, uint offset)
{
    return g_buffers[buffer].Load<OverlayView>(offset);
}

// What the overlay holds at a point: premultiplied colour and coverage, the normal's x and z
// premultiplied, and the roughness premultiplied.
public struct OverlayTexel
{
    public float4 colour;    // linear RGB times the coverage; a the coverage
    public float2 normalXZ;  // the writers' normal's x and z times the coverage
    public float roughness;  // times the coverage
};

OverlayTexel noTexel()
{
    OverlayTexel o;
    o.colour = float4(0.0, 0.0, 0.0, 0.0);
    o.normalXZ = float2(0.0, 0.0);
    o.roughness = 0.0;
    return o;
}

OverlayTexel mixTexels(OverlayTexel a, OverlayTexel b, float t)
{
    OverlayTexel o;
    o.colour = lerp(a.colour, b.colour, t);
    o.normalXZ = lerp(a.normalXZ, b.normalXZ, t);
    o.roughness = lerp(a.roughness, b.roughness, t);
    return o;
}

// How far level `level` holds `xz` away from its window's edge: 1 inside its sampled part, falling
// to 0 over the hand-over texels before the edge texels; 0 for a level not drawn yet.
float levelCover(OverlayView v, uint level, float2 xz)
{
    const float4 l = v.levels[level];
    if (l.w <= 0.0)
        return 0.0;
    const float half = float(v.counts.y) * 0.5;
    const float2 centre = l.xy + half * l.z;
    const float2 d = abs(xz - centre) / l.z;
    const float edge = max(d.x, d.y);
    return saturate((half - v.shape.y - edge) / max(v.shape.z, 1.0));
}

OverlayTexel sampleLevel(OverlayView v, uint level, float2 xz, float2 dx, float2 dy)
{
    const float4 l = v.levels[level];
    const float span = 1.0 / (l.z * float(v.counts.y));
    const float3 uv = float3(xz * span, float(level));
    const SamplerState s = g_samplers[v.params.x];
    const float4 c = g_textures2DArray[v.counts.z].SampleGrad(s, uv, dx * span, dy * span);
    const float4 m = g_textures2DArray[v.counts.w].SampleGrad(s, uv, dx * span, dy * span);
    OverlayTexel o;
    o.colour = c;
    // The material target holds (n * 0.5 + 0.5) times the coverage, summed by the blend: the sum of
    // n times the coverage is twice it less the coverage.
    o.normalXZ = m.xy * 2.0 - c.a;
    o.roughness = m.z;
    return o;
}

// The overlay at world point `xz`, whose screen derivatives are `dx` and `dy`. The level is the one
// whose texel matches the footprint across its narrower axis (the sampler's anisotropy takes the
// longer one, up to its largest ratio), or a coarser one where that level's window does not hold the
// point; it hands over to the next level as the footprint grows and towards its window's edge.
public OverlayTexel sampleOverlay(OverlayView v, float2 xz, float2 dx, float2 dy)
{
    const uint count = min(v.counts.x, kOverlayMaxLevels);
    if (count == 0)
        return noTexel();
    const float lx = length(dx);
    const float ly = length(dy);
    const float major = max(lx, ly);
    const float minor = max(min(lx, ly), major / max(v.shape.w, 1.0));
    const float lod = max(log2(max(minor, 1e-6) / v.shape.x), 0.0);
    uint level = uint(floor(lod));
    float fraction = lod - floor(lod);
    if (level >= count)
        return noTexel();
    float cover = levelCover(v, level, xz);
    while (cover <= 0.0)
    {
        ++level;
        fraction = 0.0;
        if (level >= count)
            return noTexel();
        cover = levelCover(v, level, xz);
    }
    fraction = max(fraction, 1.0 - cover);
    const OverlayTexel here = sampleLevel(v, level, xz, dx, dy);
    if (fraction <= 0.0)
        return here;
    // The next level, or nothing past the last.
    OverlayTexel next = noTexel();
    if (level + 1 < count && levelCover(v, level + 1, xz) > 0.0)
        next = sampleLevel(v, level + 1, xz, dx, dy);
    return mixTexels(here, next, fraction);
}

// Blends the overlay into the ground's inputs before lighting: the colour and roughness over the
// ground's by the coverage, and the normal towards the ground's geometric normal `geometric` tilted
// by the writers' normals.
public void applyOverlay(OverlayTexel o, float3 geometric, inout SurfaceInputs s)
{
    const float a = saturate(o.colour.a);
    if (a <= 0.0)
        return;
    s.baseColour = s.baseColour * (1.0 - a) + o.colour.rgb;
    s.roughness = s.roughness * (1.0 - a) + o.roughness;
    const float3 n = s.normal * (1.0 - a) + geometric * a + float3(o.normalXZ.x, 0.0, o.normalXZ.y);
    s.normal = dot(n, n) > 0.0 ? normalize(n) : geometric;
}
