// rend-rewrite M6.7: the local lights (Lights/Lights.h) at a surface point. Imported by frame.slang,
// which hands every receiver the walk (localLightsShade), and by meshscene.slang, whose local views'
// vertex stage places casters in a face's slot (localFaceClip); no entry points of its own.
//
// A point finds its lights through the scene camera's froxel grid (LocalLightFrame::cellFromWorld),
// whatever view draws it, and walks them in the list's order. Each light: inverse-square falloff from
// its sphere (bounded by the sphere's radius near the source), windowed smoothly to zero at its range;
// a smooth spot cone; its shadow; then lighting.slang's sphere-light model. A baked-fallback light is
// weighted by the point's fade (localBakedFade), the baked light by its complement.
//
// The shadow: the face the point lies in (the major axis of its direction from the light for a cube,
// the one face of a spot), the point moved along its normal by a share of a texel at its distance
// first. Its penumbra takes the light's size, as the sun's (shadow.slang): a blocker search of 8 taps
// over the widest penumbra an occluder within the search distance can cast gives the occluders' mean
// distance, and 12 comparison taps filter over the penumbra they cast, kept within the guard band;
// where even the widest penumbra is under two texels the search is skipped. Native (README, Rules).
// Design: docs/rend-rewrite/ (M6.7).
module locallight;

import bindless;
import froxel;
import material;
import lighting;

#include "Lights/Blocks.h"

static const float2 kLocalTaps[12] = {
    float2(-0.94201624, -0.39906216), float2(0.94558609, -0.76890725), float2(-0.09418410, -0.92938870),
    float2(0.34495938, 0.29387760),   float2(-0.91588581, 0.45771432), float2(-0.81544232, -0.87912464),
    float2(-0.38277543, 0.27676845),  float2(0.97484398, 0.75648379),  float2(0.44323325, -0.97511554),
    float2(0.53742981, -0.47373420),  float2(-0.26496911, -0.41893023), float2(0.79197514, 0.19090188)};
static const uint kLocalSearchTaps = 8;
static const uint kLocalFilterTaps = 12;
// How far from its receiver an occluder is searched for, metres.
static const float kLocalSearchDistance = 4.0;
// The filter's smallest radius, texels.
static const float kLocalMinFilter = 1.0;

public LocalFace loadLocalFace(uint buffer, uint offset, uint face)
{
    return g_buffers[buffer].Load<LocalFace>(offset + face * 112);
}

public float4 localFaceClip(LocalFace face, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float4(dot(p, face.toClip[0]), dot(p, face.toClip[1]), dot(p, face.toClip[2]), dot(p, face.toClip[3]));
}

// The point's cell in the scene camera's grid.
FroxelCell localCell(LocalLightFrame ll, float3 world)
{
    const float4 p = float4(world, 1.0);
    const float4 clip = float4(dot(p, ll.cellFromWorld[0]), dot(p, ll.cellFromWorld[1]), dot(p, ll.cellFromWorld[2]),
                               dot(p, ll.cellFromWorld[3]));
    const float2 size = float2(ll.camera.w, asfloat(ll.samplers.z));
    const float2 pixel = clip.w > 1e-4 ? (clip.xy / clip.w * 0.5 + 0.5) * size : size * 0.5;
    return froxelCell(ll.grid, pixel, dot(p, ll.depthRow));
}

// The share of the baked light a point keeps (1 beyond the fade distance; 0 where the baked-fallback
// lights light it at runtime), and so 1 minus the weight of those lights.
public float localBakedFade(LocalLightFrame ll, float3 world)
{
    if (ll.list.buffers.x == 0)
        return 1.0;
    const float d = length(world - ll.camera.xyz);
    return 1.0 - saturate((ll.fade.x - d) / max(ll.fade.y, 1e-3));
}

// The face of light `l` that holds the direction `d` from the light.
uint localFaceIndex(LocalLight l, float3 d)
{
    if (l.shape.w < 6)
        return l.shape.z;
    const float3 a = abs(d);
    uint axis = a.x >= a.y && a.x >= a.z ? 0u : (a.y >= a.z ? 1u : 2u);
    const float component = axis == 0 ? d.x : (axis == 1 ? d.y : d.z);
    return l.shape.z + axis * 2 + (component < 0.0 ? 1u : 0u);
}

// The taps' rotation for `noise` in [0, 1): a turn by that share of a circle, the same for every light
// at the point.
float2x2 localTurn(float noise)
{
    float s, c;
    sincos(noise * 6.2831853, s, c);
    return float2x2(c, -s, s, c);
}

