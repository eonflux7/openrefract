// rend-rewrite M6.6: the shadow function (Shadow/Shadow.h). What every receiver of the sun's light
// calls, through frame.slang's sunVisibility, for the share of the sun that reaches a point: the
// cascades near the camera, the receiver's own baked visibility beyond their reach.
//
// A point reads the finest cascade whose layer holds it with room for its filter. It is moved along
// its geometric normal by a few texels of that cascade first (the normal offset), which with the
// rasterised slope bias (Scene.h, depthViewBiasSlope) keeps surfaces from shadowing themselves. The
// filter takes the sun's size: a blocker search over the widest penumbra an occluder within
// ShadowFrame::filter.y can cast finds the occluders' mean depth, and the filter's radius is then the
// penumbra at the receiver's distance from them (the light's angular radius times that distance),
// kept within the smallest and largest radius. Where even the widest penumbra is under two texels the
// search is skipped and the smallest radius used. Both use a Poisson disc of comparison taps turned by
// a per-pixel noise (and per frame with temporal anti-aliasing, which resolves it). Near a layer's
// edge the next cascade takes over across a band, and before the reach the baked visibility.
// Native (README, Rules). Design: docs/rend-rewrite/ (M6.6).
module shadow;

import bindless;

#include "Shadow/Blocks.h"

static const uint kTaps = 16;
static const float2 kPoisson[kTaps] = {
    float2(-0.94201624, -0.39906216), float2(0.94558609, -0.76890725), float2(-0.09418410, -0.92938870),
    float2(0.34495938, 0.29387760),   float2(-0.91588581, 0.45771432), float2(-0.81544232, -0.87912464),
    float2(-0.38277543, 0.27676845),  float2(0.97484398, 0.75648379),  float2(0.44323325, -0.97511554),
    float2(0.53742981, -0.47373420),  float2(-0.26496911, -0.41893023), float2(0.79197514, 0.19090188),
    float2(-0.24188840, 0.99706507),  float2(-0.81409955, 0.91437590), float2(0.19984126, 0.78641367),
    float2(0.14383161, -0.14100790)};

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
// each by its place in the layer, its parameters and its layer. Found with constant indices, so the
// cascades are read field by field rather than as an array a run-time index picks from.
struct Held
{
    uint count;
    float3 at[2];
    float4 params[2];
    uint layer[2];
    float room;  // the finest one's room (inside)
};

Held held(ShadowFrame s, float3 world, float3 normal)
{
    Held h;
    h.count = 0;
    h.room = -1.0;
    h.at[0] = h.at[1] = float3(0.0, 0.0, 0.0);
    h.params[0] = h.params[1] = float4(0.0, 0.0, 0.0, 0.0);
    h.layer[0] = h.layer[1] = 0;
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
        if (h.count == 0)
        {
            h.at[0] = at;
            h.params[0] = params;
            h.layer[0] = i;
            h.room = room;
        }
        else
        {
            h.at[1] = at;
            h.params[1] = params;
            h.layer[1] = i;
        }
        ++h.count;
    }
    return h;
}

// The lit share of a point at `at` in the cascade with `params` in layer `layer`, filtered; `noise`
// in [0, 1) turns the taps.
float filterCascade(ShadowFrame s, float3 at, float4 params, uint layer, float noise)
{
    const float texel = params.x;
    const float texelUv = 1.0 / params.z;
    const float side = 2.0 * params.w;
    const uint layers = s.refs.x;
    const float angle = noise * 6.2831853;
    const float2x2 turn = float2x2(cos(angle), -sin(angle), sin(angle), cos(angle));

    float radius = s.filter.z * texelUv;
    // The widest penumbra an occluder within the search distance casts, as a share of the layer.
    const float search = s.shape.z * s.filter.y / side;
    if (search > 2.0 * texelUv)
    {
        const float searchUv = min(search, s.filter.w * texelUv);
        // An occluder is nearer the sun than the receiver by more than a texel's depth.
        const float margin = texel / params.y;
        float sum = 0.0;
        float found = 0.0;
        [loop]
        for (uint k = 0; k < kTaps; ++k)
        {
            const float2 uv = at.xy + mul(turn, kPoisson[k]) * searchUv;
            const float d = g_textures2DArray[layers].SampleLevel(g_samplers[s.refs.z], float3(uv, float(layer)), 0.0).r;
            if (d > at.z + margin)
            {
                sum += d;
                found += 1.0;
            }
        }
        if (found == 0.0)
            return 1.0;
        // The occluders' mean distance from the receiver along the sun, metres, and its penumbra.
        const float distance = (sum / found - at.z) * params.y;
        radius = clamp(distance * s.shape.z / side, s.filter.z * texelUv, s.filter.w * texelUv);
    }

    float lit = 0.0;
    [loop]
    for (uint k = 0; k < kTaps; ++k)
    {
        const float2 uv = at.xy + mul(turn, kPoisson[k]) * radius;
        lit += g_textures2DArray[layers].SampleCmpLevelZero(g_compareSamplers[s.refs.y], float3(uv, float(layer)), at.z);
    }
    return lit / float(kTaps);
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
    // Across the band at the finest layer's edge the next cascade takes over, or the baked
    // visibility where none holds the point.
    const float t = h.room < s.shape.w ? 1.0 - h.room / s.shape.w : 0.0;
    const uint passes = t > 0.0 && h.count > 1 ? 2u : 1u;
    float lit = 0.0;
    [loop]
    for (uint pass = 0; pass < passes; ++pass)
    {
        const float v = filterCascade(s, pass == 0 ? h.at[0] : h.at[1], pass == 0 ? h.params[0] : h.params[1],
                                      pass == 0 ? h.layer[0] : h.layer[1], noise);
        lit += pass == 0 ? v * (1.0 - t) : v * t;
    }
    const float bakedShare = passes == 1 ? t : 0.0;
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
