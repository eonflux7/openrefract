// rend-rewrite M3.3: the standard surface (Material/Standard.h), evaluated into the lighting's
// inputs. Imported by the passes that draw it; no entry points of its own.
module standard;

import bindless;
import material;

// The block at row `address` of the material buffer `buffer` (bindless buffer index).
public StandardSurface loadStandard(uint buffer, uint address)
{
    return g_buffers[buffer].Load<StandardSurface>(address * kRowBytes);
}

// The texture coordinate sets the material reads: x the main set, y the detail set. The geometry
// stage passes those sets as SurfacePoint.uv and detailUv.
public uint2 standardTexcoordSets(StandardSurface m)
{
    return uint2(m.params.z & 0xFF, (m.params.z >> 8) & 0xFF);
}

// The set the main texture coordinates are animated by (Material/Standard.h, animationSet), or
// 0xFF for none.
public uint standardAnimationSet(StandardSurface m)
{
    return (m.params.z >> 16) & 0xFF;
}

float4 sampleOr(uint texture, uint sampler, float2 uv, float2 dx, float2 dy, float4 absent)
{
    if (texture == 0)
        return absent;
    return g_textures2D[texture].SampleGrad(g_samplers[sampler], uv, dx, dy);
}

// The surface's alpha from its base colour sample `base` and detail colour sample `detail`
// (Material/Standard.h): the base colour's alpha, or its brightness (kStandardAlphaFromBrightness:
// red + green + blue of the sRGB-encoded colour, not the linear one, which dark colours would sink
// below the cut-off), or the block's alpha when the texture's alpha holds the roughness instead; times the detail's
// alpha with kStandardAlphaTimesDetail.
float standardAlpha(StandardSurface m, float4 base, float4 detail)
{
    float alpha;
    if ((m.params.z & kStandardAlphaFromBrightness) != 0)
    {
        const float3 c = saturate(base.rgb);
        const float3 encoded = select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
        alpha = min(encoded.r + encoded.g + encoded.b, 1.0);
    }
    else
    {
        const uint mask = (m.params.z & kStandardMaskBits) >> kStandardMaskShift;
        alpha = mask == kStandardMaskBaseAlpha ? m.baseColour.a : base.a;
    }
    if ((m.params.z & kStandardAlphaTimesDetail) != 0)
        alpha *= detail.a;
    return alpha;
}

// Whether a cut-out surface discards the point with main and detail texture coordinates `pointUv`
// and `pointDetailUv` (SurfacePoint.uv, .detailUv): evaluateStandard's `clipped` with only the
// colour textures sampled, for the cut-out prepass.
public bool standardClipped(StandardSurface m, float2 pointUv, float2 pointDetailUv)
{
    if (m.params.w != kAlphaCutout)
        return false;
    const float2 uv = pointUv * m.uvTransform.xy + m.uvTransform.zw;
    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    const float4 base = m.baseColour * sampleOr(m.textures.x, m.params.y, uv, ddx(uv), ddy(uv), one);
    float4 detail = one;
    if ((m.params.z & kStandardAlphaTimesDetail) != 0)
    {
        const float2 detailUv = pointDetailUv * m.detailUvTransform.xy + m.detailUvTransform.zw;
        detail = sampleOr(m.textures.w, m.params.y, detailUv, ddx(detailUv), ddy(detailUv), one);
    }
    return standardAlpha(m, base, detail) < m.scales.z;
}

// The surface's inputs at `p` (Material/Standard.h gives the formulas). Textures are sampled with
// explicit gradients, so a call in divergent control flow is defined.
public SurfaceInputs evaluateStandard(StandardSurface m, SurfacePoint p)
{
    const uint sampler = m.params.y;
    const float2 uv = p.uv * m.uvTransform.xy + m.uvTransform.zw;
    const float2 duvx = ddx(uv);
    const float2 duvy = ddy(uv);
    const float2 detailUv = p.detailUv * m.detailUvTransform.xy + m.detailUvTransform.zw;
    const float2 ddetailx = ddx(detailUv);
    const float2 ddetaily = ddy(detailUv);
    const float3x3 frame = tangentFrame(p, uv);

    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    const float4 base = m.baseColour * sampleOr(m.textures.x, sampler, uv, duvx, duvy, one);
    const float4 orm = sampleOr(m.textures.z, sampler, uv, duvx, duvy, one);

    SurfaceInputs s;
    s.transmission = float3(0.0, 0.0, 0.0);
    s.reflectance = kDielectricF0;
    s.baseColour = base.rgb;
    const float4 detail = sampleOr(m.textures.w, sampler, detailUv, ddetailx, ddetaily, one);
    if (m.textures.w != 0)
        s.baseColour *= m.detailColour.rgb * detail.rgb;

    float3 n = float3(0.0, 0.0, 1.0);
    const float4 normalTexel = sampleOr(m.textures.y, sampler, uv, duvx, duvy, one);
    if (m.textures.y != 0)
        n = decodeNormal(normalTexel, m.scales.x);
    if (m.params.x != 0)
        n = reorient(n, decodeNormal(sampleOr(m.params.x, sampler, detailUv, ddetailx, ddetaily, one), m.scales.y));
    s.normal = toWorld(frame, n);
    s.geometricNormal = p.normal;
    s.volumeNormal = float3(0.0, 0.0, 0.0);

    // The mask, where the block names one, drives the roughness and the specular occlusion together.
    const uint maskSource = (m.params.z & kStandardMaskBits) >> kStandardMaskShift;
    const bool masked = maskSource != kStandardMaskNone;
    const float mask = maskSource == kStandardMaskBaseAlpha     ? base.a
                       : maskSource == kStandardMaskDetailAlpha ? detail.a
                                                                : normalTexel.a;
    s.roughness = lerp(m.surface.x, m.surface.y, masked ? mask : orm.g);
    s.metalness = m.surface.z * orm.b;
    s.occlusion = lerp(1.0, orm.r, m.surface.w);
    s.specularOcclusion = masked ? lerp(m.detailColour.w, m.scales.w, mask) : m.scales.w;

    const float alpha = standardAlpha(m, base, detail);
    s.alpha = 1.0;
    s.clipped = false;
    if (m.params.w == kAlphaCutout)
        s.clipped = alpha < m.scales.z;
    else if (m.params.w == kAlphaBlended)
        s.alpha = alpha;
    return s;
}