// The share of light `l` reaching `world` (geometric normal `normal`) past its casters; `turn`
// (localTurn) turns the taps. `taps` false: one comparison, no offset (particles).
float localShadow(LocalLightFrame ll, LocalLight l, float3 world, float3 normal, float2x2 turn, bool taps)
{
    if (l.shape.w == 0)
        return 1.0;
    const LocalFace face = loadLocalFace(ll.refs.x, ll.refs.y + kLocalFacesBytes, localFaceIndex(l, world - l.position.xyz));
    const float tanHalf = face.params.z;
    const float side = face.params.w;
    // A texel's side at the receiver's distance along the face.
    const float along = localFaceClip(face, world).w;
    if (along <= face.params.x)
        return 1.0;
    const float texel = 2.0 * along * tanHalf / side;
    const float3 moved = taps ? world + normal * (ll.fade.w * texel) : world;
    const float4 clip = localFaceClip(face, moved);
    if (clip.w <= face.params.x)
        return 1.0;
    const float2 ndc = clip.xy / clip.w;
    if (any(abs(ndc) > 1.0))
        return 1.0;
    const float2 uv = ndc * face.slot.xy + face.slot.zw;
    const float depth = clip.z / clip.w;
    const uint atlas = face.refs.x == 0 ? ll.refs.z : ll.refs.w;
    if (!taps)
        return g_textures2D[atlas].SampleCmpLevelZero(g_compareSamplers[ll.samplers.x], uv, depth);

    // Reverse-Z: depth = A / z + B.
    const float n = face.params.x, F = face.params.y;
    const float A = n * F / (F - n);
    const float B = -n / (F - n);
    const float uvPerTexel = 2.0 * face.slot.x / side;
    const float radius = l.intensity.w;
    float filter = kLocalMinFilter;
    // The widest penumbra: an occluder at the search distance from the receiver.
    const float nearest = max(clip.w - kLocalSearchDistance, n);
    const float widest = radius * (clip.w - nearest) / nearest / texel;
    if (widest > 2.0)
    {
        const float searchTexels = min(widest, ll.fade.z);
        float sum = 0.0;
        float found = 0.0;
        [loop]
        for (uint k = 0; k < kLocalSearchTaps; ++k)
        {
            const float2 at = uv + mul(turn, kLocalTaps[k]) * (searchTexels * uvPerTexel);
            const float d = g_textures2D[atlas].SampleLevel(g_samplers[ll.samplers.y], at, 0.0).r;
            if (d > depth)
            {
                sum += d;
                found += 1.0;
            }
        }
        if (found == 0.0)
            return 1.0;
        const float blocker = A / max(sum / found - B, 1e-6);
        filter = clamp(radius * (clip.w - blocker) / max(blocker, n) / texel, kLocalMinFilter, ll.fade.z);
    }
    float lit = 0.0;
    [loop]
    for (uint k = 0; k < kLocalFilterTaps; ++k)
    {
        const float2 at = uv + mul(turn, kLocalTaps[k]) * (filter * uvPerTexel);
        lit += g_textures2D[atlas].SampleCmpLevelZero(g_compareSamplers[ll.samplers.x], at, depth);
    }
    return lit / float(kLocalFilterTaps);
}

// Light `l`'s illuminance at `world`, lux on a surface facing it, without its shadow: the falloff,
// the window and the cone. `toLight` and `distance` are filled in.
public float3 localIlluminance(LocalLight l, float3 world, out float3 toLight, out float distance)
{
    toLight = l.position.xyz - world;
    const float d2 = dot(toLight, toLight);
    distance = sqrt(d2);
    const float range = l.position.w;
    if (distance >= range)
        return float3(0.0, 0.0, 0.0);
    const float radius = l.intensity.w;
    const float x = d2 / (range * range);
    const float window = saturate(1.0 - x * x);
    float e = window * window / max(d2, radius * radius);
    if ((l.shape.y & kLocalLightSpot) != 0)
    {
        const float c = dot(-toLight / max(distance, 1e-4), l.spot.xyz);
        const float t = saturate((c - l.spot.w) / max(asfloat(l.shape.x) - l.spot.w, 1e-4));
        e *= t * t;
    }
    return l.intensity.rgb * e;
}

public LocalLight loadLocalLight(LocalLightFrame ll, uint index)
{
    return g_buffers[ll.refs.x].Load<LocalLight>(ll.refs.y + index * 64);
}

