// rend-rewrite M6.6: the shadow function (Shadow/Shadow.h). What every receiver of the sun's light
// calls, through frame.slang's sunVisibility, for the share of the sun that reaches a point: the
// cascades near the camera, the receiver's own baked visibility beyond their reach.
//
// A point reads the finest cascade whose layer holds it with room for its filter. It is moved along
// its geometric normal by a few texels of that cascade first (the normal offset), which with the
// rasterised slope bias (Scene.h, depthViewBiasSlope) keeps surfaces from shadowing themselves; every
// tap away from the point compares against the receiver's plane there (shadowfilter.slang's
// receiverSlope), so a slope stays clear of its own surface across the whole filter. The filter takes
// the sun's size: a blocker search over the widest penumbra an occluder within ShadowFrame::filter.y
// can cast finds the occluders' mean distance above the receiver's plane, and the filter's radius is
// then the penumbra at that distance (the light's angular radius times it), kept within the smallest
// radius and the search's. The search gathers 2 by 2 texels a tap; where it finds no occluder the
// point is lit, where every texel is one it is shadowed. Where even the widest penumbra is under two
// texels the search is skipped and the smallest radius used. Both turn Vogel discs of taps by a
// per-pixel noise (and per frame with temporal anti-aliasing, which resolves it). Near a layer's edge
// the next cascade takes over across a band (dithered between the two under temporal anti-aliasing,
// blended otherwise), and before the reach the baked visibility.
// Native (README, Rules). Design: docs/subsystems/renderer/ (M6.6).
module shadow;

import bindless;
import shadowfilter;

#include "Shadow/Blocks.h"

// The blocker search's gathers (2 by 2 texels each) and the filter's comparisons, each on
// shadowfilter.slang's kShadowDisc16.
static const uint kSearchTaps = 16;
static const uint kFilterTaps = 16;
// The steepest receiver plane the taps follow, metres along the sun per metre across it (76 degrees).
static const float kMaxSlope = 4.0;

// Where `world` is in cascade `c`: its u and v across the layer and its depth (reverse-Z).
float3 cascadePoint(ShadowCascade c, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float3(dot(p, c.toShadow[0]), dot(p, c.toShadow[1]), dot(p, c.toShadow[2]));
}

// How far inside a cascade of `texels` across a point at `at` is, as a share of the layer, less
// the room its filter and normal offset need: negative outside.
float inside(ShadowFrame s, float texels, float3 at)
{
    if (at.z <= 0.0 || at.z >= 1.0)
        return -1.0;
    const float edge = min(min(at.x, 1.0 - at.x), min(at.y, 1.0 - at.y));
    return edge - (s.filter.w + s.filter.x + 2.0) / texels;
}

// The cascades that hold a point: the finest (first) and the next one (second, when `count` is 2),
// each by its place in the layer, its parameters, its layer and the receiver plane's depth slope in
// it. Found with constant indices, so the cascades are read field by field rather than as an array a
// run-time index picks from.
struct Held
{
    uint count;
    float3 at[2];
    float4 params[2];
    uint layer[2];
    float2 slope[2];  // depth per unit of u and v (receiverSlope); zero without a normal
    float room;       // the finest one's room (inside)
};

