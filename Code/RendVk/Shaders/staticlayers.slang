// rend-rewrite M3.5: the retail static layers (Import/StaticLayersBlock.h), evaluated into the
// lighting's inputs. A shading model the retail import layer owns; imported by its scene entry
// (staticlayersscene.slang), no entry points of its own.
module staticlayers;

import bindless;
import material;

#include "Import/StaticLayersBlock.h"

public StaticLayers loadStaticLayers(uint buffer, uint address)
{
    return g_buffers[buffer].Load<StaticLayers>(address * kRowBytes);
}

// The texture coordinates the block reads, per layer: base, detail, dirt, crack.
public struct StaticLayersUv
{
    public float2 base;
    public float2 detail;
    public float2 dirt;
    public float2 crack;
};

float4 sampleOr(uint texture, uint sampler, float2 uv, float4 absent)
{
    if (texture == 0)
        return absent;
    return g_textures2D[texture].Sample(g_samplers[sampler], uv);
}

// Whether a cut-out block discards the point with base and detail coordinates `base` and `detail`:
// evaluateStaticLayers's `clipped` with only the base and detail colours sampled, for the cut-out
// prepass.
public bool staticLayersClipped(StaticLayers m, float2 base, float2 detail)
{
    if (m.maps.w != kAlphaCutout)
        return false;
    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    return sampleOr(m.colours.x, m.maps.z, base, one).a * sampleOr(m.colours.y, m.maps.z, detail, one).a <
           m.surface.z;
}

// The surface's inputs at `p` (`p.uv` unused: the layers' coordinates are in `uv`). Composited as
// the block's header describes, in linear space.
public SurfaceInputs evaluateStaticLayers(StaticLayers m, SurfacePoint p, StaticLayersUv uv)
{
    const uint sampler = m.maps.z;
    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    const float2 normalUv = m.options.x == kStaticLayersNormalDetail ? uv.detail : uv.base;
    // The frame of the coordinates the normal map reads. The block is the same for the whole draw, so
    // the branches below do not diverge within it.
    const float3x3 frame = tangentFrame(p, normalUv);

    float4 colour = sampleOr(m.colours.x, sampler, uv.base, one);
    const float4 detail = sampleOr(m.colours.y, sampler, uv.detail, one);
    colour.rgb *= detail.rgb;
    colour.rgb *= sampleOr(m.colours.z, sampler, uv.dirt, one).rgb;
    const float4 crack = sampleOr(m.colours.w, sampler, uv.crack, float4(0.0, 0.0, 0.0, 0.0));
    colour.rgb = lerp(colour.rgb, crack.rgb, crack.a);

    float3 n = float3(0.0, 0.0, 1.0);
    if (m.options.x != kStaticLayersNormalNone || m.maps.y != 0)
    {
        float4 texel = sampleOr(m.maps.x, sampler, normalUv, float4(0.5, 0.5, 1.0, 1.0));
        if (m.maps.y != 0)
            texel = lerp(texel, g_textures2D[m.maps.y].Sample(g_samplers[sampler], uv.crack), crack.a);
        n = decodeNormal(texel, m.surface.w);
    }

    SurfaceInputs s;
    s.transmission = float3(0.0, 0.0, 0.0);
    s.reflectance = kDielectricF0;
    s.baseColour = colour.rgb;
    s.normal = toWorld(frame, n);
    s.geometricNormal = p.normal;
    s.volumeNormal = float3(0.0, 0.0, 0.0);
    // The mask, the detail layer's alpha where the block names it, moves the roughness and the
    // specular occlusion together.
    const float mask = m.options.y == kStaticLayersMaskDetailAlpha ? detail.a : 1.0;
    s.roughness = lerp(m.reflection.x, m.reflection.y, mask);
    s.metalness = m.surface.y;
    s.specularOcclusion = lerp(m.reflection.z, m.reflection.w, mask);
    s.occlusion = 1.0;
    s.alpha = 1.0;
    s.clipped = false;
    // Retail's alpha test reads the base times the detail alpha (RaShaderSTM.fx, getCompositeDiffuse);
    // without it the alpha is the base colour's.
    if (m.maps.w == kAlphaCutout)
        s.clipped = colour.a * detail.a < m.surface.z;
    else if (m.maps.w == kAlphaBlended)
        s.alpha = colour.a;
    return s;
}