// The radiance the local lights reflect from surface `s` at `world` towards the camera at `camera`,
// pre-exposed; `noise` in [0, 1) turns the shadows' taps.
public float3 localLightsShade(LocalLightFrame ll, LightFrame L, SurfaceInputs s, float3 world, float3 camera,
                               float noise)
{
    if (ll.list.buffers.x == 0)
        return float3(0.0, 0.0, 0.0);
    const FroxelCell cell = localCell(ll, world);
    const uint words = froxelWords(ll.list);
    // Nothing is prepared for a point whose cell holds no light.
    uint any = 0;
    for (uint w = 0; w < words; ++w)
        any |= froxelBits(ll.list, cell, w);
    if (any == 0)
        return float3(0.0, 0.0, 0.0);
    const PointShading p = preparePoint(L, s, world, camera);
    const float bakedWeight = 1.0 - localBakedFade(ll, world);
    const float2x2 turn = localTurn(noise);
    float3 colour = float3(0.0, 0.0, 0.0);
    for (uint w = 0; w < words; ++w)
    {
        uint bits = froxelBits(ll.list, cell, w);
        while (bits != 0)
        {
            const uint index = w * 32 + firstbitlow(bits);
            bits &= bits - 1;
            const LocalLight l = loadLocalLight(ll, index);
            const float weight = (l.shape.y & kLocalLightBakedFallback) != 0 ? bakedWeight : 1.0;
            if (weight <= 0.0)
                continue;
            float3 toLight;
            float distance;
            const float3 e = localIlluminance(l, world, toLight, distance);
            if (all(e <= 0.0))
                continue;
            // Facing away from the light, nothing is lit (a thin surface's back face is its own).
            if (dot(s.geometricNormal, toLight) <= 0.0 && all(s.transmission <= 0.0))
                continue;
            const float shadow = localShadow(ll, l, world, s.geometricNormal, turn, true);
            if (shadow <= 0.0)
                continue;
            colour += shadePoint(p, s, toLight, distance, l.intensity.w, e * (shadow * weight));
        }
    }
    return colour * L.exposure.x;
}

// The local lights' illuminance at a point without a surface (a particle's corner), lux on a surface
// facing each light with normal `normal` weighted as Lambert's cosine, one shadow comparison each.
// Not pre-exposed.
public float3 localLightsAt(LocalLightFrame ll, float3 world, float3 normal)
{
    if (ll.list.buffers.x == 0)
        return float3(0.0, 0.0, 0.0);
    const FroxelCell cell = localCell(ll, world);
    const uint words = froxelWords(ll.list);
    const float bakedWeight = 1.0 - localBakedFade(ll, world);
    float3 light = float3(0.0, 0.0, 0.0);
    for (uint w = 0; w < words; ++w)
    {
        uint bits = froxelBits(ll.list, cell, w);
        while (bits != 0)
        {
            const uint index = w * 32 + firstbitlow(bits);
            bits &= bits - 1;
            const LocalLight l = loadLocalLight(ll, index);
            const float weight = (l.shape.y & kLocalLightBakedFallback) != 0 ? bakedWeight : 1.0;
            if (weight <= 0.0)
                continue;
            float3 toLight;
            float distance;
            const float3 e = localIlluminance(l, world, toLight, distance);
            if (all(e <= 0.0))
                continue;
            const float facing = saturate(dot(normal, toLight / max(distance, 1e-4)));
            light += e * (facing * weight * localShadow(ll, l, world, normal, localTurn(0.0), false));
        }
    }
    return light;
}

// The debug tint (kLocalDebugCells): the lights the point's cell holds, from grey for none through
// blue and green to red for 16 or more.
public float3 localCellTint(LocalLightFrame ll, float3 world)
{
    uint count = 0;
    if (ll.list.buffers.x != 0)
    {
        const FroxelCell cell = localCell(ll, world);
        const uint words = froxelWords(ll.list);
        for (uint w = 0; w < words; ++w)
            count += countbits(froxelBits(ll.list, cell, w));
    }
    if (count == 0)
        return float3(0.5, 0.5, 0.5);
    const float t = saturate(float(count) / 16.0);
    return t < 0.5 ? lerp(float3(0.2, 0.3, 1.0), float3(0.2, 1.0, 0.3), t * 2.0)
                   : lerp(float3(0.2, 1.0, 0.3), float3(1.0, 0.2, 0.2), t * 2.0 - 1.0);
}