Held held(ShadowFrame s, float3 world, float3 normal)
{
    Held h;
    h.count = 0;
    h.room = -1.0;
    h.at[0] = h.at[1] = float3(0.0, 0.0, 0.0);
    h.params[0] = h.params[1] = float4(0.0, 0.0, 0.0, 0.0);
    h.layer[0] = h.layer[1] = 0;
    h.slope[0] = h.slope[1] = float2(0.0, 0.0);
    const uint count = min(s.counts.x, kShadowMaxCascades);
    [unroll]
    for (uint i = 0; i < kShadowMaxCascades; ++i)
    {
        if (i >= count || h.count >= 2)
            break;
        const float4 params = s.cascades[i].params;
        const float3 at = cascadePoint(s.cascades[i], world + normal * (s.filter.x * params.x));
        const float room = inside(s, params.z, at);
        if (room < 0.0)
            continue;
        // The slope's limit in depth per uv: kMaxSlope times the layer's side over its depth range.
        const float2 slope = receiverSlope(s.cascades[i].toShadow[0].xyz, s.cascades[i].toShadow[1].xyz,
                                           s.cascades[i].toShadow[2].xyz, normal, kMaxSlope * 2.0 * params.w / params.y);
        if (h.count == 0)
        {
            h.at[0] = at;
            h.params[0] = params;
            h.layer[0] = i;
            h.slope[0] = slope;
            h.room = room;
        }
        else
        {
            h.at[1] = at;
            h.params[1] = params;
            h.layer[1] = i;
            h.slope[1] = slope;
        }
        ++h.count;
    }
    return h;
}

// The lit share of a point at `at` in the cascade with `params` in layer `layer`, filtered; `slope`
// is the receiver plane's (Held::slope), `turn` (shadowTurn) turns the taps.
float filterCascade(ShadowFrame s, float3 at, float4 params, uint layer, float2 slope, float2x2 turn)
{
    const float texelUv = 1.0 / params.z;
    const float side = 2.0 * params.w;
    const uint maps = s.refs.x;
    const float smallest = s.filter.z * texelUv;

    float radius = smallest;
    // The widest penumbra an occluder within the search distance casts, as a share of the layer.
    const float search = s.shape.z * s.filter.y / side;
    if (search > 2.0 * texelUv)
    {
        const float searchUv = min(search, s.filter.w * texelUv);
        // An occluder is nearer the sun than the receiver's plane by more than a texel's depth and the
        // plane's rise over a texel each way (a gather's texels lie up to one from its tap).
        const float margin = params.x / params.y + texelUv * (abs(slope.x) + abs(slope.y));
        float sum = 0.0;
        float found = 0.0;
        [loop]
        for (uint k = 0; k < kSearchTaps; ++k)
        {
            const float2 offset = mul(turn, kShadowDisc16[k]) * searchUv;
            const float plane = at.z + dot(slope, offset);
            const float4 d = g_textures2DArray[maps].GatherRed(g_samplers[s.refs.z], float3(at.xy + offset, float(layer)));
            const float4 hit = step(plane + margin, d);
            sum += dot(hit, d - plane);
            found += dot(hit, float4(1.0, 1.0, 1.0, 1.0));
        }
        if (found == 0.0)
            return 1.0;
        if (found == 4.0 * float(kSearchTaps))
            return 0.0;
        // The occluders' mean distance above the receiver's plane along the sun, metres, and the
        // penumbra it casts, no wider than the search (which found no occluder beyond it).
        const float distance = sum / found * params.y;
        radius = clamp(distance * s.shape.z / side, smallest, searchUv);
    }

    float lit = 0.0;
    [loop]
    for (uint k = 0; k < kFilterTaps; ++k)
    {
        const float2 offset = mul(turn, kShadowDisc16[k]) * radius;
        lit += g_textures2DArray[maps].SampleCmpLevelZero(g_compareSamplers[s.refs.y],
                                                          float3(at.xy + offset, float(layer)), at.z + dot(slope, offset));
    }
    return lit / float(kFilterTaps);
}

// The share of the sun's light reaching `world` (geometric normal `normal`, or zero), at view depth
// `viewDepth` from the camera, as x + y * baked for the receiver's own baked visibility `baked`:
// the cascades near the camera, the baked visibility beyond their reach and wherever no cascade holds
// the point. `noise` in [0, 1) turns the filter's taps.
float2 sunShadowParts(ShadowFrame s, float3 world, float3 normal, float viewDepth, float noise)
{
    if (s.counts.x == 0)
        return float2(0.0, 1.0);
    const float far = saturate((viewDepth - (s.shape.x - s.shape.y)) / max(s.shape.y, 1e-3));
    if (far >= 1.0)
        return float2(0.0, 1.0);
    const Held h = held(s, world, normal);
    if (h.count == 0)
        return float2(0.0, 1.0);
    const float2x2 turn = shadowTurn(noise);
    // Across the band at the finest layer's edge the next cascade takes over, or the baked
    // visibility where none holds the point. With the next one, under temporal anti-aliasing
    // (ShadowFrame::counts.y) each pixel reads one of the two, the next with the band's share, and
    // the resolve blends them; the pick takes its own bands of the noise, so the pixels reading
    // either still take every turn. Otherwise both are read and blended. One call site, so the
    // filter is compiled once.
    const float t = h.room < s.shape.w ? 1.0 - h.room / s.shape.w : 0.0;
    uint first = 0;
    uint passes = 1;
    float weight = 1.0 - t;      // the finest one's
    float nextWeight = t;
    float bakedShare = t;
    if (t > 0.0 && h.count > 1)
    {
        bakedShare = 0.0;
        if (s.counts.y != 0)
        {
            first = frac(noise * 8.0) < t ? 1u : 0u;
            weight = nextWeight = 1.0;
        }
        else
            passes = 2;
    }
    float lit = 0.0;
    [loop]
    for (uint pass = first; pass < first + passes; ++pass)
    {
        const bool next = pass != 0;
        const float v = filterCascade(s, next ? h.at[1] : h.at[0], next ? h.params[1] : h.params[0],
                                      next ? h.layer[1] : h.layer[0], next ? h.slope[1] : h.slope[0], turn);
        lit += v * (next ? nextWeight : weight);
    }
    return float2((1.0 - far) * lit, far + (1.0 - far) * bakedShare);
}

// sunShadowParts applied to `baked`.
public float sunShadow(ShadowFrame s, float3 world, float3 normal, float viewDepth, float noise, float baked)
{
    const float2 parts = sunShadowParts(s, world, normal, viewDepth, noise);
    return parts.x + parts.y * baked;
}

// sunShadow's form for points without a surface (particles): one bilinear comparison at the point in
// the finest cascade that holds it, no offset, no search.
public float sunShadowPoint(ShadowFrame s, float3 world, float viewDepth, float baked)
{
    if (s.counts.x == 0)
        return baked;
    const float far = saturate((viewDepth - (s.shape.x - s.shape.y)) / max(s.shape.y, 1e-3));
    if (far >= 1.0)
        return baked;
    const Held h = held(s, world, float3(0.0, 0.0, 0.0));
    if (h.count == 0)
        return baked;
    const float lit = g_textures2DArray[s.refs.x].SampleCmpLevelZero(g_compareSamplers[s.refs.y],
                                                                      float3(h.at[0].xy, float(h.layer[0])), h.at[0].z);
    return lerp(lit, baked, far);
}

// The debug tint (kShadowDebugCascades): red, green, blue and yellow for the cascades a point reads,
// white beyond them.
public float3 shadowDebugTint(ShadowFrame s, float3 world, float viewDepth)
{
    const float3 tints[kShadowMaxCascades] = {float3(1.0, 0.35, 0.35), float3(0.35, 1.0, 0.35),
                                              float3(0.35, 0.5, 1.0), float3(1.0, 1.0, 0.3)};
    if (s.counts.x == 0 || viewDepth >= s.shape.x)
        return float3(1.0, 1.0, 1.0);
    const Held h = held(s, world, float3(0.0, 0.0, 0.0));
    return h.count == 0 ? float3(1.0, 1.0, 1.0) : tints[min(h.layer[0], kShadowMaxCascades - 1)];
}

// A noise in [0, 1) per pixel (Jimenez's interleaved gradient noise), moved by `offset` (the frame's
// dither offset, 0 without temporal anti-aliasing).
public float shadowNoise(float2 pixel, float offset)
{
    return frac(52.9829189 * frac(dot(floor(pixel), float2(0.06711056, 0.00583715))) + offset);
}
